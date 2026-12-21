#pragma once
// AUTO-GENERATED from spec/pinyin-schemes.json via scripts/generate-pinyin-tables.mjs — DO NOT EDIT DIRECTLY

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "canonical_v3.hpp"

namespace weakkey::v3 {

enum class KeyRole : std::uint8_t {
  Initial = 0,
  Final = 1,
  ZeroLead = 2,
  ZeroFinal = 3
};

inline constexpr std::size_t kInitialCount = 23;
inline constexpr std::uint8_t kZeroInitialId = 23;
inline constexpr std::size_t kFinalCount = 34;
inline constexpr std::size_t kQuanpinDimCount = kInitialCount + 1 + kFinalCount;
inline constexpr std::size_t kSyllableCount = 411;
inline constexpr std::size_t kShuangpinSchemeCount = 5;
inline constexpr std::string_view kPinyinTablesHash = "99ccb21578d1fec6";

struct SyllableEntry {
  std::string_view syllable;
  std::uint8_t initialId;
  std::uint8_t finalId;
};

struct ShuangpinEncoding {
  char key0;
  char key1;
  KeyRole role0;
  KeyRole role1;
  std::uint8_t altCount;
  std::array<std::array<char, 2>, 2> alternates;
};

extern const std::array<std::string_view, kInitialCount> kInitials23;
extern const std::array<std::string_view, kFinalCount> kFinals34;
extern const std::array<SyllableEntry, kSyllableCount> kSyllables;
extern const std::array<std::array<ShuangpinEncoding, kSyllableCount>, kShuangpinSchemeCount> kShuangpinEncodings;

std::optional<std::size_t> shuangpinSchemeIndex(SchemeId scheme) noexcept;
std::optional<std::uint16_t> lookupSyllableId(std::string_view syllable) noexcept;
const SyllableEntry* lookupSyllable(std::string_view syllable) noexcept;
const ShuangpinEncoding* encodeShuangpin(SchemeId scheme, std::string_view syllable) noexcept;
const ShuangpinEncoding* encodeShuangpinById(SchemeId scheme, std::uint16_t syllableId) noexcept;

bool schemeUsesSemicolon(SchemeId scheme) noexcept;
char schemeInitialKey(SchemeId scheme, std::uint8_t initialId) noexcept;
char schemeInitialKey(SchemeId scheme, std::string_view initial) noexcept;
char schemeFinalKey(SchemeId scheme, std::uint8_t finalId) noexcept;
char schemeFinalKey(SchemeId scheme, std::string_view finalStr) noexcept;
std::span<const std::uint8_t> keyToFinals(SchemeId scheme, char key) noexcept;
std::span<const std::uint8_t> keyToInitials(SchemeId scheme, char key) noexcept;

}  // namespace weakkey::v3
