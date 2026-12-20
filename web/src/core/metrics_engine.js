import {
  BIGRAM_CATEGORIES,
  CATEGORY_RATIO,
  DRILL_WORD_COUNT,
  HALF_LIFE_SESSIONS,
  LATENCY_CAP_MS,
  SMOOTHING_K,
  TEST_DURATION_MS,
  isAdaptiveSession,
  isLowerLetter,
  normalizeLayout,
} from './constants.js';
import { bigramCategory, classifyError, relationKind, visibleChar, wordAt } from './keyboard_layout.js';
import { bigramFrequency } from './word_bank.js';

function charAt(text, pos) {
  return pos >= 0 && pos < text.length ? text[pos] : '';
}

function meanOf(values) {
  if (!values.length) return 0;
  let sum = 0;
  for (let i = 0; i < values.length; i++) sum += values[i];
  return sum / values.length;
}

function calcActiveWpm(count, milliseconds) {
  if (!(count > 0 && milliseconds > 0)) return 0;
  const minutes = milliseconds / 60000;
  if (minutes === 0) return 0;
  const wpm = (count / 5) / minutes;
  return Number.isFinite(wpm) ? wpm : 0;
}

class FirstTryPositions {
  constructor(session) {
    this.seen = new Set();
    this.swapped = new Set();
    for (const ev of session.events) {
      if (!ev.bs && ev.ft) this.seen.add(ev.p);
    }
  }
  registerSwap(pos) {
    this.swapped.add(pos);
    return !this.seen.has(pos + 1);
  }
  incomingAlreadyCharged(pos) {
    return this.swapped.has(pos - 1);
  }
}

function matchesSwap(ev, next, kind) {
  return kind === 'ahead' && isLowerLetter(ev.t) && isLowerLetter(next);
}

export function isInWordTransition(prev, target) {
  return isLowerLetter(prev) && isLowerLetter(target);
}

export function computeHesitationThreshold(medianMs) {
  return Math.max(450, medianMs * 2);
}

export function quantileSorted(sorted, q) {
  if (!sorted.length) return 0;
  const clamped = Math.max(0, Math.min(1, q));
  const index = clamped * (sorted.length - 1);
  const first = Math.floor(index);
  const next = Math.min(first + 1, sorted.length - 1);
  return sorted[first] + (sorted[next] - sorted[first]) * (index - first);
}

export function weightedMedian(items) {
  if (!items.length) return null;
  const sorted = items.slice().sort((a, b) => a[0] - b[0]);
  let total = 0;
  for (let i = 0; i < sorted.length; i++) total += sorted[i][1];
  let acc = 0;
  for (let i = 0; i < sorted.length; i++) {
    acc += sorted[i][1];
    if (acc >= total / 2) return sorted[i][0];
  }
  return sorted[sorted.length - 1][0];
}

function makeRawStat() {
  return { n: 0, err: 0, latSum: 0, latN: 0, sLatSum: 0, sLatN: 0 };
}

// Inspect a custom round in isolation, without feeding it into adaptive history.
export function roundStats(record) {
  if (record.mode !== 'custom') return aggregate([record]);
  const letters = Object.create(null);
  for (const ev of record.events) {
    if (ev.bs) continue;
    const key = ev.t.toLowerCase();
    if (!isLowerLetter(key)) continue;
    const stat = letters[key] ??= makeRawStat();
    if (ev.ft) {
      stat.n++;
      if (!ev.ok) stat.err++;
    }
    if (ev.ok && ev.lat != null && ev.lat < LATENCY_CAP_MS) {
      stat.latSum += ev.lat;
      stat.latN++;
    }
  }
  return { letters };
}

export function aggregate(sessions) {
  const result = {
    letters: Object.create(null),
    bigrams: Object.create(null),
    confusions: Object.create(null),
    confMeta: Object.create(null),
    errorKinds: Object.create(null),
    errorExamples: Object.create(null),
    errRate: 0,
    meanLat: 0,
    startLat: 0,
    firstTryLetters: 0,
  };
  let errors = 0;
  let latN = 0;
  let startN = 0;
  let latSum = 0;
  let startSum = 0;

  for (const session of sessions) {
    if (!isAdaptiveSession(session)) continue;
    const layout = normalizeLayout(session.layout);
    const positions = new FirstTryPositions(session);
    for (const ev of session.events) {
      if (ev.bs) continue;
      const target = ev.t;
      const prev = charAt(session.text, ev.p - 1);
      const next = charAt(session.text, ev.p + 1);
      const kind = ev.ok ? 'other' : classifyError(session.text, ev.p, ev.k, layout);

      if (!ev.ok) {
        const cKey = `${target}>${ev.k}`;
        result.confusions[cKey] = (result.confusions[cKey] || 0) + 1;
        if (!result.confMeta[cKey]) {
          result.confMeta[cKey] = { n: 0, ahead: 0, relations: Object.create(null) };
        }
        result.confMeta[cKey].n++;
        if (kind === 'ahead') result.confMeta[cKey].ahead++;
        const rel = relationKind(target, ev.k, null, layout).primary || 'unknown';
        result.confMeta[cKey].relations[rel] = (result.confMeta[cKey].relations[rel] || 0) + 1;
      }

      if (!ev.ft) continue;

      if (!result.letters[target]) result.letters[target] = makeRawStat();
      const letter = result.letters[target];
      letter.n++;
      if (!ev.ok) letter.err++;

      let bigram = null;
      const swap = matchesSwap(ev, next, kind);
      if (isInWordTransition(prev, target)) {
        const bgKey = prev + target;
        if (!result.bigrams[bgKey]) result.bigrams[bgKey] = makeRawStat();
        bigram = result.bigrams[bgKey];
        bigram.n++;
        if (!ev.ok && !swap && !positions.incomingAlreadyCharged(ev.p)) {
          bigram.err++;
        }
      }
      if (swap) {
        const outKey = target + next;
        if (!result.bigrams[outKey]) result.bigrams[outKey] = makeRawStat();
        const outgoing = result.bigrams[outKey];
        outgoing.err++;
        if (positions.registerSwap(ev.p)) outgoing.n++;
      }

      if (isLowerLetter(target)) {
        result.firstTryLetters++;
        if (!ev.ok) errors++;
      }

      if (!ev.ok) {
        result.errorKinds[kind] = (result.errorKinds[kind] || 0) + 1;
        if (!result.errorExamples[kind]) result.errorExamples[kind] = [];
        const examples = result.errorExamples[kind];
        if (examples.length === 6) examples.shift();
        examples.push({
          word: wordAt(session.text, ev.p),
          target,
          typed: ev.k,
          text: `${wordAt(session.text, ev.p)}：${visibleChar(target)}→${visibleChar(ev.k)}`,
        });
      }

      if (!ev.ok || ev.lat == null || ev.lat >= LATENCY_CAP_MS) continue;
      const latency = ev.lat;
      if (isLowerLetter(prev)) {
        letter.latSum += latency;
        letter.latN++;
        if (isLowerLetter(target)) {
          latSum += latency;
          latN++;
        }
      } else if (prev === ' ' && isLowerLetter(target)) {
        letter.sLatSum += latency;
        letter.sLatN++;
        startSum += latency;
        startN++;
      }
      if (bigram) {
        bigram.latSum += latency;
        bigram.latN++;
      }
    }
  }

  if (result.firstTryLetters) result.errRate = errors / result.firstTryLetters;
  if (latN) result.meanLat = latSum / latN;
  if (startN) result.startLat = startSum / startN;
  return result;
}

export function computeSummary(session) {
  const layout = normalizeLayout(session.layout);
  const result = {
    wpm: 0,
    activeWpm: 0,
    acc: 1,
    probeWpm: null,
    probeAcc: null,
    probeChars: 0,
    cv: 0,
    rhythmIqr: 0,
    hesitations: 0,
    medIn: 0,
    meanLat: 0,
    keys: 0,
    ok: 0,
    errors: 0,
    backspaces: 0,
    chars: session.pos || 0,
    durationMs: 0,
    preErrLat: null,
    preErrN: 0,
    maxStreak: 0,
    inLat: null,
    startLat: null,
    startN: 0,
    kinds: Object.create(null),
  };

  let latN = 0;
  let probeKeys = 0;
  let probeOk = 0;
  let streak = 0;
  let latSum = 0;
  let probeLatSum = 0;
  let startSum = 0;
  const latencies = [];
  const inWord = [];
  const inPairs = [];
  const positionLatency = new Map();

  for (const ev of session.events) {
    if (ev.bs) {
      result.backspaces++;
      continue;
    }
    const probe = isAdaptiveSession(session) && charAt(session.parts, ev.p) === 'p';
    if (probe) probeKeys++;
    result.keys++;
    if (!ev.ok) {
      streak = 0;
      if (ev.ft) {
        const kind = classifyError(session.text, ev.p, ev.k, layout);
        result.kinds[kind] = (result.kinds[kind] || 0) + 1;
      }
      continue;
    }

    result.ok++;
    streak++;
    if (streak > result.maxStreak) result.maxStreak = streak;
    if (probe) probeOk++;
    if (ev.lat == null) continue;

    const latency = ev.lat;
    const capped = Math.min(latency, LATENCY_CAP_MS);
    latSum += capped;
    latN++;
    if (probe) {
      probeLatSum += capped;
      result.probeChars++;
    }
    if (!ev.ft || latency >= LATENCY_CAP_MS) continue;

    latencies.push(latency);
    positionLatency.set(ev.p, latency);
    const prev = charAt(session.text, ev.p - 1);
    if (isInWordTransition(prev, ev.t)) {
      inWord.push(latency);
      inPairs.push([latency, bigramCategory(prev, ev.t, layout)]);
    } else if (isLowerLetter(ev.t) && prev === ' ') {
      startSum += latency;
      result.startN++;
    }
  }

  result.meanLat = meanOf(latencies);
  const inMean = meanOf(inWord);
  if (inWord.length) {
    result.inLat = inMean;
    let sumSq = 0;
    for (let i = 0; i < inWord.length; i++) {
      const d = inWord[i] - inMean;
      sumSq += d * d;
    }
    if (inMean !== 0) result.cv = Math.sqrt(sumSq / inWord.length) / inMean;
    const sorted = inWord.slice().sort((a, b) => a - b);
    result.medIn = quantileSorted(sorted, 0.5);
    const threshold = computeHesitationThreshold(result.medIn);
    let hes = 0;
    for (let i = 0; i < inWord.length; i++) {
      if (inWord[i] > threshold) hes++;
    }
    result.hesitations = hes;
  }
  if (result.startN) result.startLat = startSum / result.startN;

  if (inPairs.length >= 6 && result.medIn > 0) {
    const byCategory = { same: [], finger: [], hand: [], alt: [] };
    for (let i = 0; i < inPairs.length; i++) {
      byCategory[inPairs[i][1]].push(inPairs[i][0]);
    }
    const reference = Object.create(null);
    for (const cat of BIGRAM_CATEGORIES) {
      const samples = byCategory[cat];
      if (samples.length >= 5) {
        samples.sort((a, b) => a - b);
        reference[cat] = quantileSorted(samples, 0.5);
      } else {
        reference[cat] = result.medIn * CATEGORY_RATIO[cat];
      }
    }
    const normalized = [];
    for (let i = 0; i < inPairs.length; i++) {
      const ref = reference[inPairs[i][1]];
      normalized.push(inPairs[i][0] / (ref !== 0 ? ref : result.medIn));
    }
    normalized.sort((a, b) => a - b);
    const median = quantileSorted(normalized, 0.5);
    if (median !== 0) {
      result.rhythmIqr = (quantileSorted(normalized, 0.75) - quantileSorted(normalized, 0.25)) / median;
    }
  }

  let preErrorSum = 0;
  for (const ev of session.events) {
    if (ev.bs || !ev.ft || ev.ok) continue;
    let sum = 0;
    let n = 0;
    for (let delta = 1; delta <= 3; delta++) {
      const v = positionLatency.get(ev.p - delta);
      if (v !== undefined) {
        sum += v;
        n++;
      }
    }
    if (n) {
      preErrorSum += sum / n;
      result.preErrN++;
    }
  }
  if (result.preErrN >= 3) result.preErrLat = preErrorSum / result.preErrN;

  const last = session.events.length ? session.events[session.events.length - 1].ts : 0;
  const isTest = session.mode === 'test';
  result.durationMs = Math.round(last);
  if (isTest) result.durationMs = Math.max(TEST_DURATION_MS, result.durationMs);
  result.activeWpm = calcActiveWpm(latN, latSum);
  result.wpm = isTest
    ? (result.durationMs > 0 ? (result.ok / 5) / (result.durationMs / 60000) : 0)
    : result.activeWpm;
  if (!Number.isFinite(result.wpm)) result.wpm = 0;
  if (result.keys) result.acc = result.ok / result.keys;

  if (isTest) {
    result.probeWpm = result.wpm;
    result.probeAcc = result.acc;
  } else {
    if (result.probeChars >= 20) result.probeWpm = calcActiveWpm(result.probeChars, probeLatSum);
    if (probeKeys >= 20) result.probeAcc = probeOk / probeKeys;
  }
  result.errors = result.keys - result.ok;
  result.chars = session.pos || 0;
  return result;
}

export function computeImpact(sessions) {
  const adaptive = sessions.filter(isAdaptiveSession);
  const result = {
    bigrams: Object.create(null),
    letters: Object.create(null),
    categories: Object.create(null),
    errCost: 450,
    meanIn: 190,
    medIn: 190,
  };

  const categorySamples = {
    same: { latency: [], n: 0, errors: 0 },
    finger: { latency: [], n: 0, errors: 0 },
    hand: { latency: [], n: 0, errors: 0 },
    alt: { latency: [], n: 0, errors: 0 },
  };
  const bigramOrder = [];
  const latencyWeights = Object.create(null);
  let inSum = 0;
  let inWeight = 0;
  let errorSum = 0;
  let errorWeight = 0;

  const getBigram = (a, b, layout) => {
    const key = a + b;
    let item = result.bigrams[key];
    if (!item) {
      bigramOrder.push(key);
      item = {
        key,
        n: 0,
        err: 0,
        latSum: 0,
        latN: 0,
        cat: bigramCategory(a, b, layout),
        categoryWeights: Object.create(null),
        exp: 0,
        catErr: 0,
        lat: null,
        latS: 0,
        errS: 0,
        exLatSigned: 0,
        exLat: 0,
        exErr: 0,
        excess: 0,
        freq: 0.05,
        impact: 0,
      };
      result.bigrams[key] = item;
    }
    return item;
  };

  for (let i = 0; i < adaptive.length; i++) {
    const session = adaptive[i];
    const layout = normalizeLayout(session.layout);
    const weight = Math.pow(0.5, (adaptive.length - 1 - i) / HALF_LIFE_SESSIONS);
    const positions = new FirstTryPositions(session);
    const errorPositions = new Set();
    for (const ev of session.events) {
      if (!ev.bs && !ev.ok) errorPositions.add(ev.p);
    }

    for (const ev of session.events) {
      if (ev.bs) continue;
      const prev = charAt(session.text, ev.p - 1);
      const target = ev.t;
      if (!isInWordTransition(prev, target)) continue;
      const category = bigramCategory(prev, target, layout);
      const samples = categorySamples[category];

      if (ev.ft) {
        const bigram = getBigram(prev, target, layout);
        bigram.n += weight;
        bigram.categoryWeights[category] = (bigram.categoryWeights[category] || 0) + weight;
        samples.n += weight;
        if (!ev.ok) {
          const next = charAt(session.text, ev.p + 1);
          const kind = classifyError(session.text, ev.p, ev.k, layout);
          if (matchesSwap(ev, next, kind)) {
            const outgoingCategory = bigramCategory(target, next, layout);
            const outgoing = getBigram(target, next, layout);
            const swappedSamples = categorySamples[outgoingCategory];
            outgoing.err += weight;
            swappedSamples.errors += weight;
            if (positions.registerSwap(ev.p)) {
              outgoing.n += weight;
              outgoing.categoryWeights[outgoingCategory] =
                (outgoing.categoryWeights[outgoingCategory] || 0) + weight;
              swappedSamples.n += weight;
            }
          } else if (!positions.incomingAlreadyCharged(ev.p)) {
            bigram.err += weight;
            samples.errors += weight;
          }
        }
      }

      if (!ev.ok || ev.lat == null) continue;
      if (errorPositions.has(ev.p)) {
        errorSum += weight * Math.min(ev.lat, 3000);
        errorWeight += weight;
        continue;
      }
      if (ev.lat >= LATENCY_CAP_MS) continue;
      const bigram = getBigram(prev, target, layout);
      bigram.latSum += weight * ev.lat;
      bigram.latN += weight;
      if (!latencyWeights[bigram.key]) latencyWeights[bigram.key] = Object.create(null);
      latencyWeights[bigram.key][category] = (latencyWeights[bigram.key][category] || 0) + weight;
      samples.latency.push([ev.lat, weight]);
      inSum += weight * ev.lat;
      inWeight += weight;
    }
  }

  if (inWeight > 0) result.meanIn = inSum / inWeight;
  if (errorWeight >= 5) result.errCost = Math.max(150, errorSum / errorWeight - result.meanIn);

  const allLatencies = [];
  let totalN = 0;
  let totalErrors = 0;
  for (const cat of BIGRAM_CATEGORIES) {
    const s = categorySamples[cat];
    for (let i = 0; i < s.latency.length; i++) allLatencies.push(s.latency[i]);
    totalN += s.n;
    totalErrors += s.errors;
  }
  const medAll = weightedMedian(allLatencies);
  result.medIn = medAll !== null ? medAll : result.meanIn;
  const overallError = totalErrors / Math.max(1, totalN);

  for (const cat of BIGRAM_CATEGORIES) {
    const s = categorySamples[cat];
    const expected = s.latency.length >= 20 ? weightedMedian(s.latency) : result.medIn;
    result.categories[cat] = {
      expectedLatMs: expected,
      errorRate: s.n >= 20 ? s.errors / s.n : overallError,
      weightedN: s.n,
    };
  }

  for (const key of bigramOrder) {
    const b = result.bigrams[key];
    const catKeys = Object.keys(b.categoryWeights);
    const latMap = latencyWeights[key] || Object.create(null);
    const latKeys = Object.keys(latMap);

    if (catKeys.length > 1 || latKeys.length > 1) {
      let dominantWeight = -1;
      let blendedErr = 0;
      for (const cat of BIGRAM_CATEGORIES) {
        const w = b.categoryWeights[cat] || 0;
        if (w <= 0) continue;
        if (w > dominantWeight) {
          dominantWeight = w;
          b.cat = cat;
        }
        if (b.n > 0) blendedErr += result.categories[cat].errorRate * (w / b.n);
      }
      b.catErr = blendedErr;

      const useLatWeights = b.latN > 0;
      const expWeights = useLatWeights ? latMap : b.categoryWeights;
      const expTotal = useLatWeights ? b.latN : b.n;
      let blendedExp = 0;
      if (expTotal > 0) {
        for (const cat of BIGRAM_CATEGORIES) {
          const w = expWeights[cat] || 0;
          if (w > 0) blendedExp += result.categories[cat].expectedLatMs * (w / expTotal);
        }
      }
      b.exp = blendedExp;
    } else {
      if (catKeys.length === 1) b.cat = catKeys[0];
      const baseline = result.categories[b.cat];
      b.exp = baseline.expectedLatMs;
      b.catErr = baseline.errorRate;
    }
    if (b.latN > 0) b.lat = b.latSum / b.latN;
    b.latS = (b.latSum + SMOOTHING_K * b.exp) / (b.latN + SMOOTHING_K);
    b.errS = (b.err + SMOOTHING_K * b.catErr) / (b.n + SMOOTHING_K);
    b.exLatSigned = b.latS - b.exp;
    b.exLat = Math.max(0, b.exLatSigned);
    b.exErr = Math.max(0, b.errS - b.catErr) * result.errCost;
    b.excess = b.exLat + b.exErr;
    b.freq = bigramFrequency(key);
    b.impact = b.freq * b.excess;

    const ch = key[1];
    let l = result.letters[ch];
    if (!l) {
      l = {
        key: ch,
        n: 0,
        err: 0,
        fw: 0,
        impact: 0,
        latSum: 0,
        latN: 0,
        expSum: 0,
        exLatSum: 0,
        exErrSum: 0,
        excess: 0,
        lat: null,
        exp: null,
        exLatSigned: null,
        exErr: 0,
      };
      result.letters[ch] = l;
    }
    l.n += b.n;
    l.err += b.err;
    l.fw += b.freq;
    l.impact += b.impact;
    l.latSum += b.latSum;
    l.latN += b.latN;
    l.expSum += b.exp * b.latN;
    l.exLatSum += b.exLatSigned * b.latN;
    l.exErrSum += b.exErr * b.n;
  }

  for (const ch of Object.keys(result.letters)) {
    const l = result.letters[ch];
    if (l.fw > 0) l.excess = l.impact / l.fw;
    if (l.latN > 0) {
      l.lat = l.latSum / l.latN;
      l.exp = l.expSum / l.latN;
      l.exLatSigned = l.exLatSum / l.latN;
    }
    if (l.n > 0) l.exErr = l.exErrSum / l.n;
  }

  return result;
}

export function extractDrillWords(session, summary) {
  const words = [];
  const severity = new Map();
  const threshold = computeHesitationThreshold(summary.medIn || 0);

  for (const ev of session.events) {
    if (ev.bs) continue;
    const prev = charAt(session.text, ev.p - 1);
    const slow =
      ev.ok &&
      ev.ft &&
      ev.lat != null &&
      ev.lat < LATENCY_CAP_MS &&
      ev.lat > threshold &&
      ev.p > 0 &&
      ev.p < session.text.length &&
      isInWordTransition(prev, ev.t);
    if (ev.ok && !slow) continue;

    const word = wordAt(session.text, ev.p);
    if (!word || ![...word].every(isLowerLetter)) continue;
    let sev = severity.get(word);
    if (!sev) {
      sev = { errors: 0, delay: 0 };
      severity.set(word, sev);
      words.push(word);
    }
    if (!ev.ok) sev.errors++;
    if (slow) sev.delay += ev.lat - threshold;
  }

  if (words.length > DRILL_WORD_COUNT) {
    words.sort((left, right) => {
      const a = severity.get(left);
      const b = severity.get(right);
      if (a.errors !== b.errors) return b.errors - a.errors;
      return b.delay - a.delay;
    });
    words.length = DRILL_WORD_COUNT;
  }
  return words;
}

export function buildItemDetail(sessions, isLetter, key) {
  const result = {
    isLetter,
    key,
    history: [],
    confusions: [],
    topConfusions: [],
    topSlowBigrams: [],
    topSlowWords: [],
  };
  if (!key || key.length !== (isLetter ? 1 : 2)) return result;

  const words = [];
  const wordIndices = new Map();
  const confusionIndices = new Map();
  const entryIndices = new Map();

  for (const session of sessions) {
    if (!isAdaptiveSession(session)) continue;
    const layout = normalizeLayout(session.layout);
    const item = makeRawStat();
    const positions = isLetter ? null : new FirstTryPositions(session);

    for (const ev of session.events) {
      if (ev.bs || !ev.ft) continue;
      const prev = charAt(session.text, ev.p - 1);
      const next = charAt(session.text, ev.p + 1);
      const target = ev.t;
      const hit = isLetter
        ? target === key[0]
        : isInWordTransition(prev, target) && prev === key[0] && target === key[1];
      const kind = ev.ok ? 'other' : classifyError(session.text, ev.p, ev.k, layout);
      const swap = !isLetter && matchesSwap(ev, next, kind);
      const swapHit = swap && target === key[0] && next === key[1];
      const incomingError =
        hit && !ev.ok && !swap && (isLetter || !positions.incomingAlreadyCharged(ev.p));
      const charged = swapHit || incomingError;
      const needsSample = swap && positions.registerSwap(ev.p);
      const sample = hit || (swapHit && needsSample);
      if (!sample && !charged) continue;

      const inWordLatency =
        ev.ok && ev.lat != null && ev.lat < LATENCY_CAP_MS && isInWordTransition(prev, target);
      const word = wordAt(session.text, ev.p);
      let wIdx = wordIndices.get(word);
      if (wIdx === undefined) {
        wIdx = words.length;
        wordIndices.set(word, wIdx);
        words.push([word, makeRawStat()]);
      }
      const stat = words[wIdx][1];

      if (sample) {
        item.n++;
        stat.n++;
      }
      if (charged) {
        item.err++;
        stat.err++;
        const eKey = `${target}\u0000${ev.k}\u0000${kind}`;
        let eIdx = entryIndices.get(eKey);
        if (eIdx === undefined) {
          eIdx = result.confusions.length;
          entryIndices.set(eKey, eIdx);
          result.confusions.push({ target, typed: ev.k, kind, count: 0 });
        }
        result.confusions[eIdx].count++;

        const cLabel = isLetter ? ev.k : `${target}>${ev.k}`;
        let cIdx = confusionIndices.get(cLabel);
        if (cIdx === undefined) {
          cIdx = result.topConfusions.length;
          confusionIndices.set(cLabel, cIdx);
          result.topConfusions.push([cLabel, 0]);
        }
        result.topConfusions[cIdx][1]++;
      } else if (inWordLatency) {
        item.latSum += ev.lat;
        item.latN++;
        stat.latSum += ev.lat;
        stat.latN++;
      }
    }

    if (item.n >= 2) {
      result.history.push({
        sessionId: session.id,
        startedAt: session.startedAt,
        n: item.n,
        err: item.err,
        meanLat: item.latN > 0 ? item.latSum / item.latN : null,
        errRate: item.n > 0 ? item.err / item.n : 0,
      });
    }
  }

  if (isLetter) {
    const impact = computeImpact(sessions);
    for (const [bg, stat] of Object.entries(impact.bigrams)) {
      if (bg[1] === key[0] && stat.n >= 2) {
        result.topSlowBigrams.push([bg, stat.impact]);
      }
    }
    result.topSlowBigrams.sort((a, b) => (b[1] !== a[1] ? b[1] - a[1] : a[0].localeCompare(b[0])));
    if (result.topSlowBigrams.length > 6) result.topSlowBigrams.length = 6;
  }

  result.confusions.sort((a, b) => b.count - a.count);
  if (result.confusions.length > 6) result.confusions.length = 6;
  result.topConfusions.sort((a, b) => b[1] - a[1]);
  if (result.topConfusions.length > 5) result.topConfusions.length = 5;

  words.sort((a, b) => {
    if (a[1].err !== b[1].err) return b[1].err - a[1].err;
    const latA = a[1].latN > 0 ? a[1].latSum / a[1].latN : 0;
    const latB = b[1].latN > 0 ? b[1].latSum / b[1].latN : 0;
    return latB - latA;
  });
  for (const [word, stat] of words) {
    if (!stat.err && !stat.latN) continue;
    result.topSlowWords.push({
      word,
      meanLat: stat.latN > 0 ? stat.latSum / stat.latN : 0,
      n: stat.n,
      err: stat.err,
    });
    if (result.topSlowWords.length === 6) break;
  }

  return result;
}

export function filterSessions(sessions, range = 'all', mode = 'all', nowMs = Date.now()) {
  let list = (sessions || []).slice();
  if (mode && mode !== 'all') {
    list = list.filter((s) => s.mode === mode);
  }
  if (!range || range === 'all') return list;

  if (range === 'today') {
    const start = new Date(nowMs);
    start.setHours(0, 0, 0, 0);
    const cutoff = start.getTime();
    return list.filter((s) => (s.startedAt || 0) >= cutoff);
  }
  if (range === 'last_7_days') {
    const cutoff = nowMs - 7 * 86400000;
    return list.filter((s) => (s.startedAt || 0) >= cutoff);
  }
  if (range === 'last_30_days') {
    const cutoff = nowMs - 30 * 86400000;
    return list.filter((s) => (s.startedAt || 0) >= cutoff);
  }
  if (range === 'last_10_sessions') {
    return list.slice(-10);
  }
  if (range === 'last_30_sessions') {
    return list.slice(-30);
  }
  return list;
}
