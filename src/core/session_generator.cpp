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

int weightedPick(const std::vector<int>& candidates, const std::vector<double>& weights,
                 std::mt19937& rng) {
  double draw = uniform(rng) * std::accumulate(weights.begin(), weights.end(), 0.0);
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    draw -= weights[i];
    if (draw <= 0.0) return candidates[i];
  }
  return candidates.back();
}

std::optional<int> pickCapped(const std::vector<int>& candidates, const std::vector<double>& weights,
                              std::span<int> counts, int last, std::mt19937& rng) {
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

std::vector<WordPiece> probeWords(std::size_t amount, const AggregateStats* aggregate, std::size_t poolSize,
                                 std::span<int> counts, std::mt19937& rng) {
  const auto& bank = WordBank::instance();
  std::vector<int> candidates(poolSize);
  std::iota(candidates.begin(), candidates.end(), 0);
  std::vector<double> weights;
  weights.reserve(poolSize);
  for (const int index : candidates) {
    const auto& word = bank.words()[static_cast<std::size_t>(index)];
    double uncertainty = 0.0;
    if (aggregate && word.size() > 1) {
      for (std::size_t j = 1; j < word.size(); ++j) {
        const auto it = aggregate->bigrams.find(word.substr(j - 1, 2));
        const int seen = it == aggregate->bigrams.end() ? 0 : it->second.n;
        uncertainty += 1.0 / std::sqrt(1.0 + seen);
      }
      uncertainty /= static_cast<double>(word.size() - 1);
    }
    weights.push_back(bank.wordFreqWeight(index) * (1.0 + 2.0 * uncertainty));
  }
  std::vector<WordPiece> items;
  items.reserve(amount);
  int last = -1;
  while (items.size() < amount) {
    int index = 0;
    if (!counts.empty()) {
      const auto picked = pickCapped(candidates, weights, counts, last, rng);
      if (!picked) break;
      index = *picked;
    } else {
      for (int tries = 0; tries < 5; ++tries) {
        index = weightedPick(candidates, weights, rng);
        if (index != last) break;
      }
    }
    items.push_back({bank.words()[static_cast<std::size_t>(index)], 'p', index});
    last = index;
  }
  return items;
}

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
      weight *= (incoming > 0.0 ? 0.2 + 4.0 * incoming : 0.03) *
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

  std::vector<int> counts(bankSize);
  if (result.focus.empty()) {
    if (!result.cold) {
      result.idle.emplace();
      const auto status = AdaptiveEngine::computeFocusStatus(mode, ctx.sessions, ctx.impact, ctx.cache);
      for (const auto& ranked : AdaptiveEngine::rankImpact(mode, ctx.impact)) {
        const auto it = status.find(ranked.key);
        if (ranked.excess < kMinExcessMs || it == status.end() || !it->second.excluded) continue;
        auto& keys = it->second.status == FocusState::Done ? result.idle->done : result.idle->rest;
        if (keys.size() < 4) keys.push_back(ranked.key);
      }
    }
    auto items = probeWords(length, result.cold ? nullptr : &ctx.aggregate, bankSize, counts, ctx.rng);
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
      index = pickCapped(pool.candidates, pool.weights, counts, last, ctx.rng);
    }
    if (!index) break;
    pieces.push_back({bank.words()[static_cast<std::size_t>(*index)], 't', *index});
  }
  auto probes = probeWords(length - pieces.size(), &ctx.aggregate, bankSize,
                           counts, ctx.rng);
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
  const auto items = probeWords(360, nullptr, 360, {}, ctx.rng);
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
    auto probes = probeWords(4 - pool.size(), &ctx.aggregate, bankSize, counts, ctx.rng);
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
                                           ctx.sessions, ctx.impact, ctx.cache);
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
