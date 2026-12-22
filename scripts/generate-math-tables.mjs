#!/usr/bin/env node
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const SPEC_PATH = path.join(ROOT, 'spec', 'math-v3.json');
const CPP_HPP_OUT = path.join(ROOT, 'src', 'core', 'deterministic_math.hpp');
const CPP_CPP_OUT = path.join(ROOT, 'src', 'core', 'deterministic_math.cpp');
const JS_OUT = path.join(ROOT, 'web', 'src', 'core', 'deterministic_math.js');
const MAX_JS_BYTES = 7000;

const FRAC_BITS = 300n;
const SCALE = 1n << FRAC_BITS;

function roundToF64Bits(val) {
  if (val === 0n) return 0n;
  const neg = val < 0n;
  const abs = neg ? -val : val;
  const bl = BigInt(abs.toString(2).length);
  let exp = (bl - 1n) - FRAC_BITS;
  const shift = (bl - 1n) - 52n;
  let q;
  if (shift > 0n) {
    q = abs >> shift;
    const rem = abs & ((1n << shift) - 1n);
    const half = 1n << (shift - 1n);
    if (rem > half || (rem === half && (q & 1n) === 1n)) q += 1n;
    if (q === (1n << 53n)) {
      q >>= 1n;
      exp += 1n;
    }
  } else {
    q = abs << (-shift);
  }
  return ((neg ? 1n : 0n) << 63n) | ((exp + 1023n) << 52n) | (q & ((1n << 52n) - 1n));
}

function hex64(bits) {
  return '0x' + bits.toString(16).padStart(16, '0');
}

function f64BitsToBigIntScaled(bits) {
  const exp = Number((bits >> 52n) & 0x7ffn) - 1023;
  const mant = (1n << 52n) | (bits & ((1n << 52n) - 1n));
  const shift = BigInt(exp - 52) + FRAC_BITS;
  return shift >= 0n ? (mant << shift) : (mant >> (-shift));
}

function isqrtBigInt(n) {
  let x = 1n << BigInt((n.toString(2).length + 1) >> 1);
  while (true) {
    const y = (x + n / x) >> 1n;
    if (y >= x) return x;
    x = y;
  }
}

function computeReferenceTables(halfLife) {
  let ln2 = 0n;
  let pow3 = 3n;
  for (let k = 0; k < 120; k++) {
    const term = (2n * SCALE) / (BigInt(2 * k + 1) * pow3);
    if (term === 0n) break;
    ln2 += term;
    pow3 *= 9n;
  }

  const ln2FullBits = roundToF64Bits(ln2);
  const ln2HiBits = ln2FullBits & ~0x1fffffn;
  const ln2LoBits = roundToF64Bits(ln2 - f64BitsToBigIntScaled(ln2HiBits));
  const invLn2Bits = roundToF64Bits((SCALE * SCALE) / ln2);
  const sqrt2Bits = roundToF64Bits(isqrtBigInt(2n << (2n * FRAC_BITS)));

  const expNeg = (xScaled) => {
    let sum = SCALE;
    let term = SCALE;
    for (let n = 1; n <= 90; n++) {
      term = (term * xScaled) / (SCALE * BigInt(n));
      if (term === 0n) break;
      sum = n % 2 === 1 ? (sum - term) : (sum + term);
    }
    return sum;
  };

  const decayBits11 = [];
  for (let j = 0; j < 11; j++) {
    const x = (ln2 << BigInt(j)) / BigInt(halfLife);
    decayBits11.push(hex64(roundToF64Bits(expNeg(x))));
  }

  const logOddCoeffs = [];
  for (let k = 1; k <= 10; k++) {
    logOddCoeffs.push(hex64(roundToF64Bits(SCALE / BigInt(2 * k + 1))));
  }

  const expTaylorCoeffs = [];
  let fact = 1n;
  for (let k = 2; k <= 14; k++) {
    fact *= BigInt(k);
    expTaylorCoeffs.push(hex64(roundToF64Bits(SCALE / fact)));
  }

  return {
    decayBits11,
    constantsHex: {
      ln2Hi: hex64(ln2HiBits),
      ln2Lo: hex64(ln2LoBits),
      invLn2: hex64(invLn2Bits),
      sqrt2: hex64(sqrt2Bits),
      logMinBound: hex64(BigInt(1023 - 64) << 52n),
      logMaxBound: hex64(BigInt(1023 + 64) << 52n),
      inv2Pow32: hex64(BigInt(1023 - 32) << 52n),
    },
    logOddCoeffs,
    expTaylorCoeffs,
  };
}

function assertHex64(value, label) {
  if (typeof value !== 'string' || !/^0x[0-9a-f]{16}$/.test(value)) {
    throw new Error(`Invalid 64-bit hex literal for ${label}: ${JSON.stringify(value)}`);
  }
}

function validateSpec(spec) {
  if (spec.decay?.halfLifeKeystrokes !== 1600) {
    throw new Error(`Expected halfLifeKeystrokes === 1600, got ${spec.decay?.halfLifeKeystrokes}`);
  }
  if (spec.decay?.maxShiftExponent !== 1074) {
    throw new Error(`Expected maxShiftExponent === 1074, got ${spec.decay?.maxShiftExponent}`);
  }
  if (!Array.isArray(spec.decay?.bits11Hex) || spec.decay.bits11Hex.length !== 11) {
    throw new Error('Expected 11 decayBits11Hex entries');
  }
  if (!Array.isArray(spec.logOddCoeffsHex) || spec.logOddCoeffsHex.length !== 10) {
    throw new Error('Expected 10 logOddCoeffsHex entries');
  }
  if (!Array.isArray(spec.expTaylorCoeffsHex) || spec.expTaylorCoeffsHex.length !== 13) {
    throw new Error('Expected 13 expTaylorCoeffsHex entries');
  }
  if (spec.bounds?.latencyMinMs !== 20 || spec.bounds?.latencyMaxMs !== 2000) {
    throw new Error('Latency bounds must be [20, 2000]');
  }
  if (spec.bounds?.expMin !== -20 || spec.bounds?.expMax !== 20) {
    throw new Error('Exp bounds must be [-20, 20]');
  }
  if (spec.lcg32?.multiplier !== 1664525 || spec.lcg32?.increment !== 1013904223) {
    throw new Error('LCG32 constants mismatch');
  }

  const ref = computeReferenceTables(spec.decay.halfLifeKeystrokes);

  for (let j = 0; j < 11; j++) {
    assertHex64(spec.decay.bits11Hex[j], `decay.bits11Hex[${j}]`);
    if (spec.decay.bits11Hex[j] !== ref.decayBits11[j]) {
      throw new Error(`decay.bits11Hex[${j}] mismatch: spec=${spec.decay.bits11Hex[j]} ref=${ref.decayBits11[j]}`);
    }
  }
  for (const [k, expected] of Object.entries(ref.constantsHex)) {
    assertHex64(spec.constantsHex?.[k], `constantsHex.${k}`);
    if (spec.constantsHex[k] !== expected) {
      throw new Error(`constantsHex.${k} mismatch: spec=${spec.constantsHex[k]} ref=${expected}`);
    }
  }
  for (let i = 0; i < ref.logOddCoeffs.length; i++) {
    assertHex64(spec.logOddCoeffsHex[i], `logOddCoeffsHex[${i}]`);
    if (spec.logOddCoeffsHex[i] !== ref.logOddCoeffs[i]) {
      throw new Error(`logOddCoeffsHex[${i}] mismatch: spec=${spec.logOddCoeffsHex[i]} ref=${ref.logOddCoeffs[i]}`);
    }
  }
  for (let i = 0; i < ref.expTaylorCoeffs.length; i++) {
    assertHex64(spec.expTaylorCoeffsHex[i], `expTaylorCoeffsHex[${i}]`);
    if (spec.expTaylorCoeffsHex[i] !== ref.expTaylorCoeffs[i]) {
      throw new Error(`expTaylorCoeffsHex[${i}] mismatch: spec=${spec.expTaylorCoeffsHex[i]} ref=${ref.expTaylorCoeffs[i]}`);
    }
  }
}

function splitHiLo(hexStr) {
  const hi = '0x' + hexStr.slice(2, 10);
  const lo = '0x' + hexStr.slice(10, 18);
  return `[${hi}, ${lo}]`;
}

function generateCppHpp(spec, hash) {
  return `#pragma once
// AUTO-GENERATED from spec/math-v3.json via scripts/generate-math-tables.mjs -- DO NOT EDIT DIRECTLY

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace weakkey::v3 {

inline constexpr std::string_view kMathSpecVersion = "${spec.version}";
inline constexpr std::string_view kMathSpecHash = "${hash}";

inline constexpr std::int64_t kDecayHalfLifeKeystrokes = ${spec.decay.halfLifeKeystrokes};
inline constexpr std::size_t kDecayBitsCount = 11;
inline constexpr int kMaxDecayShiftExponent = ${spec.decay.maxShiftExponent};

inline constexpr double kLatencyMinMs = ${spec.bounds.latencyMinMs.toFixed(1)};
inline constexpr double kLatencyMaxMs = ${spec.bounds.latencyMaxMs.toFixed(1)};
inline constexpr double kExpMinBound = ${spec.bounds.expMin.toFixed(1)};
inline constexpr double kExpMaxBound = ${spec.bounds.expMax.toFixed(1)};

inline constexpr std::uint64_t kLogMinBoundHex = ${spec.constantsHex.logMinBound}ULL;
inline constexpr std::uint64_t kLogMaxBoundHex = ${spec.constantsHex.logMaxBound}ULL;

inline constexpr std::uint32_t kLcgMultiplier = ${spec.lcg32.multiplier}u;
inline constexpr std::uint32_t kLcgIncrement = ${spec.lcg32.increment}u;

inline constexpr std::array<std::uint64_t, kDecayBitsCount> kDecayBits11Hex = {{
${spec.decay.bits11Hex.map((h) => `  ${h}ULL`).join(',\n')}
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
`;
}

function generateCppCpp(spec) {
  const decayInit = spec.decay.bits11Hex.map((h) => `  doubleFromBits(${h}ULL)`).join(',\n');
  const logInit = spec.logOddCoeffsHex.map((h) => `  doubleFromBits(${h}ULL)`).join(',\n');
  const expInit = spec.expTaylorCoeffsHex.map((h) => `  doubleFromBits(${h}ULL)`).join(',\n');

  return `// AUTO-GENERATED from spec/math-v3.json via scripts/generate-math-tables.mjs -- DO NOT EDIT DIRECTLY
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
  const double kLn2Hi = doubleFromBits(${spec.constantsHex.ln2Hi}ULL);
  const double kLn2Lo = doubleFromBits(${spec.constantsHex.ln2Lo}ULL);
  const double kInvLn2 = doubleFromBits(${spec.constantsHex.invLn2}ULL);
  const std::array<double, 13> c = {{
${expInit}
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
${decayInit}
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
  const double kSqrt2 = doubleFromBits(${spec.constantsHex.sqrt2}ULL);
  const double kLn2Hi = doubleFromBits(${spec.constantsHex.ln2Hi}ULL);
  const double kLn2Lo = doubleFromBits(${spec.constantsHex.ln2Lo}ULL);
  const std::array<double, 10> c = {{
${logInit}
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
  const double kInv2Pow32 = doubleFromBits(${spec.constantsHex.inv2Pow32}ULL);
  return static_cast<double>(nextUint32()) * kInv2Pow32;
}

int Lcg32::nextInt(int bound) noexcept {
  if (bound <= 0) return 0;
  return static_cast<int>(nextFloat() * static_cast<double>(bound));
}

}  // namespace weakkey::v3
`;
}

function generateJs(spec, hash) {
  const decayPairs = spec.decay.bits11Hex.map(splitHiLo).join(',');
  const logPairs = spec.logOddCoeffsHex.map(splitHiLo).join(',');
  const expPairs = spec.expTaylorCoeffsHex.map(splitHiLo).join(',');

  return `// AUTO-GENERATED from spec/math-v3.json via scripts/generate-math-tables.mjs -- DO NOT EDIT DIRECTLY
export const MATH_SPEC_VERSION = ${JSON.stringify(spec.version)};
export const MATH_SPEC_HASH = ${JSON.stringify(hash)};
export const DECAY_HALF_LIFE_KEYSTROKES = ${spec.decay.halfLifeKeystrokes};
export const DECAY_BITS_COUNT = 11;
export const LATENCY_MIN_MS = ${spec.bounds.latencyMinMs};
export const LATENCY_MAX_MS = ${spec.bounds.latencyMaxMs};
export const EXP_MIN_BOUND = ${spec.bounds.expMin};
export const EXP_MAX_BOUND = ${spec.bounds.expMax};
export const LCG_MULTIPLIER = ${spec.lcg32.multiplier};
export const LCG_INCREMENT = ${spec.lcg32.increment};

const _dv = new DataView(new ArrayBuffer(8));

export function doubleFromBits(hi, lo) {
  _dv.setUint32(4, hi >>> 0, true);
  _dv.setUint32(0, lo >>> 0, true);
  return _dv.getFloat64(0, true);
}

export function doubleToBitsHex(value) {
  _dv.setFloat64(0, value, true);
  const hi = _dv.getUint32(4, true).toString(16).padStart(8, '0');
  const lo = _dv.getUint32(0, true).toString(16).padStart(8, '0');
  return hi + lo;
}

export function normalizeZero(value) {
  return value === 0 ? 0 : value;
}

function _f64(pair) {
  return doubleFromBits(pair[0], pair[1]);
}

export const LOG_MIN_BOUND = _f64(${splitHiLo(spec.constantsHex.logMinBound)});
export const LOG_MAX_BOUND = _f64(${splitHiLo(spec.constantsHex.logMaxBound)});

const _LN2_HI = _f64(${splitHiLo(spec.constantsHex.ln2Hi)});
const _LN2_LO = _f64(${splitHiLo(spec.constantsHex.ln2Lo)});
const _INV_LN2 = _f64(${splitHiLo(spec.constantsHex.invLn2)});
const _SQRT2 = _f64(${splitHiLo(spec.constantsHex.sqrt2)});
const _INV_2POW32 = _f64(${splitHiLo(spec.constantsHex.inv2Pow32)});

export const DECAY_BITS_11 = Object.freeze([${decayPairs}].map(_f64));
const _LOG_C = [${logPairs}].map(_f64);
const _EXP_C = [${expPairs}].map(_f64);

function _pow2Exact(k) {
  if (k < -1074) return 0;
  if (k >= -1022) {
    _dv.setUint32(4, ((k + 1023) << 20) >>> 0, true);
    _dv.setUint32(0, 0, true);
  } else if (k >= -1042) {
    _dv.setUint32(4, (1 << (1042 + k)) >>> 0, true);
    _dv.setUint32(0, 0, true);
  } else {
    _dv.setUint32(4, 0, true);
    _dv.setUint32(0, (1 << (1074 + k)) >>> 0, true);
  }
  return _dv.getFloat64(0, true);
}

export function decayByKeystrokes(age) {
  if (!(age > 0)) return 1;
  const a = Math.trunc(age);
  if (a >= 1720000) return 0;
  const q = Math.floor(a / DECAY_HALF_LIFE_KEYSTROKES);
  if (q > ${spec.decay.maxShiftExponent}) return 0;
  const r = a - q * DECAY_HALF_LIFE_KEYSTROKES;
  let d = 1;
  for (let j = 0; j < 11; j++) {
    if (((r >> j) & 1) !== 0) {
      d = d * DECAY_BITS_11[j];
    }
  }
  return normalizeZero(d * _pow2Exact(-q));
}

export function logBounded(x) {
  if (!(x >= LOG_MIN_BOUND)) {
    x = LOG_MIN_BOUND;
  } else if (x > LOG_MAX_BOUND) {
    x = LOG_MAX_BOUND;
  }
  _dv.setFloat64(0, x, true);
  const hi = _dv.getUint32(4, true);
  const lo = _dv.getUint32(0, true);
  let k = ((hi >>> 20) & 0x7ff) - 1023;
  _dv.setUint32(4, ((hi & 0x000fffff) | 0x3ff00000) >>> 0, true);
  _dv.setUint32(0, lo, true);
  let m = _dv.getFloat64(0, true);
  if (m >= _SQRT2) {
    m = m * 0.5;
    k = k + 1;
  }
  const s = (m - 1) / (m + 1);
  const z = s * s;
  let p = _LOG_C[9];
  p = _LOG_C[8] + (z * p);
  p = _LOG_C[7] + (z * p);
  p = _LOG_C[6] + (z * p);
  p = _LOG_C[5] + (z * p);
  p = _LOG_C[4] + (z * p);
  p = _LOG_C[3] + (z * p);
  p = _LOG_C[2] + (z * p);
  p = _LOG_C[1] + (z * p);
  p = _LOG_C[0] + (z * p);
  const zp = z * p;
  const s2 = 2 * s;
  const logM = s2 + (s2 * zp);
  return normalizeZero((k * _LN2_HI) + ((k * _LN2_LO) + logM));
}

export function logLatency(ms) {
  if (!(ms >= LATENCY_MIN_MS)) {
    ms = LATENCY_MIN_MS;
  } else if (ms > LATENCY_MAX_MS) {
    ms = LATENCY_MAX_MS;
  }
  return logBounded(ms);
}

function _evalExpReduced(x) {
  if (!(x === x)) {
    x = 0;
  } else if (x < EXP_MIN_BOUND) {
    x = EXP_MIN_BOUND;
  } else if (x > EXP_MAX_BOUND) {
    x = EXP_MAX_BOUND;
  }
  const scaled = x * _INV_LN2;
  const k = (scaled >= 0 ? (scaled + 0.5) : (scaled - 0.5)) | 0;
  const r = (x - (k * _LN2_HI)) - (k * _LN2_LO);
  let poly = _EXP_C[12];
  poly = _EXP_C[11] + (r * poly);
  poly = _EXP_C[10] + (r * poly);
  poly = _EXP_C[9] + (r * poly);
  poly = _EXP_C[8] + (r * poly);
  poly = _EXP_C[7] + (r * poly);
  poly = _EXP_C[6] + (r * poly);
  poly = _EXP_C[5] + (r * poly);
  poly = _EXP_C[4] + (r * poly);
  poly = _EXP_C[3] + (r * poly);
  poly = _EXP_C[2] + (r * poly);
  poly = _EXP_C[1] + (r * poly);
  poly = _EXP_C[0] + (r * poly);
  const q = (r * r) * poly;
  return [k, r + q];
}

export function expBounded(x) {
  const red = _evalExpReduced(x);
  const expR = 1 + red[1];
  return normalizeZero(expR * _pow2Exact(red[0]));
}

export function expm1Bounded(x) {
  const red = _evalExpReduced(x);
  const k = red[0];
  const expm1R = red[1];
  if (k === 0) return normalizeZero(expm1R);
  const p2 = _pow2Exact(k);
  if (k > 0) return normalizeZero((p2 - 1) + (p2 * expm1R));
  const expR = 1 + expm1R;
  return normalizeZero((expR * p2) - 1);
}

// Neighbouring LCG seeds share their first draws. Avalanche the seed so that the
// probe, exploration and target streams of one round start independently.
export function mixSeed(seed, stream) {
  let h = (seed ^ Math.imul(stream, 0x9e3779b9)) >>> 0;
  h = Math.imul(h ^ (h >>> 16), 0x85ebca6b) >>> 0;
  h = Math.imul(h ^ (h >>> 13), 0xc2b2ae35) >>> 0;
  return (h ^ (h >>> 16)) >>> 0;
}

export class Lcg32 {
  constructor(seed = 0) {
    this._state = seed >>> 0;
  }

  get state() {
    return this._state;
  }

  nextUint32() {
    this._state = (Math.imul(this._state, LCG_MULTIPLIER) + LCG_INCREMENT) >>> 0;
    return this._state;
  }

  nextFloat() {
    return this.nextUint32() * _INV_2POW32;
  }

  nextInt(bound) {
    if (bound <= 0) return 0;
    return Math.floor(this.nextFloat() * bound);
  }

  shuffle(items) {
    for (let i = items.length; i > 1; i--) {
      const j = this.nextInt(i);
      const tmp = items[i - 1];
      items[i - 1] = items[j];
      items[j] = tmp;
    }
    return items;
  }
}
`;
}

function main() {
  const check = process.argv.includes('--check');
  const raw = fs.readFileSync(SPEC_PATH, 'utf8');
  const spec = JSON.parse(raw);
  validateSpec(spec);

  const hash = crypto.createHash('sha256').update(JSON.stringify(spec)).digest('hex').slice(0, 16);
  const hpp = generateCppHpp(spec, hash);
  const cpp = generateCppCpp(spec);
  const js = generateJs(spec, hash);

  const jsBytes = Buffer.byteLength(js, 'utf8');
  if (jsBytes > MAX_JS_BYTES) {
    throw new Error(`web/src/core/deterministic_math.js exceeded budget: ${jsBytes} > ${MAX_JS_BYTES} bytes`);
  }

  if (check) {
    const curHpp = fs.existsSync(CPP_HPP_OUT) ? fs.readFileSync(CPP_HPP_OUT, 'utf8') : '';
    const curCpp = fs.existsSync(CPP_CPP_OUT) ? fs.readFileSync(CPP_CPP_OUT, 'utf8') : '';
    const curJs = fs.existsSync(JS_OUT) ? fs.readFileSync(JS_OUT, 'utf8') : '';
    if (curHpp !== hpp || curCpp !== cpp || curJs !== js) {
      console.error('Deterministic math files out of sync! Run: node scripts/generate-math-tables.mjs');
      process.exit(1);
    }
    console.log(`Math v3 in sync (hash=${hash}, js=${jsBytes}/${MAX_JS_BYTES} B).`);
    return;
  }

  fs.mkdirSync(path.dirname(CPP_HPP_OUT), { recursive: true });
  fs.mkdirSync(path.dirname(JS_OUT), { recursive: true });
  fs.writeFileSync(CPP_HPP_OUT, hpp, 'utf8');
  fs.writeFileSync(CPP_CPP_OUT, cpp, 'utf8');
  fs.writeFileSync(JS_OUT, js, 'utf8');
  console.log(
    `Generated math v3 (hash=${hash}, js=${jsBytes}/${MAX_JS_BYTES} B) -> ` +
    'src/core/deterministic_math.{hpp,cpp} & web/src/core/deterministic_math.js'
  );
}

main();
