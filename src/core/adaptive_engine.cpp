#include "core/adaptive_engine.hpp"

#include "core/metrics_engine.hpp"
#include "core/word_bank.hpp"
#include "core/training_policy.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

namespace weakkey::core {
namespace {

struct FocusMetrics {
  double n;
  double nEff;
  double impact;
  double excess;
  std::optional<double> exLatSigned;
  double exErr;
};

std::optional<FocusMetrics> findFocus(Mode mode, const ImpactModel& impact, const std::string& key) {
  if (mode == Mode::Letter) {
    if (key.size() != 1) return std::nullopt;
    const auto it = impact.letters.find(key[0]);
    if (it == impact.letters.end()) return std::nullopt;
    const auto& x = it->second;
    return FocusMetrics{x.n, x.nEff, x.impact, x.excess, x.exLatSigned, x.exErr};
  }
  const auto it = impact.bigrams.find(key);
  if (it == impact.bigrams.end()) return std::nullopt;
  const auto& x = it->second;
  return FocusMetrics{x.n, x.nEff, x.impact, x.excess, x.exLatSigned, x.exErr};
}

int paceAsInt(double pace) {
  return static_cast<int>(std::clamp(std::round(pace), 0.0,
                                     static_cast<double>(std::numeric_limits<int>::max())));
}

} // namespace

std::vector<RankedImpact> AdaptiveEngine::rankImpact(Mode mode, const ImpactModel& impact) {
  if (mode == Mode::Custom) return {};
  const auto& bank = WordBank::instance();
  std::vector<RankedImpact> ranked;
  const auto add = [&](std::string key, const auto& x) {
    if (!(x.nEff >= kMinEffectiveN && x.excess >= thresholdMs(impact.medIn) &&
          x.excessLow >= kMinExcessLowMs)) return;
    const bool extreme = impact.medIn > 0 &&
        (x.exLatSigned > impact.medIn || x.errS > std::max(0.12, 3 * x.catErr));
    ranked.push_back({key, x.impact, x.excess, x.n, x.impactLow, x.excessLow, extreme});
  };
  if (mode == Mode::Letter) {
    for (const auto& [key, item] : impact.letters) {
      if (isLowerLetter(key) && !bank.wordsForLetter(key).empty()) add(std::string(1, key), item);
    }
  } else {
    for (const auto& [key, item] : impact.bigrams) {
      if (!bank.wordsForBigram(key).empty()) add(key, item);
    }
  }
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
    return a.impactLow != b.impactLow ? a.impactLow > b.impactLow : a.key < b.key;
  });
  return ranked;
}

std::map<std::string, FocusItemStatus> AdaptiveEngine::computeFocusStatus(
    Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact, HistoryCache* cache) {
  if (mode == Mode::Custom) return {};
  HistoryCache local;
  if (!cache) cache = &local;
  std::vector<std::size_t> modeSessions;
  struct Run {
    std::size_t start = 0;
    std::size_t last = 0;
  };
  std::map<std::string, Run> runs;
  for (std::size_t i = 0; i < sessions.size(); ++i) {
    const auto& session = sessions[i];
    if (!trainingPolicy(session).contributesRotation || session.mode != mode) continue;
    const auto index = modeSessions.size();
    modeSessions.push_back(i);
    for (const auto& key : session.focus) {
      const auto [it, inserted] = runs.try_emplace(key, Run{index, index});
      auto& run = it->second;
      if (inserted || run.last == index) continue;
      if (index - run.last != 1) run.start = index;
      run.last = index;
    }
  }

  if (runs.empty()) return {};
  cache->sync(sessions);
  std::map<std::string, FocusItemStatus> result;
  for (const auto& [key, run] : runs) {
    const auto end = modeSessions[run.start];
    const auto base = cache->prefix(end);
    const auto start = findFocus(mode, *base, key);
    const int freshN = cache->freshAttempts(end, key);
    const auto current = findFocus(mode, currentImpact, key);
    auto& x = result[key];
    x.key = key;
    x.run = static_cast<int>(run.last - run.start + 1);
    x.since = static_cast<int>(modeSessions.size() - 1 - run.last);
    if (start) {
      x.startImpact = start->impact;
      x.startExcess = start->excess;
    }
    if (current) {
      x.impact = current->impact;
      x.excess = current->excess;
    }

    const bool wasWeak = start && start->excess > thresholdMs(base->medIn);
    if (!current || current->n < 4.0) {
      x.status = FocusState::Past;
    } else if (wasWeak && freshN >= 6 && current->nEff >= 4.0 &&
               ((start->impact > 0.0 && x.impact <= 0.4 * start->impact) ||
                x.excess <= thresholdMs(currentImpact.medIn))) {
      x.status = FocusState::Done;
    } else if (!wasWeak && x.since > 0) {
      x.status = FocusState::Past;
    } else if (x.run >= 4 && (!start || x.impact > 0.8 * start->impact || x.run >= 8) &&
               x.since < 4) {
      x.status = FocusState::Rest;
    } else {
      x.status = x.since == 0 ? FocusState::Active : FocusState::Past;
    }
    x.excluded = x.status == FocusState::Rest || (x.status == FocusState::Done && x.since < 6);
  }
  return result;
}

namespace {

struct Selection {
  std::vector<std::string> keys;
  std::string bottleneck;
};

Selection choose(Mode mode, const ImpactModel& impact, const std::map<std::string, FocusItemStatus>& statuses) {
  const auto limit = mode == Mode::Letter ? 3U : 4U;
  Selection result;
  double best = 0;
  for (const auto& item : AdaptiveEngine::rankImpact(mode, impact)) {
    const auto it = statuses.find(item.key);
    if (it != statuses.end() && it->second.excluded) continue;
    if (result.keys.size() < limit) {
      result.keys.push_back(item.key);
    } else if (item.extreme && item.excessLow > best) {
      best = item.excessLow;
      result.bottleneck = item.key;
    }
  }
  if (!result.bottleneck.empty()) result.keys.back() = result.bottleneck;
  return result;
}

} // namespace

std::vector<std::string> AdaptiveEngine::selectAutoFocus(
    Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact, HistoryCache* cache) {
  return choose(mode, currentImpact, computeFocusStatus(mode, sessions, currentImpact, cache)).keys;
}

std::map<std::string, FocusExplanation> AdaptiveEngine::explainFocus(
    Mode mode, const std::vector<std::string>& focus, bool manual,
    const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact, HistoryCache* cache, bool drill) {
  const auto statuses = computeFocusStatus(mode, sessions, currentImpact, cache);
  std::map<std::string, FocusExplanation> result;
  if (mode == Mode::Custom) return result;
  const auto bottleneck = manual || drill ? std::string{} : choose(mode, currentImpact, statuses).bottleneck;
  for (const auto& key : focus) {
    auto& explanation = result[key];
    explanation.manual = manual;
    explanation.bottleneck = !bottleneck.empty() && key == bottleneck;
    if (const auto item = findFocus(mode, currentImpact, key); item && item->n >= 1) {
      explanation.latencyDeltaMs = item->exLatSigned;
      explanation.errorCostMs = item->exErr;
      explanation.secondsPerThousandWords = std::isfinite(item->impact) ? item->impact / 1000.0 : 0;
    }
    const auto it = statuses.find(key);
    if (it != statuses.end() && it->second.since == 0) explanation.consecutiveSessions = it->second.run;
  }
  return result;
}

int AdaptiveEngine::computeAutoPace(
    Mode mode, const AppSettings& settings, const std::vector<SessionRecord>& sessions,
    const std::unordered_map<std::string, SessionSummary>& summaries) {
  if (settings.paceLock && *settings.paceLock != 0) return *settings.paceLock;
  struct Sample {
    const SessionRecord& record;
    const SessionSummary& summary;
  };
  std::vector<Sample> all, same, paced;
  for (const auto& session : sessions) {
    const auto it = summaries.find(session.id);
    if (!trainingPolicy(session).contributesPace || it == summaries.end()) continue;
    const Sample sample{session, it->second};
    all.push_back(sample);
    if (session.mode != mode) continue;
    same.push_back(sample);
    if (session.pace) paced.push_back(sample);
  }
  const auto& pool = same.size() >= 2 ? same : all;
  std::vector<double> speeds;
  for (std::size_t i = pool.size() > 5 ? pool.size() - 5 : 0; i < pool.size(); ++i) {
    const double speed = pool[i].summary.wpm;
    if (speed > 0.0 && std::isfinite(speed)) speeds.push_back(speed);
  }
  std::sort(speeds.begin(), speeds.end());
  const double base = speeds.empty() ? 40.0 : speeds[speeds.size() / 2];
  const int lower = std::max(15, paceAsInt(base * 0.92));
  const int upper = std::max(lower, paceAsInt(base * 1.18));
  int candidate = paceAsInt(base * 1.03);
  if (!paced.empty()) {
    const auto& last = paced.back();
    const double previous = *last.record.pace;
    const int target = settings.targetAcc * 10;
    if (accTenths(last.summary.acc) < target) {
      candidate = paceAsInt(previous * 0.95);
    } else if (previous < paceAsInt(base) && last.summary.wpm >= base) {
      candidate = paceAsInt(base);
    } else {
      const auto strong = [&](const Sample& sample) {
        return std::abs(*sample.record.pace - previous) < 0.5 && accTenths(sample.summary.acc) >= target + 10;
      };
      candidate = paced.size() >= 2 && strong(last) && strong(paced[paced.size() - 2])
          ? paceAsInt(std::max(previous + 2.0, previous * 1.05)) : paceAsInt(previous);
    }
  }
  return std::clamp(candidate, lower, upper);
}

} // namespace weakkey::core
