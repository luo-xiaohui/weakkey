import {
  HALF_LIFE_SESSIONS,
  SMOOTHING_K,
  isAdaptiveSession,
  isLowerLetter,
  normalizeLayout,
  normalizeMode,
} from '../core/constants.js';
import { computeFocusStatus, selectAutoFocus } from '../core/adaptive_engine.js';
import { classifyError, encodeChar, relationKind, wordAt } from '../core/keyboard_layout.js';
import { computeSummary, isInWordTransition } from '../core/metrics_engine.js';

const MAX_DATE_MS = 8640000000000000;
const MAX_INT32 = 2147483647;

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
  const cps = [...str];
  if (cps.length !== 1) return null;
  return cps[0];
}

function flagValue(val) {
  if (typeof val === 'boolean') return val;
  if (typeof val === 'number') return val !== 0;
  return false;
}

function readEvent(raw, textLen) {
  if (!raw || typeof raw !== 'object') return null;
  const p = raw.p;
  if (typeof p !== 'number' || !Number.isInteger(p) || p < 0 || p >= textLen) return null;
  const t = typeof raw.t === 'string' && raw.t.length === 1 ? raw.t : null;
  const k = singleUnicodeScalar(raw.k);
  const ts = typeof raw.ts === 'number' && Number.isFinite(raw.ts) ? raw.ts : null;
  if (!t || !k || ts === null || ts < 0 || ts > MAX_INT32 - 0.5) return null;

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

  return {
    p,
    t,
    k,
    ok: flagValue(raw.ok) ? 1 : 0,
    ft: flagValue(raw.ft) ? 1 : 0,
    bs: flagValue(raw.bs) ? 1 : 0,
    dt,
    lat,
    ts,
  };
}

function readSession(raw, forceCustom = false) {
  if (!raw || typeof raw !== 'object') return null;
  const id = typeof raw.id === 'string' && raw.id.length > 0 ? raw.id : null;
  const text = typeof raw.text === 'string' && raw.text.length > 0 ? raw.text : null;
  const parts = typeof raw.parts === 'string' ? raw.parts : null;
  const startedAt =
    typeof raw.startedAt === 'number' && Number.isFinite(raw.startedAt) ? raw.startedAt : null;

  if (
    !id ||
    !text ||
    parts === null ||
    (parts.length > 0 && parts.length !== text.length) ||
    !Array.isArray(raw.events) ||
    startedAt === null ||
    Math.abs(startedAt) > MAX_DATE_MS
  ) {
    return null;
  }

  const mode = forceCustom ? 'custom' : normalizeMode(raw.mode);
  const layout = normalizeLayout(raw.layout);
  const focus = Array.isArray(raw.focus)
    ? raw.focus.filter((x) => typeof x === 'string' && x.length > 0)
    : [];

  let pace =
    typeof raw.pace === 'number' && Number.isFinite(raw.pace) ? raw.pace : null;
  if (pace !== null && (pace <= 0 || pace > 1000)) pace = null;

  let paceKeep =
    typeof raw.paceKeep === 'number' && Number.isFinite(raw.paceKeep) ? raw.paceKeep : null;
  if (paceKeep !== null) paceKeep = Math.max(0, Math.min(1, paceKeep));

  const events = [];
  let correct = 0;
  for (const evRaw of raw.events) {
    const ev = readEvent(evRaw, text.length);
    if (!ev) return null;
    if (ev.ok && !ev.bs && correct < text.length) correct++;
    events.push(ev);
  }

  const rawPos =
    typeof raw.pos === 'number' && Number.isInteger(raw.pos) && raw.pos >= 0
      ? raw.pos
      : correct;
  const pos = Math.min(rawPos, text.length);

  return {
    id,
    mode,
    layout,
    startedAt: Math.trunc(startedAt),
    text,
    parts: parts || (mode === 'custom' ? 'c'.repeat(text.length) : ''),
    focus,
    cold: flagValue(raw.cold),
    manual: flagValue(raw.manual),
    drill: flagValue(raw.drill),
    pace,
    paceKeep,
    pos,
    events,
  };
}

export function parseBackupJson(jsonText) {
  const result = {
    ok: false,
    sessions: [],
    preferences: null,
    totalParsed: 0,
    invalidSkipped: 0,
    duplicatesInFile: 0,
    errorMessage: '',
    isSummaryFile: false,
    futureVersion: false,
  };

  let root;
  try {
    root = JSON.parse(jsonText);
  } catch (err) {
    result.errorMessage = `JSON parse error: ${err.message}`;
    return result;
  }

  if (!root || typeof root !== 'object') {
    result.errorMessage = 'Invalid backup structure.';
    return result;
  }

  if (!Array.isArray(root)) {
    // Reject future schema version > 2
    if (typeof root.version === 'number' && root.version > 2) {
      result.futureVersion = true;
      result.errorMessage = `Unsupported backup version ${root.version} (max supported: 2).`;
      return result;
    }

    // Intercept summary.json
    if (root.field_docs || root.impact_model || root.overall) {
      result.isSummaryFile = true;
      result.errorMessage =
        'This appears to be a summary.json export, not a full backup file.';
      return result;
    }

    if (!Array.isArray(root.sessions)) {
      result.errorMessage = 'Missing sessions array in backup file.';
      return result;
    }
  }

  const primaryList = Array.isArray(root) ? root : root.sessions;
  const customList =
    !Array.isArray(root) &&
    root.extensions &&
    Array.isArray(root.extensions.custom_sessions)
      ? root.extensions.custom_sessions
      : [];

  if (!Array.isArray(root) && root.extensions && root.extensions.preferences) {
    result.preferences = root.extensions.preferences;
  }

  const seenIds = new Set();
  const processList = (list, forceCustom) => {
    for (const entry of list) {
      const parsed = readSession(entry, forceCustom);
      if (!parsed) {
        result.invalidSkipped++;
        continue;
      }
      if (seenIds.has(parsed.id)) {
        result.duplicatesInFile++;
        continue;
      }
      seenIds.add(parsed.id);
      result.sessions.push(parsed);
    }
  };

  processList(primaryList, false);
  processList(customList, true);

  result.sessions.sort((a, b) => a.startedAt - b.startedAt);
  result.totalParsed = result.sessions.length;

  if (!result.sessions.length) {
    result.errorMessage =
      'No valid sessions found in file (requires a full backup JSON, not summary.json).';
    return result;
  }

  result.ok = true;
  return result;
}

function serializeSession(session) {
  return {
    id: session.id,
    mode: session.mode,
    layout: normalizeLayout(session.layout),
    startedAt: session.startedAt,
    text: session.text,
    parts: session.parts,
    focus: (session.focus || []).slice(),
    cold: Boolean(session.cold),
    manual: Boolean(session.manual),
    drill: Boolean(session.drill),
    pos: session.pos || 0,
    pace: session.pace != null ? session.pace : null,
    paceKeep: session.paceKeep != null ? session.paceKeep : null,
    events: (session.events || []).map((ev, idx) => ({
      p: ev.p,
      t: ev.t,
      k: ev.k,
      ok: ev.ok ? 1 : 0,
      ft: ev.ft ? 1 : 0,
      bs: ev.bs ? 1 : 0,
      dt: idx === 0 && (ev.dt === 0 || ev.dt == null) ? null : ev.dt ?? null,
      lat: ev.lat != null ? ev.lat : null,
      ts: ev.ts,
    })),
  };
}

export function exportBackupJson(sessions, settings = null, appVersion = '2.0.0') {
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

  return JSON.stringify(payload);
}

function escapeCsvCell(val) {
  const str = String(val ?? '');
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
      const partName = partChar === 't' ? 'target' : partChar === 'c' ? 'custom' : 'probe';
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
  appVersion = '2.0.0'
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
    .filter(([k]) => k.length === 3)
    .sort((a, b) => b[1] - a[1])
    .map(([k, count]) => {
      const rel = relationKind(k[0], k[2], aggregateStats.confMeta && aggregateStats.confMeta[k]);
      return {
        target: encodeChar(k[0]),
        typed: encodeChar(k[2]),
        count,
        relation: rel.primary + (rel.aheadHeavy ? ' (ahead)' : ''),
      };
    });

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
