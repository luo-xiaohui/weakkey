#include "core/adaptive_engine.hpp"

#include "core/metrics_engine.hpp"
#include "core/word_bank.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <optional>
#include <span>
#include <sstream>

namespace weakkey::core {
namespace {

struct FocusMetrics {
  double n;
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
    return FocusMetrics{x.n, x.impact, x.excess, x.exLatSigned, x.exErr};
  }
  const auto it = impact.bigrams.find(key);
  if (it == impact.bigrams.end()) return std::nullopt;
  const auto& x = it->second;
  return FocusMetrics{x.n, x.impact, x.excess, x.exLatSigned, x.exErr};
}

std::string fixed(double number, int decimals) {
  if (!std::isfinite(number)) return "0";
  const double scale = std::pow(10.0, decimals);
  const double rounded = std::round(number * scale) / scale;
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::fixed << std::setprecision(decimals) << rounded;
  return out.str();
}

int paceAsInt(double pace) {
  return static_cast<int>(std::clamp(std::round(pace), 0.0,
                                     static_cast<double>(std::numeric_limits<int>::max())));
}

} // namespace

std::vector<RankedImpact> AdaptiveEngine::rankImpact(Mode mode, const ImpactModel& impact) {
  const auto& bank = WordBank::instance();
  std::vector<RankedImpact> ranked;
  if (mode == Mode::Letter) {
    for (const auto& [key, item] : impact.letters) {
      if (item.n >= kMinEffectiveN && isLowerLetter(key) && !bank.wordsForLetter(key).empty()) {
        ranked.push_back({std::string(1, key), item.impact, item.excess, item.n});
      }
    }
  } else {
    for (const auto& [key, item] : impact.bigrams) {
      if (item.n >= kMinEffectiveN && !bank.wordsForBigram(key).empty()) {
        ranked.push_back({key, item.impact, item.excess, item.n});
      }
    }
  }
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
    return a.impact > b.impact;
  });
  return ranked;
}

std::map<std::string, FocusItemStatus> AdaptiveEngine::computeFocusStatus(
    Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact) {
  std::vector<std::size_t> modeSessions;
  struct Run {
    std::size_t start = 0;
    std::size_t last = 0;
  };
  std::map<std::string, Run> runs;
  for (std::size_t i = 0; i < sessions.size(); ++i) {
    const auto& session = sessions[i];
    if (session.drill || session.mode != mode) continue;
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

  std::map<std::size_t, ImpactModel> baselines;
  std::map<std::string, FocusItemStatus> result;
  for (const auto& [key, run] : runs) {
    const auto end = modeSessions[run.start];
    const auto [it, inserted] = baselines.try_emplace(end);
    if (inserted) {
      it->second = MetricsEngine::computeImpact(std::span(sessions).first(end));
    }

    const auto start = findFocus(mode, it->second, key);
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

    const bool wasWeak = start && start->excess > 10.0;
    if (wasWeak && ((start->impact > 0.0 && x.impact <= 0.4 * start->impact) ||
                    (current && x.excess <= 10.0))) {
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

std::vector<std::string> AdaptiveEngine::selectAutoFocus(
    Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact) {
  const auto statuses = computeFocusStatus(mode, sessions, currentImpact);
  const auto ranked = rankImpact(mode, currentImpact);
  const auto limit = mode == Mode::Letter ? 3U : 4U;
  std::vector<std::string> focus;
  for (const auto& item : ranked) {
    if (item.excess < kMinExcessMs) continue;
    const auto it = statuses.find(item.key);
    if (it != statuses.end() && it->second.excluded) continue;
    focus.push_back(item.key);
    if (focus.size() == limit) break;
  }
  return focus;
}

std::map<std::string, std::string> AdaptiveEngine::explainFocus(
    Mode mode, const std::vector<std::string>& focus, bool manual,
    const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact) {
  const auto statuses = computeFocusStatus(mode, sessions, currentImpact);
  std::map<std::string, std::string> result;
  for (const auto& key : focus) {
    auto& text = result[key];
    const auto append = [&text](const std::string& part) {
      if (!text.empty()) text += " · ";
      text += part;
    };
    if (manual) append("手动指定");
    if (const auto item = findFocus(mode, currentImpact, key); item && item->n >= 1) {
      if (item->exLatSigned) {
        const auto delta = *item->exLatSigned;
        append(std::string("耗时比同类") + (delta >= 0.0 ? "慢 " : "快 ") +
               fixed(std::abs(delta), 0) + " ms");
      }
      if (item->exErr >= 2.0) append("出错折算 +" + fixed(item->exErr, 0) + " ms");
      append("每千词可省 " + fixed(item->impact / 1000.0, 1) + " 秒");
    } else {
      append("还没有足够的数据");
    }
    const auto it = statuses.find(key);
    if (it != statuses.end() && it->second.since == 0) {
      append("已连续练了 " + std::to_string(it->second.run) + " 组");
    } else {
      append("这组新选上");
    }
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
    if (session.drill || it == summaries.end()) continue;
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
