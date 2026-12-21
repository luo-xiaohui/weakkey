import { STATS_RANGES, normalizeLayout, normalizeMode } from '../core/constants.js';

export const SETTINGS_STORAGE_KEY = 'tt.settings.v1';

export const DEFAULT_SETTINGS = Object.freeze({
  track: 'en',
  schemeId: 'none',
  activeBankId: '',
  freqMode: 'general',
  rubyLayout: 'pinyin_top',
  hintMode: 'always',
  mode: 'letter',
  len: 40,
  targetAcc: 96,
  highlightFocus: true,
  kbMode: 'show', // 'show' | 'dim' | 'hide'
  heatMode: 'off', // 'off' | 'lat' | 'err'
  layout: 'qwerty',
  manualLetter: [],
  manualBigram: [],
  statsRange: 'all',
  statsMode: 'all',
  statsTab: 'overview',
  minBigramN: 10,
  basis: 'probe', // 'probe' | 'all'
  lookahead: true,
  paceOn: true,
  paceCaret: false,
  paceLock: null,
  theme: 'auto', // 'auto' | 'light' | 'dark'
  lang: 'system', // 'system' | 'en' | 'zh'
  focusFade: true,
  wrongCharHint: true,
  customKeepCase: true,
  customKeepPunct: true,
  customSaveHistory: false, // Legacy preference. Each result now requires explicit saving.
  backupTs: 0,
  coldRevealShown: false,
});

const RANGE_MIGRATION = {
  all: 'all',
  today: 'today',
  '7': 'last_7_days',
  '7d': 'last_7_days',
  last_7_days: 'last_7_days',
  '30': 'last_30_days',
  '30d': 'last_30_days',
  last_30_days: 'last_30_days',
  '10': 'last_10_sessions',
  last_10_sessions: 'last_10_sessions',
  '30s': 'last_30_sessions',
  last_30_sessions: 'last_30_sessions',
};

export function normalizeStatsRange(raw) {
  const mapped = RANGE_MIGRATION[String(raw || 'all')];
  return STATS_RANGES.includes(mapped) ? mapped : 'all';
}

export const V3_CHOICES = Object.freeze({
  track: ['en', 'zh-quanpin', 'zh-shuangpin'],
  schemeId: ['none', 'quanpin', 'xiaohe', 'ziranma', 'microsoft', 'sogou', 'abc'],
  freqMode: ['general', 'auto', 'bank_only'],
  rubyLayout: ['pinyin_top', 'hanzi_top'],
  hintMode: ['always', 'smart_fade', 'error_only'],
  statsTab: ['overview', 'trend', 'weakness', 'errors', 'records'],
});

export function migrateSettings(raw) {
  const src = raw && typeof raw === 'object' ? raw : {};
  const merged = { ...DEFAULT_SETTINGS, ...src };

  merged.customSaveHistory = false;
  merged.mode = normalizeMode(merged.mode);
  merged.len = Math.max(10, Math.min(200, Math.round(Number(merged.len) || 40)));
  merged.targetAcc = Math.max(90, Math.min(99, Math.round(Number(merged.targetAcc) || 96)));
  merged.layout = normalizeLayout(merged.layout);
  merged.statsRange = normalizeStatsRange(src.statsRange || src.range || 'all');

  if (!['show', 'dim', 'hide'].includes(merged.kbMode)) merged.kbMode = 'show';
  if (!['off', 'lat', 'err'].includes(merged.heatMode)) merged.heatMode = 'off';
  if (!['auto', 'light', 'dark'].includes(merged.theme)) merged.theme = 'auto';
  if (!['system', 'en', 'zh'].includes(merged.lang)) merged.lang = 'system';
  if (!['probe', 'all'].includes(merged.basis)) merged.basis = 'probe';
  if (!['all', 'letter', 'bigram', 'test', 'custom'].includes(merged.statsMode)) {
    merged.statsMode = 'all';
  }
  if (['letters', 'bigrams'].includes(src.statsTab ?? src.tab)) merged.statsTab = 'weakness';
  for (const [key, choices] of Object.entries(V3_CHOICES)) {
    if (!choices.includes(merged[key])) merged[key] = DEFAULT_SETTINGS[key];
  }
  if (typeof merged.activeBankId !== 'string') merged.activeBankId = '';

  // Migrate legacy manual format { letter: [...], bigram: [...] }
  if (src.manual && typeof src.manual === 'object') {
    if (Array.isArray(src.manual.letter) && !Array.isArray(src.manualLetter)) {
      merged.manualLetter = src.manual.letter.filter((x) => typeof x === 'string' && x.length === 1);
    }
    if (Array.isArray(src.manual.bigram) && !Array.isArray(src.manualBigram)) {
      merged.manualBigram = src.manual.bigram.filter((x) => typeof x === 'string' && x.length === 2);
    }
  }
  if (!Array.isArray(merged.manualLetter)) merged.manualLetter = [];
  if (!Array.isArray(merged.manualBigram)) merged.manualBigram = [];

  merged.paceCaret = Boolean(merged.paceCaret);
  merged.wrongCharHint = src.wrongCharHint === undefined ? true : Boolean(src.wrongCharHint);
  merged.paceLock =
    merged.paceLock != null && Number(merged.paceLock) > 0 ? Math.round(Number(merged.paceLock)) : null;
  merged.backupTs = Number(merged.backupTs) > 0 ? Number(merged.backupTs) : 0;

  return merged;
}

export function loadSettings() {
  try {
    if (typeof localStorage === 'undefined') return { ...DEFAULT_SETTINGS };
    const raw = localStorage.getItem(SETTINGS_STORAGE_KEY);
    if (!raw) return { ...DEFAULT_SETTINGS };
    return migrateSettings(JSON.parse(raw));
  } catch {
    return { ...DEFAULT_SETTINGS };
  }
}

export function saveSettings(settings) {
  try {
    if (typeof localStorage === 'undefined') return;
    localStorage.setItem(SETTINGS_STORAGE_KEY, JSON.stringify(settings));
  } catch {
    // Ignore quota/private mode errors
  }
}
