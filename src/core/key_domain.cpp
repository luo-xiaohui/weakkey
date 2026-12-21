#include "key_domain.hpp"

#include "pinyin_tables.hpp"

namespace weakkey::v3 {

KeyDomain KeyDomain::forScope(Track track, SchemeId schemeId) noexcept {
  if (track == Track::Code) return codeAscii95();
  if (track == Track::ZhShuangpin && schemeUsesSemicolon(schemeId)) {
    return shuangpin27();
  }
  return ascii26();
}

KeyDomain KeyDomain::forScope(std::string_view trackRaw, std::string_view schemeRaw) noexcept {
  if(trackRaw=="code") return codeAscii95();
  const auto track = parseTrack(trackRaw);
  const auto scheme = parseSchemeId(schemeRaw);
  if (!track.has_value() || !scheme.has_value()) {
    return ascii26();
  }
  return forScope(*track, *scheme);
}

bool isTrackableKey(Track track, SchemeId schemeId, char32_t scalar) noexcept {
  return KeyDomain::forScope(track, schemeId).isTrackableKey(scalar);
}

bool isTrackableKey(Track track, SchemeId schemeId, char ch) noexcept {
  return KeyDomain::forScope(track, schemeId).isTrackableKey(ch);
}

}  // namespace weakkey::v3
