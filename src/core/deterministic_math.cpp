// AUTO-GENERATED from spec/math-v3.json via scripts/generate-math-tables.mjs -- DO NOT EDIT DIRECTLY
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
#pragma STDC FP_CONTRACT OFF

#include "deterministic_math.hpp"

namespace weakkey::v3 {
namespace {

double pow2Exact(int k) noexcept {
  if (k < -1074) return 0.0;
  if (k >= -1022) {
    const auto biased = static_cast<std::uint64_t>(k + 1023);
    return doubleFromBits(biased << 52);
  }
  const auto shift = static_cast<unsigned>(1074 + k);
  return doubleFromBits(std::uint64_t{1} << shift);
}

struct ExpReduced {
  int k;
  double expm1R;
};

ExpReduced evalExpReduced(double x) noexcept {
  const double kLn2Hi = doubleFromBits(0x3fe62e42fee00000ULL);
  const double kLn2Lo = doubleFromBits(0x3dea39ef35793c76ULL);
  const double kInvLn2 = doubleFromBits(0x3ff71547652b82feULL);
  const std::array<double, 13> c = {{
  doubleFromBits(0x3fe0000000000000ULL),
  doubleFromBits(0x3fc5555555555555ULL),
  doubleFromBits(0x3fa5555555555555ULL),
  doubleFromBits(0x3f81111111111111ULL),
  doubleFromBits(0x3f56c16c16c16c17ULL),
  doubleFromBits(0x3f2a01a01a01a01aULL),
  doubleFromBits(0x3efa01a01a01a01aULL),
  doubleFromBits(0x3ec71de3a556c734ULL),
  doubleFromBits(0x3e927e4fb7789f5cULL),
  doubleFromBits(0x3e5ae64567f544e4ULL),
  doubleFromBits(0x3e21eed8eff8d898ULL),
  doubleFromBits(0x3de6124613a86d09ULL),
  doubleFromBits(0x3da93974a8c07c9dULL)
  }};

  if (!(x == x)) {
    x = 0.0;
  } else if (x < kExpMinBound) {
    x = kExpMinBound;
  } else if (x > kExpMaxBound) {
    x = kExpMaxBound;
  }

  const double scaled = x * kInvLn2;
  const int k = static_cast<int>(scaled >= 0.0 ? (scaled + 0.5) : (scaled - 0.5));
  const double kd = static_cast<double>(k);
  const double r = (x - (kd * kLn2Hi)) - (kd * kLn2Lo);

  double poly = c[12];
  poly = c[11] + (r * poly);
  poly = c[10] + (r * poly);
  poly = c[9] + (r * poly);
  poly = c[8] + (r * poly);
  poly = c[7] + (r * poly);
  poly = c[6] + (r * poly);
  poly = c[5] + (r * poly);
  poly = c[4] + (r * poly);
  poly = c[3] + (r * poly);
  poly = c[2] + (r * poly);
  poly = c[1] + (r * poly);
  poly = c[0] + (r * poly);

  const double q = (r * r) * poly;
  const double expm1R = r + q;
  return {k, expm1R};
}

}  // namespace

double decayByKeystrokes(std::int64_t age) noexcept {
  if (age <= 0) return 1.0;
  const std::int64_t q = age / kDecayHalfLifeKeystrokes;
  if (q > kMaxDecayShiftExponent) return 0.0;
  const int r = static_cast<int>(age % kDecayHalfLifeKeystrokes);

  const std::array<double, kDecayBitsCount> bits = {{
  doubleFromBits(0x3feffc73acc5c388ULL),
  doubleFromBits(0x3feff8e7be427b11ULL),
  doubleFromBits(0x3feff1d10f341c2fULL),
  doubleFromBits(0x3fefe3a867bfc623ULL),
  doubleFromBits(0x3fefc769e9b9c35eULL),
  doubleFromBits(0x3fef8f37e3816d72ULL),
  doubleFromBits(0x3fef1ffd44adb52dULL),
  doubleFromBits(0x3fee461aaf9a2624ULL),
  doubleFromBits(0x3feca40b9e178b09ULL),
  doubleFromBits(0x3fe9a25d4bc1dc5eULL),
  doubleFromBits(0x3fe488e9980df434ULL)
  }};

  double d = 1.0;
  for (int j = 0; j < 11; ++j) {
    if (((r >> j) & 1) != 0) {
      d = d * bits[static_cast<std::size_t>(j)];
    }
  }
  return normalizeZero(d * pow2Exact(-static_cast<int>(q)));
}

double logBounded(double x) noexcept {
  const double kLogMin = doubleFromBits(kLogMinBoundHex);
  const double kLogMax = doubleFromBits(kLogMaxBoundHex);
  const double kSqrt2 = doubleFromBits(0x3ff6a09e667f3bcdULL);
  const double kLn2Hi = doubleFromBits(0x3fe62e42fee00000ULL);
  const double kLn2Lo = doubleFromBits(0x3dea39ef35793c76ULL);
  const std::array<double, 10> c = {{
  doubleFromBits(0x3fd5555555555555ULL),
  doubleFromBits(0x3fc999999999999aULL),
  doubleFromBits(0x3fc2492492492492ULL),
  doubleFromBits(0x3fbc71c71c71c71cULL),
  doubleFromBits(0x3fb745d1745d1746ULL),
  doubleFromBits(0x3fb3b13b13b13b14ULL),
  doubleFromBits(0x3fb1111111111111ULL),
  doubleFromBits(0x3fae1e1e1e1e1e1eULL),
  doubleFromBits(0x3faaf286bca1af28ULL),
  doubleFromBits(0x3fa8618618618618ULL)
  }};

  if (!(x >= kLogMin)) {
    x = kLogMin;
  } else if (x > kLogMax) {
    x = kLogMax;
  }

  const std::uint64_t bits = doubleToBits(x);
  int k = static_cast<int>((bits >> 52) & 0x7FFu) - 1023;
  double m = doubleFromBits((bits & 0x000FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL);
  if (m >= kSqrt2) {
    m = m * 0.5;
    k = k + 1;
  }

  const double s = (m - 1.0) / (m + 1.0);
  const double z = s * s;
  double p = c[9];
  p = c[8] + (z * p);
  p = c[7] + (z * p);
  p = c[6] + (z * p);
  p = c[5] + (z * p);
  p = c[4] + (z * p);
  p = c[3] + (z * p);
  p = c[2] + (z * p);
  p = c[1] + (z * p);
  p = c[0] + (z * p);

  const double zp = z * p;
  const double s2 = 2.0 * s;
  const double logM = s2 + (s2 * zp);
  const double kd = static_cast<double>(k);
  return normalizeZero((kd * kLn2Hi) + ((kd * kLn2Lo) + logM));
}

double logLatency(double ms) noexcept {
  if (!(ms >= kLatencyMinMs)) {
    ms = kLatencyMinMs;
  } else if (ms > kLatencyMaxMs) {
    ms = kLatencyMaxMs;
  }
  return logBounded(ms);
}

double expBounded(double x) noexcept {
  const ExpReduced red = evalExpReduced(x);
  const double expR = 1.0 + red.expm1R;
  return normalizeZero(expR * pow2Exact(red.k));
}

double expm1Bounded(double x) noexcept {
  const ExpReduced red = evalExpReduced(x);
  if (red.k == 0) {
    return normalizeZero(red.expm1R);
  }
  const double p2 = pow2Exact(red.k);
  if (red.k > 0) {
    return normalizeZero((p2 - 1.0) + (p2 * red.expm1R));
  }
  const double expR = 1.0 + red.expm1R;
  return normalizeZero((expR * p2) - 1.0);
}

double Lcg32::nextFloat() noexcept {
  const double kInv2Pow32 = doubleFromBits(0x3df0000000000000ULL);
  return static_cast<double>(nextUint32()) * kInv2Pow32;
}

int Lcg32::nextInt(int bound) noexcept {
  if (bound <= 0) return 0;
  return static_cast<int>(nextFloat() * static_cast<double>(bound));
}

}  // namespace weakkey::v3
