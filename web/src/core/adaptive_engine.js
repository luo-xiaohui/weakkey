import {
  MIN_EFFECTIVE_N,
  MIN_EXCESS_LOW_MS,
  thresholdMs,
  accTenths,
  isAdaptiveSession,
  isLowerLetter,
} from './constants.js';
import { HistoryCache } from './metrics_engine.js';
import { wordsForBigram, wordsForLetter } from './word_bank.js';

function findFocus(mode, impact, key) {
  return (mode === 'letter' ? impact.letters : impact.bigrams)[key] ?? null;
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
  if (mode === 'custom') return [];
  const ranked = [];
  const letter = mode === 'letter';
  for (const [key, item] of Object.entries(letter ? impact.letters : impact.bigrams)) {
    if (!(item.nEff >= MIN_EFFECTIVE_N && item.excess >= thresholdMs(impact.medIn) &&
          item.excessLow >= MIN_EXCESS_LOW_MS)) continue;
    if (letter ? !isLowerLetter(key) || !wordsForLetter(key).length : !wordsForBigram(key).length) continue;
    const extreme = impact.medIn > 0 &&
      (item.exLatSigned > impact.medIn || item.errS > Math.max(0.12, 3 * item.catErr));
    const { impact: score, excess, n, impactLow, excessLow } = item;
    ranked.push({ key, impact: score, excess, n, impactLow, excessLow, extreme });
  }
  return ranked.sort((a, b) => b.impactLow - a.impactLow || (a.key < b.key ? -1 : a.key > b.key ? 1 : 0));
}

export function computeFocusStatus(mode, sessions, currentImpact, cache = null) {
  if (mode === 'custom') return Object.create(null);
  const modeSessions = [];
  const runs = new Map();

  for (let i = 0; i < sessions.length; i++) {
    const session = sessions[i];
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

  const result = Object.create(null);
  if (!runs.size) return result;
  cache ??= new HistoryCache();
  cache.sync(sessions);
  for (const [key, run] of runs) {
    const end = modeSessions[run.start];
    const baseImpact = cache.prefix(end);
    const freshN = cache.freshAttempts(end, key);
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

    const wasWeak = start && start.excess > thresholdMs(baseImpact.medIn);
    if (!current || current.n < 4) {
      item.status = 'past';
    } else if (wasWeak && freshN >= 6 && current.nEff >= 4 &&
      ((start.impact > 0 && item.impact <= 0.4 * start.impact) ||
        item.excess <= thresholdMs(currentImpact.medIn))) {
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

function choose(mode, impact, statuses) {
  const limit = mode === 'letter' ? 3 : 4;
  const keys = [];
  let bottleneck = null;
  for (const item of rankImpact(mode, impact)) {
    if (statuses[item.key]?.excluded) continue;
    if (keys.length < limit) keys.push(item.key);
    else if (item.extreme && item.excessLow > (bottleneck?.excessLow ?? 0)) bottleneck = item;
  }
  if (bottleneck) keys[limit - 1] = bottleneck.key;
  return { keys, bottleneck: bottleneck?.key };
}

export function selectAutoFocus(mode, sessions, currentImpact, cache = null) {
  return choose(mode, currentImpact, computeFocusStatus(mode, sessions, currentImpact, cache)).keys;
}

export function explainFocus(mode, focus, manual, sessions, currentImpact, lang = 'zh', cache = null, drill = false) {
  const statuses = computeFocusStatus(mode, sessions, currentImpact, cache);
  const special = manual || drill ? null : choose(mode, currentImpact, statuses).bottleneck;
  const result = Object.create(null);
  const isEn = lang === 'en';

  for (const key of focus) {
    const parts = [];
    const bottleneck = special === key;
    if (bottleneck) parts.push(isEn ? 'Bottleneck focus' : '卡壳攻坚');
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
      parts.push(isEn ? `Practiced ${st.run} session${st.run === 1 ? '' : 's'} in a row` : `已连续练了 ${st.run} 组`);
    } else {
      parts.push(isEn ? 'Newly picked' : '这组新选上');
    }
    result[key] = { bottleneck, text: parts.join(' · ') };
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
