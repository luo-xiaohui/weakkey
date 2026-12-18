#pragma once

#include "core/types.hpp"

#include <cstdint>
#include <vector>

namespace weakkey::ui {

// Deterministic synthetic practice history for Demo Mode (never persisted).
// Sessions are produced by the real generators and TypingController driven by a virtual clock,
// so every record is structurally identical to one typed by a person: three calibration rounds,
// then focused Letter / Bigram rounds and a few 60 s tests, with a handful of clear weak spots
// (b, y, p, "ed", "ce", ...) that slowly improve over two weeks.
std::vector<core::SessionRecord> buildDemoSessions(int64_t nowEpochMs);

} // namespace weakkey::ui
