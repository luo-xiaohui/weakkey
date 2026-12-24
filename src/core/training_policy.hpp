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
  // Pasted text and repeated affixes say little about how someone types ordinary words.
  if (mode == Mode::Custom || mode == Mode::Affix) return {};
  return {true, !drill, !drill, !drill, !drill};
}

inline TrainingPolicy trainingPolicy(const SessionRecord& session) {
  // A drill of an affix round repeats the same affixes.
  if (session.drill && !session.focus.empty() && (session.focus.front().starts_with("prefix:") ||
      session.focus.front().starts_with("suffix:") || session.focus.front().starts_with("root:"))) return {};
  return trainingPolicy(session.mode, session.drill);
}

inline bool isEnBaselineSession(const SessionRecord& s) {
  return (s.track.empty() || s.track == "en") && s.source != "sandbox";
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

namespace weakkey::core {
inline ScopeKey trainingScope(const SessionRecord& s) {
  if(s.source!="sandbox") return {s.layout,s.track,s.schemeId,{}};
  const auto named=[](const std::optional<std::string>& id){return id && !id->empty();};
  return {s.layout,s.track,s.schemeId,named(s.bankHash)?*s.bankHash:named(s.bankId)?*s.bankId:"sandbox"};
}
}
