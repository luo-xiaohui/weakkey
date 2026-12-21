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
