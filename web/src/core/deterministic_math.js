// AUTO-GENERATED from spec/math-v3.json via scripts/generate-math-tables.mjs -- DO NOT EDIT DIRECTLY
export const MATH_SPEC_VERSION = "3.0.0";
export const MATH_SPEC_HASH = "0cdf0a7f547c70f0";
export const DECAY_HALF_LIFE_KEYSTROKES = 1600;
export const DECAY_BITS_COUNT = 11;
export const LATENCY_MIN_MS = 20;
export const LATENCY_MAX_MS = 2000;
export const EXP_MIN_BOUND = -20;
export const EXP_MAX_BOUND = 20;
export const LCG_MULTIPLIER = 1664525;
export const LCG_INCREMENT = 1013904223;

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

export const LOG_MIN_BOUND = _f64([0x3bf00000, 0x00000000]);
export const LOG_MAX_BOUND = _f64([0x43f00000, 0x00000000]);

const _LN2_HI = _f64([0x3fe62e42, 0xfee00000]);
const _LN2_LO = _f64([0x3dea39ef, 0x35793c76]);
const _INV_LN2 = _f64([0x3ff71547, 0x652b82fe]);
const _SQRT2 = _f64([0x3ff6a09e, 0x667f3bcd]);
const _INV_2POW32 = _f64([0x3df00000, 0x00000000]);

export const DECAY_BITS_11 = Object.freeze([[0x3feffc73, 0xacc5c388],[0x3feff8e7, 0xbe427b11],[0x3feff1d1, 0x0f341c2f],[0x3fefe3a8, 0x67bfc623],[0x3fefc769, 0xe9b9c35e],[0x3fef8f37, 0xe3816d72],[0x3fef1ffd, 0x44adb52d],[0x3fee461a, 0xaf9a2624],[0x3feca40b, 0x9e178b09],[0x3fe9a25d, 0x4bc1dc5e],[0x3fe488e9, 0x980df434]].map(_f64));
const _LOG_C = [[0x3fd55555, 0x55555555],[0x3fc99999, 0x9999999a],[0x3fc24924, 0x92492492],[0x3fbc71c7, 0x1c71c71c],[0x3fb745d1, 0x745d1746],[0x3fb3b13b, 0x13b13b14],[0x3fb11111, 0x11111111],[0x3fae1e1e, 0x1e1e1e1e],[0x3faaf286, 0xbca1af28],[0x3fa86186, 0x18618618]].map(_f64);
const _EXP_C = [[0x3fe00000, 0x00000000],[0x3fc55555, 0x55555555],[0x3fa55555, 0x55555555],[0x3f811111, 0x11111111],[0x3f56c16c, 0x16c16c17],[0x3f2a01a0, 0x1a01a01a],[0x3efa01a0, 0x1a01a01a],[0x3ec71de3, 0xa556c734],[0x3e927e4f, 0xb7789f5c],[0x3e5ae645, 0x67f544e4],[0x3e21eed8, 0xeff8d898],[0x3de61246, 0x13a86d09],[0x3da93974, 0xa8c07c9d]].map(_f64);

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
  if (q > 1074) return 0;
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
