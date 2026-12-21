#pragma once

#include "core/canonical_v3.hpp"
#include "core/keyboard_layout.hpp"
#include "core/pinyin_tables.hpp"
#include "core/types.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace weakkey::core {

enum class PhoneticErrorKind : std::uint8_t {
  None = 0,
  FlatRetroflex = 1,
  FrontBackNasal = 2,
  InitialNL = 3,
  InitialFH = 4,
  YuV = 5,
  CrossScheme = 6,
  SchemeVariant = 7
};

inline constexpr std::array<PhoneticErrorKind, 8> kAllPhoneticErrorKinds = {
    PhoneticErrorKind::None,
    PhoneticErrorKind::FlatRetroflex,
    PhoneticErrorKind::FrontBackNasal,
    PhoneticErrorKind::InitialNL,
    PhoneticErrorKind::InitialFH,
    PhoneticErrorKind::YuV,
    PhoneticErrorKind::CrossScheme,
    PhoneticErrorKind::SchemeVariant,
};

constexpr std::string_view phoneticErrorKindToString(PhoneticErrorKind kind) noexcept {
  switch (kind) {
    case PhoneticErrorKind::None: return "none";
    case PhoneticErrorKind::FlatRetroflex: return "flat_retroflex";
    case PhoneticErrorKind::FrontBackNasal: return "front_back_nasal";
    case PhoneticErrorKind::InitialNL: return "initial_nl";
    case PhoneticErrorKind::InitialFH: return "initial_fh";
    case PhoneticErrorKind::YuV: return "yu_v";
    case PhoneticErrorKind::CrossScheme: return "cross_scheme";
    case PhoneticErrorKind::SchemeVariant: return "scheme_variant";
  }
  return "none";
}

constexpr std::optional<PhoneticErrorKind> parsePhoneticErrorKind(std::string_view raw) noexcept {
  if (raw == "none") return PhoneticErrorKind::None;
  if (raw == "flat_retroflex") return PhoneticErrorKind::FlatRetroflex;
  if (raw == "front_back_nasal") return PhoneticErrorKind::FrontBackNasal;
  if (raw == "initial_nl") return PhoneticErrorKind::InitialNL;
  if (raw == "initial_fh") return PhoneticErrorKind::InitialFH;
  if (raw == "yu_v") return PhoneticErrorKind::YuV;
  if (raw == "cross_scheme") return PhoneticErrorKind::CrossScheme;
  if (raw == "scheme_variant") return PhoneticErrorKind::SchemeVariant;
  return std::nullopt;
}

constexpr std::uint8_t shuangpinSchemeBit(weakkey::v3::SchemeId scheme) noexcept {
  switch (scheme) {
    case weakkey::v3::SchemeId::Xiaohe: return 1u << 0;
    case weakkey::v3::SchemeId::Ziranma: return 1u << 1;
    case weakkey::v3::SchemeId::Microsoft: return 1u << 2;
    case weakkey::v3::SchemeId::Sogou: return 1u << 3;
    case weakkey::v3::SchemeId::Abc: return 1u << 4;
    default: return 0u;
  }
}

struct ErrorDiagnosis {
  ErrorKind physical = ErrorKind::Other;
  PhoneticErrorKind phonetic = PhoneticErrorKind::None;
  bool suppressSwap = false;
  std::uint8_t interferingSchemeMask = 0;

  bool operator==(const ErrorDiagnosis&) const = default;
};

constexpr bool shouldCountAsSwap(const ErrorDiagnosis& diag, bool validOutgoing) noexcept {
  return !diag.suppressSwap && diag.physical == ErrorKind::Ahead && validOutgoing;
}

struct ZhErrorContext {
  std::string_view text{};
  int pos = 0;
  char32_t typed = U'\0';
  KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs;
  weakkey::v3::SchemeId scheme = weakkey::v3::SchemeId::None;
  std::string_view syllable{};
  int unitStart = -1;
  int unitLength = -1;
  std::string_view prevSyllable{};
};

ErrorDiagnosis classifyZhError(const ZhErrorContext& ctx) noexcept;

}  // namespace weakkey::core
