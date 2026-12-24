import { validFocus } from '../core/adaptive_engine.js';
import { FOCUS_STRENGTHS, MODES, STATS_RANGES, modesForTrack, normalizeLayout, normalizeMode } from '../core/constants.js';

import {TRACKS,SCHEME_IDS,capabilities,isValidTrackScheme,defaultSchemeForTrack} from '../core/canonical_v3.js';

export const SETTINGS_STORAGE_KEY = 'tt.settings.v1';

// Both clients restore a lock between 15 and 200 WPM, the widest range their controls offer.
const validPaceLock = v => Number(v) >= 15 && Number(v) <= 200;
const DEFAULT_LEN = { en: 40, zh: 40, code: 120, keys: 30 };

export const DEFAULT_SETTINGS = Object.freeze({
  track: 'en',
  manualFocusByScope: {}, trackPrefs: {},
  schemeId: 'none',
  activeBankId: '', activeBankHash: '',
  freqMode: 'general',
  rubyLayout: 'pinyin_top',
  hintMode: 'always',
  mode: 'letter',
  len: 40,
  codeLenMigrated: true, // v3.0.0 used 40 characters for code, too short for a random line.
  targetAcc: 96,
  highlightFocus: true,
  focusStrength: 'strong', // See FOCUS_STRENGTHS.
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
  codeShiftGuide: true,
  codeSameHandWarn: true,
  codeAutoSkipIndent: false,
  spKeycapHint: true,
  backupDirty: false,
  backupTs: 0,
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
  track: TRACKS,
  schemeId: SCHEME_IDS,
  freqMode: ['general', 'auto', 'bank_only'],
  rubyLayout: ['pinyin_top', 'hanzi_top'],
  hintMode: ['always', 'smart_fade', 'error_only'],
  focusStrength: Object.keys(FOCUS_STRENGTHS),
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
  if (!['all', ...MODES].includes(merged.statsMode)) {
    merged.statsMode = 'all';
  }
  if (['letters', 'bigrams'].includes(src.statsTab ?? src.tab)) merged.statsTab = 'weakness';
  for (const [key, choices] of Object.entries(V3_CHOICES)) {
    if (!choices.includes(merged[key])) merged[key] = DEFAULT_SETTINGS[key];
  }
  if(typeof merged.activeBankHash!=='string'||!merged.activeBankId)merged.activeBankHash='';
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
    merged.paceLock != null && validPaceLock(merged.paceLock) ? Math.round(Number(merged.paceLock)) : null;
  merged.backupTs = Number(merged.backupTs) > 0 ? Number(merged.backupTs) : 0;

  if(!isValidTrackScheme(merged.track,merged.schemeId)) merged.schemeId=defaultSchemeForTrack(merged.track);
  merged.manualLetter=merged.manualLetter.filter(k=>validFocus('en','letter',k)).slice(0,4);
  merged.manualBigram=merged.manualBigram.filter(k=>validFocus('en','bigram',k)).slice(0,4);
  Object.assign(merged,cleanTrackSettings(src));
  if (src.codeLenMigrated !== true && Object.keys(src).length) {
    if (merged.trackPrefs.code?.wordCount === 40) merged.trackPrefs.code.wordCount = DEFAULT_LEN.code;
    if (merged.track === 'code' && merged.len === 40) merged.len = DEFAULT_LEN.code;
  }
  merged.codeLenMigrated = true;
  merged.mode = allowedMode(merged.track, merged.mode);
  return merged;
}

// Device-local bookkeeping stays out of a restore. Lengths and pins use their own wire names.
const LOCAL_ONLY = new Set(['backupDirty', 'backupTs', 'customSaveHistory',
  'len', 'manualLetter', 'manualBigram']);
const RESTORED_KEYS = [...Object.keys(DEFAULT_SETTINGS).filter(k => !LOCAL_ONLY.has(k)), 'spMasteryResets'];

// Copy every current preference found in a backup, ignoring values of the wrong type.
export function restorablePreferences(raw, current) {
  const patch = {};
  for (const k of RESTORED_KEYS) {
    if (raw[k] === undefined) continue;
    if (typeof DEFAULT_SETTINGS[k] === 'boolean' && typeof raw[k] !== 'boolean') continue;
    patch[k] = raw[k];
  }
  const len = Number.isFinite(raw.sessionLen) ? raw.sessionLen : raw.len;
  if (Number.isFinite(len)) patch.len = len;
  if (patch.paceLock != null && !validPaceLock(patch.paceLock)) delete patch.paceLock;
  // Pasted text is private to a page view, so its mode cannot be resumed.
  if (patch.mode === 'custom') delete patch.mode;
  const clean = migrateSettings({ ...current, ...patch, codeLenMigrated: raw.codeLenMigrated === true });
  for (const k of Object.keys(patch)) if (k in clean) patch[k] = clean[k];
  for (const pref of Object.values(patch.trackPrefs ?? {})) if (pref.mode === 'custom') pref.mode = 'letter';
  return patch;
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

const allowedMode = (track, raw) => {
  const mode = normalizeMode(raw);
  return modesForTrack(track).includes(mode) ? mode : 'letter';
};
export function cleanTrackSettings(s) {
  const trackPrefs={},manualFocusByScope={};
  for(const [k,v] of Object.entries(s.manualFocusByScope||{}))
    if(k.includes('|')&&k.length<=512&&Array.isArray(v))
      manualFocusByScope[k]=v.filter(x=>validFocus(k.split('|')[0],k.split('|').at(-1),x)&&x.length<=64).slice(0,4);
  for(const id of ['en','zh','code','keys']) {
    const row=s.trackPrefs?.[id];
    if(!row||typeof row!=='object') continue;
    const p=trackPrefs[id]={mode:allowedMode(id==='zh'?'zh-quanpin':id,row.mode),heatMode:['lat','err'].includes(row.heatMode)?row.heatMode:'off'};
    for(const [k,lo,hi,d] of [['wordCount',10,200,DEFAULT_LEN[id]],['targetAcc',90,99,96]])
      p[k]=Number.isInteger(row[k])&&row[k]>=lo&&row[k]<=hi?row[k]:d;
    for(const k of ['showKeyboard','pacer','codeShiftGuide','codeSameHandWarn','codeAutoSkipIndent','spKeycapHint'])
      p[k]=typeof row[k]==='boolean'?row[k]:k!=='codeAutoSkipIndent';
    p.kbMode=['show','dim','hide'].includes(row.kbMode)?row.kbMode:(p.showKeyboard?'show':'hide');
    p.rubyLayout=V3_CHOICES.rubyLayout.includes(row.rubyLayout)?row.rubyLayout:'pinyin_top';
    for(const k of ['zhHintMode','spHintMode']) p[k]=V3_CHOICES.hintMode.includes(row[k])?row[k]:'always';
  }
  return {trackPrefs,manualFocusByScope};
}
const family=t=>capabilities(t).isChinese?'zh':t;
const hintKey=t=>t==='zh-shuangpin'?'spHintMode':'zhHintMode';
// The accuracy goal of a track, which need not be the one being practised.
export const targetFor=(s,track)=>family(track||'en')===family(s.track||'en')?s.targetAcc:
  s.trackPrefs?.[family(track||'en')]?.targetAcc??DEFAULT_SETTINGS.targetAcc;
export function updateTrackSettings(s,patch) {
  const prefs={...s.trackPrefs,...patch.trackPrefs};
  function remember(v) {
    const id=family(v.track);
    prefs[id]={...prefs[id],mode:v.mode,wordCount:v.len,targetAcc:v.targetAcc,showKeyboard:v.kbMode!=='hide',kbMode:v.kbMode,
      heatMode:v.heatMode,pacer:v.paceOn,rubyLayout:v.rubyLayout,[hintKey(v.track)]:v.hintMode,
      codeShiftGuide:v.codeShiftGuide!==false,codeSameHandWarn:v.codeSameHandWarn!==false,
      codeAutoSkipIndent:Boolean(v.codeAutoSkipIndent),spKeycapHint:v.spKeycapHint!==false};
  }
  if(!patch.trackPrefs) remember(s);
  const track=patch.track||s.track;
  let next={...s,...patch,trackPrefs:prefs};
  if(track!==s.track||patch.trackPrefs) {
    const id=family(track);
    const p=cleanTrackSettings({trackPrefs:{[id]:prefs[id]||{}}}).trackPrefs[id];
    next={...next,mode:p.mode,len:p.wordCount,targetAcc:p.targetAcc,kbMode:p.kbMode,
      heatMode:p.heatMode,paceOn:p.pacer,rubyLayout:p.rubyLayout,hintMode:p[hintKey(track)],
      codeShiftGuide:p.codeShiftGuide,codeSameHandWarn:p.codeSameHandWarn,
      codeAutoSkipIndent:p.codeAutoSkipIndent,spKeycapHint:p.spKeycapHint,...patch,trackPrefs:prefs};
  }
  if(!next.activeBankId)next.activeBankHash='';
  if(patch.manualFocusByScope)next.manualFocusByScope=cleanTrackSettings(patch).manualFocusByScope;
  if(patch.manualLetter)next.manualLetter=patch.manualLetter.filter(k=>validFocus('en','letter',k)).slice(0,4);
  if(patch.manualBigram)next.manualBigram=patch.manualBigram.filter(k=>validFocus('en','bigram',k)).slice(0,4);
  remember(next);
  return next;
}
export function bankKey(d) {
  return d.hash?JSON.stringify([d.id,d.hash]):d.id;
}
export function clockKey(s) {
  return [s.layout,s.track,s.schemeId,s.partitionId||''].join('|');
}
export function focusScope(s,mode,partition='') {
  return [s.track,s.schemeId,s.layout,partition,mode].join('|');
}
