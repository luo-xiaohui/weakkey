#include "core/session_generator.hpp"

#include "core/adaptive_engine.hpp"
#include "core/generated_affixes.hpp"
#include "core/training_policy.hpp"
#include "core/custom_text_generator.hpp"
#include "core/metrics_engine.hpp"
#include "core/word_bank.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <map>
#include <cstdint>
#include "storage/mini_json.hpp"
#include <optional>
#include <span>
#include <utility>

namespace weakkey::core {
namespace {

double uniform(std::mt19937& rng) {
  return std::generate_canonical<double, 53>(rng);
}

int weightedPick(std::span<const int> candidates, std::span<const double> weights,
                 const std::function<double()>& rng) {
  double draw = rng() * std::accumulate(weights.begin(), weights.end(), 0.0);
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    draw -= weights[i];
    if (draw <= 0.0) return candidates[i];
  }
  return candidates.back();
}

std::optional<int> pickCapped(std::span<const int> candidates, std::span<const double> weights,
                              std::span<int> counts, int last, const std::function<double()>& rng) {
  if (candidates.empty()) return std::nullopt;
  for (int tries = 0; tries < 12; ++tries) {
    const int selected = weightedPick(candidates, weights, rng);
    auto& count = counts[static_cast<std::size_t>(selected)];
    if (count < kWordCap && selected != last) {
      ++count;
      return selected;
    }
  }
  std::vector<int> available;
  std::vector<double> availableWeights;
  for (std::size_t index = 0; index < candidates.size(); ++index) {
    if (counts[static_cast<std::size_t>(candidates[index])] >= kWordCap) continue;
    available.push_back(candidates[index]);
    availableWeights.push_back(weights[index]);
  }
  if (available.empty()) return std::nullopt;
  const int selected = weightedPick(available, availableWeights, rng);
  ++counts[static_cast<std::size_t>(selected)];
  return selected;
}

struct RetestPool {
  std::vector<int> indices;
  std::vector<double> weights;
};

// Recheck up to one needsRetest letter and one needsRetest bigram (current mode first),
// capped at half the exploration stream so general exploration always retains >= 50%.
std::vector<RetestPool> retestPools(Mode mode, const ImpactModel& impact, const std::vector<double>& explore) {
  const auto& bank = WordBank::instance();
  const auto bestLetter = [&]() -> std::optional<RetestPool> {
    std::vector<std::pair<double, char>> letters;
    for (const auto& [key, item] : impact.letters) {
      if (item.needsRetest) letters.emplace_back(-item.excess, key);
    }
    std::sort(letters.begin(), letters.end());
    for (const auto& entry : letters) {
      const char key = entry.second;
      RetestPool pool;
      for (const int index : bank.wordsForLetter(key)) {
        const auto i = static_cast<std::size_t>(index);
        if (bank.words()[i].find(key, 1) == std::string::npos || i >= explore.size()) continue;
        pool.indices.push_back(index);
        pool.weights.push_back(explore[i]);
      }
      if (pool.indices.size() >= 4) return pool;
    }
    return std::nullopt;
  };
  const auto bestBigram = [&]() -> std::optional<RetestPool> {
    std::vector<std::pair<double, std::string>> bigrams;
    for (const auto& [key, item] : impact.bigrams) {
      if (item.needsRetest) bigrams.emplace_back(-item.excess, key);
    }
    std::sort(bigrams.begin(), bigrams.end());
    for (const auto& entry : bigrams) {
      RetestPool pool;
      for (const int index : bank.wordsForBigram(entry.second)) {
        const auto i = static_cast<std::size_t>(index);
        if (i >= explore.size()) continue;
        pool.indices.push_back(index);
        pool.weights.push_back(explore[i]);
      }
      if (pool.indices.size() >= 2) return pool;
    }
    return std::nullopt;
  };
  std::vector<RetestPool> pools;
  auto first = mode == Mode::Letter ? bestLetter() : bestBigram();
  auto second = mode == Mode::Letter ? bestBigram() : bestLetter();
  if (first) pools.push_back(std::move(*first));
  if (second) pools.push_back(std::move(*second));
  return pools;
}

} // namespace

std::vector<WordPiece> probeWords(std::size_t amount, const ImpactModel* impact, std::size_t poolSize,
                                 std::span<int> counts, const std::function<double()>& rng, bool cold, Mode mode) {
  const auto& bank = WordBank::instance();
  if (poolSize > bank.words().size() || (!counts.empty() && counts.size() < poolSize)) {
    throw std::invalid_argument("Invalid probe pool");
  }
  if (!poolSize || !amount) return {};
  std::vector<int> candidates(poolSize);
  std::iota(candidates.begin(), candidates.end(), 0);
  // Hold the reference distribution fixed as the training dictionary grows.
  const auto core = std::min<std::size_t>(WordBank::kCoreWordCount, poolSize);
  const auto evaluate = !impact || cold ? amount : amount * 2 / 3;
  std::vector<double> frequency(poolSize), explore(poolSize);
  for (std::size_t i = 0; i < poolSize; ++i) {
    frequency[i] = bank.wordFreqWeight(candidates[i]);
    if (evaluate == amount) continue;
    const auto& word = bank.words()[i];
    double uncertainty = 0;
    for (std::size_t j = 1; j < word.size(); ++j) {
      const auto it = impact->bigrams.find(word.substr(j - 1, 2));
      const auto* b = it == impact->bigrams.end() ? nullptr : &it->second;
      uncertainty += (b && b->needsRetest ? 2.5 : 1.0) / std::sqrt(1.0 + (b ? b->n : 0.0));
    }
    explore[i] = frequency[i] * (word.size() > 1 ? uncertainty / static_cast<double>(word.size() - 1) : 1.0);
  }
  const auto retests = evaluate < amount ? retestPools(mode, *impact, explore) : std::vector<RetestPool>{};
  std::vector<WordPiece> items;
  items.reserve(amount);
  int last = -1;
  while (items.size() < amount) {
    const bool assessment = items.size() < evaluate;
    const auto pool = std::span(candidates).first(assessment ? core : poolSize);
    const auto weights = std::span(assessment ? frequency : explore).first(pool.size());
    int index = 0;
    if (!counts.empty()) {
      std::optional<int> picked;
      if (!assessment && !retests.empty()) {
        const std::size_t exploreIdx = items.size() - evaluate;
        if (exploreIdx % 2 == 0) {
          const auto& retest = retests[(exploreIdx / 2) % retests.size()];
          picked = pickCapped(retest.indices, retest.weights, counts, last, rng);
        }
      }
      if (!picked) picked = pickCapped(pool, weights, counts, last, rng);
      if (!picked) break;
      index = *picked;
    } else {
      for (int tries = 0; tries < 5; ++tries) {
        index = weightedPick(pool, weights, rng);
        if (index != last) break;
      }
    }
    items.push_back({bank.words()[static_cast<std::size_t>(index)], assessment ? 'p' : 'e', index});
    last = index;
  }
  return items;
}

namespace {

void shuffleAndSeparate(std::vector<WordPiece>& pieces, std::mt19937& rng) {
  for (std::size_t i = pieces.size(); i > 1; --i) {
    const auto other = static_cast<std::size_t>(uniform(rng) * static_cast<double>(i));
    std::swap(pieces[i - 1], pieces[other]);
  }
  ISessionGenerator::separateAdjacent(pieces);
}

struct TargetPool {
  const std::vector<int>& candidates;
  std::vector<double> weights;
};

TargetPool targetPool(Mode mode, const std::string& focus, const ImpactModel& impact,
                      const std::vector<std::string>& all, int power) {
  const auto& bank = WordBank::instance();
  const auto& candidates = mode == Mode::Letter ?
      bank.wordsForLetter(focus.size() == 1 ? focus[0] : '\0') : bank.wordsForBigram(focus);
  double maxImpact = 1.0;
  if (mode == Mode::Letter && !candidates.empty()) {
    for (const auto& [bigram, item] : impact.bigrams) {
      if (bigram.size() == 2 && bigram[1] == focus[0]) maxImpact = std::max(maxImpact, item.impact);
    }
  }
  std::vector<double> weights;
  for (const int index : candidates) {
    double weight = bank.wordFreqWeight(index);
    if (mode == Mode::Letter) {
      const auto& word = bank.words()[static_cast<std::size_t>(index)];
      double incoming = 0.0;
      for (std::size_t j = 1; j < word.size(); ++j) {
        if (word[j] != focus[0]) continue;
        const auto it = impact.bigrams.find(word.substr(j - 1, 2));
        if (it != impact.bigrams.end()) incoming += it->second.impact / maxImpact;
      }
      weight *= (incoming > 0.0 ? 0.2 + 4.0 * incoming : 1.0) *
                std::min(1.0, static_cast<double>(word.size()) / 4.0);
    }
    const auto& word = bank.words()[static_cast<std::size_t>(index)];
    std::size_t hits = 0;
    for (std::size_t j = 0; j + focus.size() <= word.size(); ++j)
      if (std::find(all.begin(), all.end(), word.substr(j, focus.size())) != all.end()) ++hits;
    weights.push_back(weight * focusGain(hits, word.size() + 1 - focus.size(), power));
  }
  return {candidates, std::move(weights)};
}

GeneratedSession generatePractice(Mode mode, const GeneratorContext& ctx) {
  const auto& bank = WordBank::instance();
  const auto bankSize = bank.words().size();
  const auto length = static_cast<std::size_t>(std::clamp(ctx.settings.len == 0 ? 40 : ctx.settings.len, 10, 200));
  const auto pinned=ctx.settings.manualFocusByScope.find(ctx.settings.focusScope(mode));
  const std::vector<std::string> empty;
  auto manual=ctx.settings.layout==KeyboardLayoutId::QwertyUs?
      (mode==Mode::Letter?ctx.settings.manualLetter:ctx.settings.manualBigram):
      pinned!=ctx.settings.manualFocusByScope.end()?pinned->second:empty;
  std::erase_if(manual,[&](const auto& k){return !validFocus("en",mode,k);});
  const auto normalSessions = std::count_if(ctx.sessions.begin(), ctx.sessions.end(),
      [](const auto& s) { return isEnBaselineSession(s) && trainingPolicy(s).contributesColdStart; });

  GeneratedSession result;
  result.layout = ctx.settings.layout;
  result.mode = mode;
  result.manual = !manual.empty();
  result.cold = !result.manual && normalSessions < kColdSessions;
  if (result.manual) result.focus = manual;
  else if (!result.cold) result.focus = AdaptiveEngine::selectAutoFocus(mode, ctx.sessions, ctx.impact, ctx.cache);

  const auto draw = [&] { return uniform(ctx.rng); };
  std::vector<int> counts(bankSize);
  if (result.focus.empty()) {
    if (!result.cold) {
      result.idle.emplace();
      const auto status = AdaptiveEngine::computeFocusStatus(mode, ctx.sessions, ctx.impact, ctx.cache);
      for (const auto& ranked : AdaptiveEngine::rankImpact(mode, ctx.impact)) {
        const auto it = status.find(ranked.key);
        if (it == status.end() || !it->second.excluded) continue;
        auto& keys = it->second.status == FocusState::Done ? result.idle->done : result.idle->rest;
        if (keys.size() < 4) keys.push_back(ranked.key);
      }
    }
    auto items = probeWords(length, &ctx.impact, bankSize, counts, draw, result.cold, mode);
    auto [text, parts] = ISessionGenerator::buildTextAndParts(items);
    result.text = std::move(text);
    result.parts = std::move(parts);
    return result;
  }

  const auto plan = focusPlan(ctx.settings.focusStrength);
  std::vector<TargetPool> pools;
  for (const auto& focus : result.focus) pools.push_back(targetPool(mode, focus, ctx.impact, result.focus, plan.power));
  const auto targeted = static_cast<std::size_t>(std::round(static_cast<double>(length) * plan.target));
  std::vector<WordPiece> pieces;
  std::size_t nextPool = 0;
  while (pieces.size() < targeted) {
    const int last = pieces.empty() ? -1 : pieces.back().wordIndex;
    std::optional<int> index;
    for (std::size_t attempt = 0; attempt < pools.size() && !index; ++attempt) {
      const auto& pool = pools[nextPool++ % pools.size()];
      index = pickCapped(pool.candidates, pool.weights, counts, last, draw);
    }
    if (!index) break;
    pieces.push_back({bank.words()[static_cast<std::size_t>(*index)], 't', *index});
  }
  auto probes = probeWords(length - pieces.size(), &ctx.impact, bankSize,
                           counts, draw, false, mode);
  for (auto& probe : probes) pieces.push_back(std::move(probe));
  shuffleAndSeparate(pieces, ctx.rng);

  auto [text, parts] = ISessionGenerator::buildTextAndParts(pieces);
  result.text = std::move(text);
  result.parts = std::move(parts);
  result.why = AdaptiveEngine::explainFocus(mode, result.focus, result.manual, ctx.sessions, ctx.impact, ctx.cache);
  return result;
}

} // namespace

void ISessionGenerator::separateAdjacent(std::vector<WordPiece>& items) {
  for (std::size_t k = 1; k < items.size(); ++k) {
    if (items[k].word != items[k - 1].word) continue;
    for (std::size_t j = 0; j < items.size(); ++j) {
      if (j == k || j == k - 1) continue;
      const auto& duplicate = items[k].word;
      const auto& candidate = items[j].word;
      const bool prevOk = j == 0 || items[j - 1].word != duplicate;
      const bool nextOk = j + 1 == items.size() || items[j + 1].word != duplicate;
      if (candidate != duplicate && (k + 1 == items.size() || candidate != items[k + 1].word) &&
          prevOk && nextOk) {
        std::swap(items[k], items[j]);
        break;
      }
    }
  }
}

std::pair<std::string, std::string> ISessionGenerator::buildTextAndParts(
    const std::vector<WordPiece>& items) {
  std::pair<std::string, std::string> result;
  auto& [text, parts] = result;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const auto& item = items[i];
    const bool followedBySpace = i + 1 < items.size();
    text += item.word;
    if (followedBySpace) text += ' ';
    parts.append(item.word.size() + (followedBySpace ? 1 : 0), item.part);
  }
  return result;
}

GeneratedSession LetterSessionGenerator::generate(const GeneratorContext& ctx) const {
  return generatePractice(mode(), ctx);
}

GeneratedSession BigramSessionGenerator::generate(const GeneratorContext& ctx) const {
  return generatePractice(mode(), ctx);
}

GeneratedSession StandardTestGenerator::generate(const GeneratorContext& ctx) const {
  GeneratedSession result;
  result.layout = ctx.settings.layout;
  result.mode = mode();
  const auto items = probeWords(360, nullptr, 360, {}, [&] { return uniform(ctx.rng); });
  auto [text, parts] = buildTextAndParts(items);
  result.text = std::move(text);
  result.parts = std::move(parts);
  return result;
}

DrillSessionGenerator::DrillSessionGenerator(SessionRecord sourceRecord, SessionSummary sourceSummary,
                                              Mode drillMode)
    : sourceRecord_(std::move(sourceRecord)), sourceSummary_(std::move(sourceSummary)),
      drillMode_(drillMode == Mode::Test ? Mode::Letter : drillMode) {
  if (drillMode == Mode::Custom || drillMode == Mode::Affix) throw std::invalid_argument("Custom text does not support drills");
}

GeneratedSession DrillSessionGenerator::generate(const GeneratorContext& ctx) const {
  GeneratedSession result;
  result.layout = ctx.settings.layout;
  result.mode = mode();
  result.drill = true;
  result.focus = sourceRecord_.focus;
  result.drillWords = MetricsEngine::extractDrillWords(sourceRecord_, sourceSummary_);
  auto pool = result.drillWords;
  if (pool.size() < 4) {
    const auto bankSize = WordBank::instance().words().size();
    std::vector<int> counts(bankSize);
    auto probes = probeWords(4 - pool.size(), &ctx.impact, bankSize, counts, [&] { return uniform(ctx.rng); });
    for (auto& probe : probes) {
      if (std::find(pool.begin(), pool.end(), probe.word) == pool.end()) pool.push_back(std::move(probe.word));
    }
  }
  std::vector<WordPiece> items;
  for (std::size_t index = 0; index < kDrillWordCount; ++index) items.push_back({pool[index % pool.size()], 't'});
  shuffleAndSeparate(items, ctx.rng);
  auto [text, parts] = buildTextAndParts(items);
  result.text = std::move(text);
  result.parts = std::move(parts);
  result.why = AdaptiveEngine::explainFocus(mode(), result.focus, sourceRecord_.manual,
                                           ctx.sessions, ctx.impact, ctx.cache, true);
  return result;
}

std::unique_ptr<ISessionGenerator> createSessionGenerator(Mode mode, CustomTextRequest request) {
  switch (mode) {
    case Mode::Letter: return std::make_unique<LetterSessionGenerator>();
    case Mode::Bigram: return std::make_unique<BigramSessionGenerator>();
    case Mode::Custom: return std::make_unique<CustomTextGenerator>(std::move(request));
    case Mode::Affix: break;  // Built by generateAffixRound().
    case Mode::Test: return std::make_unique<StandardTestGenerator>();
  }
  return {};
}

} // namespace weakkey::core

#include "core/deterministic_math.hpp"
#include "core/pinyin_tables.hpp"
#include "core/wordlist_codec.hpp"
#include <sstream>
#include <unordered_set>
#include "generated_code_packs.hpp"

namespace weakkey::core {
PreparedText prepareCodeText(std::string_view text,bool autoSkipIndent) {
  PreparedText p;
  int line=0;
  bool leading=true;
  for(char c:text) {
    if(p.targetKeys.size()>=kMaxCustomChars) break;
    if(c=='\r') continue;
    if(c=='\t') {
      if(autoSkipIndent && leading) {
        p.skippedIndent.push_back(static_cast<int>(p.displayText.size()));
        p.displayText+=c;
        continue;
      }
      for(int i=0;i<4 && p.targetKeys.size()<kMaxCustomChars;++i) {
        p.keyToUnit.push_back(static_cast<int>(p.units.size()));
        p.units.push_back({static_cast<int>(p.targetKeys.size()),1,line,{}});
        p.unitToWord.push_back(line);
        p.targetKeys+=' ';
      }
      p.displayText+=c;
      continue;
    }
    if(!v3::KeyDomain::codeAscii95().contains(c)) {++p.skippedWords;continue;}
    p.displayText+=c;
    if(autoSkipIndent && leading && c==' ') {
      p.skippedIndent.push_back(static_cast<int>(p.displayText.size())-1);
      continue;
    }
    p.keyToUnit.push_back(static_cast<int>(p.units.size()));
    p.units.push_back({static_cast<int>(p.targetKeys.size()),1,line,{}});
    p.unitToWord.push_back(line);
    p.targetKeys+=c;
    if(c!=' ') leading=c=='\n';
    if(c=='\n') ++line;
  }
  if(p.targetKeys.find_first_not_of(" \n")==std::string::npos) return {};
  return p;
}
PreparedText prepareText(std::span<const ZhWordEntry> words,std::string_view schemeId) {
  PreparedText p;
  auto scheme=v3::parseSchemeId(schemeId);
  if (!scheme) {p.skippedWords=static_cast<int>(words.size());return p;}
  if(v3::isValidTrackScheme(v3::Track::Keys,*scheme)) {schemeId="none";scheme=v3::SchemeId::None;}
  if(v3::isValidTrackScheme(v3::Track::Code,*scheme)) {
    std::string text;
    for(auto& w:words) {if(!text.empty()) text+='\n'; text+=w.word;}
    return prepareCodeText(text);
  }
  int i=0;
  for (const auto& w:words) {
    if(w.word.empty() || (schemeId!="none" && (w.syllables.empty() ||
        std::count_if(w.word.begin(),w.word.end(),[](char c){return (c&0xc0)!=0x80;})!=static_cast<std::ptrdiff_t>(w.syllables.size()) ||
        std::any_of(w.syllables.begin(),w.syllables.end(),[&](auto& syl){
          return !v3::lookupSyllable(syl) || (v3::isShuangpinScheme(*scheme) && !v3::encodeShuangpin(*scheme,syl));
        })))) {++p.skippedWords;continue;}
    if (i) {
      p.targetKeys+=' ';
      p.displayText+=' ';
      p.keyToUnit.push_back(-1);
    }
    p.displayText+=w.word;
    auto append=[&](const std::string& s) {
      std::string keys=s;

      if (v3::isShuangpinScheme(*scheme)) {
        auto enc=v3::encodeShuangpin(*scheme,s);

        keys={enc->key0,enc->key1};
      }
      p.keyToUnit.insert(p.keyToUnit.end(),keys.size(),static_cast<int>(p.units.size()));
      p.units.push_back({static_cast<int>(p.targetKeys.size()),static_cast<int>(keys.size()),i,schemeId=="none"?"":s});
      p.unitToWord.push_back(i);
      p.targetKeys+=keys;
    };
    if (schemeId=="none") append(w.word);
    else for (auto& s:w.syllables) append(s);
    ++i;
  }
  return p;
}

static void markFocus(GeneratedSession& g) {
  g.highlightMask.assign(g.text.size(),false);
  std::unordered_set<std::string> found;
  for(std::size_t p=0;p<g.text.size();++p) {
    int i=g.prepared->keyToUnit[p];
    for(auto& id:channelsAt(g.scope.track,g.text,static_cast<int>(p),i<0?nullptr:&g.prepared->units[static_cast<std::size_t>(i)])) {
      if(std::find(g.focus.begin(),g.focus.end(),id)==g.focus.end()) continue;
      found.insert(id);
      g.highlightMask[p]=true;
      if(p && (id.size()==2 || id.starts_with("cpair:") || id.starts_with("in_syllable:") || id.starts_with("cross_syllable:")))
        g.highlightMask[p-1]=true;
    }
  }
  g.limitedCoverage=found.size()<g.focus.size();
}

namespace {
// Letter groups. `keys_random` deals every key evenly and nothing can be guessed from habit.
// `keys_smooth` follows the letter sequences of the word bank. session_gen.js builds the same groups.
struct LetterChain {
  std::vector<double> start=std::vector<double>(676),next=std::vector<double>(17576);
  std::unordered_set<std::string> words;
  LetterChain() {
    const auto& bank=WordBank::instance();
    for(std::size_t i=0;i<bank.words().size();++i) {
      const auto& w=bank.words()[i];
      const auto at=[&](std::size_t j){return static_cast<std::size_t>(w[j]-'a');};
      const double f=bank.wordFreqWeight(static_cast<int>(i));
      if(w.size()>1) start[at(0)*26+at(1)]+=f;
      for(std::size_t j=2;j<w.size();++j) next[(at(j-2)*26+at(j-1))*26+at(j)]+=f;
      words.insert(w);
    }
  }
};
bool blockedGroup(const std::string& text) {
  for(const std::string_view bad:{"fuck","shit","cunt","nig","fag","rape","dick","cock","slut","whor","twat","jizz",
                                  "porn","nazi","kike","cum","tits","anus","piss"})
    if(text.find(bad)!=text.npos) return true;
  return false;
}
class LetterGroups {
 public:
  LetterGroups(std::uint32_t seed,bool smooth,const std::vector<std::string>& focus,FocusPlan plan)
      : rng_(v3::mixSeed(seed,7)),smooth_(smooth),plan_(plan) {
    for(int i=0;i<26;++i) alphabet_.push_back(i);
    for(const auto& k:focus) codes_.push_back(k[0]-'a');
  }
  std::string group(bool aim,int must=-1) {
    const auto& words=chain().words;
    std::string text;
    for(int attempt=0;attempt<20;++attempt) {
      text.clear();
      for(int c:smooth_?smoothGroup(aim?plan_.boost:1,must):randomGroup(aim?plan_.keys:0,must)) text+=static_cast<char>('a'+c);
      if(!used_.contains(text) && !words.contains(text) && !blockedGroup(text)) break;
    }
    used_.insert(text);
    return text;
  }
  template <class T> void shuffle(std::vector<T>& rows) {rng_.shuffleRange(rows.begin(),rows.end());}

 private:
  static const LetterChain& chain() {static const LetterChain value;return value;}
  // Shuffled decks give every key its turn. The same key never comes twice in a row.
  int deal(std::vector<int>& deck,const std::vector<int>& letters,int last) {
    for(int round=0;round<2;++round) {
      for(auto i=deck.size();i-->0;) if(deck[i]!=last) {
        const int c=deck[i];
        deck.erase(deck.begin()+static_cast<std::ptrdiff_t>(i));
        return c;
      }
      auto fresh=letters;
      shuffle(fresh);
      deck.insert(deck.begin(),fresh.begin(),fresh.end());
    }
    return -1;
  }
  std::vector<int> randomGroup(double share,int must) {
    const int size=4+rng_.nextInt(2),at=must<0?-1:rng_.nextInt(size);
    std::vector<int> out;
    bool placed=must<0;
    for(int i=0;i<size;++i) {
      const int last=out.empty()?-1:out.back();
      int c=-1;
      if(!placed && i>=at && last!=must) {c=must;placed=true;}
      if(c<0 && share>0 && rng_.nextFloat()<share) c=deal(aimed_,codes_,last);
      out.push_back(c<0?deal(all_,alphabet_,last):c);
    }
    return out;
  }
  template <class Mass> int weighted(int size,Mass mass) {
    double total=0;
    int last=-1;
    for(int i=0;i<size;++i) total+=mass(i);
    if(!(total>0)) return -1;
    double x=rng_.nextFloat()*total;
    for(int i=0;i<size;++i) {
      const double w=mass(i);
      if(!(w>0)) continue;
      last=i;
      if((x-=w)<0) return i;
    }
    return last;
  }
  std::vector<int> smoothGroup(int boost,int must) {
    const auto& [start,next,words]=chain();
    const auto gain=[&](int c){return std::find(codes_.begin(),codes_.end(),c)!=codes_.end()?boost:1;};
    const auto has=[](const std::vector<int>& list,int c){return std::find(list.begin(),list.end(),c)!=list.end();};
    for(int attempt=0;attempt<60;++attempt) {
      const auto size=static_cast<std::size_t>(4+rng_.nextInt(2));
      const int pair=weighted(676,[&](int i){return start[static_cast<std::size_t>(i)]*gain(i/26)*gain(i%26);});
      std::vector<int> out{pair/26,pair%26};
      while(out.size()<size) {
        const int a=out[out.size()-2],b=out.back(),row=(a*26+b)*26;
        const int c=weighted(26,[&](int i){return a==b && i==b?0.:next[static_cast<std::size_t>(row+i)]*gain(i);});
        if(c<0) break;
        out.push_back(c);
      }
      if(out.size()==size && (must<0 || has(out,must)) &&
         std::any_of(out.begin(),out.end(),[](int c){return c==0 || c==4 || c==8 || c==14 || c==20 || c==24;})) return out;
    }
    return randomGroup(must<0 && boost>1?plan_.keys:0,must);
  }

  v3::Lcg32 rng_;
  bool smooth_;
  FocusPlan plan_;
  std::vector<int> codes_,alphabet_,all_,aimed_;
  std::unordered_set<std::string> used_;
};
GeneratedSession generateKeys(GenerationV3 r) {
  const bool test=r.mode==Mode::Test;
  r.mode=test?Mode::Test:Mode::Letter;
  r.count=test?360:std::clamp(r.count,1,10000);
  if(test) {r.focus.clear();r.impact=nullptr;r.states.clear();r.drillWords.clear();}
  std::erase_if(r.focus,[](const auto& k){return !validFocus("keys",Mode::Letter,k);});
  GeneratedSession g;
  g.scope=r.scope;
  g.mode=r.mode;
  g.layout=r.scope.layout;
  g.seed=r.seed;
  g.manual=!r.focus.empty();
  g.focus=r.focus;
  if(!g.manual && r.impact) g.focus=selectFocusV3Filtered(*r.impact,r.states,r.mode);
  if(g.focus.empty() && r.impact) g.idle.emplace();
  std::vector<std::string> due;
  for(const auto& [k,state]:r.states) {
    if(!validFocus("keys",Mode::Letter,k)) continue;
    if(g.idle) {
      auto* bucket=state.flags.resting?&g.idle->rest:state.phase==Phase::Done?&g.idle->done:nullptr;
      if(bucket && bucket->size()<4) bucket->push_back(k);
    }
    if(r.drillWords.empty() && !state.flags.resting && (state.phase==Phase::ReviewDue || state.phase==Phase::PendingVerify))
      due.push_back(k);
  }
  const auto plan=focusPlan(r.strength);
  LetterGroups groups(r.seed,r.scope.schemeId=="keys_smooth",g.focus,plan);
  struct Row { std::string word; char part; std::string verifyKey; };
  std::vector<Row> rows;
  if(!r.drillWords.empty()) {
    g.drill=true;
    g.drillWords=r.drillWords;
    for(int i=0;i<r.count;++i) rows.push_back({r.drillWords[static_cast<std::size_t>(i)%r.drillWords.size()],'t',{}});
  } else {
    const int extra=test?0:static_cast<int>(std::round(r.count*.1)),checks=due.empty()?0:std::max(1,extra);
    const int probes=g.focus.empty()?r.count-checks:
        std::min(r.count-checks,static_cast<int>(std::round(r.count*plan.probe))+(due.empty()?extra:0));
    for(int i=0;i<probes;++i) rows.push_back({groups.group(false),'p',{}});
    for(int i=0;i<checks;++i) {
      const auto& id=due[(static_cast<std::size_t>(r.seed)+static_cast<std::size_t>(i))%due.size()];
      rows.push_back({groups.group(false,id[0]-'a'),'e',id});
    }
    while(static_cast<int>(rows.size())<r.count) rows.push_back({groups.group(true),'t',{}});
    groups.shuffle(rows);
  }
  std::vector<ZhWordEntry> words;
  for(const auto& row:rows) {
    if(!g.parts.empty()) g.parts+=row.part;
    const auto start=g.parts.size();
    g.parts.append(row.word.size(),row.part);
    storage::json::Value::Object entry{{"start",static_cast<int>(start)},{"end",static_cast<int>(g.parts.size())},
        {"part",std::string(1,row.part)},{"availableWords",3},{"holdout",!row.verifyKey.empty()}};
    if(!row.verifyKey.empty()) entry["verifyKey"]=row.verifyKey;
    g.probePlan.push_back({storage::json::stringify(std::move(entry))});
    words.push_back({row.word,{},{},false});
  }
  g.prepared=prepareText(words,r.scope.schemeId);
  g.text=g.prepared->targetKeys;
  markFocus(g);
  return g;
}
}

GeneratedSession generateV3(const GenerationV3& request,const BankDataV3* bank) {
  auto r=request;
  GeneratedSession g;
  auto track=v3::parseTrack(r.scope.track).value_or(v3::Track::En);
  if(!v3::isValidTrackScheme(r.scope.track,r.scope.schemeId)) {
    r.scope.track=v3::toString(track);
    r.scope.schemeId=v3::toString(v3::defaultSchemeForTrack(track));
    g.warning="default_scheme";
  }
  if(track==v3::Track::Keys) {
    r.scope.track="keys";
    r.scope.partitionId.clear();
    return generateKeys(r);
  }
  const auto caps=v3::capabilities(track);
  bool zh=caps.isChinese,code=caps.isCode;
  if(bank && (!caps.supportsWordBank || bank->record.lang!=(zh?"zh":"en"))) {
    r.scope.partitionId.clear();
    bank=nullptr; g.warning="bank_language";
  }
  if(r.mode==Mode::Test) {
    r.focus.clear(); r.drillWords.clear(); r.states.clear(); r.impact=nullptr;
    bank=nullptr; r.scope.partitionId.clear();
    r.count=code?2000:zh?600:360;
  }
  r.count=std::clamp(r.count,1,10000);
  g.scope=r.scope;
  g.mode=r.mode;
  g.layout=r.scope.layout;
  g.seed=r.seed;
  std::erase_if(r.focus,[&](const auto& k){return !validFocus(r.scope.track,r.mode,k);});
  g.manual=!r.focus.empty();
  g.focus=r.focus;
  if(r.impact && !g.manual) g.focus=selectFocusV3Filtered(*r.impact,r.states,r.mode);
  if(g.focus.empty() && r.impact) {
    g.idle.emplace();
    for(const auto& [k,state]:r.states) {
      if(!validFocus(r.scope.track,r.mode,k)) continue;
      auto* bucket=state.flags.resting?&g.idle->rest:state.phase==Phase::Done?&g.idle->done:nullptr;
      if(bucket && bucket->size()<4) bucket->push_back(k);
    }
  }
  const auto& scheme=r.scope.schemeId;
  std::vector<ZhWordEntry> words;
  std::map<std::string,double> freq;
  if (bank) {

    g.bankId=bank->record.id;
    g.bankHash=bank->record.hash;
    if (bank->record.sandbox) g.scope.partitionId=bank->record.hash;
    freq=bank->effective.frequencies;
    std::istringstream input(bank->tsv);
    std::string line;
    for (int i=0;i<6;++i) std::getline(input,line);
    while (std::getline(input,line)) {
      std::istringstream row(line);
      ZhWordEntry w;
      std::getline(row,w.word,'\t');
      if(!zh && !std::all_of(w.word.begin(),w.word.end(),isLowerLetter)) {++g.skippedWords;continue;}
      if (zh) {
        std::getline(row,w.pinyin,'\t');
        std::istringstream reading(w.pinyin);
        for (std::string s;reading>>s;) w.syllables.push_back(s);
      }
      // FNV-1a over UTF-8 keeps membership stable across imports and clients.
      std::uint32_t hash=2166136261u;
      for(char c:w.word) hash=(hash^static_cast<unsigned char>(c))*16777619u;
      w.holdout=hash%5==0;
      words.push_back(std::move(w));
    }
  } else if (code) {
    for(auto row:codePack(scheme)) words.push_back({std::string(row),{},{},false});
    // A rare transition from a pasted snippet may be absent from the static pack.
    if(scheme=="code_symbols") for(auto& id:g.focus) {
      if(!validFocus("code",r.mode,id)) continue;
      auto token=id.substr(id.find(':')+1);
      if(std::all_of(token.begin(),token.end(),[](char c){return c>32 && c<=126 && !isLowerLetter(c) && !(c>='A' && c<='Z');}) &&
         std::none_of(words.begin(),words.end(),[&](auto& w){return w.word.find(token)!=w.word.npos;}))
        words.push_back({"a "+token+" b "+token+" c",{},{},false});
    }
  } else if (zh) words=ZhWordBank::instance().entries();
  else for (auto& w:WordBank::instance().words()) words.push_back({w,{},{},words.size()%5==0});
  if(r.mode==Mode::Test && zh && words.size()>360) words.resize(360);
  const auto plan=focusPlan(r.strength);
  struct Item { const ZhWordEntry* word; double weight, bias; std::size_t length; double gain; };
  std::vector<Item> pool,held,target,explore,drill,valid;
  std::map<std::string,std::map<std::string,Item>> checks;
  const bool reserve=code || bank;
  for(const auto& [id,state]:r.states)
    if(reserve && !state.flags.resting && (state.phase==Phase::ReviewDue || state.phase==Phase::PendingVerify))
      checks.try_emplace(id);
  auto weightOf=[&](const auto& key){return freq.contains(key)?freq.at(key):.05;};
  for (std::size_t i=0;i<words.size();++i) {
    const auto& w=words[i];
    auto prepared=prepareText(std::span(&w,1),scheme);
    auto& keys=prepared.targetKeys;
    if(keys.empty()) {++g.skippedWords;continue;}
    double weight=1/std::sqrt(static_cast<double>(i)+15);
    if (bank) {
      weight=.05;
      if (zh) for (auto& s:w.syllables) weight+=weightOf(s);
      else for (std::size_t j=1;j<keys.size();++j) weight+=weightOf(keys.substr(j-1,2));
    }
    std::unordered_set<std::string> ids;
    double bias=0;
    std::size_t hits=0;
    for(std::size_t j=0;j<keys.size();++j) {
      auto u=prepared.keyToUnit[j];
      bool any=false;
      for(auto& id:channelsAt(r.scope.track,keys,static_cast<int>(j),u<0?nullptr:&prepared.units[static_cast<std::size_t>(u)])) {
        ids.insert(id);
        if(std::find(g.focus.begin(),g.focus.end(),id)==g.focus.end()) continue;
        any=true;
        if(code) bias+=1;
      }
      if(any) ++hits;
    }
    const Item item{&w,weight,bias,keys.size(),focusGain(hits,keys.size(),plan.power)};
    auto hit=[&](auto& k) {return ids.contains(k);};
    if (std::any_of(r.drillWords.begin(),r.drillWords.end(),[&](auto& k){return k==keys || k==w.word;}))
      drill.push_back(item);
    valid.push_back(item);
    for(auto& [id,materials]:checks) if(hit(id)) materials.emplace(keys,item);
    if (!reserve && w.holdout && std::any_of(r.states.begin(),r.states.end(),[&](auto& it){
      return (it.second.phase==Phase::ReviewDue || it.second.phase==Phase::PendingVerify) && hit(it.first);
    })) held.push_back(item);
    if (bank && g.manual && std::any_of(g.focus.begin(),g.focus.end(),hit)) target.push_back(item);
    if (!w.holdout || words.size()<3 || (bank && words.size()<=20) || r.mode==Mode::Test) {
      pool.push_back(item);
      if (!(bank && g.manual) && std::any_of(g.focus.begin(),g.focus.end(),hit)) target.push_back(item);
      if (r.impact && std::any_of(r.impact->units.begin(),r.impact->units.end(),[&](auto& it){
        return it.second.tier=="needsRetest" && hit(it.first);
      })) explore.push_back(item);
    }
  }
  if(bank && (pool.empty() || valid.size()<=20)) pool=valid;
  if(pool.empty()) {
    if(bank) {
      r.scope.partitionId.clear();
      r.impact=nullptr;
      r.states.clear();
      auto fallback=generateV3(r);
      fallback.warning="empty_bank"; fallback.skippedWords=g.skippedWords;
      return fallback;
    }
    g.warning="empty_pool"; return g;
  }
  if(!r.drillWords.empty() && drill.empty()) g.warning="empty_drill";
  if(g.skippedWords && g.warning.empty()) g.warning="skipped_words";
  g.drill=!drill.empty();
  g.drillWords=r.drillWords;
  std::vector<ZhWordEntry> chosen;
  int used=0;
  std::unordered_map<std::string,int> frequency;
  bool limited=false;
  std::vector<std::string> due;
  for(auto& [id,rows]:checks) {
    // Prefer held-out entries. Supplement sparse sets only to reach three distinct prompts.
    if(bank && valid.size()>20) {
      const auto count=std::count_if(rows.begin(),rows.end(),[](const auto& row){return row.second.word->holdout;});
      auto needed=std::max<std::ptrdiff_t>(0,3-count);
      for(auto it=rows.begin();it!=rows.end();) {
        if(it->second.word->holdout) ++it;
        else if(needed>0) {--needed;++it;}
        else it=rows.erase(it);
      }
    }
    if(rows.size()<3) limited=true;
    if(!rows.empty()) due.push_back(id);
  }
  // Reserve a whole verification material before the character budget is consumed.
  if(!g.drill && !due.empty()) {
    const auto& id=due[r.seed%due.size()];
    const auto& seen=r.states.at(id).words;
    const auto& rows=checks.at(id);
    auto visits=[&](const auto& row){auto it=seen.find(row.first);return it==seen.end()?0:it->second;};
    auto it=std::min_element(rows.begin(),rows.end(),[&](const auto& a,const auto& b){return visits(a)<visits(b);});
    const auto& w=*it->second.word;
    // Do not immediately reuse verification evidence as a training example.
    for(auto* candidates:{&pool,&target,&explore}) {
      // Two words can still alternate. One alone would fill the round with itself.
      if(candidates->size()>(candidates==&pool?2u:1u))std::erase_if(*candidates,[&](const Item& row){return row.word==&w;});
    }
    chosen.push_back(w);
    ++frequency[w.word];
    used=zh?static_cast<int>(w.syllables.size()):code?static_cast<int>(it->first.size()):1;
    g.parts.assign(it->first.size(),'e');
    g.probePlan.push_back({storage::json::stringify(storage::json::Value::Object{
      {"start",0},{"end",static_cast<int>(g.parts.size())},{"part","e"},{"holdout",true},
      {"verifyKey",id},{"availableWords",static_cast<int>(rows.size())}})});
  }
  auto draw=[&](int limit,char part,unsigned salt) {
    v3::Lcg32 rng(v3::mixSeed(r.seed,salt));
    for (int i=0;used<limit;++i) {
      const auto& list=g.drill?drill:part=='p'?pool:part=='t'?(!target.empty()?target:pool):
          i%2==0?pool:!held.empty()?held:!explore.empty()?explore:pool;
      // Only targeted lines favour the focus. Probes must sample the pack as it is.
      auto mass=[&](const Item& v){return v.weight+(part=='t'?v.bias:0);};
      auto pick=[&](const auto& candidates,int cap)->const Item* {
        // Words without the focus only appear once the targets run out. Then their own weights decide.
        auto value=[&](const Item& v){return &candidates==&target?mass(v)*v.gain:mass(v);};
        auto allowed=[&](const Item& v){
          if(g.drill) return true;
          return frequency[v.word->word]<cap &&
            (chosen.empty() || chosen.back().word!=v.word->word) &&
            (!zh || used+static_cast<int>(v.word->syllables.size())<=r.count+2);
        };
        double total=0;
        for(auto& v:candidates) if(allowed(v)) total+=value(v);
        if(total<=0) return nullptr;
        double x=rng.nextFloat()*total;
        for(auto& v:candidates) if(allowed(v) && (x-=value(v))<0) return &v;
        return nullptr;
      };
      auto selected=pick(list,kWordCap);
      // A deck too small for the cap repeats evenly instead of favouring a few words.
      int most=0;
      for(const auto& [word,n]:frequency) most=std::max(most,n);
      for(int cap=kWordCap;!selected && cap<=std::max(kWordCap,most+1);++cap) selected=pick(pool,cap);
      if(!selected && zh && used>=r.count-2 && used>0) break;
      const auto& item=selected?*selected:pool.front();
      ++frequency[item.word->word];
      used+=zh?static_cast<int>(item.word->syllables.size()):code?static_cast<int>(item.length)+!chosen.empty():1;
      if (!chosen.empty()) g.parts+=part;
      const auto start=g.parts.size();
      g.parts.append(item.length,part);
      const bool verify=&list==&held && (code || item.word->holdout || words.size()==2);
      g.probePlan.push_back({R"({"start":)"+std::to_string(start)+R"(,"end":)"+std::to_string(g.parts.size())+
          R"(,"part":")"+part+R"(","availableWords":)"+std::to_string(words.size())+
          R"(,"holdout":)"+(verify?"true}":"false}")});
      chosen.push_back(*item.word);
    }
  };
  int p=g.drill?0:static_cast<int>(std::round(r.count*plan.probe)),e=g.drill?0:static_cast<int>(std::round(r.count*.1));
  if(code && !g.drill && r.mode!=Mode::Test) {
    // Lines are long and a verification line may already fill the budget. Every
    // round still measures one random line and, once a focus exists, trains one.
    const int verified=used;
    draw(verified+std::max(1,p),'p',1);
    if(g.focus.empty() || r.count>48) draw(verified+p+e,'e',2);
    draw(std::max(r.count,g.focus.empty()?0:used+1),'t',3);
  } else if(r.mode==Mode::Test) draw(r.count,'p',1);
  else {
    draw(p,'p',1);
    draw(p+e,'e',2);
    draw(r.count,'t',3);
  }
  g.prepared=prepareText(chosen,scheme);
  g.text=g.prepared->targetKeys;
  markFocus(g);
  g.limitedCoverage|=limited;
  return g;
}
}

namespace weakkey::core {
namespace {
// Position of an affix inside a word that carries it.
std::size_t affixStart(std::string_view id,std::string_view word) {
  const auto colon=id.find(':');
  const auto kind=id.substr(0,colon),affix=id.substr(colon+1);
  if(kind=="prefix") return word.starts_with(affix)?0:word.npos;
  if(kind=="suffix") return word.ends_with(affix)?word.size()-affix.size():word.npos;
  return word.find(affix);
}
std::size_t affixSize(std::string_view id) {return id.size()-id.find(':')-1;}
}
// session_gen.js builds the same rounds.
GeneratedSession generateAffixRound(std::uint32_t seed,int count,const ImpactModel* impact,std::span<const SessionRecord> sessions) {
  v3::Lcg32 rng(v3::mixSeed(seed,9));
  const auto shuffle=[&](auto& list){rng.shuffleRange(list.begin(),list.end());};
  count=std::clamp(count,10,200);
  const std::size_t many=count<20?2:count<30?3:4;
  std::vector<const SessionRecord*> rounds;
  for(const auto& s:sessions) if(s.mode==Mode::Affix && !s.drill) rounds.push_back(&s);
  std::map<std::string,int> last;
  for(std::size_t i=0;i<rounds.size();++i) for(const auto& id:rounds[i]->focus) last[id]=static_cast<int>(rounds.size()-i);
  struct Row { std::string id,affix; double slow=0; std::vector<std::string> words; int seen=99; };
  std::vector<Row> rows;
  for(const auto& source:kAffixes) {
    Row row{std::string(source.kind)+":"+std::string(source.affix),std::string(source.affix),0,{},99};
    for(std::size_t j=1;impact && j<row.affix.size();++j)
      if(auto it=impact->bigrams.find(row.affix.substr(j-1,2));it!=impact->bigrams.end()) row.slow+=std::max(0.,it->second.impactLow);
    row.slow/=static_cast<double>(std::max<std::size_t>(1,row.affix.size()-1));
    std::istringstream in{std::string(source.words)};
    for(std::string w;in>>w;) row.words.push_back(w);
    shuffle(row.words);
    if(auto it=last.find(row.id);it!=last.end()) row.seen=it->second;
    rows.push_back(std::move(row));
  }
  shuffle(rows);
  // An affix rests for two rounds. Never practised ones come first among the rotating half.
  std::vector<Row> slow,rest,chosen;
  for(auto& row:rows) if(row.seen>2) (row.slow>0?slow:rest).push_back(row);
  std::stable_sort(slow.begin(),slow.end(),[](const Row& a,const Row& b){return a.slow>b.slow;});
  const auto weak=std::min(slow.size(),many/2);
  chosen.assign(slow.begin(),slow.begin()+static_cast<std::ptrdiff_t>(weak));
  rest.clear();
  for(auto& row:rows) if(row.seen>2 && std::none_of(chosen.begin(),chosen.end(),[&](const Row& c){return c.id==row.id;})) rest.push_back(row);
  std::stable_sort(rest.begin(),rest.end(),[](const Row& a,const Row& b){return a.seen>b.seen;});
  for(auto& row:rest) if(chosen.size()<many) chosen.push_back(row);
  shuffle(chosen);

  struct Item { std::string word,id; };
  std::vector<Item> items,mix;
  std::unordered_set<std::string> used;
  const auto total=static_cast<std::size_t>(count),block=std::max<std::size_t>(4,static_cast<std::size_t>(count*0.7/static_cast<double>(many)));
  const auto take=[&](Row& row)->Item {
    const auto it=std::find_if(row.words.begin(),row.words.end(),[&](const auto& w){return !used.contains(w);});
    std::string word;
    if(it==row.words.end()) word=row.words[static_cast<std::size_t>(rng.nextInt(static_cast<int>(row.words.size())))];
    else {
      word=*it;
      row.words.erase(it);
      row.words.push_back(word);
    }
    used.insert(word);
    return {word,row.id};
  };
  for(auto& row:chosen) {
    for(int i=0;i<2 && items.size()<total;++i) items.push_back({row.affix,row.id});
    for(std::size_t i=2;i<std::min(block,row.words.size()+2) && items.size()<total;++i) items.push_back(take(row));
  }
  // The mix never shows the same affix twice in a row.
  for(std::size_t i=0;items.size()+mix.size()<total;++i) mix.push_back(take(chosen[i%chosen.size()]));
  for(std::size_t i=0;i+chosen.size()<=mix.size();i+=chosen.size()) {
    const auto from=mix.begin()+static_cast<std::ptrdiff_t>(i),to=from+static_cast<std::ptrdiff_t>(chosen.size());
    rng.shuffleRange(from,to);
    if(i && from->id==mix[i-1].id) std::reverse(from,to);
  }
  items.insert(items.end(),mix.begin(),mix.end());

  GeneratedSession g;
  g.mode=Mode::Affix;
  g.seed=seed;
  for(const auto& row:chosen) g.focus.push_back(row.id);
  for(const auto& [word,id]:items) {
    if(!g.text.empty()) {g.text+=' ';g.highlightMask.push_back(false);}
    const auto at=affixStart(id,word),size=affixSize(id);
    for(std::size_t j=0;j<word.size();++j) g.highlightMask.push_back(j>=at && j<at+size);
    g.text+=word;
  }
  g.parts.assign(g.text.size(),'t');
  return g;
}
std::vector<std::pair<std::string,AffixStat>> affixStats(const SessionRecord& record) {
  std::vector<std::pair<std::string,AffixStat>> stats;
  for(const auto& id:record.focus) if(id.find(':')!=id.npos) stats.emplace_back(id,AffixStat{});
  std::vector<std::vector<std::pair<std::size_t,std::size_t>>> owner(record.text.size());
  std::size_t start=0;
  std::istringstream in(record.text);
  for(std::string word;std::getline(in,word,' ');start+=word.size()+1)
    for(std::size_t k=0;k<stats.size();++k)
      if(const auto at=affixStart(stats[k].first,word);at!=word.npos)
        for(std::size_t j=0;j<affixSize(stats[k].first);++j) owner[start+at+j].emplace_back(k,j);
  for(const auto& e:record.events) {
    if(!e.firstTry || e.isBackspace || e.pos<0 || static_cast<std::size_t>(e.pos)>=owner.size()) continue;
    for(const auto& [k,j]:owner[static_cast<std::size_t>(e.pos)]) {
      auto& st=stats[k].second;
      ++st.n;
      if(!e.ok) ++st.err;
      else if(j>0 && e.latMs && *e.latMs>0 && *e.latMs<kLatencyCapMs) {st.latSum+=*e.latMs;++st.latN;}
    }
  }
  return stats;
}
GeneratedSession nextSessionV3(const TrainingEngineV3& engine,GenerationV3 r,const BankDataV3* bank) {
  r.scope=engine.metrics.scope();
  if ((bank && bank->record.sandbox?bank->record.hash:"")!=r.scope.partitionId)
    bank=nullptr;
  auto snapshot=engine.metrics.impact();
  r.impact=&snapshot;
  r.states=engine.capsules();
  return generateV3(r,bank);
}
}

namespace weakkey::core {
GeneratedSession generateDrillV3(const SessionRecord& s,const SessionSummary& summary) {
  GeneratedSession g;
  g.scope=trainingScope(s);
  g.layout=s.layout;
  g.bankId=s.bankId;
  g.bankHash=s.bankHash;
  g.drill=true;
  g.mode=s.mode==Mode::Bigram?Mode::Bigram:Mode::Letter;
  const bool code=s.track=="code";
  const auto units=decodedUnits(s);
  std::vector<ZhWordEntry> words;
  std::istringstream input(s.displayText.empty()?s.text:s.displayText);
  for(std::string word;std::getline(input,word,code?'\n':' ');) words.push_back({word,{},{},false});
  for(auto& u:units) if(static_cast<std::size_t>(u.word)<words.size())
    words[static_cast<std::size_t>(u.word)].syllables.push_back(u.syllable);
  std::vector<ZhWordEntry> chosen;
  std::unordered_set<int> seen;
  const auto threshold=MetricsEngine::computeHesitationThreshold(summary.medIn);
  for(auto& e:s.events) if(e.firstTry && (!e.ok || (e.latMs && *e.latMs>threshold && *e.latMs<kLatencyCapMs)) && !e.isBackspace && e.pos>=0 && static_cast<std::size_t>(e.pos)<s.text.size()) {
    int index=-1;
    for(auto& u:units) if(u.start<=e.pos && e.pos<u.start+u.length) {index=u.word;break;}
    if(index<0) index=static_cast<int>(std::count(s.text.begin(),s.text.begin()+e.pos,code?'\n':' '));
    if(static_cast<std::size_t>(index)<words.size() && seen.insert(index).second) chosen.push_back(words[static_cast<std::size_t>(index)]);
  }

  if(!chosen.empty() && s.track=="en" && !s.bankId && units.empty()) {
    auto errors=MetricsEngine::extractDrillWords(s,summary);
    if(!errors.empty()) {
      chosen.clear();
      for(auto& word:errors) chosen.push_back({word,{},{},false});
    }
  }
  for(auto& w:chosen) g.drillWords.push_back(w.word);
  // The display keeps indentation even when it did not contribute target keys.
  if(code) {
    std::string lines;
    for(std::size_t j=0;j<chosen.size();++j) {
      if(j) lines+='\n';
      lines+=chosen[j].word;
    }
    const bool skipped=!s.displayText.empty() && prepareCodeText(s.displayText).targetKeys!=s.text;
    g.prepared=prepareCodeText(lines,skipped);
  } else g.prepared=prepareText(chosen,s.schemeId);
  if(g.prepared->targetKeys.empty()) g.drillWords.clear();
  g.text=g.prepared->targetKeys;
  g.parts.assign(g.text.size(),'t');
  markFocus(g);
  return g;
}
}
