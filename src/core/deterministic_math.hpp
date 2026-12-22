#pragma once
// AUTO-GENERATED from spec/math-v3.json via scripts/generate-math-tables.mjs -- DO NOT EDIT DIRECTLY

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace weakkey::v3 {

inline constexpr std::string_view kMathSpecVersion = "3.0.0";
inline constexpr std::string_view kMathSpecHash = "0cdf0a7f547c70f0";

inline constexpr std::int64_t kDecayHalfLifeKeystrokes = 1600;
inline constexpr std::size_t kDecayBitsCount = 11;
inline constexpr int kMaxDecayShiftExponent = 1074;

inline constexpr double kLatencyMinMs = 20.0;
inline constexpr double kLatencyMaxMs = 2000.0;
inline constexpr double kExpMinBound = -20.0;
inline constexpr double kExpMaxBound = 20.0;

inline constexpr std::uint64_t kLogMinBoundHex = 0x3bf0000000000000ULL;
inline constexpr std::uint64_t kLogMaxBoundHex = 0x43f0000000000000ULL;

inline constexpr std::uint32_t kLcgMultiplier = 1664525u;
inline constexpr std::uint32_t kLcgIncrement = 1013904223u;

inline constexpr std::array<std::uint64_t, kDecayBitsCount> kDecayBits11Hex = {{
  0x3feffc73acc5c388ULL,
  0x3feff8e7be427b11ULL,
  0x3feff1d10f341c2fULL,
  0x3fefe3a867bfc623ULL,
  0x3fefc769e9b9c35eULL,
  0x3fef8f37e3816d72ULL,
  0x3fef1ffd44adb52dULL,
  0x3fee461aaf9a2624ULL,
  0x3feca40b9e178b09ULL,
  0x3fe9a25d4bc1dc5eULL,
  0x3fe488e9980df434ULL
}};

inline double doubleFromBits(std::uint64_t bits) noexcept {
  return std::bit_cast<double>(bits);
}

inline std::uint64_t doubleToBits(double value) noexcept {
  return std::bit_cast<std::uint64_t>(value);
}

inline double normalizeZero(double value) noexcept {
  return value == 0.0 ? 0.0 : value;
}

double decayByKeystrokes(std::int64_t age) noexcept;
double logBounded(double x) noexcept;
double logLatency(double ms) noexcept;
double expBounded(double x) noexcept;
double expm1Bounded(double x) noexcept;

// Neighbouring LCG seeds share their first draws. Avalanche the seed so that the
// probe, exploration and target streams of one round start independently.
constexpr std::uint32_t mixSeed(std::uint32_t seed, std::uint32_t stream) noexcept {
  std::uint32_t h = seed ^ (stream * 0x9e3779b9u);
  h = (h ^ (h >> 16)) * 0x85ebca6bu;
  h = (h ^ (h >> 13)) * 0xc2b2ae35u;
  return h ^ (h >> 16);
}

class Lcg32 {
 public:
  explicit constexpr Lcg32(std::uint32_t seed = 0u) noexcept : state_(seed) {}

  constexpr std::uint32_t state() const noexcept { return state_; }

  constexpr std::uint32_t nextUint32() noexcept {
    state_ = state_ * kLcgMultiplier + kLcgIncrement;
    return state_;
  }

  double nextFloat() noexcept;
  int nextInt(int bound) noexcept;

  template <typename RandomIt>
  void shuffleRange(RandomIt first, RandomIt last) noexcept {
    const auto count = static_cast<std::size_t>(last - first);
    for (std::size_t i = count; i > 1; --i) {
      const auto j = static_cast<std::size_t>(nextInt(static_cast<int>(i)));
      std::swap(first[static_cast<std::ptrdiff_t>(i - 1)], first[static_cast<std::ptrdiff_t>(j)]);
    }
  }

  template <typename T>
  void shuffle(std::span<T> items) noexcept {
    shuffleRange(items.begin(), items.end());
  }

  template <typename Container>
  void shuffle(Container& items) noexcept {
    shuffleRange(items.begin(), items.end());
  }

 private:
  std::uint32_t state_ = 0u;
};

}  // namespace weakkey::v3
