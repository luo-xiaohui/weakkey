#pragma once

#include "core/types.hpp"
#include "storage/mini_json.hpp"

#include <string>

namespace weakkey::storage {

// Version 3.1.1 refuses a whole history when it meets a mode it does not know. Affix rounds are therefore
// stored as custom text, which every version keeps out of the weak-key model, with a mark that brings the
// mode back. web/src/storage/stored_mode.js writes the same rows.
inline std::string storedMode(const core::SessionRecord& s) {
  return core::modeToString(s.mode == core::Mode::Affix ? core::Mode::Custom : s.mode);
}

inline std::string storedLegacy(const core::SessionRecord& s) {
  if (s.mode != core::Mode::Affix) return s.legacyJson;
  json::Value::Object out;
  if (!s.legacyJson.empty()) {
    const auto old = json::parse(s.legacyJson, {}, true);
    if (old.object()) out = *old.object();
  }
  out["weakkey"] = json::Value::Object{{"mode", "affix"}};
  return json::stringify(std::move(out));
}

inline void restoreMode(core::SessionRecord& s) {
  if (s.mode != core::Mode::Custom || s.legacyJson.empty()) return;
  const auto legacy = json::parse(s.legacyJson, {}, true);
  const auto* mark = legacy.find("weakkey");
  const auto* mode = mark ? mark->find("mode") : nullptr;
  if (!mode || !mode->string() || *mode->string() != "affix") return;
  auto rest = *legacy.object();
  rest.erase("weakkey");
  s.mode = core::Mode::Affix;
  s.legacyJson = rest.empty() ? std::string{} : json::stringify(std::move(rest));
}

} // namespace weakkey::storage
