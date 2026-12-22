#pragma once

#include "core/types.hpp"

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

class HistoryCache;

struct RankedImpact {
  std::string key;
  double impact = 0.0;
  double excess = 0.0;
  double n = 0.0;
  double impactLow = 0.0;
  double excessLow = 0.0;
  bool extreme = false;
};

class AdaptiveEngine {
 public:
  static std::vector<RankedImpact> rankImpact(Mode mode, const ImpactModel& impact);

  static std::map<std::string, FocusItemStatus> computeFocusStatus(
      Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact,
      HistoryCache* cache = nullptr);

  static std::vector<std::string> selectAutoFocus(
      Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact,
      HistoryCache* cache = nullptr);

  static std::map<std::string, FocusExplanation> explainFocus(
      Mode mode, const std::vector<std::string>& focus, bool manual,
      const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact,
      HistoryCache* cache = nullptr, bool drill = false);

  static int computeAutoPace(
      Mode mode, const AppSettings& settings, const std::vector<SessionRecord>& sessions,
      const std::unordered_map<std::string, SessionSummary>& summaries);
};

} // namespace weakkey::core

namespace weakkey::core {
FocusCapsuleVM reduceFocus(FocusCapsuleVM state, const FocusEvidence& evidence);
bool validFocus(std::string_view track,Mode mode,std::string_view key);
std::vector<std::string> selectFocusV3Filtered(const ImpactV3& impact,
    const std::map<std::string,FocusCapsuleVM>& states,Mode mode);
std::vector<std::string> selectFocusV3(const ImpactV3& impact, Mode mode);
}

#include "core/metrics_engine.hpp"
namespace weakkey::core {
// Scope-local orchestration. A snapshot can be restored alongside the raw cache.
class TrainingEngineV3 {
 public:
  explicit TrainingEngineV3(ScopeKey scope={},const EngineV3* source=nullptr):metrics(std::move(scope),source){}
  bool append(const SessionRecord& session);
  void advanceClock(std::int64_t tsMs,int day);
  const auto& capsules() const {return states_;}
  // Session-derived only. Missing entries have no observed pre-focus baseline.
  std::map<std::string,double> startExcess;
  EngineV3 metrics;
 private:
  struct FocusRun {
    int rounds = 0, stalled = 0, away = 0;
    double errorRate = -1, latency = 0;
  };
  std::map<std::string,FocusRun> runs_;
  std::map<std::string,FocusCapsuleVM> states_;
};
}
