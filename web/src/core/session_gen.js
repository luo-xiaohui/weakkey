import {
  COLD_SESSIONS,
  DRILL_WORD_COUNT,
  TARGET_SHARE,
  WORD_CAP,
  isAdaptiveSession,
  isEnBaselineSession,
} from './constants.js';
import {
  computeFocusStatus,
  explainFocus,
  rankImpact,
  selectAutoFocus,
} from './adaptive_engine.js';
import { extractDrillWords } from './metrics_engine.js';
import { CORE_WORD_COUNT, WORDS, wordFreqWeight, wordsForBigram, wordsForLetter } from './word_bank.js';

function weightedPick(candidates, weights, rng) {
  let total = 0;
  for (let i = 0; i < weights.length; i++) total += weights[i];
  let draw = rng() * total;
  for (let i = 0; i < candidates.length; i++) {
    draw -= weights[i];
    if (draw <= 0) return candidates[i];
  }
  return candidates[candidates.length - 1];
}

function pickCapped(candidates, weights, counts, last, rng) {
  if (!candidates.length) return null;
  for (let tries = 0; tries < 12; tries++) {
    const selected = weightedPick(candidates, weights, rng);
    if (counts[selected] < WORD_CAP && selected !== last) {
      counts[selected]++;
      return selected;
    }
  }
  const available = [];
  const availableWeights = [];
  for (let i = 0; i < candidates.length; i++) {
    const idx = candidates[i];
    if (counts[idx] >= WORD_CAP) continue;
    available.push(idx);
    availableWeights.push(weights[i]);
  }
  if (!available.length) return null;
  const selected = weightedPick(available, availableWeights, rng);
  counts[selected]++;
  return selected;
}

// Recheck up to one needsRetest letter and one needsRetest bigram (current mode first),
// capped at half the exploration stream so general exploration always retains >= 50%.
function retestPools(mode, impact, explore) {
  const bestLetter = () => {
    const letters = Object.values(impact.letters ?? {})
      .filter(l => l.needsRetest)
      .sort((a, b) => b.excess - a.excess || (a.key < b.key ? -1 : a.key > b.key ? 1 : 0));
    for (const l of letters) {
      const indices = wordsForLetter(l.key).filter(i => i < explore.length && WORDS[i].includes(l.key, 1));
      if (indices.length >= 4) return { indices, weights: indices.map(i => explore[i]) };
    }
    return null;
  };
  const bestBigram = () => {
    const bigrams = Object.values(impact.bigrams ?? {})
      .filter(b => b.needsRetest)
      .sort((a, b) => b.excess - a.excess || (a.key < b.key ? -1 : a.key > b.key ? 1 : 0));
    for (const b of bigrams) {
      const indices = wordsForBigram(b.key).filter(i => i < explore.length);
      if (indices.length >= 2) return { indices, weights: indices.map(i => explore[i]) };
    }
    return null;
  };
  const pools = [];
  const first = mode === 'letter' ? bestLetter() : bestBigram();
  const second = mode === 'letter' ? bestBigram() : bestLetter();
  if (first) pools.push(first);
  if (second) pools.push(second);
  return pools;
}

export function probeWords(amount, impact, poolSize, counts, rng, cold = false, mode = 'bigram') {
  if (poolSize > WORDS.length || (counts && counts.length < poolSize)) throw new RangeError('Invalid probe pool');
  if (!poolSize || !amount) return [];
  const candidates = new Array(poolSize);
  const frequency = new Array(poolSize);
  const explore = new Array(poolSize);
  const evaluate = !impact || cold ? amount : Math.floor(amount * 2 / 3);
  for (let idx = 0; idx < poolSize; idx++) {
    candidates[idx] = idx;
    frequency[idx] = wordFreqWeight(idx);
    if (evaluate === amount) continue;
    const word = WORDS[idx];
    let uncertainty = 0;
    for (let j = 1; j < word.length; j++) {
      const b = impact.bigrams[word.slice(j - 1, j + 1)];
      uncertainty += (b?.needsRetest ? 2.5 : 1) / Math.sqrt(1 + (b?.n ?? 0));
    }
    explore[idx] = frequency[idx] * (word.length > 1 ? uncertainty / (word.length - 1) : 1);
  }

  // Preserve the reference distribution even as the training dictionary grows.
  const retests = evaluate < amount ? retestPools(mode, impact, explore) : [];
  const core = candidates.slice(0, CORE_WORD_COUNT);
  frequency.length = core.length;
  const items = [];
  let last = -1;
  while (items.length < amount) {
    const assessment = items.length < evaluate;
    const pool = assessment ? core : candidates;
    const weights = assessment ? frequency : explore;
    let idx = 0;
    if (counts) {
      let picked = null;
      if (!assessment && retests.length) {
        const exploreIdx = items.length - evaluate;
        if (exploreIdx % 2 === 0) {
          const retest = retests[Math.floor(exploreIdx / 2) % retests.length];
          picked = pickCapped(retest.indices, retest.weights, counts, last, rng);
        }
      }
      if (picked === null) picked = pickCapped(pool, weights, counts, last, rng);
      if (picked === null) break;
      idx = picked;
    } else {
      for (let tries = 0; tries < 5; tries++) {
        idx = weightedPick(pool, weights, rng);
        if (idx !== last) break;
      }
    }
    items.push({ word: WORDS[idx], part: assessment ? 'p' : 'e', wordIndex: idx });
    last = idx;
  }
  return items;
}

export function separateAdjacent(items) {
  for (let k = 1; k < items.length; k++) {
    if (items[k].word !== items[k - 1].word) continue;
    for (let j = 0; j < items.length; j++) {
      if (j === k || j === k - 1) continue;
      const duplicate = items[k].word;
      const candidate = items[j].word;
      const prevOk = j === 0 || items[j - 1].word !== duplicate;
      const nextOk = j + 1 === items.length || items[j + 1].word !== duplicate;
      if (
        candidate !== duplicate &&
        (k + 1 === items.length || candidate !== items[k + 1].word) &&
        prevOk &&
        nextOk
      ) {
        const tmp = items[k];
        items[k] = items[j];
        items[j] = tmp;
        break;
      }
    }
  }
}

function shuffleAndSeparate(pieces, rng) {
  for (let i = pieces.length; i > 1; i--) {
    const other = Math.floor(rng() * i);
    const tmp = pieces[i - 1];
    pieces[i - 1] = pieces[other];
    pieces[other] = tmp;
  }
  separateAdjacent(pieces);
}

export function buildTextAndParts(items) {
  let text = '';
  let parts = '';
  for (let i = 0; i < items.length; i++) {
    const item = items[i];
    const followedBySpace = i + 1 < items.length;
    text += item.word + (followedBySpace ? ' ' : '');
    parts += item.part.repeat(item.word.length + (followedBySpace ? 1 : 0));
  }
  return { text, parts };
}

function buildTargetPool(mode, focusKey, impact) {
  const candidates =
    mode === 'letter'
      ? wordsForLetter(focusKey.length === 1 ? focusKey : '')
      : wordsForBigram(focusKey);
  let maxImpact = 1;
  if (mode === 'letter' && candidates.length) {
    for (const [bg, item] of Object.entries(impact.bigrams)) {
      if (bg.length === 2 && bg[1] === focusKey[0] && item.impact > maxImpact) {
        maxImpact = item.impact;
      }
    }
  }
  const weights = new Array(candidates.length);
  for (let i = 0; i < candidates.length; i++) {
    const idx = candidates[i];
    let w = wordFreqWeight(idx);
    if (mode === 'letter') {
      const word = WORDS[idx];
      let incoming = 0;
      for (let j = 1; j < word.length; j++) {
        if (word[j] !== focusKey[0]) continue;
        const item = impact.bigrams[word.slice(j - 1, j + 1)];
        if (item) incoming += item.impact / maxImpact;
      }
      w *= (incoming > 0 ? 0.2 + 4 * incoming : 1) * Math.min(1, word.length / 4);
    }
    weights[i] = w;
  }
  return { candidates, weights };
}

export function generatePractice(mode, ctx) {
  const rng = ctx.rng || Math.random;
  const lang = ctx.lang || 'zh';
  const adaptive = (ctx.sessions || []).filter(s => isAdaptiveSession(s) && isEnBaselineSession(s));
  const bankSize = WORDS.length;
  const rawLen = ctx.settings && ctx.settings.len ? ctx.settings.len : 40;
  const length = Math.max(10, Math.min(200, Math.round(rawLen)));
  const manual =
    mode === 'letter'
      ? (ctx.settings && ctx.settings.manualLetter) || []
      : (ctx.settings && ctx.settings.manualBigram) || [];
  const normalSessions = adaptive.filter((s) => !s.drill).length;

  const result = {
    mode,
    text: '',
    parts: '',
    focus: [],
    cold: false,
    manual: manual.length > 0,
    drill: false,
    idle: null,
    drillWords: [],
    why: Object.create(null),
  };

  result.cold = !result.manual && normalSessions < COLD_SESSIONS;
  if (result.manual) result.focus = manual.slice();
  else if (!result.cold) result.focus = selectAutoFocus(mode, ctx.sessions || [], ctx.impact, ctx.cache);

  const counts = new Int32Array(bankSize);

  if (!result.focus.length) {
    if (!result.cold) {
      result.idle = { done: [], rest: [] };
      const status = computeFocusStatus(mode, ctx.sessions || [], ctx.impact, ctx.cache);
      for (const ranked of rankImpact(mode, ctx.impact)) {
        const st = status[ranked.key];
        if (!st || !st.excluded) continue;
        const bucket = st.status === 'done' ? result.idle.done : result.idle.rest;
        if (bucket.length < 4) bucket.push(ranked.key);
      }
    }
    const items = probeWords(length, ctx.impact, bankSize, counts, rng, result.cold, mode);
    const built = buildTextAndParts(items);
    result.text = built.text;
    result.parts = built.parts;
    return result;
  }

  const pools = result.focus.map((f) => buildTargetPool(mode, f, ctx.impact));
  const targeted = Math.round(length * TARGET_SHARE);
  const pieces = [];
  let nextPool = 0;

  while (pieces.length < targeted) {
    const last = pieces.length ? pieces[pieces.length - 1].wordIndex : -1;
    let index = null;
    for (let attempt = 0; attempt < pools.length && index === null; attempt++) {
      const pool = pools[nextPool++ % pools.length];
      index = pickCapped(pool.candidates, pool.weights, counts, last, rng);
    }
    if (index === null) break;
    pieces.push({ word: WORDS[index], part: 't', wordIndex: index });
  }

  const probes = probeWords(length - pieces.length, ctx.impact, bankSize, counts, rng, false, mode);
  for (const probe of probes) pieces.push(probe);
  shuffleAndSeparate(pieces, rng);

  const built = buildTextAndParts(pieces);
  result.text = built.text;
  result.parts = built.parts;
  result.why = explainFocus(mode, result.focus, result.manual, ctx.sessions || [], ctx.impact, lang, ctx.cache);
  return result;
}

export function generateStandardTest(ctx = {}) {
  const rng = ctx.rng || Math.random;
  const items = probeWords(360, null, 360, null, rng);
  const built = buildTextAndParts(items);
  return {
    mode: 'test',
    text: built.text,
    parts: built.parts,
    focus: [],
    cold: false,
    manual: false,
    drill: false,
    idle: null,
    drillWords: [],
    why: Object.create(null),
  };
}

export function generateDrill(sourceRecord, sourceSummary, drillMode, ctx) {
  const rng = ctx.rng || Math.random;
  const lang = ctx.lang || 'zh';
  const normalizedMode = drillMode === 'test' || drillMode === 'custom' ? 'letter' : drillMode;
  const drillWords = extractDrillWords(sourceRecord, sourceSummary);
  const pool = drillWords.slice();

  if (pool.length < 4) {
    const bankSize = WORDS.length;
    const counts = new Int32Array(bankSize);
    const probes = probeWords(4 - pool.length, ctx.impact, bankSize, counts, rng);
    for (const probe of probes) {
      if (!pool.includes(probe.word)) pool.push(probe.word);
    }
  }

  const items = [];
  for (let i = 0; i < DRILL_WORD_COUNT; i++) {
    items.push({ word: pool[i % pool.length], part: 't', wordIndex: -1 });
  }
  shuffleAndSeparate(items, rng);
  const built = buildTextAndParts(items);

  return {
    mode: normalizedMode,
    text: built.text,
    parts: built.parts,
    focus: (sourceRecord.focus || []).slice(),
    cold: false,
    manual: false,
    drill: true,
    idle: null,
    drillWords,
    why: explainFocus(
      normalizedMode,
      sourceRecord.focus || [],
      Boolean(sourceRecord.manual),
      ctx.sessions || [],
      ctx.impact,
      lang,
      ctx.cache,
      true
    ),
  };
}

export function normalizeCustomText(rawText, options = {}) {
  const keepCase = options.keepCase !== false;
  const keepPunct = options.keepPunct !== false;
  let text = String(rawText || '')
    .replace(/[\u2018\u2019]/g, "'")
    .replace(/[\u201C\u201D]/g, '"')
    .replace(/[\u2013\u2014]/g, '-')
    .replace(/\u2026/g, '...')
    .replace(/\r?\n+/g, ' ')
    .replace(/\t+/g, ' ');
  if (!keepCase) text = text.toLowerCase();
  if (!keepPunct) {
    text = text.replace(/[^a-zA-Z0-9\s]/g, ' ');
  } else {
    text = text.replace(/[^\x20-\x7E]/g, ' ');
  }
  return text.replace(/\s+/g, ' ').trim().slice(0, 10000).trim();
}

export function generateCustomSession(rawText, options = {}) {
  const text = normalizeCustomText(rawText, options);
  return {
    mode: 'custom',
    text,
    parts: 'c'.repeat(text.length),
    focus: [],
    cold: false,
    manual: false,
    drill: false,
    idle: null,
    drillWords: [],
    why: Object.create(null),
  };
}

import {ZH_WORDS} from './zh_word_bank.js';
import {encodeShuangpin,lookupSyllable} from './pinyin_tables.js';
import {Lcg32} from './deterministic_math.js';
import {computeEffectiveFrequencies,exportWordBankTsv} from './wordlist_codec.js';
import {isValidTrackScheme} from './canonical_v3.js';
import {selectFocusV3} from './adaptive_engine.js';

export function prepareText(words,schemeId='none') {
  const p={displayText:'',targetKeys:'',units:[],keyToUnit:[],unitToWord:[]};
  words.forEach(({word,syllables},i)=>{
    if(i) {
      p.targetKeys+=' ';
      p.displayText+=' ';
      p.keyToUnit.push(-1);
    }
    p.displayText+=word;
    for(const s of schemeId==='none'?[word]:syllables) {
      const keys=schemeId==='none'||schemeId==='quanpin'?s:encodeShuangpin(schemeId,s)?.keys;
      if(!keys || (schemeId!=='none'&&!lookupSyllable(s))) throw new RangeError('reading');
      const start=p.targetKeys.length;
      for(const k of keys) p.keyToUnit.push(p.units.length);
      p.units.push({start,length:keys.length,end:start+keys.length,word:i,syllable:schemeId==='none'?'':s});
      p.unitToWord.push(i);
      p.targetKeys+=keys;
    }
  });
  return p;
}

export function generateV3({scope={},seed=1,count=40,bank,impact,mode='letter',focus,states={},drillWords=[]}={}) {
  const {track='en',schemeId='none',layout='qwerty'}=scope;
  if(!isValidTrackScheme(track,schemeId)) throw new RangeError('track/scheme');
  if(!Number.isSafeInteger(count)||count<=0) throw new RangeError('count');
  const zh=track!=='en';
  if(bank && (bank.lang==='zh')!==zh) throw new RangeError('bank language');
  const freq=bank?computeEffectiveFrequencies(bank).frequencies:null;
  const words=bank?exportWordBankTsv(bank).trimEnd().split('\n').slice(6).map((line,i)=>{
    const [word,s]=line.split('\t');
    return {word,syllables:zh?s.split(' '):[],holdout:i%5===0};
  }):zh?ZH_WORDS:WORDS.map((word,i)=>({word,holdout:i%5===0}));
  if (!focus?.length) focus=impact?selectFocusV3(impact,mode).filter(k=>!states[k] ||
    (!states[k].flags?.resting && ['Active','Relapsed'].includes(states[k].phase))):[];
  const review=Object.keys(states).filter(k=>['ReviewDue','PendingVerify'].includes(states[k].phase));
  const retest=Object.keys(impact?.units||{}).filter(k=>impact.units[k].tier==='needsRetest');
  const pool=[],held=[],target=[],explore=[],drill=[];
  words.forEach((w,i)=>{
    const keys=prepareText([w],schemeId).targetKeys;
    let weight=1/Math.sqrt(i+15);
    if(freq) {
      weight=.05;
      if(zh) for(const s of w.syllables) weight+=freq[s]??.05;
      else for(let j=1;j<keys.length;j++) weight+=freq[keys.slice(j-1,j+1)]??.05;
    }
    const item={w,weight,keys};
    const hit=k=>keys.includes(k)||w.syllables?.includes(k);
    if(drillWords.includes(keys)||drillWords.includes(w.word)) drill.push(item);
    if((w.holdout||words.length===2) && review.some(hit)) held.push(item);
    if(!w.holdout || words.length<3) {
      pool.push(item);
      if(focus.some(hit)) target.push(item);
      if(retest.some(hit)) explore.push(item);
    }
  });
  if(!pool.length) for(const w of words) pool.push({w,weight:1,keys:prepareText([w],schemeId).targetKeys});
  if(!pool.length || (drillWords.length&&!drill.length)) throw new RangeError('empty pool');
  const chosen=[],probePlan=[];
  let parts='';
  function draw(n,part,salt) {
    const rng=new Lcg32(seed^salt);
    for(let i=0;i<n;i++) {
      const list=drill.length?drill:part==='p'?pool:part==='t'?(target.length?target:pool):
        i%2===0?pool:held.length?held:explore.length?explore:pool;
      let x=rng.nextFloat()*list.reduce((sum,v)=>sum+v.weight,0);
      const item=list.find(v=>(x-=v.weight)<0)??list.at(-1);
      const start=parts.length+(chosen.length?1:0);
      if(chosen.length) parts+=part;
      parts+=part.repeat(item.keys.length);
      probePlan.push({start,end:parts.length,part,availableWords:words.length,holdout:list===held});
      chosen.push(item.w);
    }
  }
  const p=drill.length?0:Math.round(count*.2), e=drill.length?0:Math.round(count*.1);
  draw(p,'p',1);
  draw(e,'e',2);
  draw(count-p-e,'t',3);
  const prepared=prepareText(chosen,schemeId);
  return {prepared,...prepared,text:prepared.targetKeys,parts,probePlan,focus,layout,mode,track,schemeId,
    drillWords,drill:!!drill.length,seed:seed>>>0,policyVersion:3,probeVersion:3,
    source:bank?.sandbox||scope.partitionId?'sandbox':bank?'installed':'builtin',bankId:bank?.id,
    bankHash:bank?.sandbox?bank.hash:scope.partitionId||bank?.hash,
    partitionId:bank?.sandbox?bank.hash:scope.partitionId||''};
}

export function nextSessionV3(engine,options={}) {
  const scope=engine.metrics.scope;
  if((options.bank?.sandbox?options.bank.hash:'')!==scope.partitionId) throw new RangeError('partition');
  return generateV3({...options,scope,impact:engine.metrics.impact(),states:engine.states});
}
