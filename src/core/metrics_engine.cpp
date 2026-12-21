#include "core/metrics_engine.hpp"

#include "core/keyboard_layout.hpp"
#include "core/word_bank.hpp"
#include "core/training_policy.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

// Keep intermediate products rounded as in ES2022.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize ("fp-contract=off")
#endif

namespace weakkey::core {
namespace {

using Category = BigramCategory;
constexpr std::array kCategories{Category::SameKey, Category::SameFinger,
                                 Category::SameHand, Category::Alternate};
constexpr std::array kCategoryRatio{0.86, 1.36, 1.12, 0.92};

char charAt(std::string_view text, int pos) {
  const auto index = static_cast<std::size_t>(pos);
  return index < text.size() ? text[index] : '\0';
}

double meanOf(const std::vector<double>& values) {
  return values.empty() ? 0.0 : std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

double activeWpm(int count, double milliseconds) {
  if (!(count > 0 && milliseconds > 0.0)) return 0.0;
  const double minutes = milliseconds / 60000.0;
  if (minutes == 0.0) return 0.0;
  const double wpm = (count / 5.0) / minutes;
  return std::isfinite(wpm) ? wpm : 0.0;
}

struct FirstTryPositions {
  std::unordered_set<int> seen;
  std::unordered_set<int> swapped;

  explicit FirstTryPositions(const SessionRecord& record) {
    for (const auto& event : record.events) {
      if (!event.isBackspace && event.firstTry) seen.insert(event.pos);
    }
  }

  bool registerSwap(int pos) {
    swapped.insert(pos);
    return !seen.contains(pos + 1);
  }

  bool incomingAlreadyCharged(int pos) const { return swapped.contains(pos - 1); }
};

bool matchesSwap(const KeystrokeEvent& event, char next, ErrorKind kind) {
  return kind == ErrorKind::Ahead && isLowerLetter(event.target) && isLowerLetter(next);
}

} // namespace

void HistoryCache::clear() {
  summaries_.clear();
  ids_.clear();
  features_.clear();
  prefixes_.clear();
}

void HistoryCache::sync(std::span<const SessionRecord> sessions) {
  std::size_t common = 0;
  while (common < ids_.size() && common < sessions.size() && ids_[common] == sessions[common].id &&
         features_[common].eventCount == sessions[common].events.size()) ++common;
  if (common == ids_.size() && common == sessions.size()) return;
  prefixes_.erase(prefixes_.upper_bound(common), prefixes_.end());
  if (common < ids_.size()) {
    for (std::size_t i = common; i < ids_.size(); ++i) summaries_.erase(ids_[i]);
  }
  ids_.resize(common);
  features_.resize(common);
  for (const auto& session : sessions.subspan(common)) {
    if (!summaries_.contains(session.id)) summaries_.emplace(session.id, MetricsEngine::computeSummary(session));
    features_.push_back(extract(session));
    ids_.push_back(session.id);
  }
}

bool MetricsEngine::isInWordTransition(char previous, char target) {
  return isLowerLetter(previous) && isLowerLetter(target);
}

bool MetricsEngine::isInWordTransition(std::string_view text, int pos) {
  return pos > 0 && isInWordTransition(charAt(text, pos - 1), charAt(text, pos));
}

bool MetricsEngine::isInWordTransition(const SessionRecord& session, const KeystrokeEvent& event) {
  return event.pos > 0 && static_cast<std::size_t>(event.pos) < session.text.size() &&
         isInWordTransition(charAt(session.text, event.pos - 1), event.target);
}

double MetricsEngine::computeHesitationThreshold(double medianMs) {
  return std::max(450.0, medianMs * 2.0);
}

double MetricsEngine::quantileSorted(const std::vector<double>& sorted, double q) {
  if (sorted.empty()) return 0.0;
  const double index = std::clamp(q, 0.0, 1.0) * static_cast<double>(sorted.size() - 1);
  const auto first = static_cast<std::size_t>(index);
  const auto next = std::min(first + 1, sorted.size() - 1);
  return sorted[first] + (sorted[next] - sorted[first]) * (index - static_cast<double>(first));
}

std::optional<double> MetricsEngine::weightedMedian(std::vector<std::pair<double, double>> items) {
  if (items.empty()) return std::nullopt;
  std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
    return a.first < b.first;
  });
  const double total = std::accumulate(items.begin(), items.end(), 0.0, [](double sum, const auto& item) {
    return sum + item.second;
  });
  double weight = 0.0;
  for (const auto& [value, sampleWeight] : items) {
    weight += sampleWeight;
    if (weight >= total / 2.0) return value;
  }
  return items.back().first;
}

AggregateStats MetricsEngine::aggregate(const std::vector<SessionRecord>& sessions) {
  AggregateStats result;
  int errors = 0, latN = 0, startN = 0;
  double latSum = 0.0, startSum = 0.0;
  for (const auto& session : sessions) {
    if (!trainingPolicy(session).contributesImpact) continue;
    FirstTryPositions positions(session);
    for (const auto& event : session.events) {
      if (event.isBackspace) continue;
      const char target = event.target;
      const char prev = charAt(session.text, event.pos - 1);
      const char next = charAt(session.text, event.pos + 1);
      const auto kind = event.ok ? ErrorKind::Other :
          KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout);
      if (!event.ok) {
        const ConfusionKey key{target, event.typed};
        ++result.confusions[key];
        auto& meta = result.confMeta[key];
        ++meta.n;
        ++meta.relations[KeyboardLayout::relation(static_cast<unsigned char>(target), event.typed, session.layout)];
        if (kind == ErrorKind::Ahead) ++meta.ahead;
      }
      if (!event.firstTry) continue;

      auto& letter = result.letters[target];
      ++letter.n;
      if (!event.ok) ++letter.err;

      RawKeyStat* bigram = nullptr;
      const bool swap = matchesSwap(event, next, kind);
      if (isInWordTransition(prev, target)) {
        bigram = &result.bigrams[{prev, target}];
        ++bigram->n;
        if (!event.ok && !swap && !positions.incomingAlreadyCharged(event.pos)) ++bigram->err;
      }
      if (swap) {
        auto& outgoing = result.bigrams[{target, next}];
        ++outgoing.err;
        if (positions.registerSwap(event.pos)) ++outgoing.n;
      }

      if (isLowerLetter(target)) {
        ++result.firstTryLetters;
        if (!event.ok) ++errors;
      }
      if (!event.ok) {
        ++result.errorKinds[kind];
        auto& examples = result.errorExamples[kind];
        if (examples.size() == 6) examples.erase(examples.begin());
        examples.push_back({KeyboardLayout::wordAt(session.text, event.pos), target, event.typed, session.layout});
      }
      if (!event.ok || !event.latMs || *event.latMs >= kLatencyCapMs) continue;

      const double latency = *event.latMs;
      if (isLowerLetter(prev)) {
        letter.latSum += latency;
        ++letter.latN;
        if (isLowerLetter(target)) {
          latSum += latency;
          ++latN;
        }
      } else if (prev == ' ' && isLowerLetter(target)) {
        letter.sLatSum += latency;
        ++letter.sLatN;
        startSum += latency;
        ++startN;
      }
      if (bigram) {
        bigram->latSum += latency;
        ++bigram->latN;
      }
    }
  }
  if (result.firstTryLetters) result.errRate = static_cast<double>(errors) / result.firstTryLetters;
  if (latN) result.meanLat = latSum / latN;
  if (startN) result.startLat = startSum / startN;
  return result;
}

SessionSummary MetricsEngine::computeSummary(const SessionRecord& session) {
  SessionSummary result;
  int latN = 0, probeKeys = 0, probeOk = 0, streak = 0;
  double latSum = 0.0, probeLatSum = 0.0, startSum = 0.0;
  std::vector<double> latencies, inWord;
  std::vector<std::pair<double, Category>> inPairs;
  std::unordered_map<int, double> positionLatency;
  for (const auto& event : session.events) {
    if (event.isBackspace) {
      ++result.backspaces;
      continue;
    }
    const bool probe = trainingPolicy(session).contributesProbe && charAt(session.parts, event.pos) == 'p';
    if (probe) ++probeKeys;
    ++result.keys;
    if (!event.ok) {
      streak = 0;
      if (event.firstTry) {
        ++result.kinds[KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout)];
      }
      continue;
    }

    ++result.ok;
    result.maxStreak = std::max(result.maxStreak, ++streak);
    if (probe) ++probeOk;
    if (!event.latMs) continue;
    const double latency = *event.latMs;
    const double capped = std::min(latency, kLatencyCapMs);
    latSum += capped;
    ++latN;
    if (probe) {
      probeLatSum += capped;
      ++result.probeChars;
    }
    if (!event.firstTry || latency >= kLatencyCapMs) continue;
    latencies.push_back(latency);
    positionLatency[event.pos] = latency;
    const char prev = charAt(session.text, event.pos - 1);
    if (isInWordTransition(prev, event.target)) {
      inWord.push_back(latency);
      inPairs.emplace_back(latency, KeyboardLayout::bigramCategory(prev, event.target, session.layout));
    } else if (isLowerLetter(event.target) && prev == ' ') {
      startSum += latency;
      ++result.startN;
    }
  }

  result.meanLat = meanOf(latencies);
  const double inMean = meanOf(inWord);
  if (!inWord.empty()) {
    result.inLat = inMean;
    const double sumSquared = std::accumulate(inWord.begin(), inWord.end(), 0.0,
        [inMean](double sum, double value) {
          const double delta = value - inMean;
          return sum + delta * delta;
        });
    if (inMean != 0.0) result.cv = std::sqrt(sumSquared / static_cast<double>(inWord.size())) / inMean;

    auto sorted = inWord;
    std::sort(sorted.begin(), sorted.end());
    result.medIn = quantileSorted(sorted, 0.5);
    const double threshold = computeHesitationThreshold(result.medIn);
    result.hesitations = static_cast<int>(std::count_if(inWord.begin(), inWord.end(),
                                         [threshold](double v) { return v > threshold; }));
  }
  if (result.startN) result.startLat = startSum / result.startN;

  if (inPairs.size() >= 6 && result.medIn > 0.0) {
    std::array<std::vector<double>, kCategories.size()> byCategory;
    std::array<double, kCategories.size()> reference{};
    for (const auto& [latency, category] : inPairs) {
      byCategory[static_cast<std::size_t>(category)].push_back(latency);
    }
    for (std::size_t i = 0; i < byCategory.size(); ++i) {
      auto& samples = byCategory[i];
      if (samples.size() >= 5) {
        std::sort(samples.begin(), samples.end());
        reference[i] = quantileSorted(samples, 0.5);
      } else {
        reference[i] = result.medIn * kCategoryRatio[i];
      }
    }
    std::vector<double> normalized;
    for (const auto& [latency, category] : inPairs) {
      const double ref = reference[static_cast<std::size_t>(category)];
      normalized.push_back(latency / (ref != 0.0 ? ref : result.medIn));
    }
    std::sort(normalized.begin(), normalized.end());
    const double median = quantileSorted(normalized, 0.5);
    if (median != 0.0) {
      result.rhythmIqr = (quantileSorted(normalized, 0.75) - quantileSorted(normalized, 0.25)) / median;
    }
  }

  double preErrorSum = 0.0;
  for (const auto& event : session.events) {
    if (event.isBackspace || !event.firstTry || event.ok) continue;
    double sum = 0.0;
    int n = 0;
    for (int delta = 1; delta <= 3; ++delta) {
      if (const auto it = positionLatency.find(event.pos - delta); it != positionLatency.end()) {
        sum += it->second;
        ++n;
      }
    }
    if (n) {
      preErrorSum += sum / n;
      ++result.preErrN;
    }
  }
  if (result.preErrN >= 3) result.preErrLat = preErrorSum / result.preErrN;

  const double last = session.events.empty() ? 0.0 : session.events.back().tsMs;
  const bool isTest = session.mode == Mode::Test;
  result.durationMs = static_cast<int>(std::round(last));
  if (isTest) result.durationMs = std::max(kTestDurationMs, result.durationMs);
  result.activeWpm = activeWpm(latN, latSum);
  result.wpm = isTest ? (result.ok / 5.0) / (result.durationMs / 60000.0) : result.activeWpm;
  if (result.keys) result.acc = static_cast<double>(result.ok) / result.keys;
  if (isTest && probeKeys == result.keys && !session.drill) {
    result.probeWpm = result.wpm;
    result.probeAcc = result.acc;
  } else {
    if (result.probeChars >= 20) result.probeWpm = activeWpm(result.probeChars, probeLatSum);
    if (probeKeys >= 20) result.probeAcc = static_cast<double>(probeOk) / probeKeys;
  }
  result.errors = result.keys - result.ok;
  result.chars = session.pos;
  return result;
}

HistoryCache::Features HistoryCache::extract(const SessionRecord& session) {
  Features result;
  result.eventCount = session.events.size();
  if (!trainingPolicy(session).contributesImpact) return result;
  result.adaptive = true;
  result.observations.reserve(session.events.size());
  FirstTryPositions positions(session);
  std::unordered_set<int> errors;
  for (const auto& ev : session.events) {
    if (!ev.isBackspace && !ev.ok) errors.insert(ev.pos);
  }
  for (const auto& ev : session.events) {
    if (ev.isBackspace) continue;
    const char prev = charAt(session.text, ev.pos - 1);
    bool error = false;
    if (ev.firstTry && !ev.ok) {
      const auto kind = KeyboardLayout::classifyError(session.text, ev.pos, ev.typed, session.layout);
      const char next = charAt(session.text, ev.pos + 1);
      if (matchesSwap(ev, next, kind)) {
        result.observations.push_back({-1, ev.target, next,
            KeyboardLayout::bigramCategory(ev.target, next, session.layout), positions.registerSwap(ev.pos), true});
      } else {
        error = !positions.incomingAlreadyCharged(ev.pos);
      }
    }
    if (!MetricsEngine::isInWordTransition(prev, ev.target)) continue;
    double lat = -1;
    if (ev.ok && ev.latMs) {
      if (errors.contains(ev.pos)) result.recovery.push_back(std::min(*ev.latMs, 3000.0));
      else if (!errors.contains(ev.pos - 1) && *ev.latMs < kLatencyCapMs) lat = *ev.latMs;
    }
    if (ev.firstTry || lat >= 0) {
      result.observations.push_back({lat, prev, ev.target,
          KeyboardLayout::bigramCategory(prev, ev.target, session.layout), ev.firstTry, error});
    }
  }
  if (trainingPolicy(session).contributesRotation) {
    for (const auto& obs : result.observations) {
      if (!obs.attempt) continue;
      const auto target = static_cast<std::size_t>(obs.to - 'a');
      ++result.fresh[target];
      ++result.fresh[26 + static_cast<std::size_t>(obs.from - 'a') * 26 + target];
    }
  }
  return result;
}

int HistoryCache::freshAttempts(std::size_t start, std::string_view key) const {
  if ((key.size() != 1 && key.size() != 2) || !std::all_of(key.begin(), key.end(), isLowerLetter)) return 0;
  auto index = static_cast<std::size_t>(key.back() - 'a');
  if (key.size() == 2) index += 26 + static_cast<std::size_t>(key.front() - 'a') * 26;
  int n = 0;
  for (std::size_t i = start; i < features_.size(); ++i) n += features_[i].fresh[index];
  return n;
}

std::shared_ptr<const ImpactModel> HistoryCache::prefix(std::size_t end) {
  if (end > features_.size()) throw std::out_of_range("Invalid history prefix");
  if (auto it = prefixes_.find(end); it != prefixes_.end()) return it->second;
  auto model = std::make_shared<const ImpactModel>(buildImpact(std::span(features_).first(end)));
  prefixes_.emplace(end, model);
  if (prefixes_.size() > 64) prefixes_.erase(prefixes_.begin());
  return model;
}

ImpactModel HistoryCache::impact() const {
  return buildImpact(features_);
}

ImpactModel MetricsEngine::computeImpact(std::span<const SessionRecord> sessions) {
  std::vector<HistoryCache::Features> features;
  features.reserve(sessions.size());
  for (const auto& session : sessions) features.push_back(HistoryCache::extract(session));
  return HistoryCache::buildImpact(features);
}

ImpactModel HistoryCache::buildImpact(std::span<const Features> features) {
  struct CategorySamples {
    std::vector<std::pair<double, double>> latency;
    double n = 0.0;
    double errors = 0.0;
  };

  ImpactModel result;
  std::array<CategorySamples, kCategories.size()> categorySamples;
  std::vector<std::string> bigramOrder;
  std::map<std::string, std::map<Category, double>> latencyWeights;
  double inSum = 0.0, inWeight = 0.0, errorWeight = 0.0;
  std::vector<std::pair<double, double>> recovery;
  std::array<BigramImpact*, 676> pairs{};
  const auto pairId = [](char a, char b) { return static_cast<std::size_t>((a - 'a') * 26 + (b - 'a')); };
  const auto getBigram = [&](char a, char b, Category cat) -> BigramImpact& {
    auto& pair = pairs[pairId(a, b)];
    if (pair) return *pair;
    auto [it, inserted] = result.bigrams.try_emplace(std::string{a, b});
    if (inserted) {
      bigramOrder.push_back(it->first);
      it->second.key = it->first;
      it->second.cat = cat;
    }
    pair = &it->second;
    return *pair;
  };
  // Fixed eighth roots keep decay identical across libm and JavaScript engines.
  constexpr std::array decay{1.0, 0.9170040432046712, 0.8408964152537145, 0.7711054127039704,
                             0.7071067811865476, 0.6484197773255048, 0.5946035575013605, 0.5452538663326288};
  static_assert(kHalfLifeSessions == decay.size());
  std::vector<double> weights(features.size());
  std::size_t age = 0;
  for (std::size_t i = features.size(); i-- > 0;) {
    if (!features[i].adaptive) continue;
    weights[i] = std::ldexp(decay[age % decay.size()], -static_cast<int>(age / decay.size()));
    ++age;
  }
  for (std::size_t i = 0; i < features.size(); ++i) {
    const double w = weights[i];
    for (const auto lat : features[i].recovery) {
      recovery.emplace_back(lat, w);
      errorWeight += w;
    }
    for (const auto& obs : features[i].observations) {
      auto& b = getBigram(obs.from, obs.to, obs.category);
      auto& samples = categorySamples[static_cast<std::size_t>(obs.category)];
      if (obs.attempt) {
        b.n += w;
        b.w2 += w * w;
        b.categoryWeights[obs.category] += w;
        samples.n += w;
      }
      if (obs.error) {
        b.err += w;
        samples.errors += w;
      }
      const double lat = obs.latency;
      if (lat < 0) continue;
      b.latSum += w * lat;
      b.latN += w;
      b.latSqSum += w * lat * lat;
      b.latW2 += w * w;
      latencyWeights[b.key][obs.category] += w;
      samples.latency.emplace_back(lat, w);
      inSum += w * lat;
      inWeight += w;
    }
  }

  if (inWeight > 0.0) result.meanIn = inSum / inWeight;

  std::vector<std::pair<double, double>> allLatencies;
  double totalN = 0.0, totalErrors = 0.0;
  for (const auto& samples : categorySamples) {
    allLatencies.insert(allLatencies.end(), samples.latency.begin(), samples.latency.end());
    totalN += samples.n;
    totalErrors += samples.errors;
  }
  result.medIn = MetricsEngine::weightedMedian(std::move(allLatencies)).value_or(result.meanIn);
  if (errorWeight >= 5.0) {
    result.errCost = std::clamp(*MetricsEngine::weightedMedian(std::move(recovery)) - result.medIn, 150.0, 1200.0);
  }
  const double overallError = totalErrors / std::max(1.0, totalN);
  for (const auto category : kCategories) {
    auto& samples = categorySamples[static_cast<std::size_t>(category)];
    const double expected = samples.latency.size() >= 20 ?
        *MetricsEngine::weightedMedian(std::move(samples.latency)) : result.medIn;
    result.categories[category] = {expected, samples.n >= 20.0 ? samples.errors / samples.n :
                                 overallError, samples.n};
  }
  const double skewGap = std::max(0.0, result.meanIn - result.medIn);
  const auto finish = [&](auto& x, double sum, double sqSum, double exp, double delta, double freq, double zLat) {
    x.nEff = x.w2 > 0 ? x.n * x.n / x.w2 : 0;
    x.latNEff = x.latW2 > 0 ? x.latN * x.latN / x.latW2 : 0;
    const double mean = x.latN > 0 ? sum / x.latN : 0;
    const double rawVar = x.latN > 0 ? std::max(0.0, sqSum / x.latN - mean * mean) : 0;
    const double prior = 0.35 * exp;
    const double postVar = (x.latN * rawVar + kLatSmoothingK * (prior * prior)) / (x.latN + kLatSmoothingK);
    x.seLat = std::sqrt(postVar * x.latW2) / (x.latN + kLatSmoothingK);
    x.errS = (x.err + kErrSmoothingK * x.catErr) / (x.n + kErrSmoothingK);
    x.seErr = std::sqrt(std::max(0.0, x.errS * (1 - x.errS)) * x.w2) /
              (x.n + kErrSmoothingK) * result.errCost;
    x.exLat = std::max(0.0, delta);
    x.exErr = std::max(0.0, x.errS - x.catErr) * result.errCost;
    x.excess = x.exLat + x.exErr;
    x.impact = freq * x.excess;
    const double latMargin = zLat * x.seLat;
    const double errMargin = kErrZ * x.seErr;
    x.excessLow = std::max(0.0, x.excess - std::sqrt(latMargin * latMargin + errMargin * errMargin));
    x.impactLow = freq * x.excessLow;
    const double threshold = thresholdMs(result.medIn);
    x.needsRetest = x.excess >= threshold && x.excessLow < kMinExcessLowMs && x.n >= 2;
  };
  for (const auto& key : bigramOrder) {
    auto& b = result.bigrams.at(key);
    // A pair can change category across layouts. Mix the error baseline by attempts
    // and the latency baseline by clean latency samples, never by the current UI layout.
    const auto& latWeights = latencyWeights[key];
    if (b.categoryWeights.size() > 1 || latWeights.size() > 1 ||
        (!b.categoryWeights.empty() && !latWeights.empty() &&
         b.categoryWeights.begin()->first != latWeights.begin()->first)) {
      double dominant = -1.0;
      for (const auto& [category, n] : b.categoryWeights) {
        if (n > dominant) { dominant = n; b.cat = category; }
        if (b.n > 0) b.catErr += result.categories.at(category).errorRate * (n / b.n);
      }
      const auto& baselineWeights = b.latN > 0 ? latWeights : b.categoryWeights;
      const double total = b.latN > 0 ? b.latN : b.n;
      if (total > 0) {
        for (const auto& [category, n] : baselineWeights) b.exp += result.categories.at(category).expectedLatMs * (n / total);
      }
    } else {
      if (!b.categoryWeights.empty()) b.cat = b.categoryWeights.begin()->first;
      else if (!latWeights.empty()) b.cat = latWeights.begin()->first;
      const auto& baseline = result.categories.at(b.cat);
      b.exp = baseline.expectedLatMs;
      b.catErr = baseline.errorRate;
    }
    if (b.latN > 0.0) b.lat = b.latSum / b.latN;
    b.latS = (b.latSum + kLatSmoothingK * b.exp) / (b.latN + kLatSmoothingK);
    b.exLatSigned = (b.latSum - b.latN * (b.exp + skewGap)) / (b.latN + kLatSmoothingK);
    b.freq = WordBank::instance().bigramFrequency(key);
    finish(b, b.latSum, b.latSqSum, b.exp, b.exLatSigned, b.freq, kBigramLatZ);

    auto& l = result.letters[key[1]];
    l.key = key[1];
    l.n += b.n;
    l.w2 += b.w2;
    l.err += b.err;
    l.catErr += b.catErr * b.n;
    l.latSum += b.latSum;
    l.latN += b.latN;
    l.latW2 += b.latW2;
    l.expSum += b.exp * b.latN;
  }
  // Pool signed residuals before truncating, including fast incoming transitions.
  for (std::size_t i = 0; i < features.size(); ++i) {
    for (const auto& obs : features[i].observations) {
      if (obs.latency < 0) continue;
      const auto& b = *pairs[pairId(obs.from, obs.to)];
      auto& l = result.letters.at(obs.to);
      const double r = obs.latency - b.exp;
      l.resSum += weights[i] * r;
      l.resSqSum += weights[i] * r * r;
    }
  }
  for (auto& [key, l] : result.letters) {
    for (char prev = 'a'; prev <= 'z'; ++prev) l.fw += WordBank::instance().bigramFrequency({prev, key});
    if (l.latN > 0) {
      l.lat = l.latSum / l.latN;
      l.exp = l.expSum / l.latN;
      l.exLatSigned = (l.resSum - l.latN * skewGap) / (l.latN + kLatSmoothingK);
    }
    if (l.n > 0) l.catErr /= l.n;
    finish(l, l.resSum, l.resSqSum, l.exp.value_or(result.medIn), l.exLatSigned.value_or(0), l.fw, kLetterLatZ);
    l.exLatSum = l.resSum;
    l.exErrSum = l.exErr * l.n;
  }
  return result;
}

std::vector<std::string> MetricsEngine::extractDrillWords(const SessionRecord& session,
                                                         const SessionSummary& summary) {
  std::vector<std::string> words;
  std::unordered_map<std::string, std::pair<int, double>> severity;
  const double threshold = computeHesitationThreshold(summary.medIn);
  for (const auto& event : session.events) {
    if (event.isBackspace) continue;
    const bool slow = event.ok && event.firstTry && event.latMs &&
        *event.latMs < kLatencyCapMs && *event.latMs > threshold &&
        isInWordTransition(session, event);
    if (event.ok && !slow) continue;
    auto word = KeyboardLayout::wordAt(session.text, event.pos);
    if (word.empty() || !std::all_of(word.begin(), word.end(), isLowerLetter)) continue;
    auto [it, inserted] = severity.try_emplace(word);
    if (inserted) words.push_back(std::move(word));
    auto& [errors, delay] = it->second;
    if (!event.ok) ++errors;
    if (slow) delay += *event.latMs - threshold;
  }
  if (words.size() > kDrillWordCount) {
    std::stable_sort(words.begin(), words.end(), [&](const auto& left, const auto& right) {
      return severity.at(left) > severity.at(right);
    });
    words.resize(kDrillWordCount);
  }
  return words;
}

ItemDetailReport MetricsEngine::buildItemDetail(const std::vector<SessionRecord>& sessions,
                                                bool isLetter, const std::string& key) {
  ItemDetailReport result{isLetter, key, {}, {}, {}, {}, {}};
  if (key.size() != (isLetter ? 1U : 2U)) return result;

  std::vector<std::pair<std::string, RawKeyStat>> words;
  std::unordered_map<std::string, std::size_t> wordIndices;
  std::map<ConfusionKey, std::size_t> confusionIndices;
  std::map<std::tuple<char, char32_t, ErrorKind>, std::size_t> entryIndices;
  for (const auto& session : sessions) {
    if (!trainingPolicy(session).contributesImpact) continue;
    RawKeyStat item;
    std::optional<FirstTryPositions> positions;
    if (!isLetter) positions.emplace(session);

    for (const auto& event : session.events) {
      if (event.isBackspace || !event.firstTry) continue;
      const char prev = charAt(session.text, event.pos - 1);
      const char next = charAt(session.text, event.pos + 1);
      const char target = event.target;
      const bool hit = isLetter ? target == key[0] :
          isInWordTransition(prev, target) && prev == key[0] && target == key[1];
      const auto kind = event.ok ? ErrorKind::Other :
          KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout);
      const bool swap = !isLetter && matchesSwap(event, next, kind);
      const bool swapHit = swap && target == key[0] && next == key[1];
      const bool incomingError = hit && !event.ok && !swap &&
          (isLetter || !positions->incomingAlreadyCharged(event.pos));
      const bool charged = swapHit || incomingError;
      const bool needsSample = swap && positions->registerSwap(event.pos);
      const bool sample = hit || (swapHit && needsSample);
      if (!sample && !charged) continue;
      const bool inWordLatency = event.ok && event.latMs && *event.latMs < kLatencyCapMs &&
          isInWordTransition(prev, target);
      const auto word = KeyboardLayout::wordAt(session.text, event.pos);
      const auto [wordIt, newWord] = wordIndices.try_emplace(word, words.size());
      if (newWord) words.emplace_back(word, RawKeyStat{});
      auto& stat = words[wordIt->second].second;
      if (sample) {
        ++item.n;
        ++stat.n;
      }
      if (charged) {
        ++item.err;
        ++stat.err;
        const auto [entry, inserted] = entryIndices.try_emplace(std::tuple{target, event.typed, kind}, result.confusions.size());
        if (inserted) result.confusions.push_back({target, event.typed, kind, 0});
        ++result.confusions[entry->second].count;
        const ConfusionKey typed{target, event.typed};
        const auto [confIt, newConfusion] = confusionIndices.try_emplace(typed, result.topConfusions.size());
        if (newConfusion) result.topConfusions.emplace_back(typed, 0);
        ++result.topConfusions[confIt->second].second;
      } else if (inWordLatency) {
        item.latSum += *event.latMs;
        ++item.latN;
        stat.latSum += *event.latMs;
        ++stat.latN;
      }
    }
    if (item.n >= 2) {
      result.history.push_back({session.id, session.startedAtMs, item.n, item.err,
                                item.meanLat(), item.errRate()});
    }
  }

  if (isLetter) {
    const auto impact = computeImpact(sessions);
    for (const auto& [bigram, stat] : impact.bigrams) {
      if (bigram[1] == key[0] && stat.n >= 2.0) result.topSlowBigrams.emplace_back(bigram, stat.impact);
    }
    std::stable_sort(result.topSlowBigrams.begin(), result.topSlowBigrams.end(),
                     [](const auto& a, const auto& b) {
                       return a.second != b.second ? a.second > b.second : a.first < b.first;
                     });
    if (result.topSlowBigrams.size() > 6) result.topSlowBigrams.resize(6);
  }
  std::stable_sort(result.confusions.begin(), result.confusions.end(),
                   [](const auto& left, const auto& right) { return left.count > right.count; });
  if (result.confusions.size() > 6) result.confusions.resize(6);
  std::stable_sort(result.topConfusions.begin(), result.topConfusions.end(),
                   [](const auto& a, const auto& b) { return a.second > b.second; });
  if (result.topConfusions.size() > 5) result.topConfusions.resize(5);

  std::stable_sort(words.begin(), words.end(), [](const auto& a, const auto& b) {
    if (a.second.err != b.second.err) return a.second.err > b.second.err;
    return a.second.meanLat().value_or(0.0) > b.second.meanLat().value_or(0.0);
  });
  for (const auto& [word, stat] : words) {
    if (!stat.err && !stat.latN) continue;
    result.topSlowWords.push_back({word, stat.meanLat().value_or(0.0), stat.n});
    if (result.topSlowWords.size() == 6) break;
  }
  return result;
}

} // namespace weakkey::core
