import { fromStored, toStored } from './stored_mode.js';
import {
  HALF_LIFE_SESSIONS,
  SMOOTHING_K,
  STATS_RANGES,
  isAdaptiveSession,
  isLowerLetter,
  normalizeLayout,
  normalizeMode,
} from '../core/constants.js';
import { computeFocusStatus, selectAutoFocus } from '../core/adaptive_engine.js';
import { classifyError, encodeChar, relationKind, wordAt } from '../core/keyboard_layout.js';
import { computeSummary, isInWordTransition } from '../core/metrics_engine.js';

import { isValidTrackScheme } from '../core/canonical_v3.js';
import { V3_CHOICES, cleanTrackSettings } from './settings.js';

const MAX_FILE_BYTES = 64 * 1024 * 1024;
const MAX_SESSIONS = 10000;
const MAX_EVENTS = 500000;
const MAX_SESSION_EVENTS = 25000;
const MAX_DATE_MS = 8640000000000000;
const MAX_INT32 = 2147483647;
const MAX_CUSTOM_CHARS = 10000;
const VALID_MODES = new Set(['letter', 'bigram', 'affix', 'test', 'custom']);
const VALID_LAYOUTS = new Set(['qwerty', 'colemak', 'colemak-dh', 'dvorak']);

function tryParseMode(raw) {
  if (raw === 'practice') return 'bigram';
  return typeof raw === 'string' && VALID_MODES.has(raw) ? raw : null;
}

function tryParseLayout(raw) {
  return typeof raw === 'string' && VALID_LAYOUTS.has(raw) ? raw : null;
}

function isPrintableAscii(str) {
  for (let i = 0; i < str.length; i++) {
    const code = str.charCodeAt(i);
    if (code < 0x20 || code > 0x7e) return false;
  }
  return true;
}

function readEventFlag(val, legacy) {
  if (legacy && typeof val === 'boolean') return val;
  if (typeof val === 'number' && (val === 0 || val === 1)) return val === 1;
  return null;
}

function readBoolField(raw, name, legacy, fallback = false) {
  if (raw[name] === undefined) return { ok: true, value: fallback };
  const v = raw[name];
  if (typeof v === 'boolean') return { ok: true, value: v };
  if (legacy && typeof v === 'number' && Number.isFinite(v)) return { ok: true, value: v !== 0 };
  return { ok: false, value: fallback };
}

function roundFixed(num, digits) {
  if (!Number.isFinite(num)) return 0;
  const scale = Math.pow(10, digits);
  return Math.round(num * scale) / scale;
}

function isoDate(ms) {
  const d = new Date(ms);
  if (Number.isNaN(d.getTime())) return new Date(0).toISOString();
  return d.toISOString();
}

function singleUnicodeScalar(str) {
  if (typeof str !== 'string' || !str.length) return null;
  if (str.length > 2 || /[\uD800-\uDFFF]/u.test(str)) return null;
  const cps = [...str];
  if (cps.length !== 1) return null;
  return cps[0];
}

function readEvent(raw, text, legacy, v3) {
  if (!raw || typeof raw !== 'object') return null;
  const p = raw.p;
  if (typeof p !== 'number' || !Number.isInteger(p) || p < 0 || p >= text.length) return null;
  const t = singleUnicodeScalar(raw.t) && raw.t === text[p] ? raw.t : null;
  const k = singleUnicodeScalar(raw.k);
  const ts = typeof raw.ts === 'number' && Number.isFinite(raw.ts) ? raw.ts : null;
  const ok = readEventFlag(raw.ok, legacy);
  const ft = readEventFlag(raw.ft, legacy);
  const bs = readEventFlag(raw.bs, legacy);
  if (!t || !k || ok === null || ft === null || bs === null || ts === null || ts < 0 || ts > MAX_INT32 - 0.5) {
    return null;
  }

  let dt = null;
  if (raw.dt !== null && raw.dt !== undefined) {
    if (typeof raw.dt !== 'number' || !Number.isFinite(raw.dt) || raw.dt < 0) return null;
    dt = raw.dt;
  }
  let lat = null;
  if (raw.lat !== null && raw.lat !== undefined) {
    if (typeof raw.lat !== 'number' || !Number.isFinite(raw.lat) || raw.lat < 0) return null;
    lat = raw.lat;
  }

  if (v3 && raw.sh !== undefined && !['L', 'R', 'Unknown'].includes(raw.sh)) return null;
  if (v3 && raw.up !== undefined && (!Number.isFinite(raw.up) || raw.up < ts)) return null;
  return {
    ...(v3 && raw.sh !== undefined && { sh: raw.sh }),
    ...(v3 && raw.up !== undefined && { up: raw.up }),
    p,
    t,
    k,
    ok: ok ? 1 : 0,
    ft: ft ? 1 : 0,
    bs: bs ? 1 : 0,
    dt,
    lat,
    ts,
  };
}

function readSession(raw, legacy, forceCustom = false, v3 = false) {
  if (!raw || typeof raw !== 'object') return null;
  const id = typeof raw.id === 'string' && raw.id.length > 0 ? raw.id : null;
  const text = v3 ? raw.targetKeys : raw.text;
  if (typeof text !== 'string' || !text.length) return null;
  const keys = v3 ? Array.from(text) : text;
  if (v3 && !validMetadata(raw,keys.length)) return null;
  const parts = typeof raw.parts === 'string' ? raw.parts : null;
  const startedAt =
    typeof raw.startedAt === 'number' && Number.isFinite(raw.startedAt) && Number.isInteger(raw.startedAt)
      ? raw.startedAt
      : null;
  const mode = tryParseMode(raw.mode);

  if (
    !mode ||
    (mode === 'custom') !== forceCustom ||
    (mode === 'affix' && !v3) ||
    !id ||
    !text ||
    parts === null ||
    ((v3 || parts.length > 0) && parts.length !== keys.length) ||
    !Array.isArray(raw.events) ||
    startedAt === null ||
    (!legacy && !v3 && startedAt < 0) ||
    Math.abs(startedAt) > MAX_DATE_MS
  ) {
    return null;
  }

  if (!v3 && ((forceCustom && text.length > MAX_CUSTOM_CHARS) || !isPrintableAscii(text))) {
    return null;
  }
  const allowedParts = v3 ? /^[ptec]*$/ : forceCustom ? /^c*$/ : /^[pte]*$/;
  if (!allowedParts.test(parts)) return null;

  let layout = 'qwerty';
  if (raw.layout !== undefined) {
    const parsedLayout = tryParseLayout(raw.layout);
    if (!parsedLayout) return null;
    layout = parsedLayout;
  }

  let focus = [];
  if (raw.focus !== undefined) {
    if (!Array.isArray(raw.focus) || !raw.focus.every((x) => typeof x === 'string')) return null;
    focus = raw.focus.slice();
  }

  const coldField = readBoolField(raw, 'cold', legacy, false);
  const manualField = readBoolField(raw, 'manual', legacy, false);
  const drillField = readBoolField(raw, 'drill', legacy, false);
  if (!coldField.ok || !manualField.ok || !drillField.ok) return null;

  let pace = null;
  if (raw.pace !== undefined && raw.pace !== null) {
    if (typeof raw.pace !== 'number' || !Number.isFinite(raw.pace)) return null;
    pace = raw.pace;
    if (legacy && (pace <= 0 || pace > 1000)) pace = null;
  }

  let paceKeep = null;
  if (raw.paceKeep !== undefined && raw.paceKeep !== null) {
    if (typeof raw.paceKeep !== 'number' || !Number.isFinite(raw.paceKeep)) return null;
    paceKeep = raw.paceKeep;
    if (paceKeep < 0 || paceKeep > 1) {
      if (!legacy) return null;
      paceKeep = Math.max(0, Math.min(1, paceKeep));
    }
  }

  const events = [];
  let correct = 0;
  for (const evRaw of raw.events) {
    const ev = readEvent(evRaw, keys, legacy, v3);
    if (!ev) return null;
    if (ev.ok && !ev.bs) correct++;
    events.push(ev);
  }

  let rawPos = correct;
  if (raw.pos !== undefined) {
    if (typeof raw.pos !== 'number' || !Number.isInteger(raw.pos) || raw.pos < 0) return null;
    if (!legacy && raw.pos > keys.length) return null;
    rawPos = raw.pos;
  }
  const pos = Math.min(rawPos, keys.length);

  return {
    ...metadata(raw, text, !v3),
    id,
    mode,
    layout,
    startedAt: Math.trunc(startedAt),
    text,
    targetKeys: text,
    parts: parts.length === 0 ? (forceCustom ? 'c' : 'p').repeat(text.length) : parts,
    focus,
    cold: coldField.value,
    manual: manualField.value,
    drill: drillField.value,
    pace,
    paceKeep,
    pos,
    events,
  };
}

const isObject = v => v !== null && typeof v === 'object' && !Array.isArray(v);
const indexNumber = n => Number.isInteger(n) && n >= 0 && n <= MAX_INT32;
const items = a => Array.isArray(a) && a.every(isObject);
const bytes = s => new TextEncoder().encode(s).length;

// Check decoded keys before JSON.parse can collapse duplicate members. Count
// array elements while scanning so oversized files never build a JS tree.
function strictParse(input) {
  const text = input.replace(/^\uFEFF/, '');
  if (bytes(text) > MAX_FILE_BYTES) throw Error('Backup too large');
  let i = 0, sessions = 0, events = 0, units = 0, entries = 0;
  const space = () => { while (i < text.length && /\s/.test(text[i])) i++; };
  function string() {
    const start = i;
    if (text[i++] !== '"') throw Error('Expected string');
    while (i < text.length && text[i] !== '"') {
      if (text[i] === '\\') i++;
      i++;
    }
    const decoded = JSON.parse(text.slice(start, ++i));
    if (/[\uD800-\uDFFF]/u.test(decoded)) throw Error('Unpaired surrogate');
    return decoded;
  }
  function value(depth, name) {
    if (depth > 256) throw Error('Nesting limit');
    space();
    if (text[i] === '"') return string();
    if (text[i] === '{') {
      i++;
      const seen = new Set();
      space();
      while (text[i] !== '}') {
        const key = string();
        if (seen.has(key)) throw Error('Duplicate key');
        seen.add(key);
        space();
        if (text[i++] !== ':') throw Error('Expected colon');
        value(depth + 1, key);
        space();
        if (text[i] !== ',') break;
        i++;
        space();
      }
      if (text[i++] !== '}') throw Error('Expected object end');
    } else if (text[i] === '[') {
      i++;
      space();
      let count = 0;
      while (text[i] !== ']') {
        if (++count > 500000) throw Error('Array limit');
        if ((!depth || name === 'sessions' || name === 'custom_sessions') && ++sessions > MAX_SESSIONS)
          throw Error('Session limit');
        if (name === 'events' && (count > MAX_SESSION_EVENTS || ++events > MAX_EVENTS)) throw Error('Event limit');
        if ((name === 'units' || name === 'probePlan') && (count > 50000 || ++units > 500000))
          throw Error('Unit limit');
        if (name === 'entries' && ++entries > 100000) throw Error('Entry limit');
        value(depth + 1);
        space();
        if (text[i] !== ',') break;
        i++;
        space();
      }
      if (text[i++] !== ']') throw Error('Expected array end');
    } else {
      const start = i;
      while (i < text.length && !/[\s,}\]]/.test(text[i])) i++;
      const token = text.slice(start, i);
      if (!token || (!['null','true','false'].includes(token) && !Number.isFinite(Number(token))))
        throw Error('Invalid token');
    }
  }
  value(0);
  return JSON.parse(text);
}

function validRanges(rows,n,parts) {
  let prev=0;
  return items(rows)&&rows.length<=50000&&rows.every(r=>{
    const {start:a,length:l,end:b=a+l}=r;
    if(!indexNumber(a)||!indexNumber(b)||a<prev||a>=b||b>n||
      (l!==undefined&&l!==b-a)||(r.word!==undefined&&!indexNumber(r.word))||
      (r.syllable!==undefined&&typeof r.syllable!=='string')) return false;
    prev=b;
    return !parts || (r.end!==undefined && (r.holdout===undefined||typeof r.holdout==='boolean') &&
      (r.availableWords===undefined||indexNumber(r.availableWords)) &&
      (r.verifyKey===undefined||typeof r.verifyKey==='string') &&
      (r.part===undefined||(typeof r.part==='string'&&r.part.length===1&&parts.slice(a,b)===r.part.repeat(b-a))));
  });
}
function validMetadata(s,n) {
  return s.mode !== 'practice' && V3_CHOICES.track.includes(s.track) &&
    isValidTrackScheme(s.track, s.schemeId) && indexNumber(s.schemeVersion) &&
    ['builtin','installed','sandbox','temporary','legacy'].includes(s.source) &&
    [s.bankId, s.bankHash].every(x => x === null || typeof x === 'string') &&
    typeof s.displayText === 'string' && validRanges(s.units,n) && typeof s.parts==='string' && validRanges(s.probePlan,n,s.parts) &&
    Number.isInteger(s.utcOffsetMin) && Math.abs(s.utcOffsetMin) <= 1440 &&
    Number.isSafeInteger(s.seed) && indexNumber(s.policyVersion) && indexNumber(s.probeVersion) &&
    ['layout','focus','cold','manual','drill','pos','pace','paceKeep'].every(k => Object.hasOwn(s,k));
}

function metadata(s, text, old = false) {
  const v = old ? {} : s;
  return {
    track: v.track ?? 'en', schemeId: v.schemeId ?? 'none', schemeVersion: v.schemeVersion ?? 1,
    bankId: v.bankId ?? null, bankHash: v.bankHash ?? null,
    source: v.source ?? (s.mode === 'custom' ? 'temporary' : 'legacy'),
    displayText: v.displayText ?? text, units: v.units ?? [], probePlan: v.probePlan ?? [],
    utcOffsetMin: v.utcOffsetMin ?? 0, seed: v.seed ?? 0,
    policyVersion: v.policyVersion ?? 0, probeVersion: v.probeVersion ?? 0,
    ...(v.legacy !== undefined && { legacy: v.legacy }),
  };
}

function validEntry(entry, lang) {
  const nonempty = v => typeof v === 'string' && /[^ \t\r\n\f\v]/.test(v);
  if (![entry.w, entry.word, entry.text].some(nonempty)) return false;
  for (const k of ['weight','count']) {
    if (k in entry && (!Number.isFinite(entry[k]) || entry[k] <= 0)) return false;
  }
  if (lang === 'zh') {
    for (const k of ['pinyin','syllables']) {
      const v = entry[k];
      if (k in entry && !nonempty(v) && !(Array.isArray(v) && v.length && v.every(nonempty))) return false;
    }
  }
  return true;
}

function validBanks(banks) {
  let count = 0;
  return items(banks) && banks.every(b =>
    ['id','hash','name','lang'].every(k => typeof b[k] === 'string' && b[k].length) &&
    ['list','corpus'].includes(b.kind) && V3_CHOICES.freqMode.includes(b.freqMode) &&
    ['revision','normalizerVersion','tokenizerVersion','tokenCount'].every(k => indexNumber(b[k])) &&
    Number.isSafeInteger(b.createdAt) && b.createdAt >= 0 && b.createdAt <= MAX_DATE_MS &&
    typeof b.sandbox === 'boolean' && items(b.entries) && (count += b.entries.length) <= 100000 &&
    b.entries.every(e => validEntry(e, b.lang))
  ) && bytes(JSON.stringify(banks)) <= 16 * 1024 * 1024;
}

function preferences(raw) {
  if (!isObject(raw)) throw Error('Invalid settings');
  const out = { ...raw };
  if(typeof out.track==='string' && out.track && !V3_CHOICES.track.includes(out.track)) {
    delete out.track;delete out.schemeId;delete out.activeBankId;
  }
  const scoped=cleanTrackSettings(raw);
  for(const k of Object.keys(scoped)) if(k in out) out[k]=scoped[k];
  if (['letters','bigrams'].includes(out.statsTab)) out.statsTab = 'weakness';
  for (const [key, choices] of Object.entries(V3_CHOICES)) {
    if (key in out && !choices.includes(out[key])) throw Error('Invalid ' + key);
  }
  for (const [key,min,max] of [['targetAcc',90,99],['sessionLen',10,200]]) {
    if (key in out && (!Number.isInteger(out[key]) || out[key] < min || out[key] > max)) throw Error(key);
  }
  if (('layout' in out && !tryParseLayout(out.layout)) ||
      ('statsRange' in out && !STATS_RANGES.includes(out.statsRange)) ||
      ('activeBankId' in out && typeof out.activeBankId !== 'string') ||
      ('activeBankHash' in out && typeof out.activeBankHash !== 'string') ||
      ('paceOn' in out && typeof out.paceOn !== 'boolean') ||
      ('manual' in out && (!isObject(out.manual) || ['letter','bigram'].some(k =>
        k in out.manual && (!Array.isArray(out.manual[k]) || out.manual[k].some(x => typeof x !== 'string'))))))
    throw Error('Invalid preferences');
  return out;
}

// Existing UI passes the array alone. Keep associated backup metadata out
// of session objects and release it with the array.
const extrasBySessions = new WeakMap();
export function attachBackupExtras(sessions, extras) {
  extrasBySessions.set(sessions, extras);
  for (const row of sessions) extrasBySessions.set(row, extras);
  return sessions;
}
export function backupExtras(sessions) {
  const direct = extrasBySessions.get(sessions);
  if (direct) return direct;
  // UI deletion uses Array.filter(), retaining the same record identities.
  for (const row of sessions) {
    const extras = extrasBySessions.get(row);
    if (extras) return extras;
  }
  return {};
}

export function parseBackupJson(jsonText) {
  const result = {
    ok: false,
    sessions: [],
    preferences: null,
    totalParsed: 0,
    invalidSkipped: 0,
    unknownTracksSkipped: 0,
    duplicatesInFile: 0,
    conflictsInFile: 0,
    errorMessage: '',
    isSummaryFile: false,
    futureVersion: false,
  };

  let root;
  try {
    const text = typeof jsonText === 'string' ? jsonText :
      new TextDecoder('utf-8', { fatal: true }).decode(jsonText);
    root = strictParse(text);
  } catch (err) {
    result.errorMessage = `JSON parse error: ${err.message}`;
    return result;
  }

  if (!root || typeof root !== 'object') {
    result.errorMessage = 'Invalid backup structure.';
    return result;
  }

  const isBareArray = Array.isArray(root);
  let legacy = isBareArray;

  if (!isBareArray) {
    // Intercept summary.json
    if (root.type === 'summary' || root.field_docs || root.impact_model || root.overall) {
      result.isSummaryFile = true;
      result.errorMessage =
        'This appears to be a summary.json export, not a full backup file.';
      return result;
    }

    if (typeof root.version !== 'number' || !Number.isInteger(root.version)) {
      result.errorMessage = 'Invalid or missing backup version.';
      return result;
    }
    if (root.version > 3) {
      result.futureVersion = true;
      result.errorMessage = `Unsupported backup version ${root.version} (max supported: 3).`;
      return result;
    }
    if (![1, 2, 3].includes(root.version)) {
      result.errorMessage = `Unsupported backup version ${root.version}.`;
      return result;
    }
    legacy = root.version === 1;

    if (
      root.app !== undefined &&
      (typeof root.app !== 'string' ||
        (root.app !== 'weakkey' && root.app !== 'WeakKey Native 1.1'))
    ) {
      result.errorMessage = `Unsupported backup app: ${String(root.app)}.`;
      return result;
    }

    if (!Array.isArray(root.sessions)) {
      result.errorMessage = 'Missing sessions array in backup file.';
      return result;
    }

    if (
      root.extensions !== undefined &&
      (!root.extensions || typeof root.extensions !== 'object' || Array.isArray(root.extensions))
    ) {
      result.errorMessage = 'Invalid extensions block in backup file.';
      return result;
    }
    if (
      root.extensions &&
      root.extensions.custom_sessions !== undefined &&
      !Array.isArray(root.extensions.custom_sessions)
    ) {
      result.errorMessage = 'Invalid custom_sessions array in backup file.';
      return result;
    }
  }

  if ((root.schema_revision !== undefined && (!indexNumber(root.schema_revision) || root.schema_revision < 1)) ||
      (root.exported_at !== undefined && typeof root.exported_at !== 'string') ||
      (root.app_version !== undefined && typeof root.app_version !== 'string')) {
    result.errorMessage = 'Invalid envelope metadata';
    return result;
  }
  const v3 = root.version === 3;
  if (v3 && (root.app !== 'weakkey' || root.schema_revision !== 1 ||
      typeof root.app_version !== 'string' || typeof root.exported_at !== 'string' ||
      !validBanks(root.word_banks) || root.extensions?.custom_sessions !== undefined ||
      (root.clockWatermarks !== undefined && !isObject(root.clockWatermarks)))) {
    result.errorMessage = 'Invalid v3 envelope';
    return result;
  }
  result.wordBanks = root.word_banks ?? [];
  result.extensions = { ...root.extensions };
  result.clockWatermarks = root.clockWatermarks ?? {};
  if (!v3) {
    result.wordBanks = [];
    result.clockWatermarks = {};
    delete result.extensions.custom_sessions;
    delete result.extensions.preferences;
  }
  try {
    if (v3 || root.extensions?.preferences !== undefined)
      result.preferences = preferences(v3 ? root.settings : root.extensions.preferences);
  } catch (err) {
    result.errorMessage = err.message;
    return result;
  }
  result.settings = result.preferences;
  const primaryList = isBareArray ? root : root.sessions;
  const customList =
    !isBareArray &&
    root.extensions &&
    Array.isArray(root.extensions.custom_sessions)
      ? root.extensions.custom_sessions
      : [];

  const seenIds = new Map();
  const processList = (list, forceCustom) => {
    for (const raw of list) {
      const entry = v3 ? fromStored(raw) : raw;
      if(v3 && typeof entry?.track==='string' && entry.track && !V3_CHOICES.track.includes(entry.track)) {
        result.unknownTracksSkipped++;continue;
      }
      const bareCustom = (legacy || v3) && entry && entry.mode === 'custom';
      const parsed = readSession(entry, legacy, forceCustom || bareCustom, v3);
      if (!parsed) {
        result.invalidSkipped++;
        continue;
      }
      if (seenIds.has(parsed.id)) {
        result.duplicatesInFile++;
        if (canonicalSession(seenIds.get(parsed.id)) !== canonicalSession(parsed)) result.conflictsInFile++;
        continue;
      }
      seenIds.set(parsed.id,parsed);
      result.sessions.push(parsed);
    }
  };

  processList(primaryList, false);
  processList(customList, true);

  result.sessions.sort((a, b) => {
    if (a.startedAt !== b.startedAt) return a.startedAt - b.startedAt;
    return a.id < b.id ? -1 : a.id > b.id ? 1 : 0;
  });
  result.totalParsed = result.sessions.length;

  if (v3 && result.invalidSkipped) {
    result.sessions = [];
    result.errorMessage = 'Invalid v3 session';
    return result;
  }
  if (!v3 && !result.sessions.length) {
    result.errorMessage =
      'No valid sessions found in file (requires a full backup JSON, not summary.json).';
    return result;
  }

  attachBackupExtras(result.sessions, {
    wordBanks: result.wordBanks, extensions: result.extensions, clockWatermarks: result.clockWatermarks,
  });
  result.ok = true;
  return result;
}

function serializeSession(session) {
  return {
    id: session.id,
    mode: session.mode,
    layout: normalizeLayout(session.layout),
    startedAt: session.startedAt,
    text: session.targetKeys ?? session.text,
    parts: session.parts,
    focus: (session.focus || []).slice(),
    cold: Boolean(session.cold),
    manual: Boolean(session.manual),
    drill: Boolean(session.drill),
    pos: session.pos || 0,
    pace: session.pace != null ? session.pace : null,
    paceKeep: session.paceKeep != null ? session.paceKeep : null,
    events: (session.events || []).map(ev => ({
      p: ev.p,
      t: ev.t,
      k: ev.k,
      ok: ev.ok ? 1 : 0,
      ft: ev.ft ? 1 : 0,
      bs: ev.bs ? 1 : 0,
      dt: ev.dt ?? null,
      lat: ev.lat != null ? ev.lat : null,
      ts: ev.ts,
    })),
  };
}

function serializeBackup(payload) {
  const text = JSON.stringify(payload);
  if (bytes(text) > MAX_FILE_BYTES) throw Error('Backup exceeds 64 MiB');
  return text;
}

function exportLegacyEnvelope(sessions, settings, appVersion) {
  const adaptiveSessions = [];
  const customSessions = [];
  for (const s of sessions) {
    if (isAdaptiveSession(s)) adaptiveSessions.push(serializeSession(s));
    else customSessions.push(serializeSession(s));
  }

  const payload = {
    app: 'weakkey',
    version: 2,
    schema_revision: 1,
    app_version: appVersion,
    exported_at: new Date().toISOString(),
    sessions: adaptiveSessions,
    extensions: {
      custom_sessions: customSessions,
    },
  };

  if (settings) {
    payload.extensions.preferences = {
      targetAcc: settings.targetAcc,
      sessionLen: settings.len,
      paceOn: Boolean(settings.paceOn),
      layout: normalizeLayout(settings.layout),
      statsRange: settings.statsRange || 'all',
      manual: {
        letter: (settings.manualLetter || []).slice(),
        bigram: (settings.manualBigram || []).slice(),
      },
    };
  }

  return serializeBackup(payload);
}

export function upgradeSession(session) {
  const text = session.targetKeys ?? session.text;
  const parts = session.parts || (session.mode === 'custom' ? 'c' : 'p').repeat(Array.from(text).length);
  return {
    ...session, ...metadata(session, text), text, targetKeys: text, parts,
    mode: session.mode === 'practice' ? 'bigram' : session.mode,
    layout: session.layout ?? 'qwerty',
  };
}

function v3Session(session) {
  const s = upgradeSession(session);
  const { text, ...row } = serializeSession(s);
  row.events.forEach((ev, i) => {
    if (s.events[i].sh !== undefined) ev.sh = s.events[i].sh;
    if (s.events[i].up !== undefined) ev.up = s.events[i].up;
  });
  return toStored({ ...row, ...metadata(s, text), targetKeys: text });
}

export function canonicalSession(s) {
  return JSON.stringify(v3Session(s), (_, item) =>
    isObject(item) ? Object.fromEntries(Object.keys(item).sort().map(k => [k, item[k]])) : item);
}

function envelope(version, appVersion) {
  return { app: 'weakkey', version, schema_revision: 1, app_version: appVersion,
    exported_at: new Date().toISOString() };
}

export function exportBackupJson(sessions, settings = null, appVersion = '3.0.0', extras = backupExtras(sessions)) {
  if (sessions.length > MAX_SESSIONS) throw Error('Backup exceeds 10000 sessions');
  let events = 0, units=0;
  for (const s of sessions) {
    for(const a of [s.units,s.probePlan]) if(a&&(a.length>50000||(units+=a.length)>MAX_EVENTS)) throw Error('Unit limit (50000 per array, 500000 total)');
    const count = s.events?.length ?? 0;
    if (count > MAX_SESSION_EVENTS) throw Error('Session exceeds 25000 events');
    if ((events += count) > MAX_EVENTS) throw Error('Backup exceeds 500000 events');
  }
  // Explicit v2 producers still use the original split-envelope API. Never
  // route v3 settings, banks or non-legacy records through this path.
  if (/^2\./.test(appVersion) && !settings?.track && !extras.wordBanks?.length &&
      !Object.keys(extras.extensions ?? {}).length && !Object.keys(extras.clockWatermarks ?? {}).length &&
      sessions.every(s => (!s.track || s.track === 'en') &&
        (!s.source || ['legacy','temporary'].includes(s.source)) &&
        !s.bankId && !s.bankHash && !s.units?.length && !s.probePlan?.length &&
        !s.events?.some(e => e.sh !== undefined || e.up !== undefined))) {
    return exportLegacyEnvelope(sessions, settings, appVersion);
  }
  const banks = extras.wordBanks ?? extras.word_banks ?? [];
  if (!validBanks(banks)) throw Error('Invalid word banks');
  const prefs = { ...settings };
  if (settings?.len !== undefined) prefs.sessionLen = settings.len;
  if (settings?.manualLetter || settings?.manualBigram) {
    prefs.manual = { letter: settings.manualLetter ?? [], bigram: settings.manualBigram ?? [] };
  }
  const payload = {
    ...envelope(3, appVersion), sessions: sessions.map(v3Session),
    word_banks: banks, settings: preferences(prefs),
  };
  if (extras.clockWatermarks) payload.clockWatermarks = extras.clockWatermarks;
  if (extras.extensions) payload.extensions = extras.extensions;
  const text=serializeBackup(payload);
  const checked=parseBackupJson(text);
  if(!checked.ok||checked.unknownTracksSkipped) throw Error(checked.errorMessage||'Unsupported track');
  return text;
}

// Cut a long history into ordinary backups that each satisfy the import budgets.
// Every volume carries the decks, settings and clocks, so any subset restores on
// its own and importing them in any order merges by session ID.
export function exportBackupVolumes(sessions, settings = null, appVersion = '3.0.0', extras = backupExtras(sessions),
  limits = { sessions: MAX_SESSIONS, events: MAX_EVENTS, bytes: MAX_FILE_BYTES }) {
  const base = bytes(exportBackupJson([], settings, appVersion, extras));
  const volumes = [];
  let rows = [], events = 0, units = 0, size = base;
  for (const s of sessions) {
    const e = s.events?.length ?? 0;
    const u = (s.units?.length ?? 0) + (s.probePlan?.length ?? 0);
    const b = bytes(JSON.stringify(v3Session(s))) + 1;
    if (rows.length && (rows.length >= limits.sessions || events + e > limits.events ||
        units + u > limits.events || size + b > limits.bytes)) {
      volumes.push(rows);
      rows = [];
      events = units = 0;
      size = base;
    }
    rows.push(s);
    events += e;
    units += u;
    size += b;
  }
  volumes.push(rows);
  return volumes.map(v => exportBackupJson(v, settings, appVersion, extras));
}

export function encodeV2CompatBackup(sessions, appVersion = '3.0.0') {
  const result = { included: 0, excluded: 0, excludedZh: 0, excludedCustom: 0,
    excludedSandbox: 0, excludedOther: 0 };
  const rows = [];
  for (const input of sessions) {
    const s = upgradeSession(input);
    if (['code','keys'].includes(s.track)) result.excludedOther++;
    else if (['zh-quanpin','zh-shuangpin'].includes(s.track)) result.excludedZh++;
    else if (s.source === 'sandbox') result.excludedSandbox++;
    else if (s.mode === 'custom' || s.source === 'temporary') result.excludedCustom++;
    else if (s.schemeId !== 'none' || !['builtin','legacy'].includes(s.source) ||
        !['letter','bigram','test'].includes(s.mode) || s.displayText !== s.targetKeys ||
        !/^[pte]*$/.test(input.parts) || input.parts?.length !== s.text.length) result.excludedOther++;
    else {
      const row = serializeSession(s);
      if (readSession(row, false)) rows.push(row);
      else result.excludedOther++;
    }
  }
  result.included = rows.length;
  result.excluded = sessions.length - rows.length;
  result.payload = JSON.stringify({ ...envelope(2, appVersion), sessions: rows });
  return result;
}

export function previewV2CompatExport(sessions, appVersion) {
  return encodeV2CompatBackup(sessions, appVersion);
}

function escapeCsvCell(val) {
  let str = String(val ?? '');
  const trimmed = str.replace(/^[ \t\r\n]+/, '');
  if (
    (str.length > 0 && (str[0] === '\t' || str[0] === '\r' || str[0] === '\n')) ||
    (trimmed.length > 0 && '=+-@'.includes(trimmed[0]))
  ) {
    str = `'${str}`;
  }
  if (!/[",\r\n]/.test(str)) return str;
  return `"${str.replace(/"/g, '""')}"`;
}

function csvNum(val) {
  return val != null && Number.isFinite(val) ? String(val) : '';
}

export function exportKeystrokesCsv(sessions) {
  const lines = [
    'session_id,session_mode,session_started_at,part,seq,pos,target,typed,correct,first_try,is_backspace,error_kind,word_initial,dt_ms,latency_ms,prev_char,word,ts_ms,pace_wpm',
  ];

  for (const session of sessions) {
    const layout = normalizeLayout(session.layout);
    const tsIso = isoDate(session.startedAt);
    const pace = csvNum(session.pace);

    for (let i = 0; i < session.events.length; i++) {
      const ev = session.events[i];
      const prev = ev.p > 0 && ev.p - 1 < session.text.length ? session.text[ev.p - 1] : '';
      const partChar = ev.p < session.parts.length ? session.parts[ev.p] : '';
      const partName = partChar === 't' ? 'target' : partChar === 'c' ? 'custom' :
        partChar === 'e' ? 'exploration' : 'probe';
      const errKind =
        ev.ok || ev.bs ? '' : classifyError(session.text, ev.p, ev.k, layout);
      const wordInitial = ev.p === 0 || prev === ' ' ? '1' : '0';
      const hasDt = i !== 0 || (ev.dt != null && ev.dt !== 0);

      const fields = [
        session.id,
        session.mode,
        tsIso,
        partName,
        String(i),
        String(ev.p),
        encodeChar(ev.t),
        encodeChar(ev.k),
        ev.ok ? '1' : '0',
        ev.ft ? '1' : '0',
        ev.bs ? '1' : '0',
        errKind,
        wordInitial,
        hasDt ? csvNum(ev.dt) : '',
        csvNum(ev.lat),
        encodeChar(prev),
        wordAt(session.text, ev.p),
        csvNum(ev.ts),
        pace,
      ];
      lines.push(fields.map(escapeCsvCell).join(','));
    }
  }

  return lines.join('\n');
}

export function exportSummaryJson(
  settings,
  sessions,
  summaries,
  aggregateStats,
  impact,
  appVersion = '2.2.0'
) {
  const sessionRows = sessions.map((s) => {
    const sum =
      (summaries instanceof Map ? summaries.get(s.id) : summaries && summaries[s.id]) ||
      computeSummary(s);
    return {
      id: s.id,
      mode: s.mode,
      layout: normalizeLayout(s.layout),
      started_at: isoDate(s.startedAt),
      focus: (s.focus || []).slice(),
      manual: Boolean(s.manual),
      cold: Boolean(s.cold),
      drill: Boolean(s.drill),
      chars_total: s.text.length,
      chars_done: s.pos || 0,
      pace_wpm: s.pace ?? null,
      pace_keep: s.paceKeep ?? null,
      ...sum,
    };
  });

  const categories = {};
  for (const [cat, base] of Object.entries(impact.categories || {})) {
    categories[cat] = {
      expected_latency_ms: roundFixed(base.expectedLatMs, 1),
      error_rate: roundFixed(base.errorRate, 4),
      weighted_n: roundFixed(base.weightedN, 1),
    };
  }

  const buildStatList = (rawMap, minN, impactMap, isBigram) => {
    const rows = [];
    for (const [key, stat] of Object.entries(rawMap || {})) {
      if (stat.n < minN) continue;
      const imp = impactMap && impactMap[key];
      const score = imp ? roundFixed(imp.impact / 1000, 3) : 0;
      const item = {
        key: isBigram ? key : encodeChar(key),
        n: stat.n,
        errors: stat.err,
        err_rate: roundFixed(stat.n > 0 ? stat.err / stat.n : 0, 4),
        mean_latency_ms: stat.latN > 0 ? roundFixed(stat.latSum / stat.latN, 1) : null,
        latency_n: stat.latN,
        word_initial_latency_ms: stat.sLatN > 0 ? roundFixed(stat.sLatSum / stat.sLatN, 1) : null,
        expected_latency_ms: imp && imp.exp != null ? roundFixed(imp.exp, 1) : null,
        smoothed_latency_excess_ms:
          imp && imp.exLatSigned != null ? roundFixed(imp.exLatSigned, 1) : null,
        excess_ms: imp ? roundFixed(imp.excess, 1) : null,
        impact_s_per_1000_words: imp ? score : null,
      };
      if (isBigram && imp) {
        item.category = imp.cat;
        item.english_per_1000_words = imp.freq;
      }
      rows.push({ score, item });
    }
    rows.sort((a, b) => b.score - a.score);
    return rows.map((r) => r.item);
  };

  const confusions = Object.entries(aggregateStats.confusions || {})
    .map(([k, count]) => {
      const sep = k.indexOf('>');
      if (sep <= 0) return null;
      const target = k.slice(0, sep);
      const typed = k.slice(sep + 1);
      if ([...target].length !== 1 || [...typed].length !== 1) return null;
      const meta = aggregateStats.confMeta && aggregateStats.confMeta[k];
      const relations = (meta && meta.relations) || {};
      let primary = '';
      let most = 0;
      for (const [relName, relCount] of Object.entries(relations)) {
        if (relCount > most) {
          most = relCount;
          primary = relName;
        }
      }
      if (!primary) {
        primary = relationKind(target, typed, meta).primary;
      }
      const aheadHeavy = Boolean(meta && meta.n > 0 && meta.ahead / meta.n >= 0.5);
      return {
        target: encodeChar(target),
        typed: encodeChar(typed),
        count,
        relation: primary + (aheadHeavy ? ' (ahead)' : ''),
        relations,
        ahead: meta ? meta.ahead || 0 : 0,
      };
    })
    .filter(Boolean)
    .sort((a, b) => b.count - a.count);

  const payload = {
    exported_at: new Date().toISOString(),
    app: 'weakkey',
    version: 2,
    app_version: appVersion,
    settings,
    field_docs: {
      note: 'Summary export for analysis. Use full backup JSON to restore sessions.',
    },
    sessions: sessionRows,
    overall: {
      letter_error_rate: roundFixed(aggregateStats.errRate, 4),
      in_word_latency_ms: roundFixed(aggregateStats.meanLat, 1),
      word_initial_latency_ms: roundFixed(aggregateStats.startLat, 1),
      first_try_letters: aggregateStats.firstTryLetters,
    },
    error_kinds: aggregateStats.errorKinds,
    letters: buildStatList(aggregateStats.letters, 1, impact.letters, false),
    bigrams: buildStatList(aggregateStats.bigrams, 5, impact.bigrams, true),
    impact_model: {
      half_life_sessions: HALF_LIFE_SESSIONS,
      smoothing_k: SMOOTHING_K,
      error_cost_ms: roundFixed(impact.errCost, 0),
      categories,
    },
    focus_status: {
      letter: computeFocusStatus('letter', sessions, impact),
      bigram: computeFocusStatus('bigram', sessions, impact),
    },
    confusions,
    auto_focus: {
      letter: selectAutoFocus('letter', sessions, impact),
      bigram: selectAutoFocus('bigram', sessions, impact),
    },
  };

  return JSON.stringify(payload, null, 2);
}
