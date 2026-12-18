#pragma once

#include "core/types.hpp"

#include <cstdint>
#include <vector>

namespace weakkey::ui {

// Deterministic synthetic practice history for Demo Mode (never persisted).
std::vector<core::SessionRecord> buildDemoSessions(int64_t nowEpochMs);

} // namespace weakkey::ui
