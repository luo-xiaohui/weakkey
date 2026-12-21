#include "core/session_generator.hpp"

#include "core/adaptive_engine.hpp"
#include "core/training_policy.hpp"
#include "core/custom_text_generator.hpp"
#include "core/metrics_engine.hpp"
#include "core/word_bank.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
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

TargetPool targetPool(Mode mode, const std::string& focus, const ImpactModel& impact) {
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
    weights.push_back(weight);
  }
  return {candidates, std::move(weights)};
}

GeneratedSession generatePractice(Mode mode, const GeneratorContext& ctx) {
  const auto& bank = WordBank::instance();
  const auto bankSize = bank.words().size();
  const auto length = static_cast<std::size_t>(std::clamp(ctx.settings.len == 0 ? 40 : ctx.settings.len, 10, 200));
  const auto& manual = mode == Mode::Letter ? ctx.settings.manualLetter : ctx.settings.manualBigram;
  const auto normalSessions = std::count_if(ctx.sessions.begin(), ctx.sessions.end(),
                                            [](const auto& s) { return trainingPolicy(s).contributesColdStart; });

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

  std::vector<TargetPool> pools;
  for (const auto& focus : result.focus) pools.push_back(targetPool(mode, focus, ctx.impact));
  const auto targeted = static_cast<std::size_t>(std::round(static_cast<double>(length) * kTargetShare));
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
  if (drillMode == Mode::Custom) throw std::invalid_argument("Custom text does not support drills");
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
    case Mode::Test: return std::make_unique<StandardTestGenerator>();
  }
  return {};
}

} // namespace weakkey::core

#include "core/deterministic_math.hpp"
#include "core/pinyin_tables.hpp"
#include "core/wordlist_codec.hpp"
#include <sstream>

namespace weakkey::core {
PreparedText prepareText(std::span<const ZhWordEntry> words,std::string_view schemeId) {
  PreparedText p;
  auto scheme=v3::parseSchemeId(schemeId);
  if (!scheme) throw std::invalid_argument("scheme");
  int i=0;
  for (const auto& w:words) {
    if (i) {
      p.targetKeys+=' ';
      p.displayText+=' ';
      p.keyToUnit.push_back(-1);
    }
    p.displayText+=w.word;
    auto append=[&](const std::string& s) {
      std::string keys=s;
      if (schemeId!="none" && !v3::lookupSyllable(s)) throw std::invalid_argument("reading");
      if (v3::isShuangpinScheme(*scheme)) {
        auto enc=v3::encodeShuangpin(*scheme,s);
        if (!enc) throw std::invalid_argument("reading");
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

GeneratedSession generateV3(const GenerationV3& r,const BankDataV3* bank) {
  GeneratedSession g;
  g.scope=r.scope;
  g.mode=r.mode;
  g.layout=r.scope.layout;
  g.seed=r.seed;
  g.focus=r.impact && r.focus.empty()?selectFocusV3(*r.impact,r.mode):r.focus;
  if (r.focus.empty()) std::erase_if(g.focus,[&](auto& k){
    auto it=r.states.find(k);
    if (it==r.states.end()) return false;
    auto& state=it->second;
    return state.flags.resting || (state.phase!=Phase::Active && state.phase!=Phase::Relapsed);
  });
  const auto& scheme=r.scope.schemeId;
  const bool zh=r.scope.track!="en";
  if (r.count<=0) throw std::invalid_argument("count");
  if (!v3::isValidTrackScheme(r.scope.track,scheme)) throw std::invalid_argument("track/scheme");
  std::vector<ZhWordEntry> words;
  std::map<std::string,double> freq;
  if (bank) {
    if ((bank->record.lang=="zh")!=zh) throw std::invalid_argument("bank language");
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
      if (zh) {
        std::getline(row,w.pinyin,'\t');
        std::istringstream reading(w.pinyin);
        for (std::string s;reading>>s;) w.syllables.push_back(s);
      }
      w.holdout=words.size()%5==0;
      words.push_back(std::move(w));
    }
  } else if (zh) words=ZhWordBank::instance().entries();
  else for (auto& w:WordBank::instance().words()) words.push_back({w,{},{},words.size()%5==0});
  struct Item { const ZhWordEntry* word; double weight; std::size_t length; };
  std::vector<Item> pool,held,target,explore,drill;
  auto weightOf=[&](const auto& key){return freq.contains(key)?freq.at(key):.05;};
  for (std::size_t i=0;i<words.size();++i) {
    const auto& w=words[i];
    auto keys=prepareText(std::span(&w,1),scheme).targetKeys;
    double weight=1/std::sqrt(static_cast<double>(i)+15);
    if (bank) {
      weight=.05;
      if (zh) for (auto& s:w.syllables) weight+=weightOf(s);
      else for (std::size_t j=1;j<keys.size();++j) weight+=weightOf(keys.substr(j-1,2));
    }
    const Item item{&w,weight,keys.size()};
    auto hit=[&](auto& k) {
      return keys.find(k)!=keys.npos || std::find(w.syllables.begin(),w.syllables.end(),k)!=w.syllables.end();
    };
    if (std::any_of(r.drillWords.begin(),r.drillWords.end(),[&](auto& k){return k==keys || k==w.word;}))
      drill.push_back(item);
    if ((w.holdout || words.size()==2) && std::any_of(r.states.begin(),r.states.end(),[&](auto& it){
      return (it.second.phase==Phase::ReviewDue || it.second.phase==Phase::PendingVerify) && hit(it.first);
    })) held.push_back(item);
    if (!w.holdout || words.size()<3) {
      pool.push_back(item);
      if (std::any_of(g.focus.begin(),g.focus.end(),hit)) target.push_back(item);
      if (r.impact && std::any_of(r.impact->units.begin(),r.impact->units.end(),[&](auto& it){
        return it.second.tier=="needsRetest" && hit(it.first);
      })) explore.push_back(item);
    }
  }
  if (pool.empty() && !words.empty()) {
    for (auto& w:words) pool.push_back({&w,1,prepareText(std::span(&w,1),scheme).targetKeys.size()});
  }
  if (pool.empty() || (!r.drillWords.empty() && drill.empty())) throw std::invalid_argument("empty pool");
  g.drill=!drill.empty();
  g.drillWords=r.drillWords;
  std::vector<ZhWordEntry> chosen;
  auto draw=[&](int n,char part,unsigned salt) {
    v3::Lcg32 rng(r.seed^salt);
    for (int i=0;i<n;++i) {
      const auto& list=g.drill?drill:part=='p'?pool:part=='t'?(!target.empty()?target:pool):
          i%2==0?pool:!held.empty()?held:!explore.empty()?explore:pool;
      double total=0;
      for (auto& v:list) total+=v.weight;
      double x=rng.nextFloat()*total;
      auto it=std::find_if(list.begin(),list.end(),[&](auto& v){return (x-=v.weight)<0;});
      const auto& item=it==list.end()?list.back():*it;
      if (!chosen.empty()) g.parts+=part;
      const auto start=g.parts.size();
      g.parts.append(item.length,part);
      const bool verify=&list==&held;
      g.probePlan.push_back({R"({"start":)"+std::to_string(start)+R"(,"end":)"+std::to_string(g.parts.size())+
          R"(,"part":")"+part+R"(","availableWords":)"+std::to_string(words.size())+
          R"(,"holdout":)"+(verify?"true}":"false}")});
      chosen.push_back(*item.word);
    }
  };
  int p=g.drill?0:static_cast<int>(std::round(r.count*.2)),e=g.drill?0:static_cast<int>(std::round(r.count*.1));
  draw(p,'p',1);
  draw(e,'e',2);
  draw(r.count-p-e,'t',3);
  g.prepared=prepareText(chosen,scheme);
  g.text=g.prepared->targetKeys;
  return g;
}
}

namespace weakkey::core {
GeneratedSession nextSessionV3(const TrainingEngineV3& engine,GenerationV3 r,const BankDataV3* bank) {
  r.scope=engine.metrics.scope();
  if ((bank && bank->record.sandbox?bank->record.hash:"")!=r.scope.partitionId)
    throw std::invalid_argument("partition");
  auto snapshot=engine.metrics.impact();
  r.impact=&snapshot;
  r.states=engine.capsules();
  return generateV3(r,bank);
}
}
