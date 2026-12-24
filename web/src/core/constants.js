export const LATENCY_CAP_MS = 2000;
export const TEST_DURATION_MS = 60000;
export const COLD_SESSIONS = 3;
// How hard automatic rounds push the focus. `target` and `probe` are shares of the round. `power` favours
// words where the focus is dense. A long word with one common letter hardly trains it.
// Letter groups are built key by key: `keys` is the chance that a key is a focus key, `boost` its weight
// among the likely next letters. `group` is the share of natural groups that must contain a focus key.
export const FOCUS_STRENGTHS = Object.freeze({
  standard: Object.freeze({ target: 0.7, probe: 0.2, power: 0, pairPower: 0, keys: 0.35, boost: 3, group: 0.7 }),
  strong: Object.freeze({ target: 0.8, probe: 0.1, power: 3, pairPower: 3, keys: 0.5, boost: 6, group: 0.85 }),
  max: Object.freeze({ target: 0.8, probe: 0.1, power: 5, pairPower: 7, keys: 0.65, boost: 12, group: 1 }),
});
// Progress is measured on random common words. Six of them give the 20 characters that takes.
export const MIN_RANDOM_WORDS = 6;
export const focusPlan = (strength) => FOCUS_STRENGTHS[strength] ?? FOCUS_STRENGTHS.standard;
// Repeated multiplication keeps C++ and JavaScript bit-identical.
export function focusGain(hits, length, power) {
  let gain = 1;
  if (hits > 0 && length > 0) for (let i = 0; i < power; i++) gain *= hits / length;
  return gain;
}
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

export const MODES = Object.freeze(['letter', 'bigram', 'affix', 'test', 'custom']);
// Letter groups train single keys, and affixes are an English exercise.
export const modesForTrack = (track) => (track === 'keys' ? ['letter', 'test']
  : !track || track === 'en' ? MODES : MODES.filter((m) => m !== 'affix'));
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
  if (raw === 'custom' || raw === 'affix') return raw;
  return 'letter';
}

export function normalizeLayout(raw) {
  if (raw === 'colemak' || raw === 'colemak-dh' || raw === 'dvorak') return raw;
  return 'qwerty';
}

export function isEnBaselineSession(s) {
  return (!s.track || s.track === 'en') && s.source !== 'sandbox';
}

export function isAdaptiveSession(session) {
  // Pasted text and repeated affixes say little about how someone types ordinary words.
  return Boolean(session) && session.mode !== 'custom' && session.mode !== 'affix' &&
    // A drill of an affix round repeats the same affixes.
    !(session.drill && /^(prefix|suffix|root):/.test(session.focus?.[0] ?? ''));
}

export const V3 = Object.freeze({sigma0:.35,latSeScale:1.075});

// Minimal UTF-8 support for offline script hosts without the Encoding API.
// The bundled word banks initialize their encoders at module load time.
if (typeof TextEncoder==='undefined') globalThis.TextEncoder=class {
  encode(text='') {
    const bytes=encodeURIComponent(text).replace(/%([0-9A-F]{2})/g,(_,hex)=>String.fromCharCode(parseInt(hex,16)));
    return Uint8Array.from(bytes,c=>c.charCodeAt(0));
  }
};
if (typeof TextDecoder==='undefined') globalThis.TextDecoder=class {
  decode(bytes) {
    return decodeURIComponent(Array.from(new Uint8Array(bytes),b=>'%'+b.toString(16).padStart(2,'0')).join(''));
  }
};
