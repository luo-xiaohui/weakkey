#include "core/zh_error_classifier.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace weakkey::core {
namespace {

using weakkey::v3::KeyRole;
using weakkey::v3::SchemeId;
using weakkey::v3::SyllableEntry;
using weakkey::v3::encodeShuangpin;
using weakkey::v3::encodeShuangpinById;
using weakkey::v3::isShuangpinScheme;
using weakkey::v3::kFinals34;
using weakkey::v3::kInitialCount;
using weakkey::v3::kInitials23;
using weakkey::v3::kShuangpinSchemeCount;
using weakkey::v3::kZeroInitialId;
using weakkey::v3::lookupSyllable;
using weakkey::v3::lookupSyllableId;
using weakkey::v3::schemeFinalKey;
using weakkey::v3::schemeInitialKey;

constexpr std::array<SchemeId, kShuangpinSchemeCount> kShuangpinSchemes = {
    SchemeId::Xiaohe,
    SchemeId::Ziranma,
    SchemeId::Microsoft,
    SchemeId::Sogou,
    SchemeId::Abc,
};

constexpr bool isValidTypedKey(char32_t c) noexcept {
  return (c >= U'a' && c <= U'z') || c == U';' || c == U' ';
}

constexpr std::string_view initialOf(const SyllableEntry& entry) noexcept {
  return entry.initialId < kInitialCount ? kInitials23[entry.initialId] : std::string_view{};
}

constexpr std::string_view finalOf(const SyllableEntry& entry) noexcept {
  return entry.finalId < kFinals34.size() ? kFinals34[entry.finalId] : std::string_view{};
}

constexpr std::string_view flatRetroflexCounterpart(std::string_view initial) noexcept {
  if (initial == "z") return "zh";
  if (initial == "zh") return "z";
  if (initial == "c") return "ch";
  if (initial == "ch") return "c";
  if (initial == "s") return "sh";
  if (initial == "sh") return "s";
  return {};
}

constexpr bool isRetroflexInitial(std::string_view initial) noexcept {
  return initial == "zh" || initial == "ch" || initial == "sh";
}

constexpr bool isFlatInitial(std::string_view initial) noexcept {
  return initial == "z" || initial == "c" || initial == "s";
}

constexpr bool isFrontNasalFinal(std::string_view fin) noexcept {
  return fin == "an" || fin == "en" || fin == "in" || fin == "ian" || fin == "uan";
}

constexpr bool isBackNasalFinal(std::string_view fin) noexcept {
  return fin == "ang" || fin == "eng" || fin == "ing" || fin == "iang" || fin == "uang";
}

constexpr std::string_view nasalCounterpartFinal(std::string_view fin) noexcept {
  if (fin == "an") return "ang";
  if (fin == "ang") return "an";
  if (fin == "en") return "eng";
  if (fin == "eng") return "en";
  if (fin == "in") return "ing";
  if (fin == "ing") return "in";
  if (fin == "ian") return "iang";
  if (fin == "iang") return "ian";
  if (fin == "uan") return "uang";
  if (fin == "uang") return "uan";
  return {};
}

constexpr bool isYuVInitial(std::string_view initial) noexcept {
  return initial == "j" || initial == "q" || initial == "x" ||
         initial == "y" || initial == "l" || initial == "n";
}

bool prevSyllableIsFrontNasal(const ZhErrorContext& ctx) noexcept {
  if (ctx.pos <= 0 || static_cast<std::size_t>(ctx.pos) > ctx.text.size()) return false;
  const auto pos = static_cast<std::size_t>(ctx.pos);
  if (ctx.text[pos - 1] != 'n') return false;

  if (!ctx.prevSyllable.empty()) {
    const auto* prev = lookupSyllable(ctx.prevSyllable);
    return prev != nullptr && isFrontNasalFinal(finalOf(*prev));
  }

  std::size_t tokStart = pos;
  while (tokStart > 0 && ctx.text[tokStart - 1] != ' ') --tokStart;
  const std::string_view tok = ctx.text.substr(tokStart, pos - tokStart);
  if (const auto* exact = lookupSyllable(tok)) {
    return isFrontNasalFinal(finalOf(*exact));
  }

  const std::size_t maxLen = std::min<std::size_t>(5, tok.size());
  for (std::size_t len = maxLen; len >= 2; --len) {
    const std::string_view suffix = tok.substr(tok.size() - len);
    if (const auto* cand = lookupSyllable(suffix)) {
      return isFrontNasalFinal(finalOf(*cand));
    }
  }
  return false;
}

ErrorDiagnosis finalizeDiagnosis(ErrorKind physical, PhoneticErrorKind phonetic,
                                 std::uint8_t interferingMask = 0) noexcept {
  const bool suppressSwap =
      (phonetic == PhoneticErrorKind::FlatRetroflex ||
       phonetic == PhoneticErrorKind::FrontBackNasal) &&
      physical == ErrorKind::Ahead;
  return ErrorDiagnosis{physical, phonetic, suppressSwap, interferingMask};
}

ErrorDiagnosis classifyQuanpin(const ZhErrorContext& ctx, ErrorKind physical) noexcept {
  const auto pos = static_cast<std::size_t>(ctx.pos);
  const char target = ctx.text[pos];
  const char typed = static_cast<char>(ctx.typed);

  int uStart = -1;
  int uLen = 0;
  if (ctx.unitStart >= 0) {
    uStart = ctx.unitStart;
    uLen = ctx.unitLength > 0 ? ctx.unitLength : static_cast<int>(ctx.syllable.size());
  } else if (target == ' ') {
    uStart = ctx.pos;
    uLen = 0;
  } else {
    std::size_t s = pos;
    while (s > 0 && ctx.text[s - 1] != ' ') --s;
    std::size_t e = pos;
    while (e < ctx.text.size() && ctx.text[e] != ' ') ++e;
    uStart = static_cast<int>(s);
    uLen = static_cast<int>(e - s);
  }

  const bool hasValidUnit =
      uStart >= 0 && uLen > 0 &&
      static_cast<std::size_t>(uStart) <= pos &&
      static_cast<std::size_t>(uStart + uLen) <= ctx.text.size() &&
      pos < static_cast<std::size_t>(uStart + uLen);

  const int offset = hasValidUnit ? (ctx.pos - uStart) : -1;
  const SyllableEntry* sylEntry = nullptr;
  if (!ctx.syllable.empty()) {
    sylEntry = lookupSyllable(ctx.syllable);
  } else if (hasValidUnit) {
    sylEntry = lookupSyllable(ctx.text.substr(static_cast<std::size_t>(uStart),
                                              static_cast<std::size_t>(uLen)));
  }

  // P1: FlatRetroflex (Quanpin omitted 'h' or extra 'h')
  if (hasValidUnit && sylEntry != nullptr && offset == 1) {
    const std::string_view ini = initialOf(*sylEntry);
    if (isRetroflexInitial(ini) && uLen >= 3 && target == 'h' &&
        typed == ctx.text[static_cast<std::size_t>(uStart + 2)]) {
      return finalizeDiagnosis(physical, PhoneticErrorKind::FlatRetroflex);
    }
    if (isFlatInitial(ini) && target != 'h' && typed == 'h') {
      return finalizeDiagnosis(physical, PhoneticErrorKind::FlatRetroflex);
    }
  }

  // P2: FrontBackNasal (Quanpin omitted 'g' or extra 'g')
  if (hasValidUnit && sylEntry != nullptr && offset == uLen - 1 && target == 'g' &&
      isBackNasalFinal(finalOf(*sylEntry))) {
    const bool omittedG =
        (pos + 1 < ctx.text.size() && typed == ctx.text[pos + 1]) ||
        (pos + 1 == ctx.text.size() && typed == ' ');
    if (omittedG) {
      return finalizeDiagnosis(physical, PhoneticErrorKind::FrontBackNasal);
    }
  }
  if (typed == 'g' && target != 'g' &&
      (target == ' ' || (hasValidUnit && offset == 0)) &&
      prevSyllableIsFrontNasal(ctx)) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::FrontBackNasal);
  }

  if (!hasValidUnit || sylEntry == nullptr) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }

  const std::string_view ini = initialOf(*sylEntry);

  // P3: InitialNL (n <-> l)
  if (offset == 0 && ((ini == "n" && typed == 'l') || (ini == "l" && typed == 'n'))) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::InitialNL);
  }

  // P4: InitialFH (f <-> h)
  if (offset == 0 && ((ini == "f" && typed == 'h') || (ini == "h" && typed == 'f'))) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::InitialFH);
  }

  // P5: YuV (v <-> u)
  if (offset == 1) {
    if (target == 'v' && typed == 'u') {
      return finalizeDiagnosis(physical, PhoneticErrorKind::YuV);
    }
    if (target == 'u' && typed == 'v' && isYuVInitial(ini)) {
      return finalizeDiagnosis(physical, PhoneticErrorKind::YuV);
    }
  }

  return finalizeDiagnosis(physical, PhoneticErrorKind::None);
}

ErrorDiagnosis classifyShuangpin(const ZhErrorContext& ctx, ErrorKind physical) noexcept {
  const auto pos = static_cast<std::size_t>(ctx.pos);
  const char target = ctx.text[pos];
  const char typed = static_cast<char>(ctx.typed);
  if (typed == ' ') return finalizeDiagnosis(physical, PhoneticErrorKind::None);

  int uStart = -1;
  int uLen = 0;
  if (ctx.unitStart >= 0) {
    uStart = ctx.unitStart;
    uLen = ctx.unitLength > 0 ? ctx.unitLength : 2;
  } else if (target != ' ') {
    std::size_t s = pos;
    while (s > 0 && ctx.text[s - 1] != ' ') --s;
    std::size_t e = pos;
    while (e < ctx.text.size() && ctx.text[e] != ' ') ++e;
    if (e - s == 2) {
      uStart = static_cast<int>(s);
      uLen = 2;
    }
  }

  if (uStart < 0 || uLen != 2 ||
      static_cast<std::size_t>(uStart) > pos ||
      static_cast<std::size_t>(uStart + 2) > ctx.text.size() ||
      pos >= static_cast<std::size_t>(uStart + 2)) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }

  const auto sylIdOpt = lookupSyllableId(ctx.syllable);
  if (!sylIdOpt.has_value()) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }
  const std::uint16_t sylId = *sylIdOpt;
  const SyllableEntry& sylEntry = weakkey::v3::kSyllables[sylId];
  const auto* enc = encodeShuangpinById(ctx.scheme, sylId);
  if (enc == nullptr) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }

  const int offset = ctx.pos - uStart;
  const char expectedKey = offset == 0 ? enc->key0 : enc->key1;
  if (target != expectedKey) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }

  const std::string_view ini = initialOf(sylEntry);
  const std::string_view fin = finalOf(sylEntry);

  // P1: FlatRetroflex (initial key swap)
  if (offset == 0 && enc->role0 == KeyRole::Initial) {
    const std::string_view counterIni = flatRetroflexCounterpart(ini);
    if (!counterIni.empty()) {
      const char counterKey = schemeInitialKey(ctx.scheme, counterIni);
      if (counterKey != '\0' && typed == counterKey) {
        return finalizeDiagnosis(physical, PhoneticErrorKind::FlatRetroflex);
      }
    }
  }

  // P2: FrontBackNasal (final key swap, including Microsoft/Sogou n <-> ;)
  if (offset == 1) {
    const std::string_view counterFin = nasalCounterpartFinal(fin);
    if (!counterFin.empty()) {
      if (sylEntry.initialId == kZeroInitialId) {
        const auto* counterEnc = encodeShuangpin(ctx.scheme, counterFin);
        const char finKey = schemeFinalKey(ctx.scheme, counterFin);
        if ((counterEnc != nullptr && typed == counterEnc->key1) ||
            (finKey != '\0' && typed == finKey)) {
          return finalizeDiagnosis(physical, PhoneticErrorKind::FrontBackNasal);
        }
      } else {
        const char counterKey = schemeFinalKey(ctx.scheme, counterFin);
        if (counterKey != '\0' && typed == counterKey) {
          return finalizeDiagnosis(physical, PhoneticErrorKind::FrontBackNasal);
        }
      }
    }
  }

  // P3: InitialNL (n <-> l)
  if (offset == 0 && enc->role0 == KeyRole::Initial &&
      ((ini == "n" && typed == 'l') || (ini == "l" && typed == 'n'))) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::InitialNL);
  }

  // P4: InitialFH (f <-> h)
  if (offset == 0 && enc->role0 == KeyRole::Initial &&
      ((ini == "f" && typed == 'h') || (ini == "h" && typed == 'f'))) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::InitialFH);
  }

  // P5: YuV (v <-> u)
  if (offset == 1 && enc->role1 == KeyRole::Final) {
    if (fin == "v") {
      const char uKey = schemeFinalKey(ctx.scheme, "u");
      if (uKey != '\0' && typed == uKey) {
        return finalizeDiagnosis(physical, PhoneticErrorKind::YuV);
      }
    } else if (fin == "u" && isYuVInitial(ini)) {
      const char vKey = schemeFinalKey(ctx.scheme, "v");
      if ((vKey != '\0' && typed == vKey) || typed == 'v') {
        return finalizeDiagnosis(physical, PhoneticErrorKind::YuV);
      }
    }
  }

  // P6: SchemeVariant (within-scheme alternates, e.g. Microsoft lve/nve -> t)
  for (std::uint8_t i = 0; i < enc->altCount; ++i) {
    const auto& alt = enc->alternates[i];
    if (offset == 0 && typed == alt[0] && alt[1] == enc->key1) {
      return finalizeDiagnosis(physical, PhoneticErrorKind::SchemeVariant);
    }
    if (offset == 1 && typed == alt[1] && alt[0] == enc->key0) {
      return finalizeDiagnosis(physical, PhoneticErrorKind::SchemeVariant);
    }
  }

  // P7: CrossScheme (Shuangpin only; strictly exclude SameFinger/Adjacent/Ahead/Repeat/Other)
  if (physical == ErrorKind::SameHand || physical == ErrorKind::CrossHand) {
    std::uint8_t mask = 0;
    for (std::size_t sIdx = 0; sIdx < kShuangpinSchemeCount; ++sIdx) {
      const SchemeId other = kShuangpinSchemes[sIdx];
      if (other == ctx.scheme) continue;
      const auto* otherEnc = encodeShuangpinById(other, sylId);
      if (otherEnc == nullptr) continue;
      const char otherKey = offset == 0 ? otherEnc->key0 : otherEnc->key1;
      if (typed == otherKey) {
        mask |= static_cast<std::uint8_t>(1u << sIdx);
      }
    }
    if (mask != 0) {
      return finalizeDiagnosis(physical, PhoneticErrorKind::CrossScheme, mask);
    }
  }

  return finalizeDiagnosis(physical, PhoneticErrorKind::None);
}

}  // namespace

ErrorDiagnosis classifyZhError(const ZhErrorContext& ctx) noexcept {
  const ErrorKind physical =
      KeyboardLayout::classifyError(ctx.text, ctx.pos, ctx.typed, ctx.layout);
  if (ctx.pos < 0 || static_cast<std::size_t>(ctx.pos) >= ctx.text.size()) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }
  if (ctx.scheme == SchemeId::None) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }
  if (ctx.typed == static_cast<unsigned char>(ctx.text[static_cast<std::size_t>(ctx.pos)]) ||
      !isValidTypedKey(ctx.typed)) {
    return finalizeDiagnosis(physical, PhoneticErrorKind::None);
  }
  if (ctx.scheme == SchemeId::Quanpin) {
    return classifyQuanpin(ctx, physical);
  }
  if (isShuangpinScheme(ctx.scheme)) {
    return classifyShuangpin(ctx, physical);
  }
  return finalizeDiagnosis(physical, PhoneticErrorKind::None);
}

}  // namespace weakkey::core
