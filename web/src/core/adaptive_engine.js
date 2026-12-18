import {
  MIN_EFFECTIVE_N,
  MIN_EXCESS_MS,
  accTenths,
  isAdaptiveSession,
  isLowerLetter,
} from './constants.js';
import { computeImpact } from './metrics_engine.js';
import { wordsForBigram, wordsForLetter } from './word_bank.js';

function findFocus(mode, impact, key) {
  if (mode === 'letter') {
    if (!key || key.length !== 1) return null;
    const x = impact.letters[key];
    if (!x) return null;
    return {
      n: x.n,
      impact: x.impact,
      excess: x.excess,
      exLatSigned: x.exLatSigned,
      exErr: x.exErr,
    };
  }
  const x = impact.bigrams[key];
  if (!x) return null;
  return {
    n: x.n,
    impact: x.impact,
    excess: x.excess,
    exLatSigned: x.exLatSigned,
    exErr: x.exErr,
  };
}

function fixed(num, decimals) {
  if (!Number.isFinite(num)) return '0';
  const scale = Math.pow(10, decimals);
  const rounded = Math.round(num * scale) / scale;
  return rounded.toFixed(decimals);
}

function paceAsInt(pace) {
  if (!Number.isFinite(pace)) return 0;
  return Math.max(0, Math.round(pace));
}

export function rankImpact(mode, impact) {
  const ranked = [];
  if (mode === 'letter') {
    for (const [key, item] of Object.entries(impact.letters)) {
      if (item.n >= MIN_EFFECTIVE_N && isLowerLetter(key) && wordsForLetter(key).length > 0) {
        ranked.push({ key, impact: item.impact, excess: item.excess, n: item.n });
      }
    }
  } else {
    for (const [key, item] of Object.entries(impact.bigrams)) {
      if (item.n >= MIN_EFFECTIVE_N && wordsForBigram(key).length > 0) {
        ranked.push({ key, impact: item.impact, excess: item.excess, n: item.n });
      }
    }
  }
  ranked.sort((a, b) => {
    if (b.impact !== a.impact) return b.impact - a.impact;
    return a.key < b.key ? -1 : a.key > b.key ? 1 : 0;
  });
  return ranked;
}

export function computeFocusStatus(mode, sessions, currentImpact) {
  const adaptive = sessions.filter(isAdaptiveSession);
  const modeSessions = [];
  const runs = new Map();

  for (let i = 0; i < adaptive.length; i++) {
    const session = adaptive[i];
    if (session.drill || session.mode !== mode) continue;
    const idx = modeSessions.length;
    modeSessions.push(i);
    for (const key of session.focus || []) {
      const run = runs.get(key);
      if (!run) {
        runs.set(key, { start: idx, last: idx });
      } else if (run.last !== idx) {
        if (idx - run.last !== 1) run.start = idx;
        run.last = idx;
      }
    }
  }

  const baselines = new Map();
  const result = Object.create(null);

  for (const [key, run] of runs.entries()) {
    const end = modeSessions[run.start];
    let baseImpact = baselines.get(end);
    if (!baseImpact) {
      baseImpact = computeImpact(adaptive.slice(0, end));
      baselines.set(end, baseImpact);
    }

    const start = findFocus(mode, baseImpact, key);
    const current = findFocus(mode, currentImpact, key);
    const item = {
      key,
      status: 'past',
      run: run.last - run.start + 1,
      since: modeSessions.length - 1 - run.last,
      startImpact: start ? start.impact : null,
      impact: current ? current.impact : 0,
      startExcess: start ? start.excess : null,
      excess: current ? current.excess : 0,
      excluded: false,
    };

    const wasWeak = Boolean(start && start.excess > 10);
    if (
      wasWeak &&
      ((start.impact > 0 && item.impact <= 0.4 * start.impact) ||
        (current && item.excess <= 10))
    ) {
      item.status = 'done';
    } else if (!wasWeak && item.since > 0) {
      item.status = 'past';
    } else if (
      item.run >= 4 &&
      (!start || item.impact > 0.8 * start.impact || item.run >= 8) &&
      item.since < 4
    ) {
      item.status = 'rest';
    } else {
      item.status = item.since === 0 ? 'active' : 'past';
    }
    item.excluded = item.status === 'rest' || (item.status === 'done' && item.since < 6);
    result[key] = item;
  }

  return result;
}

export function selectAutoFocus(mode, sessions, currentImpact) {
  const adaptive = sessions.filter(isAdaptiveSession);
  const statuses = computeFocusStatus(mode, adaptive, currentImpact);
  const ranked = rankImpact(mode, currentImpact);
  const limit = mode === 'letter' ? 3 : 4;
  const focus = [];

  for (const item of ranked) {
    if (item.excess < MIN_EXCESS_MS) continue;
    const st = statuses[item.key];
    if (st && st.excluded) continue;
    focus.push(item.key);
    if (focus.length === limit) break;
  }
  return focus;
}

export function explainFocus(mode, focus, manual, sessions, currentImpact, lang = 'zh') {
  const adaptive = sessions.filter(isAdaptiveSession);
  const statuses = computeFocusStatus(mode, adaptive, currentImpact);
  const result = Object.create(null);
  const isEn = lang === 'en';

  for (const key of focus) {
    const parts = [];
    if (manual) parts.push(isEn ? 'Pinned manually' : '手动指定');
    const item = findFocus(mode, currentImpact, key);
    if (item && item.n >= 1) {
      if (item.exLatSigned != null) {
        const delta = item.exLatSigned;
        if (isEn) {
          parts.push(
            `${fixed(Math.abs(delta), 0)} ms ${delta >= 0 ? 'slower' : 'faster'} than category`
          );
        } else {
          parts.push(`耗时比同类${delta >= 0 ? '慢 ' : '快 '}${fixed(Math.abs(delta), 0)} ms`);
        }
      }
      if (item.exErr >= 2) {
        parts.push(
          isEn
            ? `Error cost +${fixed(item.exErr, 0)} ms`
            : `出错折算 +${fixed(item.exErr, 0)} ms`
        );
      }
      parts.push(
        isEn
          ? `Saves ${fixed(item.impact / 1000, 1)} s / 1k words`
          : `每千词可省 ${fixed(item.impact / 1000, 1)} 秒`
      );
    } else {
      parts.push(isEn ? 'Not enough data yet' : '还没有足够的数据');
    }
    const st = statuses[key];
    if (st && st.since === 0) {
      parts.push(isEn ? `Practiced ${st.run} sessions in a row` : `已连续练了 ${st.run} 组`);
    } else {
      parts.push(isEn ? 'Newly picked' : '这组新选上');
    }
    result[key] = parts.join(' · ');
  }
  return result;
}

export function computeAutoPace(mode, settings, sessions, summaries) {
  if (settings && settings.paceLock && settings.paceLock !== 0) {
    return settings.paceLock;
  }
  const adaptive = sessions.filter(isAdaptiveSession);
  const all = [];
  const same = [];
  const paced = [];

  for (const session of adaptive) {
    const summary = summaries instanceof Map ? summaries.get(session.id) : summaries[session.id];
    if (session.drill || !summary) continue;
    const sample = { record: session, summary };
    all.push(sample);
    if (session.mode !== mode) continue;
    same.push(sample);
    if (session.pace != null && session.pace > 0) paced.push(sample);
  }

  const pool = same.length >= 2 ? same : all;
  const speeds = [];
  const startIdx = pool.length > 5 ? pool.length - 5 : 0;
  for (let i = startIdx; i < pool.length; i++) {
    const speed = pool[i].summary.wpm;
    if (speed > 0 && Number.isFinite(speed)) speeds.push(speed);
  }
  speeds.sort((a, b) => a - b);
  const base = speeds.length ? speeds[Math.floor(speeds.length / 2)] : 40;
  const lower = Math.max(15, paceAsInt(base * 0.92));
  const upper = Math.max(lower, paceAsInt(base * 1.18));
  let candidate = paceAsInt(base * 1.03);

  const targetAcc = (settings && settings.targetAcc) || 96;
  if (paced.length) {
    const last = paced[paced.length - 1];
    const previous = last.record.pace;
    const target = targetAcc * 10;
    if (accTenths(last.summary.acc) < target) {
      candidate = paceAsInt(previous * 0.95);
    } else if (previous < paceAsInt(base) && last.summary.wpm >= base) {
      candidate = paceAsInt(base);
    } else {
      const strong = (sample) =>
        Math.abs(sample.record.pace - previous) < 0.5 &&
        accTenths(sample.summary.acc) >= target + 10;
      candidate =
        paced.length >= 2 && strong(last) && strong(paced[paced.length - 2])
          ? paceAsInt(Math.max(previous + 2, previous * 1.05))
          : paceAsInt(previous);
    }
  }

  return Math.max(lower, Math.min(upper, candidate));
}
