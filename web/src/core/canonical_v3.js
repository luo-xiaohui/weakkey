// AUTO-GENERATED from spec/canonical-v3.json via scripts/generate-canonical.mjs — DO NOT EDIT DIRECTLY

export const CANONICAL_VERSION = "3.0.0";
export const CANONICAL_SPEC_HASH = "ddb7af510ed597e0";

export const TRACKS = Object.freeze(["en","zh-quanpin","zh-shuangpin"]);
export const SCHEME_IDS = Object.freeze(["none","quanpin","xiaohe","ziranma","microsoft","sogou","abc"]);
export const SHUANGPIN_SCHEME_IDS = Object.freeze(["xiaohe","ziranma","microsoft","sogou","abc"]);
export const SOURCES = Object.freeze(["builtin","installed","sandbox","temporary","legacy"]);
export const FOCUS_STATES = Object.freeze(["active","pending_verify","done","review_due","relapsed"]);
export const FREQ_MODES = Object.freeze(["general","auto","bank_only"]);
export const LEXICON_KINDS = Object.freeze(["list","corpus"]);
export const RUBY_LAYOUTS = Object.freeze(["pinyin_top","hanzi_top"]);
export const HINT_MODES = Object.freeze(["always","smart_fade","error_only"]);
export const STATS_TABS = Object.freeze(["overview","trend","weakness","errors","records"]);
export const WEAKNESS_SUB_TABS = Object.freeze(["letters","bigrams","keys","initials_finals","syllables","key_slots","sp_pairs","cross_char"]);

export const VALID_TRACK_SCHEMES = Object.freeze({
  "en": Object.freeze(["none"]),
  "zh-quanpin": Object.freeze(["quanpin"]),
  "zh-shuangpin": Object.freeze(["xiaohe","ziranma","microsoft","sogou","abc"]),
});

export const DEFAULT_SCHEME_BY_TRACK = Object.freeze({
  "en": "none",
  "zh-quanpin": "quanpin",
  "zh-shuangpin": "xiaohe",
});

export const WEAKNESS_SUB_TABS_BY_TRACK = Object.freeze({
  "en": Object.freeze(["letters","bigrams"]),
  "zh-quanpin": Object.freeze(["keys","initials_finals","syllables"]),
  "zh-shuangpin": Object.freeze(["key_slots","sp_pairs","cross_char"]),
});

const _TRACK_SET = new Set(TRACKS);
export function isTrack(value) {
  return typeof value === 'string' && _TRACK_SET.has(value);
}
export function parseTrack(value) {
  return isTrack(value) ? value : null;
}

const _SCHEME_ID_SET = new Set(SCHEME_IDS);
export function isSchemeId(value) {
  return typeof value === 'string' && _SCHEME_ID_SET.has(value);
}
export function parseSchemeId(value) {
  return isSchemeId(value) ? value : null;
}

const _SHUANGPIN_SCHEME_ID_SET = new Set(SHUANGPIN_SCHEME_IDS);
export function isShuangpinSchemeId(value) {
  return typeof value === 'string' && _SHUANGPIN_SCHEME_ID_SET.has(value);
}
export function parseShuangpinSchemeId(value) {
  return isShuangpinSchemeId(value) ? value : null;
}

const _SOURCE_SET = new Set(SOURCES);
export function isSource(value) {
  return typeof value === 'string' && _SOURCE_SET.has(value);
}
export function parseSource(value) {
  return isSource(value) ? value : null;
}

const _FOCUS_STATE_SET = new Set(FOCUS_STATES);
export function isFocusState(value) {
  return typeof value === 'string' && _FOCUS_STATE_SET.has(value);
}
export function parseFocusState(value) {
  return isFocusState(value) ? value : null;
}

const _FREQ_MODE_SET = new Set(FREQ_MODES);
export function isFreqMode(value) {
  return typeof value === 'string' && _FREQ_MODE_SET.has(value);
}
export function parseFreqMode(value) {
  return isFreqMode(value) ? value : null;
}

const _LEXICON_KIND_SET = new Set(LEXICON_KINDS);
export function isLexiconKind(value) {
  return typeof value === 'string' && _LEXICON_KIND_SET.has(value);
}
export function parseLexiconKind(value) {
  return isLexiconKind(value) ? value : null;
}

const _RUBY_LAYOUT_SET = new Set(RUBY_LAYOUTS);
export function isRubyLayout(value) {
  return typeof value === 'string' && _RUBY_LAYOUT_SET.has(value);
}
export function parseRubyLayout(value) {
  return isRubyLayout(value) ? value : null;
}

const _HINT_MODE_SET = new Set(HINT_MODES);
export function isHintMode(value) {
  return typeof value === 'string' && _HINT_MODE_SET.has(value);
}
export function parseHintMode(value) {
  return isHintMode(value) ? value : null;
}

const _STATS_TAB_SET = new Set(STATS_TABS);
export function isStatsTab(value) {
  return typeof value === 'string' && _STATS_TAB_SET.has(value);
}
export function parseStatsTab(value) {
  return isStatsTab(value) ? value : null;
}

const _WEAKNESS_SUB_TAB_SET = new Set(WEAKNESS_SUB_TABS);
export function isWeaknessSubTab(value) {
  return typeof value === 'string' && _WEAKNESS_SUB_TAB_SET.has(value);
}
export function parseWeaknessSubTab(value) {
  return isWeaknessSubTab(value) ? value : null;
}

export function isValidTrackScheme(track, schemeId) {
  const allowed = VALID_TRACK_SCHEMES[track];
  return Boolean(allowed) && allowed.includes(schemeId);
}

export function defaultSchemeForTrack(track) {
  return DEFAULT_SCHEME_BY_TRACK[track] ?? null;
}

export function weaknessSubTabsForTrack(track) {
  return WEAKNESS_SUB_TABS_BY_TRACK[track] ?? Object.freeze([]);
}

export function isValidWeaknessSubTab(track, subTab) {
  const allowed = WEAKNESS_SUB_TABS_BY_TRACK[track];
  return Boolean(allowed) && allowed.includes(subTab);
}
