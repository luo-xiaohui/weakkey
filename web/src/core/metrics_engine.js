import {
  BIGRAM_CATEGORIES,
  CATEGORY_RATIO,
  DRILL_WORD_COUNT,
  HALF_LIFE_SESSIONS,
  LATENCY_CAP_MS,
  LAT_SMOOTHING_K,
  ERR_SMOOTHING_K,
  LETTER_LAT_Z,
  BIGRAM_LAT_Z,
  ERR_Z,
  MIN_EXCESS_LOW_MS,
  thresholdMs,
  TEST_DURATION_MS,
  isAdaptiveSession,
  isEnBaselineSession,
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

import {forScope, shuangpin27} from './key_domain.js';
import {classifyZhError, shouldCountAsSwap} from './zh_error_classifier.js';
import {physicalLeaf, leafCategory, fingerInfoOf} from './keyboard_layout.js';
import {logLatency, expBounded, expm1Bounded, decayByKeystrokes} from './deterministic_math.js';
import {lookupSyllable} from './pinyin_tables.js';

const maxKeys=shuangpin27();
const domainOf=s=>forScope(s.track,s.schemeId);
function diagnosis(s,e,i) {
  const units=s.units||[];
  i??=units.findIndex(u=>u.start<=e.p && e.p<(u.end??u.start+u.length));
  const u=units[i];
  return classifyZhError({text:s.text,pos:e.p,typed:e.k,layout:s.layout,scheme:s.schemeId,
    syllable:u?.syllable,unitStart:u?.start,unitLength:u?.length??(u?.end-u?.start),prevSyllable:units[i-1]?.syllable});
}
function outgoing(s,e,next) {
  return !e.ok && shouldCountAsSwap(diagnosis(s,e),domainOf(s).pairIndex(e.t,next)>=0);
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

// Letter groups and isolated decks are typed like English words, so the same error classes apply. Only their
// own pages may read them this way: the English model must never see them.
export const asPlainRound = (record) => ({ ...record, track: 'en', schemeId: 'none', source: 'builtin' });

// Inspect a custom round in isolation, without feeding it into adaptive history.
export function roundStats(record) {
  if(capabilities(record.track).isChinese || capabilities(record.track).isCode)
    return {letters:heatmapV3([record],{...record,partitionId:record.partitionId??(record.source==='sandbox'?record.bankHash??record.bankId??'sandbox':'')})};
  if (record.track === 'keys' || record.source === 'sandbox') record = asPlainRound(record);
  if (record.mode === 'affix') record = { ...record, mode: 'letter' };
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
  return appendAggregate(sessions, {});
}

function appendAggregate(sessions, state) {
  const result = state.result ??= {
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
  let { errors = 0, latN = 0, startN = 0, latSum = 0, startSum = 0 } = state;

  for (const session of sessions) {
    if (!isAdaptiveSession(session) || !isEnBaselineSession(session)) continue;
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
      const swap = outgoing(session,ev,next);
      if ((domainOf(session).pairIndex(prev,target)>=0)) {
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

      if (domainOf(session).contains(target)) {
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
      if (domainOf(session).contains(prev)) {
        letter.latSum += latency;
        letter.latN++;
        if (domainOf(session).contains(target)) {
          latSum += latency;
          latN++;
        }
      } else if (prev === ' ' && domainOf(session).contains(target)) {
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

  Object.assign(state, { errors, latN, startN, latSum, startSum });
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
    const probe = isAdaptiveSession(session) && !session.drill && charAt(session.parts || '', ev.p) === 'p';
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
    if ((domainOf(session).pairIndex(prev,ev.t)>=0)) {
      inWord.push(latency);
      inPairs.push([latency, bigramCategory(prev, ev.t, layout)]);
    } else if (domainOf(session).contains(ev.t) && prev === ' ') {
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

  if (isTest && probeKeys === result.keys && !session.drill) {
    result.probeWpm = result.wpm;
    result.probeAcc = result.acc;
  } else {
    if (result.probeChars >= 20) result.probeWpm = calcActiveWpm(result.probeChars, probeLatSum);
    if (probeKeys >= 20) result.probeAcc = probeOk / probeKeys;
  }
  result.errors = result.keys - result.ok;
  result.chars = session.pos || 0;
  result.completedUnits=completedUnits(session);
  result.speedUnit=capabilities(session.track||'en').speedUnit;
  result.speed=result.wpm;
  result.probeSpeed=result.probeWpm??0;
  result.codeErrors={};
  result.keysPerUnit=0;
  if(result.speedUnit!=='Wpm') {
    result.speed=result.durationMs?result.completedUnits*60000/result.durationMs:0;
    let end=0,probe=0,keys=0,ms=0;
    for(const u of session.units||[]) if(finished(session,u)) {
      end=Math.max(end,u.start+u.length||u.end);
      if(session.parts?.[u.start]==='p') probe++;
    }
    if(session.track==='code'&&!session.units?.length) end=result.completedUnits;
    const count=k=>result.codeErrors[k]=(result.codeErrors[k]||0)+1;
    for(const e of session.events) {
      if(e.p>=0&&e.p<end) {
        if(!e.bs) keys++;
        if(session.parts?.[e.p]==='p') ms+=e.dt||0;
      }
      if(session.track==='code'&&e.ft&&!e.bs) {
        const kind=classifyCodeError(e.t,e.k);
        if(kind) count(kind);
        if(e.ok&&sameHandShift(e.t,e.sh,session.layout)) count('same_hand_shift');
      }
    }
    result.keysPerUnit=result.completedUnits?keys/result.completedUnits:0;
    result.probeSpeed=session.drill?0:isTest?result.speed:ms?probe*60000/ms:0;
  }
  if(result.speedUnit!=='Wpm' && probeKeys>0)result.probeAcc=probeOk/probeKeys;
  result.hasProbe=result.probeSpeed>0 && result.probeChars>0 && isAdaptiveSession(session) && !session.drill;
  return result;
}

// Match the desktop's binary64 decay factors even on engines with different pow implementations.
const DECAY = [1, 0.9170040432046712, 0.8408964152537145, 0.7711054127039704,
  0.7071067811865476, 0.6484197773255048, 0.5946035575013605, 0.5452538663326288];
const pairKeys = Array.from({ length: maxKeys.pairCount }, (_, i) =>
  maxKeys.scalarAt(Math.floor(i/maxKeys.size))+maxKeys.scalarAt(i%maxKeys.size));
const incomingFrequency = Object.create(null);
for (const key of pairKeys) {
  if(key.includes(";")) continue;
  const ch = key[1];
  incomingFrequency[ch] = (incomingFrequency[ch] ?? 0) + bigramFrequency(key);
}
const ATTEMPT = 1;
const ERROR = 2;

// Decode strings and classify swaps only once per immutable completed record.
function featuresOf(session) {
  const positions = new FirstTryPositions(session);
  const errors = new Set();
  let firstErrors = 0;
  for (const ev of session.events) {
    if (ev.bs || ev.ok) continue;
    errors.add(ev.p);
    if (ev.ft) firstErrors++;
  }
  // A swap can produce both an outgoing charge and an incoming attempt.
  const size = session.events.length + firstErrors;
  const pairs = new Uint16Array(size);
  const cats = new Uint8Array(size);
  const flags = new Uint8Array(size);
  const lat = new Float64Array(size);
  const recovery = [];
  const fresh = Object.create(null);
  let count = 0;
  function add(a, b, bits, latency) {
    const pair = maxKeys.pairIndex(a,b);
    pairs[count] = pair;
    cats[count] = BIGRAM_CATEGORIES.indexOf(bigramCategory(a, b, session.layout));
    flags[count] = bits;
    lat[count++] = latency;
    if (!session.drill && (bits & ATTEMPT)) {
      const key = pairKeys[pair];
      fresh[key] = (fresh[key] || 0) + 1;
      fresh[b] = (fresh[b] || 0) + 1;
    }
  }
  for (const ev of session.events) {
    if (ev.bs) continue;
    const prev = charAt(session.text, ev.p - 1);
    let bits = ev.ft ? ATTEMPT : 0;
    if (ev.ft && !ev.ok) {
      const next = charAt(session.text, ev.p + 1);
      if (outgoing(session,ev,next)) {
        add(ev.t, next, ERROR | (positions.registerSwap(ev.p) ? ATTEMPT : 0), -1);
      } else if (!positions.incomingAlreadyCharged(ev.p)) bits |= ERROR;
    }
    if (!(domainOf(session).pairIndex(prev,ev.t)>=0)) continue;
    let latency = -1;
    if (ev.ok && ev.lat != null) {
      if (errors.has(ev.p)) recovery.push(Math.min(ev.lat, 3000));
      else if (!errors.has(ev.p - 1) && ev.lat < LATENCY_CAP_MS) latency = ev.lat;
    }
    if (bits || latency >= 0) add(prev, ev.t, bits, latency);
  }
  return { pairs, cats, flags, lat, count, recovery, fresh };
}

// A single ordering serves all four categories, the pooled median and every prefix.
// Ties follow category then session order, as in the stable desktop median.
function sortedLatencies(features, start = 0, previous = null) {
  const added = [];
  for (let i = start; i < features.length; i++) {
    const f = features[i];
    if (!f) continue;
    for (let j = 0; j < f.count; j++) {
      if (f.lat[j] >= 0) added.push({ value: f.lat[j], cat: f.cats[j], index: i });
    }
  }
  added.sort((a, b) => a.value - b.value || a.cat - b.cat || a.index - b.index);
  // Merge only the new suffix. Keep fractional latencies exact, with two
  // category bits in each session tag for sequential median scans.
  const old = previous?.tags.length ?? 0;
  if (previous && !added.length) return previous;
  const values = new Float64Array(old + added.length);
  const tags = new Uint32Array(values.length);
  let j = 0;
  for (let i = 0; i < old; i++) {
    const value = previous.values[i], tag = previous.tags[i];
    while (j < added.length && (added[j].value < value ||
           (added[j].value === value && added[j].cat < (tag & 3)))) {
      values[i + j] = added[j].value;
      tags[i + j] = added[j].index * 4 + added[j].cat;
      j++;
    }
    values[i + j] = value;
    tags[i + j] = tag;
  }
  for (; j < added.length; j++) {
    values[old + j] = added[j].value;
    tags[old + j] = added[j].index * 4 + added[j].cat;
  }
  return { values, tags };
}

// Completed records are immutable. Object identity also detects replacement
// by an imported record with the same id. Prefix lengths include custom rows.
export class HistoryCache {
  // The English model covers one layout: a key that is weak on Dvorak says nothing about QWERTY.
  // Summaries still cover every round. Without a layout all of them count.
  constructor(layout = null) {
    this.layout = layout;
    this.clear();
  }

  setLayout(layout) {
    if (layout === this.layout) return;
    this.layout = layout;
    this.clear();
  }

  covers(session) {
    return isAdaptiveSession(session) && isEnBaselineSession(session) &&
      (!this.layout || normalizeLayout(session.layout) === this.layout);
  }

  clear() {
    this.records = [];
    this.eventCounts = [];
    this.aggregateState = {};
    this.previous = null;
    this.summaries = new Map();
    this.features = [];
    this.sorted = sortedLatencies([]);
    this.prefixes = new Map();
    this.current = null;
  }

  sync(sessions) {
    let common = 0;
    while (common < this.records.length && common < sessions.length &&
           this.records[common] === sessions[common] &&
           Boolean(this.features[common]) === this.covers(sessions[common]) &&
           this.eventCounts[common] === sessions[common].events.length) common++;
    if (common === this.records.length && common === sessions.length) return;
    this.previous = common === this.records.length && this.current ? { end: common, model: this.current } : null;
    if (common < this.records.length) {
      this.aggregateState = {};
      for (const end of this.prefixes.keys()) if (end > common) this.prefixes.delete(end);
      for (let i = common; i < this.records.length; i++) this.summaries.delete(this.records[i].id);
      this.sorted = null;
      this.eventCounts.length = this.features.length = this.records.length = common;
    }
    this.current = null;
    for (let i = common; i < sessions.length; i++) {
      const s = sessions[i];
      this.records.push(s);
      this.eventCounts.push(s.events.length);
      this.summaries.set(s.id, computeSummary(s));
      const f = this.covers(s) ? featuresOf(s) : null;
      this.features.push(f);
    }
    this.sorted = sortedLatencies(this.features, this.sorted ? common : 0, this.sorted);
  }

  aggregate() {
    const state = this.aggregateState;
    if (state.end !== this.records.length) {
      appendAggregate(this.records.slice(state.end ?? 0), state);
      state.end = this.records.length;
    }
    return state.result;
  }

  freshAttempts(start, key) {
    let count = 0;
    for (let i = start; i < this.features.length; i++) count += this.features[i]?.fresh[key] ?? 0;
    return count;
  }

  prefix(end) {
    if (end < 0 || end > this.records.length) throw new RangeError('Invalid history prefix');
    if (end === this.records.length) return this.current ??= buildImpact(this.features, this.sorted, end);
    if (this.prefixes.has(end)) return this.prefixes.get(end);
    const model = this.previous?.end === end ? this.previous.model : buildImpact(this.features, this.sorted, end);
    this.prefixes.set(end, model);
    if (this.prefixes.size > 64) this.prefixes.delete(Math.min(...this.prefixes.keys()));
    return model;
  }
}

export function computeImpact(sessions, cache = null) {
  if (cache) {
    cache.sync(sessions);
    return cache.prefix(sessions.length);
  }
  const features = sessions.map(s => isAdaptiveSession(s) && isEnBaselineSession(s) ? featuresOf(s) : null);
  return buildImpact(features, sortedLatencies(features), features.length);
}

function finish(item, sum, sqSum, exp, signed, freq, model, zLat) {
  const { n, w2, latN, latW2, catErr } = item;
  item.nEff = w2 > 0 ? n * n / w2 : 0;
  item.latNEff = latW2 > 0 ? latN * latN / latW2 : 0;
  const mean = latN > 0 ? sum / latN : 0;
  const rawVar = latN > 0 ? Math.max(0, sqSum / latN - mean * mean) : 0;
  const prior = 0.35 * exp;
  const postVar = (latN * rawVar + LAT_SMOOTHING_K * (prior * prior)) / (latN + LAT_SMOOTHING_K);
  item.seLat = Math.sqrt(postVar * latW2) / (latN + LAT_SMOOTHING_K);
  item.errS = (item.err + ERR_SMOOTHING_K * catErr) / (n + ERR_SMOOTHING_K);
  item.seErr = Math.sqrt(Math.max(0, item.errS * (1 - item.errS)) * w2) /
    (n + ERR_SMOOTHING_K) * model.errCost;
  item.exLatSigned = signed;
  item.exLat = Math.max(0, signed ?? 0);
  item.exErr = Math.max(0, item.errS - catErr) * model.errCost;
  item.excess = item.exLat + item.exErr;
  item.impact = freq * item.excess;
  const latMargin = zLat * item.seLat;
  const errMargin = ERR_Z * item.seErr;
  item.excessLow = Math.max(0, item.excess - Math.sqrt(latMargin * latMargin + errMargin * errMargin));
  item.impactLow = freq * item.excessLow;
  const threshold = thresholdMs(model.medIn);
  item.needsRetest = item.excess >= threshold && item.excessLow < MIN_EXCESS_LOW_MS && n >= 2;
}

function buildImpact(features, sorted, end) {
  const result = {
    bigrams: Object.create(null), letters: Object.create(null), categories: Object.create(null),
    errCost: 450, meanIn: 190, medIn: 190,
  };
  const samples = BIGRAM_CATEGORIES.map(() => ({ count: 0, n: 0, errors: 0 }));
  const byPair = new Array(maxKeys.pairCount);
  const attemptWeights = new Float64Array(maxKeys.pairCount * 4);
  const latWeights = new Float64Array(maxKeys.pairCount * 4);
  const targets = new Array(maxKeys.pairCount);
  const order = [];
  const weights = new Float64Array(end);
  const recoveries = [];
  let inSum = 0, inWeight = 0, errorWeight = 0;
  for (let i = end - 1, age = 0; i >= 0; i--) {
    if (!features[i]) continue;
    weights[i] = DECAY[age % HALF_LIFE_SESSIONS] * 2 ** -Math.floor(age / HALF_LIFE_SESSIONS);
    age++;
  }
  for (let i = 0; i < end; i++) {
    const f = features[i];
    if (!f) continue;
    const w = weights[i];
    for (const value of f.recovery) {
      recoveries.push([value, w]);
      errorWeight += w;
    }
    for (let j = 0; j < f.count; j++) {
      const id = f.pairs[j], c = f.cats[j];
      const sample = samples[c];
      let b = byPair[id];
      if (!b) {
        const key = pairKeys[id];
        order.push(id);
        b = byPair[id] = result.bigrams[key] = {
          key, n: 0, err: 0, w2: 0, latSum: 0, latN: 0, latSqSum: 0, latW2: 0,
          cat: BIGRAM_CATEGORIES[c], categoryWeights: Object.create(null), exp: 0, catErr: 0, lat: null,
        };
      }
      if (f.flags[j] & ATTEMPT) {
        b.n += w;
        b.w2 += w * w;
        attemptWeights[id * 4 + c] += w;
        sample.n += w;
      }
      if (f.flags[j] & ERROR) {
        b.err += w;
        sample.errors += w;
      }
      const lat = f.lat[j];
      if (lat < 0) continue;
      b.latSum += w * lat;
      b.latN += w;
      b.latSqSum += w * lat * lat;
      b.latW2 += w * w;
      latWeights[id * 4 + c] += w;
      sample.count++;
      inSum += w * lat;
      inWeight += w;
    }
  }
  if (inWeight > 0) result.meanIn = inSum / inWeight;
  const totals = new Float64Array(5), acc = new Float64Array(5);
  const med = [null, null, null, null, null];
  const { tags, values } = sorted;
  for (let j = 0; j < tags.length; j++) {
    const index = tags[j] >>> 2;
    if (index >= end) continue;
    totals[tags[j] & 3] += weights[index];
    totals[4] += weights[index];
  }
  for (let j = 0; j < tags.length; j++) {
    const index = tags[j] >>> 2, c = tags[j] & 3;
    if (index >= end) continue;
    const w = weights[index];
    acc[c] += w;
    acc[4] += w;
    if (acc[c] >= totals[c] / 2) med[c] ??= values[j];
    if (acc[4] >= totals[4] / 2) med[4] ??= values[j];
  }
  result.medIn = med[4] ?? result.meanIn;
  if (errorWeight >= 5) {
    result.errCost = Math.min(1200, Math.max(150, weightedMedian(recoveries) - result.medIn));
  }
  const overall = samples.reduce((n, s) => n + s.errors, 0) /
    Math.max(1, samples.reduce((n, s) => n + s.n, 0));
  samples.forEach((s, c) => {
    result.categories[BIGRAM_CATEGORIES[c]] = {
      expectedLatMs: s.count >= 20 ? med[c] : result.medIn,
      errorRate: s.n >= 20 ? s.errors / s.n : overall, weightedN: s.n,
    };
  });
  const skewGap = Math.max(0, result.meanIn - result.medIn);
  for (const id of order) {
    const b = byPair[id], key = b.key;
    const latMap = Object.create(null);
    for (let c = 0; c < 4; c++) {
      const at = id * 4 + c;
      if (attemptWeights[at]) b.categoryWeights[BIGRAM_CATEGORIES[c]] = attemptWeights[at];
      if (latWeights[at]) latMap[BIGRAM_CATEGORIES[c]] = latWeights[at];
    }
    const catKeys = Object.keys(b.categoryWeights);
    const latKeys = Object.keys(latMap);

    if (catKeys.length > 1 || latKeys.length > 1 ||
        (catKeys.length && latKeys.length && catKeys[0] !== latKeys[0])) {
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
      b.cat = catKeys[0] ?? latKeys[0] ?? b.cat;
      const baseline = result.categories[b.cat];
      b.exp = baseline.expectedLatMs;
      b.catErr = baseline.errorRate;
    }
    if (b.latN > 0) b.lat = b.latSum / b.latN;
    b.latS = (b.latSum + LAT_SMOOTHING_K * b.exp) / (b.latN + LAT_SMOOTHING_K);
    b.freq = bigramFrequency(key);
    const signed = (b.latSum - b.latN * (b.exp + skewGap)) / (b.latN + LAT_SMOOTHING_K);
    finish(b, b.latSum, b.latSqSum, b.exp, signed, b.freq, result, BIGRAM_LAT_Z);
    const ch = key[1];
    const l = result.letters[ch] ??= {
      key: ch, n: 0, err: 0, fw: incomingFrequency[ch]??0, w2: 0, latW2: 0, latSum: 0, latN: 0, expSum: 0,
      resSum: 0, resSqSum: 0, catErr: 0, lat: null, exp: null,
    };
    targets[id] = l;
    l.n += b.n;
    l.w2 += b.w2;
    l.err += b.err;
    l.catErr += b.catErr * b.n;
    l.latSum += b.latSum;
    l.latN += b.latN;
    l.latW2 += b.latW2;
    l.expSum += b.exp * b.latN;
  }
  // Only truncate after pooling signed residuals from all incoming transitions.
  for (let i = 0; i < end; i++) {
    const f = features[i];
    if (!f) continue;
    for (let j = 0; j < f.count; j++) {
      if (f.lat[j] < 0) continue;
      const b = byPair[f.pairs[j]];
      const l = targets[f.pairs[j]];
      const r = f.lat[j] - b.exp;
      l.resSum += weights[i] * r;
      l.resSqSum += weights[i] * r * r;
    }
  }
  for (const l of Object.values(result.letters)) {
    if (l.latN > 0) {
      l.lat = l.latSum / l.latN;
      l.exp = l.expSum / l.latN;
    }
    if (l.n > 0) l.catErr /= l.n;
    const signed = l.latN > 0 ? (l.resSum - l.latN * skewGap) / (l.latN + LAT_SMOOTHING_K) : null;
    finish(l, l.resSum, l.resSqSum, l.exp ?? result.medIn, signed, l.fw, result, LETTER_LAT_Z);
    l.exLatSum = l.resSum;
    l.exErrSum = l.exErr * l.n;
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
      (domainOf(session).pairIndex(prev,ev.t)>=0);
    if (ev.ok && !slow) continue;

    const word = wordAt(session.text, ev.p);
    if (!word || ![...word].every(c=>domainOf(session).contains(c))) continue;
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

export function buildItemDetail(sessions, isLetter, key, model = null) {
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
    if (!isAdaptiveSession(session) || !isEnBaselineSession(session)) continue;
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
        : (domainOf(session).pairIndex(prev,target)>=0) && prev === key[0] && target === key[1];
      const kind = ev.ok ? 'other' : classifyError(session.text, ev.p, ev.k, layout);
      const swap = !isLetter && outgoing(session,ev,next);
      const swapHit = swap && target === key[0] && next === key[1];
      const incomingError =
        hit && !ev.ok && !swap && (isLetter || !positions.incomingAlreadyCharged(ev.p));
      const charged = swapHit || incomingError;
      const needsSample = swap && positions.registerSwap(ev.p);
      const sample = hit || (swapHit && needsSample);
      if (!sample && !charged) continue;

      const inWordLatency =
        ev.ok && ev.lat != null && ev.lat < LATENCY_CAP_MS && (domainOf(session).pairIndex(prev,target)>=0);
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
    const impact = model ?? computeImpact(sessions);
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

import {V3,MIN_EFFECTIVE_N} from './constants.js';
import {isValidTrackScheme,capabilities,defaultSchemeForTrack} from './canonical_v3.js';
import {referenceFrequency} from './reference_frequency.js';

// Eleven Float64 slots: timed weight, its squares, log sum, log squares, attempts, their squares, errors,
// clock, raw attempts, expected log sum, expected errors. A pool expects nothing, so it holds plain values.
// Reads materialize a decayed copy so polling cannot change rounding or subsequent estimates.
const emptyMoment=()=>new Float64Array(11);
function materialize(m,k) {
  const d=decayByKeystrokes(k-m[7]);
  for(let i=0;i<11;i++) if(i!==7&&i!==8) m[i]*=i===1||i===5?d*d:d;
  m[7]=k;
  return m;
}
function observe(m,k,y,error,mu=0,p=0) {
  materialize(m,k);
  m[4]++; m[5]++; m[6]+=Number(error)-p; m[8]++; m[10]+=p;
  if(y>0) { const r=y-mu; m[0]++; m[1]++; m[2]+=r; m[3]+=r*r; m[9]+=mu; }
}
function baseline(m,parent,lat,err) {
  return [(m[2]+lat*parent[0])/(m[0]+lat),(m[6]+err*parent[1])/(m[4]+err)];
}
function medianBin(hist,fallback) {
  let n=0;
  for(const v of hist) n+=v;
  if(!n) return fallback;
  for(let i=0;i<hist.length;i++) if((n-=2*hist[i])<=0) return i;
}
function reason(m,common,h,letter=false,kLat=LAT_SMOOTHING_K) {
  const [w,w2,sum,sq,n,n2,errors]=m;
  const mu=w?m[9]/w:common[0],rate=n?m[10]/n:0;
  const b=expBounded(mu), delta=sum/(w+kLat);
  const latencyDeltaMs=b*expm1Bounded(delta);
  const errorCostMs=Math.max(0,errors/(n+ERR_SMOOTHING_K))*h.errCost;
  const variance=(Math.max(0,sq-(w?sum*sum/w:0))+kLat*V3.sigma0**2)/(w+kLat);
  const latMargin=(letter?LETTER_LAT_Z:BIGRAM_LAT_Z)*V3.latSeScale*b*Math.sqrt(variance*w2)/(w+kLat);
  const p=rate+errors/(n+ERR_SMOOTHING_K);
  const errMargin=ERR_Z*h.errCost*Math.sqrt(Math.max(0,p*(1-p))*n2)/(n+ERR_SMOOTHING_K);
  const excess=Math.max(0,latencyDeltaMs)+errorCostMs;
  const excessLowMs=Math.max(0,excess-Math.sqrt(latMargin*latMargin+errMargin*errMargin));
  const effectiveN=n2?n*n/n2:0;
  const tier=excess<thresholdMs(h.medIn)?'explore':
    effectiveN>=MIN_EFFECTIVE_N && excessLowMs>=MIN_EXCESS_LOW_MS?'train':'needsRetest';
  return {baseline:b,predicted:expBounded(mu+delta),latencyDeltaMs,errorCostMs,
    excessLowMs,effectiveN,attempts:n,errors:errors+m[10],tier};
}

const plainKeys="\x601234567890-=[]\\;',./abcdefghijklmnopqrstuvwxyz";
const shiftedKeys="~!@#$%^&*()_+{}|:\"<>?ABCDEFGHIJKLMNOPQRSTUVWXYZ";
function physical(t) {
  const i=shiftedKeys.indexOf(t);
  return i<0?t:plainKeys[i];
}
export function classifyCodeError(t,k) {
  if(!t||!k||t===k) return '';
  if(physical(t)===k) return 'shift_missed';
  if(physical(k)===t) return 'shift_extra';
  return '()[]{}<>'.includes(t)&&'()[]{}<>'.includes(k)?'bracket_mismatch':'';
}
export function sameHandShift(t,sh,layout) {
  if(physical(t)===t || !['L','R'].includes(sh)) return false;
  return fingerInfoOf(physical(t),layout)?.hand===(sh==='L'?'left':'right');
}
function finished(s,u) {
  const n=u.length??u.end-u.start;
  return u.start>=0 && n>0 && u.start+n<=s.pos && u.start+n<=s.text.length;
}
export function completedUnits(s) {
  if(!s.track || s.track==='en'||s.track==='keys'||(s.track==='code'&&!s.units?.length)) return Math.max(0,Math.min(s.pos||0,s.text.length));
  return (s.units||[]).filter(u=>finished(s,u)).length;
}
export function channelsAt(track,text,p,u) {
  const a=text[p-1],t=text[p],ids=[];
  if(track==='code') {
    const sym=c=>c>' ' && c<='~' && !/[a-z]/i.test(c);
    if(sym(t)) ids.push('sym:'+t);
    if(sym(a)&&sym(t)) ids.push('cpair:'+a+t);
    return ids;
  }
  if(t===' ') return ids;
  ids.push(t);
  if(!track || track==='en') {
    if(p && a!==' ') ids.push(a+t);
    return ids;
  }
  const info=u&&lookupSyllable(u.syllable);
  if(!info) return ids;
  const i=p-u.start;
  if(track==='zh-quanpin') {
    ids.push('dim:'+(i<info.initial.length?info.initialId:24+info.finalId));
    if(!info.initial && !i) ids.push('dim:23');
    ids.push('syl:'+u.syllable);
  } else if(track==='zh-shuangpin') {
    if(i) ids.push('final:'+t+':'+info.final);
    if(p && a!==' ') ids.push((i?'in_syllable:':'cross_syllable:')+a+t);
  }
  return ids;
}
export function sessionChannels(s) {
  let j=0;
  const units=s.units||[];
  return Array.from(s.text,(_,p)=>{
    while(j<units.length && (units[j].start+units[j].length||units[j].end)<=p) j++;
    return channelsAt(s.track,s.text,p,units[j]?.start<=p?units[j]:null);
  });
}
export function recordScope(s) {
  const track=s.track||'en';
  return {track,schemeId:s.schemeId||defaultSchemeForTrack(track),layout:s.layout||'qwerty',
    partitionId:s.partitionId||(s.source==='sandbox'?s.bankHash||s.bankId||'sandbox':'')};
}
export function unitExcess(u) {return Math.max(0,u.latencyDeltaMs)+u.errorCostMs;}

export function matchesWeaknessSubTab(track,i,k) {
  if(!Number.isInteger(i)||i<0||i>2) return false;
  const key=k.length===1&&k!==' ';
  if(track==='en')return i===0?key:i===1&&k.length===2&&!k.includes(' ');
  if(track==='keys')return i===0&&key;
  if(track==='zh-quanpin')return i===0?key:k.startsWith(i===1?'dim:':'syl:');
  if(track==='zh-shuangpin')return i===0?key||k.startsWith('final:'):k.startsWith(i===1?'in_syllable:':'cross_syllable:');
  return track==='code'&&k.startsWith(['sym:','cpair:','shift:'][i]);
}

export function computeTrackBaseStats(sessions) {
  const r={latSum:0,latN:0,meanKeyLatMs:null,firstKeyExtraMs:null,symbolExtraMs:null,
    firstTryN:0,firstTryErrors:0,confusions:{},phonetic:{counts:{}},
    shiftMissed:0,shiftExtra:0,bracketMismatch:0,other:0,leftShift:0,rightShift:0,
    sameHandShift:0,unknownShift:0,sameHandBySymbol:{}};
  let first=0,fn=0,sym=0,sn=0,plain=0,pn=0;
  const inc=(obj,key)=>obj[key]=(obj[key]||0)+1;
  for(const s of sessions) {
    if(!isAdaptiveSession(s)) continue;
    const code=s.track==='code',zh=capabilities(s.track).isChinese,units=s.units||[];
    let i=0;
    for(const e of s.events) {
      const t=s.text[e.p];
      if(!e.ft||e.bs||!t) continue;
      r.firstTryN++;
      const symbol=t>' '&&t<='~'&&!/[a-z]/i.test(t);
      if(!e.ok) {
        r.firstTryErrors++;
        inc(r.confusions[t]??={},e.k);
        if(code) inc(r,({shift_missed:'shiftMissed',shift_extra:'shiftExtra',bracket_mismatch:'bracketMismatch'})[classifyCodeError(t,e.k)]||'other');
        else if(zh&&t!==' ') {
          while(i<units.length&&(units[i].end??units[i].start+units[i].length)<=e.p)i++;
          if(units[i]?.start<=e.p) {
            const kind=diagnosis(s,e,i).phonetic;
            if(kind!=='none')inc(r.phonetic.counts,kind);
          }
        }
        continue;
      }
      if(code&&physical(t)!==t) {
        inc(r,e.sh==='L'?'leftShift':e.sh==='R'?'rightShift':'unknownShift');
        if(sameHandShift(t,e.sh,s.layout)) {
          r.sameHandShift++;
          if(symbol)inc(r.sameHandBySymbol,t);
        }
      }
      if(!e.p||t<=' '||!(e.dt>0&&e.dt<=2000))continue;
      if(s.text[e.p-1]<=' ') {first+=e.dt;fn++;continue;}
      r.latSum+=e.dt;r.latN++;
      if(code) {
        if(symbol){sym+=e.dt;sn++;}
        else {plain+=e.dt;pn++;}
      }
    }
  }
  if(r.latN)r.meanKeyLatMs=r.latSum/r.latN;
  if(fn&&r.latN)r.firstKeyExtraMs=first/fn-r.meanKeyLatMs;
  if(sn&&pn)r.symbolExtraMs=sym/sn-plain/pn;
  return r;
}

export function matchesUnitEvent(s,e,key,channels) {
  const t=s.text[e.p];
  if(!t||e.bs||!e.ft||!isAdaptiveSession(s))return false;
  if(key.startsWith('shift:'))return s.track==='code'&&physical(t)!==t&&['L','R'].includes(e.sh)&&
    (key==='shift:'+e.sh||(key==='shift:same_hand'&&sameHandShift(t,e.sh,s.layout)));
  return channels[e.p]?.includes(key);
}

export function heatmapV3(sessions,{layout='qwerty',track='en',schemeId='none',partitionId=''}) {
  const out={};
  for(const s of sessions) {
    if((s.layout??'qwerty')!==layout||(s.track??'en')!==track||(s.schemeId??'none')!==schemeId||
       recordScope(s).partitionId!==partitionId) continue;
    for(const e of s.events) if(e.ft&&!e.bs&&(s.text?.[e.p]||e.t)) {
      const v=out[physical(s.text?.[e.p]||e.t)]??={n:0,err:0,latN:0,latSum:0};
      v.n++; if(!e.ok) v.err++;
      if(e.ok&&e.lat>0&&e.lat<LATENCY_CAP_MS) {v.latN++;v.latSum+=e.lat;}
    }
  }
  return out;
}
export function zhErrorCounts(sessions,key) {
  const counts=new Map();
  for(const s of sessions) if(isAdaptiveSession(s) && capabilities(s.track).isChinese) {
    const channels=sessionChannels(s),words=(s.displayText||"").split(' ');
    for(const e of s.events) if(e.ft&&!e.ok&&!e.bs&&(!key||channels[e.p]?.includes(key))) {
      const u=s.units?.find(v=>v.start<=e.p&&e.p<(v.start+v.length||v.end));
      if(words[u?.word]) counts.set(words[u.word],(counts.get(words[u.word])||0)+1);
    }
  }
  return counts;
}
export function extractZhErrorWords(sessions,key) {
  const counts=zhErrorCounts(sessions,key);
  return [...counts.keys()].sort((a,b)=>counts.get(b)-counts.get(a)||(a<b?-1:1));
}
export function compareImpact(a,ka,b,kb) {
  return Number(!!b.hasSamples)-Number(!!a.hasSamples)||b.savedSecPerK-a.savedSecPerK||
    b.excessLowMs-a.excessLowMs||(ka<kb?-1:ka>kb?1:0);
}
// Where a key stands decides what it is compared with. Each context names its pools from narrow to wide, with
// the shrinkage of each step for latency and errors.
const WORD_START=[['initial',1,1]];
const symbolKey=c=>c>' ' && c<='~' && !/[a-z]/i.test(c);
function contextOf(track,layout,a,t,first,crossing) {
  if(first) return WORD_START;
  if(track==='code') {
    const kind=physical(t)!==t?'shift':/[0-9]/.test(t)?'digit':symbolKey(t)?'plain':'';
    // After a space comes the next token, and reading it takes time.
    if(a===' ') return kind?[['gap:'+kind,10,40],['gap',1,1]]:[['gap',1,1]];
    if(!kind) return [['letter',1,1],['global',1,1]];
    // Two symbols in a row also depend on whether Shift has to change in between.
    const pool=!symbolKey(a)?'symbol:'+kind:
      (kind==='shift'?'pair:shift':'pair:plain')+((kind==='shift')===(physical(a)!==a)?'':':switch');
    return [[pool,10,80],['symbol',1,1],['global',1,1]];
  }
  const leaf=physicalLeaf(a,t,layout),c=leafCategory(leaf);
  return crossing?[['cross:'+c,40,80],['cross',20,40],['global',1,1]]:
    [['leaf:'+leaf,60,120],['cat:'+c,40,80],['global',1,1]];
}
export class EngineV3 {
  constructor(scope={}) {
    this.scope=Object.freeze({layout:'qwerty',track:'en',schemeId:'none',partitionId:'',...scope});
    const {track,schemeId,partitionId}=this.scope;
    if(!isValidTrackScheme(track,schemeId)) {
      const id=defaultSchemeForTrack(track);
      if(!id) throw new RangeError('unknown track');
      this.scope=Object.freeze({...this.scope,schemeId:id});
    }
    this.domain=domainOf(this.scope);
    this.health={keystrokes:0,regularSeq:0,maxObservedTsMs:0,maxObservedDay:0};
    this.lat=new Uint32Array(2001);
    this.recovery=new Uint32Array(3001);
    this.raw=new Map(); this.pools=new Map();
    this.counts={}; this.codeErrors={}; this.completed=0;
    // An isolated deck has its own frequencies. Only untargeted keys can tell them.
    this.reference=partitionId?null:referenceFrequency(this.scope.track,this.scope.schemeId,channelsAt);
    this.free=new Map(); this.freeDone=0;
    this.lastRound=[];
  }
  read(id,from=this.raw) {
    return materialize(from.get(id)?.slice()||emptyMoment(),this.health.keystrokes);
  }
  add(to,id,k,y,err,mu=0,p=0) {
    let m=to.get(id);
    if(!m) to.set(id,m=emptyMoment());
    observe(m,k,y,err,mu,p);
  }
  // Expected log latency and error rate for key t. Its own share of every pool is left out.
  expected(context,t,median) {
    let base=[median,0];
    for(let i=context.length-1;i>=0;i--) {
      const [pool,lat,err]=context[i],m=this.read(pool,this.pools),own=this.read(pool+'|'+t,this.pools);
      for(const j of [0,2,4,6]) m[j]=Math.max(0,m[j]-own[j]);
      base=baseline(m,base,lat,err);
    }
    return base;
  }
  append(s) {
    const {layout,track,schemeId,partitionId}=this.scope;
    if(!isAdaptiveSession(s)||(s.layout??'qwerty')!==layout||(s.track??'en')!==track||
      (s.schemeId??'none')!==schemeId||recordScope(s).partitionId!==partitionId) return false;
    this.snapshot=null;
    const h=this.health,d=this.domain,code=track==='code',focus=new Set(s.focus||[]);
    const ts=s.startedAt??0;
    h.maxObservedTsMs=Math.max(h.maxObservedTsMs,ts);
    h.maxObservedDay=Math.max(h.maxObservedDay,Math.floor((ts+(s.utcOffsetMin||0)*60000)/86400000));
    if(!s.drill) h.regularSeq++;
    const index=new Int32Array(s.text.length).fill(-1);
    const targeted=p=>s.parts?.[p]==='t'&&focus.size>0;
    // Finished text that nobody picked for a unit tells how often each unit turns up by itself.
    const free=new Uint8Array(s.text.length),checks=(s.probePlan||[]).filter(e=>e?.holdout);
    const done=(start,end=start)=>{
      this.completed++;
      if(s.drill||targeted(start)||checks.some(e=>e.start<=start&&start<e.end)) return;
      this.freeDone++;
      free.fill(1,start,end+1);
    };
    if(track==='en'||track==='keys') {
      let start=0;
      for(let j=0;j<Math.min(s.pos,s.text.length);j++) {
        if(s.text[j]===' ') start=j+1;
        else if(!s.text[j+1]||s.text[j+1]===' ') done(start,j);
      }
    } else if(s.units?.length) for(const u of s.units) {if(finished(s,u)) done(u.start,(u.end??u.start+u.length)-1);}
    else for(let j=0;j<completedUnits(s);j++) done(j);
    if(capabilities(track).isChinese) s.units?.forEach((u,i)=>index.fill(i,u.start,(u.end??u.start+u.length)));
    const round=[];
    // Drills and the focus inside targeted text would drag the pools towards the weak keys.
    const pool=(context,t,y,error,aimed)=>{
      if(aimed||t<=' ') return;
      for(const [id] of context) {
        this.add(this.pools,id,h.keystrokes,y,error);
        this.add(this.pools,id+'|'+t,h.keystrokes,y,error);
      }
    };
    const place=p=>{
      const t=s.text[p],a=s.text[p-1],u=s.units?.[index[p]],prev=s.units?.[index[p]-1];
      const first=code?!a||a==='\n':a===' ' || (u && u.start===p && prev?.word!==u.word) || !d.contains(a);
      const ids=channelsAt(track,s.text,p,u),hit=focus.has(t)||ids.some(id=>focus.has(id));
      return {k:h.keystrokes,p,t,ids,unit:index[p],first,start:first||a===' ',
        hit,aimed:Boolean(s.drill)||(targeted(p)&&hit),
        context:contextOf(track,layout,a,t,first,Boolean(u&&u.start===p))};
    };
    let dirty=-2,swap=-2,positions;
    for(const e of s.events) {
      const p=e.p,t=s.text[p],a=s.text[p-1];
      if(e.bs) {dirty=p;continue;}
      if(!e.ft) {
        if(e.ok && dirty===p && e.lat>0) this.recovery[Math.min(3000,Math.round(e.lat))]++;
        continue;
      }
      if(!d.contains(t)) continue;
      h.keystrokes++;
      const o=place(p),{ids,first,aimed,context}=o;
      const y=e.ok && e.lat>0 && dirty!==p-1 && dirty!==p && p>0?logLatency(e.lat):0;
      let error=swap===p;
      if(code) {
        error=!e.ok;
        if(['L','R'].includes(e.sh)&&physical(t)!==t) {
          ids.push('shift:'+e.sh);
          if(sameHandShift(t,e.sh,layout)) {
            this.codeErrors.same_hand_shift=(this.codeErrors.same_hand_shift||0)+1;
            ids.push('shift:same_hand');
          }
        }
        const kind=classifyCodeError(t,e.k);
        if(kind) this.codeErrors[kind]=(this.codeErrors[kind]||0)+1;
        if(!e.ok) dirty=p;
      } else if(!e.ok) {
        dirty=p;
        const diag=diagnosis(s,e,index[p]);
        if(diag.phonetic!=='none') this.counts[diag.phonetic]=(this.counts[diag.phonetic]||0)+1;
        if(shouldCountAsSwap(diag,d.contains(s.text[p+1]))) {
          swap=p+1;
          positions??=new FirstTryPositions(s);
          if(!positions.seen.has(swap)) {
            const next=place(swap);
            pool(next.context,next.t,0,true,next.aimed);
            round.push({...next,ids:[next.t,t+next.t],y:0,error:true,wrong:true,unit:-1});
          }
        }
        else error=true;
      }
      if(!code) {
        // A pair needs both keys. The first key of a word forms one with the space.
        const pair=(first?' ':a)+t;
        if(!ids.includes(pair)) ids.push(pair);
      }
      if(free[p]) for(const id of ids) this.free.set(id,(this.free.get(id)||0)+1);
      pool(context,t,y,error,aimed);
      if(y&&!first&&!aimed&&t>' '&&a!==' ') this.lat[Math.max(20,Math.min(2000,Math.round(e.lat)))]++;
      o.y=y; o.error=error; o.wrong=!e.ok;
      round.push(o);
    }
    // Judge the round once its own pools are complete. The first round has nothing earlier to lean on.
    const cache=new Map(),median=logLatency(this.medianLatency());
    // On a fast or slow day every key moves together. That shift says nothing about a single key.
    // The focus is slow for reasons of its own, and Space and Enter have no pool, so neither tells the day.
    let moved=0,steady=0;
    for(const o of round) {
      const key=o.context[0][0]+'|'+o.t;
      let base=cache.get(key);
      if(!base) cache.set(key,base=this.expected(o.context,o.t,median));
      [o.mu,o.rate]=base;
      if(o.y&&!o.aimed&&!o.hit&&!o.start&&o.t>' ') {moved+=o.y-o.mu;steady++;}
    }
    const shift=steady>=15?moved/(steady+10):0;
    for(const o of round) {
      o.mu+=shift;
      for(const id of o.ids) this.add(this.raw,id,o.k,o.y,id.length>2?o.wrong:o.error,o.mu,o.rate);
    }
    this.lastRound=round;
    return true;
  }
  medianLatency() {return medianBin(this.lat,190);}
  errorCost() {
    let n=0;
    for(const v of this.recovery) n+=v;
    return n<5?450:Math.min(1200,Math.max(150,medianBin(this.recovery,450)-this.medianLatency()));
  }
  // Expected keystrokes of a unit per completed word, syllable, line character or letter group.
  frequency(id) {
    if(!this.completed) return 0;
    if(this.scope.track==='keys') return 4.5/26;
    return this.reference?.get(id)??((this.free.get(id)||0)+.5)/(this.freeDone+1);
  }
  impact(rebuild=false) {
    if(!rebuild && this.snapshot) {
      const {maxObservedDay,maxObservedTsMs}=this.health,old=this.snapshot;
      if(old.health.maxObservedDay===maxObservedDay && old.health.maxObservedTsMs===maxObservedTsMs) return old;
      // Appending clears the snapshot, so only the clock moved, and no unit depends on it.
      return this.snapshot=Object.freeze({...old,health:Object.freeze({...old.health,maxObservedDay,maxObservedTsMs})});
    }
    const h={...this.health,medIn:this.medianLatency(),errCost:this.errorCost()};
    const units={},levels={},common=baseline(this.read('global',this.pools),[logLatency(h.medIn),0],1,1);
    const ids=new Set(this.raw.keys());
    if(this.scope.track==='zh-quanpin') for(let i=0;i<58;i++) ids.add('dim:'+i);
    for(const id of [...ids].sort()) {
      const m=this.read(id);
      const u=units[id]=reason(m,common,h,id.length===1,id.startsWith('syl:')?12:LAT_SMOOTHING_K);
      if(id.startsWith('final:')) levels[id]=m[0]<4?0:u.predicted>1.5*h.medIn?1:u.predicted>1.15*h.medIn?2:3;
      u.rawAttempts=m[8];
      u.hasSamples=u.attempts>0;
      // The lower bound decides whether a unit is weak. The estimate then says how much it costs, so a
      // unit does not rise in the ranking just because it was practised more.
      u.savedSecPerK=(u.excessLowMs>=MIN_EXCESS_LOW_MS?unitExcess(u):u.excessLowMs)*this.frequency(id);
      Object.freeze(u);
    }
    return this.snapshot=Object.freeze({scope:this.scope,codeErrors:{...this.codeErrors},health:Object.freeze(h),units:Object.freeze(units),
      mastery:Object.freeze({levels:Object.freeze(levels)}),
      phonetic:Object.freeze({counts:Object.freeze({...this.counts})})});
  }
}
export function computeImpactV3(sessions,scope) {
  const engine=new EngineV3(scope);
  for(const s of sessions) engine.append(s);
  return engine.impact();
}
