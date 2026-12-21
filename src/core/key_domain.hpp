#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "canonical_v3.hpp"

namespace weakkey::v3 {

using KeyId = std::uint16_t;
// Key IDs use ASCII scalars, independently of the dense domain index.
constexpr std::optional<KeyId> codeKeyId(char32_t c) noexcept {
  if (c == U'\n' || (c >= 32 && c <= 126)) return static_cast<KeyId>(c);
  return std::nullopt;
}

inline constexpr int kAscii26Size = 26;
inline constexpr int kShuangpin27Size = 27;
inline constexpr int kSemicolonIndex = 26;
inline constexpr int kInvalidKeyIndex = -1;

inline constexpr std::uint32_t kStablePairShift = 12u;
inline constexpr std::uint32_t kStablePairMask = 0xFFFu;
inline constexpr std::uint32_t kUnitKindShift = 24u;
inline constexpr std::uint32_t kUnitValueMask = 0x00FFFFFFu;

enum class UnitKind : std::uint8_t {
  Key = 0,
  Bigram = 1,
  Initial = 2,
  Final = 3,
  Syllable = 4,
  KeySlot = 5,
  SpPair = 6,
  CrossChar = 7
};

constexpr std::uint32_t packStablePairId(std::uint32_t keyA, std::uint32_t keyB) noexcept {
  return ((keyA & kStablePairMask) << kStablePairShift) | (keyB & kStablePairMask);
}

constexpr std::uint32_t packStablePairId(char32_t keyA, char32_t keyB) noexcept {
  return packStablePairId(static_cast<std::uint32_t>(keyA), static_cast<std::uint32_t>(keyB));
}

constexpr std::uint32_t packStablePairId(char keyA, char keyB) noexcept {
  return packStablePairId(static_cast<std::uint32_t>(static_cast<unsigned char>(keyA)),
                          static_cast<std::uint32_t>(static_cast<unsigned char>(keyB)));
}

constexpr std::pair<std::uint32_t, std::uint32_t> unpackStablePairId(
    std::uint32_t stablePairId) noexcept {
  return {(stablePairId >> kStablePairShift) & kStablePairMask, stablePairId & kStablePairMask};
}

constexpr std::uint32_t packUnitId(UnitKind kind, std::uint32_t value) noexcept {
  return (static_cast<std::uint32_t>(kind) << kUnitKindShift) | (value & kUnitValueMask);
}

constexpr UnitKind unpackUnitKind(std::uint32_t unitId) noexcept {
  return static_cast<UnitKind>((unitId >> kUnitKindShift) & 0xFFu);
}

constexpr std::uint32_t unpackUnitValue(std::uint32_t unitId) noexcept {
  return unitId & kUnitValueMask;
}

class KeyDomain {
 public:
  static constexpr KeyDomain ascii26() noexcept { return KeyDomain(false); }
  static constexpr KeyDomain shuangpin27() noexcept { return KeyDomain(true); }

  static constexpr KeyDomain codeAscii95() noexcept { return KeyDomain(true,true); }
  static KeyDomain forScope(Track track, SchemeId schemeId) noexcept;
  static KeyDomain forScope(std::string_view track, std::string_view schemeId) noexcept;

  constexpr int size() const noexcept {
    return code_ ? 96 : includesSemicolon_ ? kShuangpin27Size : kAscii26Size;
  }

  constexpr int pairCount() const noexcept {
    const int n = size();
    return n * n;
  }

  constexpr bool includesSemicolon() const noexcept { return includesSemicolon_; }

  constexpr int indexOf(char32_t scalar) const noexcept {
    if (code_) return scalar==U'\n'?95:scalar>=32 && scalar<=126?static_cast<int>(scalar)-32:-1;
    if (scalar >= U'a' && scalar <= U'z') {
      return static_cast<int>(scalar - U'a');
    }
    if (includesSemicolon_ && scalar == U';') {
      return kSemicolonIndex;
    }
    return kInvalidKeyIndex;
  }

  constexpr int indexOf(char ch) const noexcept {
    return indexOf(static_cast<char32_t>(static_cast<unsigned char>(ch)));
  }

  constexpr bool contains(char32_t scalar) const noexcept {
    return indexOf(scalar) >= 0;
  }

  constexpr bool contains(char ch) const noexcept {
    return indexOf(ch) >= 0;
  }

  constexpr bool isTrackableKey(char32_t scalar) const noexcept {
    return contains(scalar);
  }

  constexpr bool isTrackableKey(char ch) const noexcept {
    return contains(ch);
  }

  constexpr char32_t scalarAt(int index) const noexcept {
    if (code_) return index==95?U'\n':index>=0 && index<95?static_cast<char32_t>(32+index):0;
    if (index >= 0 && index < kAscii26Size) {
      return U'a' + static_cast<char32_t>(index);
    }
    if (includesSemicolon_ && index == kSemicolonIndex) {
      return U';';
    }
    return U'\0';
  }

  constexpr int pairIndexFromIndices(int firstIdx, int secondIdx) const noexcept {
    const int n = size();
    if (firstIdx < 0 || firstIdx >= n || secondIdx < 0 || secondIdx >= n) {
      return kInvalidKeyIndex;
    }
    return firstIdx * n + secondIdx;
  }

  constexpr int pairIndex(char32_t first, char32_t second) const noexcept {
    const int i = indexOf(first);
    const int j = indexOf(second);
    if (i < 0 || j < 0) return kInvalidKeyIndex;
    return i * size() + j;
  }

  constexpr int pairIndex(char first, char second) const noexcept {
    return pairIndex(static_cast<char32_t>(static_cast<unsigned char>(first)),
                     static_cast<char32_t>(static_cast<unsigned char>(second)));
  }

  constexpr std::optional<std::pair<int, int>> decodePairIndices(int pairIdx) const noexcept {
    const int n = size();
    if (pairIdx < 0 || pairIdx >= n * n) return std::nullopt;
    return std::pair<int, int>{pairIdx / n, pairIdx % n};
  }

  constexpr std::optional<std::pair<char32_t, char32_t>> decodePair(int pairIdx) const noexcept {
    const auto indices = decodePairIndices(pairIdx);
    if (!indices.has_value()) return std::nullopt;
    return std::pair<char32_t, char32_t>{scalarAt(indices->first), scalarAt(indices->second)};
  }

  constexpr bool operator==(const KeyDomain&) const noexcept = default;

 private:
  explicit constexpr KeyDomain(bool includesSemicolon,bool code=false) noexcept
      : includesSemicolon_(includesSemicolon), code_(code) {}
  bool includesSemicolon_ = false, code_ = false;

};

constexpr bool isTrackableKey(const KeyDomain& domain, char32_t scalar) noexcept {
  return domain.isTrackableKey(scalar);
}

constexpr bool isTrackableKey(const KeyDomain& domain, char ch) noexcept {
  return domain.isTrackableKey(ch);
}

bool isTrackableKey(Track track, SchemeId schemeId, char32_t scalar) noexcept;
bool isTrackableKey(Track track, SchemeId schemeId, char ch) noexcept;

}  // namespace weakkey::v3
