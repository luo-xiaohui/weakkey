#pragma once

#include "core/types.hpp"

#include <span>

namespace weakkey::core {

struct TrainingPolicy {
  bool contributesImpact;
  bool contributesColdStart;
  bool contributesRotation;
  bool contributesPace;
  bool contributesProbe;
};

constexpr TrainingPolicy trainingPolicy(Mode mode, bool drill = false) {
  if (mode == Mode::Custom) return {};
  return {true, !drill, !drill, !drill, !drill};
}

inline TrainingPolicy trainingPolicy(const SessionRecord& session) {
  return trainingPolicy(session.mode, session.drill);
}

// Borrowed pointers remain valid until the caller moves or erases records.
inline std::vector<const SessionRecord*> filterAdaptiveHistory(
    std::span<const SessionRecord> sessions,
    bool TrainingPolicy::*contributes = &TrainingPolicy::contributesImpact) {
  std::vector<const SessionRecord*> history;
  history.reserve(sessions.size());
  for (const auto& session : sessions) {
    if (trainingPolicy(session).*contributes) history.push_back(&session);
  }
  return history;
}

} // namespace weakkey::core
