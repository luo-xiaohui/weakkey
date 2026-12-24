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

// Keep intermediate products rounded as in ES2022.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize ("fp-contract=off")
#endif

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
  const auto evaluate = !impact || cold ? amount : std::max(std::min(amount, kMinRandomWords), amount * 2 / 3);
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
      [&](const auto& s) {
        return (ctx.cache ? ctx.cache->covers(s) : isEnBaselineSession(s)) && trainingPolicy(s).contributesColdStart;
      });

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
  for (const auto& focus : result.focus) pools.push_back(targetPool(mode, focus, ctx.impact, result.focus,
                                                                mode == Mode::Bigram ? plan.pairPower : plan.power));
  const auto targeted = std::min(static_cast<std::size_t>(std::round(static_cast<double>(length) * plan.target)),
                                 length - kMinRandomWords);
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
  result.layout = sourceRecord_.layout;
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
  int nextFocus() {return deal(aimed_,codes_,-1);}
  std::string group(bool aim,int must=-1) {
    const auto& words=chain().words;
    std::string text;
    for(int attempt=0;attempt<20;++attempt) {
      text.clear();
      const auto keys=!smooth_?randomGroup(aim?plan_.keys:0,must):must>=0?pieceWith(must,aim?plan_.boost:1):smoothGroup(aim?plan_.boost:1);
      for(int c:keys) text+=static_cast<char>('a'+c);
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
  struct Piece { std::string text; double weight; };
  static const std::vector<Piece>& piecesWith(int code) {
    static std::map<int,std::vector<Piece>> cache;
    const auto [it,fresh]=cache.try_emplace(code);
    if(!fresh) return it->second;
    const auto& bank=WordBank::instance();
    for(std::size_t at=0;at<bank.words().size();++at) {
      const auto& word=bank.words()[at];
      for(const std::size_t size:{4u,5u}) for(std::size_t i=0;i+size<=word.size();++i) {
        auto text=word.substr(i,size);
        if(text.find(static_cast<char>('a'+code))!=text.npos)
          it->second.push_back({std::move(text),bank.wordFreqWeight(static_cast<int>(at))});
      }
    }
    return it->second;
  }
  // A piece of a real word is natural by construction, even around a rare key.
  std::vector<int> pieceWith(int must,int boost) {
    auto [it,fresh]=boosted_.try_emplace(must*2+(boost>1));
    auto& list=it->second;
    if(fresh) for(auto piece:piecesWith(must)) {
      for(char c:piece.text) if(std::find(codes_.begin(),codes_.end(),c-'a')!=codes_.end()) piece.weight*=boost;
      list.push_back(std::move(piece));
    }
    const int at=weighted(static_cast<int>(list.size()),[&](int i){return list[static_cast<std::size_t>(i)].weight;});
    std::vector<int> out;
    for(char c:list[static_cast<std::size_t>(at)].text) out.push_back(c-'a');
    return out;
  }
  std::vector<int> smoothGroup(int boost) {
    const auto& [start,next,words]=chain();
    const auto gain=[&](int c){return std::find(codes_.begin(),codes_.end(),c)!=codes_.end()?boost:1;};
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
      if(out.size()==size &&
         std::any_of(out.begin(),out.end(),[](int c){return c==0 || c==4 || c==8 || c==14 || c==20 || c==24;})) return out;
    }
    return randomGroup(boost>1?plan_.keys:0,-1);
  }

  v3::Lcg32 rng_;
  bool smooth_;
  FocusPlan plan_;
  std::vector<int> codes_,alphabet_,all_,aimed_;
  std::unordered_set<std::string> used_;
  std::map<int,std::vector<Piece>> boosted_;
};
bool measuring(const GenerationV3& r,bool manual) {
  return !manual && r.mode!=Mode::Test && r.drillWords.empty() &&
      r.cold.value_or(r.impact && r.impact->health.regularSeq<kColdSessions);
}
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
  g.cold=measuring(r,g.manual);
  if(!g.manual && r.impact && !g.cold) g.focus=selectFocusV3Filtered(*r.impact,r.states,r.mode);
  if(g.focus.empty() && r.impact && !g.cold) g.idle.emplace();
  std::vector<std::string> due;
  for(const auto& [k,state]:r.states) {
    if(!validFocus("keys",Mode::Letter,k)) continue;
    if(g.idle) {
      auto* bucket=state.flags.resting?&g.idle->rest:state.phase==Phase::Done?&g.idle->done:nullptr;
      if(bucket && bucket->size()<4) bucket->push_back(k);
    }
    if(r.drillWords.empty() && checkReady(state,r.impact?&r.impact->health:nullptr,1))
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
    const int extra=test?0:static_cast<int>(std::round(r.count*.1));
    int left=0;
    for(const auto& k:due) left+=checksLeft(r.states.at(k));
    const int checks=due.empty()?0:std::max({1,extra,std::min((left+14)/15,static_cast<int>(std::floor(r.count*.25)))});
    // Natural groups hardly contain rare keys, so some groups go to the keys seen least.
    const int covers=r.scope.schemeId!="keys_smooth" || test?0:g.cold?static_cast<int>(std::floor(r.count*.8)):checks?std::max(1,extra/2):extra;
    std::vector<int> scarce;
    if(covers) {
      const auto seen=[&](int c)->std::int64_t {
        if(!r.impact) return 0;
        const auto it=r.impact->units.find(std::string(1,static_cast<char>('a'+c)));
        return it==r.impact->units.end()?0:it->second.rawAttempts;
      };
      for(int i=0;i<26;++i) scarce.push_back(i);
      groups.shuffle(scarce);
      std::stable_sort(scarce.begin(),scarce.end(),[&](int a,int b){return seen(a)<seen(b);});
    }
    const int probes=g.focus.empty()?r.count-checks-covers:
        std::min(r.count-checks-covers,static_cast<int>(std::round(r.count*plan.probe))+(checks || covers?0:extra));
    for(int i=0;i<probes;++i) rows.push_back({groups.group(false),'p',{}});
    for(int i=0;i<covers;++i) rows.push_back({groups.group(false,scarce[static_cast<std::size_t>(i%26)]),'e',{}});
    for(int i=0;i<checks;++i) {
      const auto& id=due[(static_cast<std::size_t>(r.seed)+static_cast<std::size_t>(i))%due.size()];
      rows.push_back({groups.group(false,id[0]-'a'),'e',id});
    }
    const int musts=r.scope.schemeId=="keys_smooth"?static_cast<int>(std::round((r.count-static_cast<int>(rows.size()))*plan.group)):0;
    for(int i=0;static_cast<int>(rows.size())<r.count;++i) {
      const int key=i<musts?groups.nextFocus():-1;
      rows.push_back({groups.group(true,key),'t',{}});
    }
    groups.shuffle(rows);
    // The first key of a round has no interval, so it cannot verify anything.
    if(!rows.front().verifyKey.empty()) {
      auto at=std::find_if(rows.begin(),rows.end(),[](const Row& row){return row.verifyKey.empty();});
      if(at!=rows.end()) std::swap(rows.front(),*at);
    }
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

double materialWeight(std::string_view track,std::size_t index) {
  return track=="code"?1:1/std::sqrt(static_cast<double>(index)+15);
}
const FrequencyTable* referenceFrequency(const std::string& track,const std::string& schemeId) {
  static std::map<std::string,FrequencyTable> tables;
  if(track=="keys") return nullptr;
  const auto [it,fresh]=tables.try_emplace(track+'|'+schemeId);
  auto& table=it->second;
  if(!fresh) return &table;
  std::vector<ZhWordEntry> rows;
  if(track=="code") for(auto row:codePack(schemeId)) rows.push_back({std::string(row),{},{},false});
  else if(track=="en") for(const auto& w:WordBank::instance().words()) rows.push_back({w,{},{},false});
  else rows=ZhWordBank::instance().entries();
  double total=0;
  for(std::size_t i=0;i<rows.size();++i) {
    const auto prepared=prepareText(std::span(&rows[i],1),schemeId);
    const auto& text=prepared.targetKeys;
    if(text.empty()) continue;
    const double w=materialWeight(track,i);
    total+=w*static_cast<double>(track=="en"?1:track=="code"?text.size():prepared.units.size());
    for(std::size_t p=0;p<text.size();++p) {
      const int u=prepared.keyToUnit[p];
      for(const auto& id:channelsAt(track,text,static_cast<int>(p),u<0?nullptr:&prepared.units[static_cast<std::size_t>(u)])) table[id]+=w;
    }
  }
  for(auto& [id,n]:table) n/=total;
  return &table;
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
  const auto domain=v3::KeyDomain::forScope(r.scope.track,r.scope.schemeId);
  std::erase_if(r.focus,[&](const auto& k){return !validFocus(r.scope.track,r.mode,k) || (k.size()==1 && !domain.contains(k[0]));});
  g.manual=!r.focus.empty();
  g.focus=r.focus;
  g.cold=measuring(r,g.manual);
  if(r.impact && !g.manual && !g.cold) g.focus=selectFocusV3Filtered(*r.impact,r.states,r.mode);
  if(g.focus.empty() && r.impact && !g.cold) {
    g.idle.emplace();
    for(const auto& [k,state]:r.states) {
      if(!validFocus(r.scope.track,r.mode,k)) continue;
      auto* bucket=state.flags.resting?&g.idle->rest:state.phase==Phase::Done?&g.idle->done:nullptr;
      if(bucket && bucket->size()<4) bucket->push_back(k);
    }
  }
  const auto& scheme=r.scope.schemeId;
  struct Item { const ZhWordEntry* word; double weight, bias; std::size_t length; double gain; };
  std::map<std::string,std::map<std::string,Item>> checks;
  for(const auto& [id,state]:r.states)
    if(validFocus(r.scope.track,r.mode,id) && checkReady(state,r.impact?&r.impact->health:nullptr,1)) checks.try_emplace(id);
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
    // A pasted snippet may hold a symbol that the pack lacks. Practising and checking it needs a line.
    auto wanted=g.focus;
    for(const auto& [id,rows]:checks) if(std::find(wanted.begin(),wanted.end(),id)==wanted.end()) wanted.push_back(id);
    for(const auto& id:wanted) {
      auto token=id.substr(id.find(':')+1);
      if(std::all_of(token.begin(),token.end(),[](char c){return c>32 && c<=126 && !isLowerLetter(c) && !(c>='A' && c<='Z');}) &&
         std::none_of(words.begin(),words.end(),[&](auto& w){return w.word.find(token)!=w.word.npos;}))
        words.push_back({"a "+token+" b "+token+" c",{},{},false});
    }
  } else if (zh) words=ZhWordBank::instance().entries();
  else for (auto& w:WordBank::instance().words()) words.push_back({w,{},{},words.size()%5==0});
  if(r.mode==Mode::Test && zh && words.size()>360) words.resize(360);
  const auto plan=focusPlan(r.strength);
  std::vector<Item> pool,target,explore,drill,valid;
  auto weightOf=[&](const auto& key){return freq.contains(key)?freq.at(key):.05;};
  for (std::size_t i=0;i<words.size();++i) {
    const auto& w=words[i];
    auto prepared=prepareText(std::span(&w,1),scheme);
    auto& keys=prepared.targetKeys;
    if(keys.empty()) {++g.skippedWords;continue;}
    double weight=materialWeight(r.scope.track,i);
    if (bank) {
      // The mean, not the sum: a long word is not a common one.
      double sum=0;
      const auto n=zh?w.syllables.size():keys.size()-1;
      if (zh) for (auto& s:w.syllables) sum+=weightOf(s);
      else for (std::size_t j=0;j<n;++j) sum+=weightOf(keys.substr(j,2));
      weight=.05+(n?sum/static_cast<double>(n):0);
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
    const Item item{&w,weight,bias,keys.size(),focusGain(hits,keys.size(),
        r.scope.track=="en" && r.mode==Mode::Bigram ? plan.pairPower : plan.power)};
    auto hit=[&](auto& k) {return ids.contains(k);};
    if (std::any_of(r.drillWords.begin(),r.drillWords.end(),[&](auto& k){return k==keys || k==w.word;}))
      drill.push_back(item);
    valid.push_back(item);
    for(auto& [id,materials]:checks) if(hit(id)) materials.emplace(keys,item);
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
  struct Row { std::string word; const ZhWordEntry* entry; std::size_t length; char part; std::string verifyKey; int available; };
  std::vector<Row> chosen;
  int used=0;
  const auto cost=[&](const Item& item){
    return zh?static_cast<int>(item.word->syllables.size()):code?static_cast<int>(item.length)+!chosen.empty():1;
  };
  std::unordered_map<std::string,int> frequency;
  bool limited=false;
  std::vector<std::string> due;
  for(auto& [id,rows]:checks) {
    // Prefer held-out entries. Supplement sparse sets only to reach three distinct prompts.
    if(!bank || valid.size()>20) {
      std::vector<std::string> extras;
      for(const auto& [keys,row]:rows) if(!row.word->holdout) extras.push_back(keys);
      // Short lines leave room for the rest of the round.
      if(code) std::stable_sort(extras.begin(),extras.end(),[](const auto& a,const auto& b){return a.size()<b.size();});
      const auto needed=static_cast<std::size_t>(std::max<std::ptrdiff_t>(0,3-static_cast<std::ptrdiff_t>(rows.size()-extras.size())));
      for(std::size_t i=needed;i<extras.size();++i) rows.erase(extras[i]);
    }
    if(rows.size()<3) limited=true;
    if(!rows.empty()) due.push_back(id);
  }
  if(!g.drill && !due.empty()) {
    // Units take turns. A backlog gets more room, up to a quarter of the round.
    const int size=zh?2:code?20:1;
    int left=0;
    for(const auto& id:due) left+=checksLeft(r.states.at(id));
    const int slots=std::max({1,static_cast<int>(std::round(r.count*.1/size)),
        std::min((left+14)/15,static_cast<int>(std::floor(r.count*.25/size)))});
    for(int i=0;i<slots;++i) {
      const auto& id=due[(static_cast<std::size_t>(r.seed)+static_cast<std::size_t>(i))%due.size()];
      const auto& seen=r.states.at(id).words;
      const auto& rows=checks.at(id);
      const Item* item=nullptr;
      int fewest=0;
      for(const auto& [keys,row]:rows) {
        if(frequency.contains(row.word->word)) continue;
        const auto it=seen.find(keys);
        const int visits=(it==seen.end()?0:it->second)*2+!row.word->holdout;
        if(!item || visits<fewest) {item=&row;fewest=visits;}
      }
      if(!item) continue;
      const auto* w=item->word;
      for(auto* candidates:{&pool,&target,&explore}) {
        // Two words can still alternate. One alone would fill the round with itself.
        if(candidates->size()>(candidates==&pool?2u:1u))std::erase_if(*candidates,[&](const Item& row){return row.word==w;});
      }
      used+=cost(*item);
      chosen.push_back({w->word,w,item->length,'e',id,static_cast<int>(rows.size())});
      frequency[w->word]=1;
    }
  }
  auto draw=[&](int limit,char part,unsigned salt) {
    v3::Lcg32 rng(v3::mixSeed(r.seed,salt));
    for (int i=0;used<limit;++i) {
      const auto& list=g.drill?drill:part=='p'?pool:part=='t'?(!target.empty()?target:pool):
          i%2==0 || explore.empty()?pool:explore;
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
      used+=cost(item);
      chosen.push_back({item.word->word,item.word,item.length,part,{},static_cast<int>(words.size())});
    }
  };
  int p=g.drill?0:static_cast<int>(std::round(r.count*plan.probe)),e=g.drill?0:static_cast<int>(std::round(r.count*.1));
  if(r.mode==Mode::Test) draw(r.count,'p',1);
  else {
    const int verified=used;
    // Lines are long and verification may already fill the budget. Every round still measures
    // some random material and, once a focus exists, trains it.
    draw(verified+(g.drill?0:std::max(1,p)),'p',1);
    if(!code || g.focus.empty() || r.count>48) draw(std::max(verified,e)+p,'e',2);
    draw(std::max(r.count,!g.focus.empty() && !g.drill?used+1:0),'t',3);
    // Measuring only at the start would time the warm-up. The first key has no interval, so a round
    // should not open with a verification. A tiny deck may only work as drawn, forwards or backwards.
    if(!g.drill && !chosen.empty()) {
      auto list=chosen;
      v3::Lcg32(v3::mixSeed(r.seed,4)).shuffleRange(list.begin(),list.end());
      ISessionGenerator::separateAdjacent(list);
      if(!list.front().verifyKey.empty()) {
        const auto at=std::find_if(list.begin(),list.end(),[](const Row& row){return row.verifyKey.empty();});
        if(at!=list.end()) std::swap(list.front(),*at);
      }
      if(std::adjacent_find(list.begin(),list.end(),[](const Row& a,const Row& b){return a.word==b.word;})==list.end())
        chosen=std::move(list);
      else if(!chosen.front().verifyKey.empty()) std::reverse(chosen.begin(),chosen.end());
    }
  }
  std::vector<ZhWordEntry> material;
  for(const auto& row:chosen) {
    if(!g.parts.empty()) g.parts+=row.part;
    const auto start=g.parts.size();
    g.parts.append(row.length,row.part);
    storage::json::Value::Object entry{{"start",static_cast<int>(start)},{"end",static_cast<int>(g.parts.size())},
        {"part",std::string(1,row.part)},{"availableWords",row.available},{"holdout",!row.verifyKey.empty()}};
    if(!row.verifyKey.empty()) entry["verifyKey"]=row.verifyKey;
    g.probePlan.push_back({storage::json::stringify(std::move(entry))});
    material.push_back(*row.entry);
  }
  g.prepared=prepareText(material,scheme);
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
// The one affix a word stands for: the word itself, then the longest match, then the first in the list.
std::optional<std::size_t> affixOwner(std::string_view word,const std::vector<std::string>& focus) {
  std::optional<std::size_t> best;
  for(std::size_t i=0;i<focus.size();++i)
    if(focus[i].find(':')!=focus[i].npos && affixStart(focus[i],word)!=word.npos &&
       (!best || affixSize(focus[i])>affixSize(focus[*best]))) best=i;
  return best;
}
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
  if(std::count_if(rows.begin(),rows.end(),[](const Row& row){return row.seen>2;})<static_cast<std::ptrdiff_t>(many))
    for(auto& row:rows) row.seen+=3;
  for(auto& row:rows) if(row.seen>2) (row.slow>0?slow:rest).push_back(row);
  std::stable_sort(slow.begin(),slow.end(),[](const Row& a,const Row& b){return a.slow>b.slow;});
  const auto weak=std::min(slow.size(),many/2);
  chosen.assign(slow.begin(),slow.begin()+static_cast<std::ptrdiff_t>(weak));
  rest.clear();
  for(auto& row:rows) if(row.seen>2 && std::none_of(chosen.begin(),chosen.end(),[&](const Row& c){return c.id==row.id;})) rest.push_back(row);
  std::stable_sort(rest.begin(),rest.end(),[](const Row& a,const Row& b){return a.seen>b.seen;});
  for(auto& row:rest) if(chosen.size()<many) chosen.push_back(row);
  shuffle(chosen);
  // A word that also carries another affix of this round would be scored for the wrong one.
  std::vector<std::string> names;
  for(const auto& row:chosen) names.push_back(row.id);
  for(std::size_t i=0;i<chosen.size();++i) {
    std::vector<std::string> own;
    for(const auto& w:chosen[i].words) if(affixOwner(w,names)==i) own.push_back(w);
    if(!own.empty()) chosen[i].words=std::move(own);
  }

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
  g.focus=names;
  for(const auto& item:items) {
    const auto& word=item.word;
    const auto& id=names[*affixOwner(word,names)];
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
  std::vector<std::string> names;
  for(const auto& [id,stat]:stats) names.push_back(id);
  std::vector<std::optional<std::pair<std::size_t,std::size_t>>> owner(record.text.size());
  std::size_t start=0;
  std::istringstream in(record.text);
  for(std::string word;std::getline(in,word,' ');start+=word.size()+1)
    if(const auto k=affixOwner(word,names)) {
      const auto at=affixStart(names[*k],word);
      for(std::size_t j=0;j<affixSize(names[*k]);++j) owner[start+at+j]=std::pair{*k,j};
    }
  for(const auto& e:record.events) {
    if(!e.firstTry || e.isBackspace || e.pos<0 || static_cast<std::size_t>(e.pos)>=owner.size()) continue;
    const auto& place=owner[static_cast<std::size_t>(e.pos)];
    if(!place) continue;
    auto& st=stats[place->first].second;
    ++st.n;
    if(!e.ok) ++st.err;
    else if(place->second>0 && e.latMs && *e.latMs>0 && *e.latMs<kLatencyCapMs) {st.latSum+=*e.latMs;++st.latN;}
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
