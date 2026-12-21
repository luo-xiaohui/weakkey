export const LATENCY_CAP_MS = 2000;
export const TEST_DURATION_MS = 60000;
export const COLD_SESSIONS = 3;
export const TARGET_SHARE = 0.7;
export const WORD_CAP = 2;
export const DRILL_WORD_COUNT = 20;
export const HALF_LIFE_SESSIONS = 8;
export const SMOOTHING_K = 10; // Legacy v2 summary metadata only.
export const LAT_SMOOTHING_K = 8;
export const ERR_SMOOTHING_K = 20;
// Bonferroni-scaled latency & error confidence multipliers (26 letters vs 676 bigrams).
export const LETTER_LAT_Z = 2.7;
export const BIGRAM_LAT_Z = 3.6;
export const ERR_Z = 2.0;
export const MIN_EXCESS_LOW_MS = 2;
export const MIN_EFFECTIVE_N = 4;
export const MIN_EXCESS_MS = 8;
export const thresholdMs = (medIn) => Math.max(MIN_EXCESS_MS, 0.04 * medIn);
export const DONE_GUARD_MS = 500;
export const MAX_MANUAL_FOCUS = 4;

export const MODES = Object.freeze(['letter', 'bigram', 'test', 'custom']);
export const ADAPTIVE_MODES = Object.freeze(['letter', 'bigram', 'test']);
export const LAYOUT_IDS = Object.freeze(['qwerty', 'colemak', 'colemak-dh', 'dvorak']);
export const BIGRAM_CATEGORIES = Object.freeze(['same', 'finger', 'hand', 'alt']);
export const CATEGORY_RATIO = Object.freeze({
  same: 0.86,
  finger: 1.36,
  hand: 1.12,
  alt: 0.92,
});

export const ERROR_KINDS = Object.freeze([
  'ahead',
  'repeat',
  'samefinger',
  'adjacent',
  'samehand',
  'crosshand',
  'other',
]);

export const STATS_RANGES = Object.freeze([
  'all',
  'today',
  'last_7_days',
  'last_30_days',
  'last_10_sessions',
  'last_30_sessions',
]);

export function isLowerLetter(ch) {
  if (!ch || ch.length !== 1) return false;
  const code = ch.charCodeAt(0);
  return code >= 97 && code <= 122;
}

export function accTenths(acc) {
  return Math.floor(acc * 1000 + 0.5);
}

export function isAccOk(acc, targetPercent) {
  return accTenths(acc) >= targetPercent * 10;
}

export function normalizeMode(raw) {
  if (raw === 'test') return 'test';
  if (raw === 'bigram' || raw === 'practice') return 'bigram';
  if (raw === 'custom') return 'custom';
  return 'letter';
}

export function normalizeLayout(raw) {
  if (raw === 'colemak' || raw === 'colemak-dh' || raw === 'dvorak') return raw;
  return 'qwerty';
}

export function isAdaptiveSession(session) {
  return Boolean(session) && session.mode !== 'custom';
}
