import {
  COLD_SESSIONS,
  DRILL_WORD_COUNT,
  MIN_RANDOM_WORDS,
  WORD_CAP,
  isAdaptiveSession,
  focusGain,
  focusPlan,
  isEnBaselineSession,
} from './constants.js';
import {
  computeFocusStatus,
  explainFocus,
  rankImpact,
  selectAutoFocus,
} from './adaptive_engine.js';
import { AFFIXES } from './affixes.js';
import { computeHesitationThreshold,extractDrillWords } from './metrics_engine.js';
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
  const evaluate = !impact || cold ? amount : Math.max(Math.min(amount, MIN_RANDOM_WORDS), Math.floor(amount * 2 / 3));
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

function buildTargetPool(mode, focusKey, impact, focus, power) {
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
    const word = WORDS[idx], size = focusKey.length;
    let hits = 0;
    for (let j = 0; j + size <= word.length; j++) if (focus.includes(word.slice(j, j + size))) hits++;
    weights[i] = w * focusGain(hits, word.length + 1 - size, power);
  }
  return { candidates, weights };
}

export function generatePractice(mode, ctx) {
  const rng = ctx.rng || Math.random;
  const lang = ctx.lang || 'zh';
  const adaptive = (ctx.sessions || []).filter(s => ctx.cache ? ctx.cache.covers(s) : isAdaptiveSession(s) && isEnBaselineSession(s));
  const bankSize = WORDS.length;
  const rawLen = ctx.settings && ctx.settings.len ? ctx.settings.len : 40;
  const length = Math.max(10, Math.min(200, Math.round(rawLen)));
  const manual = (ctx.settings?.layout && ctx.settings.layout!=='qwerty'?
    ctx.settings.manualFocusByScope?.[['en','none',ctx.settings.layout,'',mode].join('|')]||[]:
    mode === 'letter'
      ? (ctx.settings && ctx.settings.manualLetter) || []
      : (ctx.settings && ctx.settings.manualBigram) || []).filter(k=>validFocus('en',mode,k));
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

  const plan = focusPlan(ctx.settings?.focusStrength);
  const power = mode === 'bigram' ? plan.pairPower : plan.power;
  const pools = result.focus.map((f) => buildTargetPool(mode, f, ctx.impact, result.focus, power));
  const targeted = Math.min(Math.round(length * plan.target), length - MIN_RANDOM_WORDS);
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
  const normalizedMode = drillMode === 'bigram' ? 'bigram' : 'letter';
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
  const letters = { ß: 'ss', æ: 'ae', Æ: 'AE', œ: 'oe', Œ: 'OE', ø: 'o', Ø: 'O', đ: 'd', Đ: 'D', ł: 'l', Ł: 'L', ı: 'i' };
  let text = String(rawText || '')
    .normalize('NFD').replace(/[\u0300-\u036f]/g, '')
    .replace(/[ßæÆœŒøØđĐłŁı]/g, c => letters[c])
    .replace(/[\u2018\u2019]/g, "'")
    .replace(/[\u201C\u201D]/g, '"')
    .replace(/[\u2013\u2014]/g, '-')
    .replace(/\u2026/g, '...')
    .replace(/\r?\n+/g, ' ')
    .replace(/\t+/g, ' ');
  if (!keepCase) text = text.replace(/[A-Z]/g,c=>c.toLowerCase());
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
import {prepareCodeText,prepareText} from './prepare_text.js';
import {materialWeight} from './reference_frequency.js';
export {prepareCodeText,prepareText};
import {Lcg32,mixSeed} from './deterministic_math.js';
import {computeEffectiveFrequencies,exportWordBankTsv} from './wordlist_codec.js';
import {CODE_PACKS} from "./code_packs.js";
import {channelsAt} from "./metrics_engine.js";
import {isValidTrackScheme,defaultSchemeForTrack,capabilities,isTrack} from './canonical_v3.js';
import {forScope} from './key_domain.js';
import {checkReady,checksLeft,selectFocusV3Filtered,timesSeen,validFocus} from './adaptive_engine.js';

function focusMask(track,prepared,focus) {
  const text=prepared.targetKeys,highlightMask=Array(text.length).fill(false),found=new Set();
  for(let p=0;p<text.length;p++) {
    for(const id of channelsAt(track,text,p,prepared.units[prepared.keyToUnit[p]])) if(focus.includes(id)) {
      found.add(id);
      highlightMask[p]=true;
      if(p&&(id.length===2||/^(cpair|in_syllable|cross_syllable):/.test(id))) highlightMask[p-1]=true;
    }
  }
  return {highlightMask,limitedCoverage:found.size<focus.length};
}
const apart=items=>items.every((item,i)=>!i||item.word!==items[i-1].word);
// Shuffles a round. The first key has no interval, so a round should not open with a verification.
// A tiny deck may only work in the order it was drawn, forwards or backwards.
function mixed(items,seed) {
  const list=items.slice();
  new Lcg32(mixSeed(seed>>>0,4)).shuffle(list);
  separateAdjacent(list);
  const at=list[0]?.verifyKey?list.findIndex(item=>!item.verifyKey):0;
  if(at>0) [list[0],list[at]]=[list[at],list[0]];
  return apart(list)?list:items[0]?.verifyKey?items.slice().reverse():items;
}
export function generateV3({scope={},seed=1,count=40,bank,impact,mode='letter',focus,states={},drillWords=[],autoSkipIndent=false,strength='standard',cold}={}) {
  const track=isTrack(scope.track)?scope.track:'en',layout=scope.layout??'qwerty';
  const schemeId=isValidTrackScheme(track,scope.schemeId)?scope.schemeId:defaultSchemeForTrack(track);
  if(track==='keys') return generateKeys({scope:{...scope,track,schemeId,partitionId:''},seed,count,impact,mode,focus,states,drillWords,strength,cold});
  let warning=scope.schemeId&&scope.schemeId!==schemeId?'default_scheme':'',skippedWords=0;
  count=Number.isSafeInteger(count)?Math.max(1,Math.min(count,10000)):40;
  const {isChinese:zh,isCode:code}=capabilities(track);
  if(bank && (code||bank.lang!==(zh?'zh':'en'))) {bank=null;scope={...scope,partitionId:''};warning='bank_language';}
  if(mode==='test') {
    focus=[];drillWords=[];states={};impact=null;bank=null;
    scope={...scope,partitionId:''};count=code?2000:zh?600:360;
  }
  const domain=forScope(track,schemeId);
  focus=(focus||[]).filter(k=>validFocus(track,mode,k)&&(k.length>1||domain.contains(k)));
  const manualInput=focus;
  const fallback=reason=>({...generateV3({scope:{...scope,partitionId:''},seed,count,mode,focus:manualInput,drillWords,strength}),warning:reason,skippedWords});
  let words,freq;
  if(bank) {
    try {
      freq=computeEffectiveFrequencies(bank).frequencies;
      words=exportWordBankTsv(bank).trimEnd().split('\n').slice(6).map((line,i)=>{
        const [word,s]=line.split('\t');
        let hash=2166136261;
        for(const b of new TextEncoder().encode(word))hash=Math.imul(hash^b,16777619)>>>0;
        return {word,syllables:zh?s?.split(' ')??[]:[],holdout:hash%5===0};
      });
    } catch {skippedWords=bank.entries?.length??0;return fallback('invalid_bank');}
  } else words=code?CODE_PACKS[schemeId].map(word=>({word})):zh?
    (mode==='test'?ZH_WORDS.slice(0,360):ZH_WORDS):WORDS.map((word,i)=>({word,holdout:i%5===0}));
  const manual=!!focus?.length;
  // The first rounds only measure, so an early slip cannot steer the material.
  cold=!manual&&mode!=='test'&&!drillWords.length&&(cold??impact?.health.regularSeq<COLD_SESSIONS);
  if (!manual) focus=impact&&!cold?selectFocusV3Filtered(impact,states,mode):[];
  const review=Object.keys(states).sort().filter(k=>validFocus(track,mode,k)&&checkReady(states[k],impact?.health,1));
  // A pasted snippet may hold a symbol that the pack lacks. Practising and checking it needs a line.
  if(code) for(const id of new Set([...focus,...review])) {
    const token=id.slice(id.indexOf(':')+1);
    if(/^[!-~]+$/.test(token)&&!/[a-z]/i.test(token)&&!words.some(w=>w.word.includes(token)))
      words.push({word:'a '+token+' b '+token+' c'});
  }
  const plan=focusPlan(strength);
  let idle=null;
  if(!focus.length&&impact&&!cold&&mode!=='test') {
    idle={done:[],rest:[]};
    for(const k of Object.keys(states).sort()) {
      if(!validFocus(track,mode,k))continue;
      const bucket=states[k].flags?.resting?idle.rest:states[k].phase==='Done'?idle.done:null;
      if(bucket&&bucket.length<4)bucket.push(k);
    }
  }
  const retest=Object.keys(impact?.units||{}).filter(k=>impact.units[k].tier==='needsRetest');
  let pool=[];
  const target=[],explore=[],drill=[],validRows=[];
  const checks=new Map(review.map(k=>[k,new Map()]));
  words.forEach((w,i)=>{
    const prepared=prepareText([w],schemeId,autoSkipIndent),keys=prepared.targetKeys;
    if(!keys || (bank&&!zh&&!/^[a-z]+$/.test(keys))) {skippedWords++;return;}
    let weight=materialWeight(track,i);
    if(freq) {
      // The mean, not the sum: a long word is not a common one.
      const rates=zh?w.syllables.map(s=>freq[s]??.05):Array.from({length:keys.length-1},(_,j)=>freq[keys.slice(j,j+2)]??.05);
      weight=.05+(rates.length?rates.reduce((a,b)=>a+b,0)/rates.length:0);
    }
    const ids=new Set();
    let bias=0,hits=0;
    for(let j=0;j<keys.length;j++) {
      let any=false;
      for(const id of channelsAt(track,keys,j,prepared.units[prepared.keyToUnit[j]])) {
        ids.add(id);
        if(!focus.includes(id)) continue;
        any=true;
        if(code) bias++;
      }
      if(any) hits++;
    }
    const item={w,word:w.word,weight,bias,keys,gain:focusGain(hits,keys.length,track==='en' && mode==='bigram'?plan.pairPower:plan.power)};
    const hit=k=>ids.has(k);
    if(drillWords.includes(keys)||drillWords.includes(w.word)) drill.push(item);
    validRows.push(item);
    for(const [id,rows] of checks)if(hit(id)&&!rows.has(keys))rows.set(keys,item);
    if(bank&&manual&&focus.some(hit))target.push(item);
    if(!w.holdout || words.length<3 || (bank&&words.length<=20) || mode==='test') {
      pool.push(item);
      if(!(bank&&manual)&&focus.some(hit)) target.push(item);
      if(retest.some(hit)) explore.push(item);
    }
  });
  if(bank&&(!pool.length||validRows.length<=20))pool=validRows;
  if(!pool.length) return fallback('empty_bank');
  if(drillWords.length&&!drill.length) warning='empty_drill';
  if(skippedWords&&!warning) warning='skipped_words';
  let items=[];
  const frequency=new Map(),last=()=>items.at(-1)?.word;
  let used=0;
  const cost=item=>zh?item.w.syllables.length:code?item.keys.length+Number(!!items.length):1;
  // Prefer held-out entries. Supplement sparse sets only to reach three distinct prompts.
  if(!bank||validRows.length>20)for(const rows of checks.values()){
    // Short lines leave room for the rest of the round.
    const extras=[...rows.keys()].filter(k=>!rows.get(k).w.holdout).sort((a,b)=>(code?a.length-b.length:0)||(a<b?-1:a>b?1:0));
    for(const k of extras.slice(Math.max(0,3-rows.size+extras.length)))rows.delete(k);
  }
  const due=[...checks.keys()].filter(k=>checks.get(k).size);
  const limited=[...checks.values()].some(rows=>rows.size<3);
  if(!drill.length&&due.length){
    // Units take turns. A backlog gets more room, up to a quarter of the round.
    const size=zh?2:code?20:1,left=due.reduce((n,k)=>n+checksLeft(states[k]),0);
    const slots=Math.max(1,Math.round(count*.1/size),Math.min(Math.ceil(left/15),Math.floor(count*.25/size)));
    for(let i=0;i<slots;i++){
      const id=due[((seed>>>0)+i)%due.length],rows=checks.get(id),seen=states[id].words;
      const visits=k=>timesSeen(seen,k)*2+Number(!rows.get(k).w.holdout);
      const keys=[...rows.keys()].sort().filter(k=>!frequency.has(rows.get(k).w.word));
      if(!keys.length) continue;
      const item=rows.get(keys.reduce((a,b)=>visits(a)<=visits(b)?a:b));
      for(const list of [pool,target,explore]){
        const at=list.findIndex(row=>row.w===item.w);
        // Two words can still alternate. One alone would fill the round with itself.
        if(at>=0&&list.length>(list===pool?2:1))list.splice(at,1);
      }
      used+=cost(item);
      items.push({...item,part:'e',holdout:true,verifyKey:id,availableWords:rows.size});
      frequency.set(item.w.word,1);
    }
  }
  function draw(limit,part,salt) {
    const rng=new Lcg32(mixSeed(seed>>>0,salt));
    for(let i=0;used<limit;i++) {
      const list=drill.length?drill:part==='p'?pool:part==='t'?(target.length?target:pool):
        i%2===0||!explore.length?pool:explore;
      // Only targeted lines favour the focus. Probes must sample the pack as it is.
      const mass=v=>v.weight+(part==='t'?v.bias:0);
      function pick(candidates,cap) {
        // Words without the focus only appear once the targets run out. Then their own weights decide.
        const value=v=>candidates===target?mass(v)*v.gain:mass(v);
        const valid=drill.length?candidates:candidates.filter(({w})=>
          (frequency.get(w.word)||0)<cap&&last()!==w.word&&(!zh||used+w.syllables.length<=count+2));
        if(!valid.length) return null;
        let x=rng.nextFloat()*valid.reduce((sum,v)=>sum+value(v),0);
        return valid.find(v=>(x-=value(v))<0);
      }
      let selected=pick(list,WORD_CAP);
      // A deck too small for the cap repeats evenly instead of favouring a few words.
      const most=Math.max(0,...frequency.values());
      for(let cap=WORD_CAP;!selected&&cap<=Math.max(WORD_CAP,most+1);cap++)selected=pick(pool,cap);
      if(!selected&&zh&&used>=count-2&&used>0) break;
      const item=selected||pool[0];
      frequency.set(item.w.word,(frequency.get(item.w.word)||0)+1);
      used+=cost(item);
      items.push({...item,part,holdout:false,availableWords:words.length});
    }
  }
  const p=drill.length?0:Math.round(count*plan.probe), e=drill.length?0:Math.round(count*.1);
  const verified=used;
  if(mode==='test') draw(count,'p',1);
  else {
    // Lines are long and verification may already fill the budget. Every round still measures
    // some random material and, once a focus exists, trains it.
    draw(verified+(drill.length?0:Math.max(1,p)),'p',1);
    if(!code||!focus.length||count>48) draw(Math.max(verified,e)+p,'e',2);
    draw(Math.max(count,focus.length&&!drill.length?used+1:0),'t',3);
    // Measuring only at the start would time the warm-up.
    if(!drill.length) items=mixed(items,seed);
  }
  const prepared=prepareText(items.map(item=>item.w),schemeId,autoSkipIndent),probePlan=[];
  let parts='';
  for(const {keys,part,holdout,verifyKey,availableWords} of items) {
    if(parts) parts+=part;
    const start=parts.length;
    parts+=part.repeat(keys.length);
    probePlan.push({start,end:parts.length,part,availableWords,holdout,...(verifyKey&&{verifyKey})});
  }
  return {prepared,...prepared,...focusMask(track,prepared,focus),...(limited&&{limitedCoverage:true}),manual,warning,skippedWords,text:prepared.targetKeys,parts,probePlan,focus,idle,cold,layout,mode,track,schemeId,
    drillWords,drill:!!drill.length,seed:seed>>>0,policyVersion:3,probeVersion:3,
    source:bank?.sandbox||scope.partitionId?'sandbox':bank?'installed':'builtin',bankId:bank?.id,
    bankHash:bank?.sandbox?bank.hash:scope.partitionId||bank?.hash,
    partitionId:bank?.sandbox?bank.hash:scope.partitionId||''};
}

export const affixId = (row) => `${row.kind}:${row.affix}`;
// Position of an affix inside a word that carries it.
export function affixStart(id, word) {
  const [kind, affix] = id.split(':');
  return kind === 'prefix' ? (word.startsWith(affix) ? 0 : -1)
    : kind === 'suffix' ? (word.endsWith(affix) ? word.length - affix.length : -1) : word.indexOf(affix);
}
// The one affix a word stands for: the word itself, then the longest match, then the first in the list.
export function affixOwner(word, focus) {
  const length = (id) => id.length - id.indexOf(':') - 1;
  let best = null;
  for (const id of focus) if (affixStart(id, word) >= 0 && (best === null || length(id) > length(best))) best = id;
  return best;
}
// English affixes and roots. Each one is typed alone twice, then in words. The round ends with a mix, so
// the hand has to switch. Slow letter pairs decide half of the choice, the rest rotates.
export function generateAffixRound({ seed = 1, count = 40, impact, sessions = [] } = {}) {
  const rng = new Lcg32(mixSeed(seed >>> 0, 9));
  count = Math.max(10, Math.min(200, Math.round(count) || 40));
  const many = count < 20 ? 2 : count < 30 ? 3 : 4;
  const last = new Map(), rounds = sessions.filter((s) => s.mode === 'affix' && !s.drill);
  rounds.forEach((s, i) => (s.focus || []).forEach((id) => last.set(id, rounds.length - i)));
  const rows = AFFIXES.map((row) => {
    let slow = 0;
    for (let j = 1; j < row.affix.length; j++) slow += Math.max(0, impact?.bigrams?.[row.affix.slice(j - 1, j + 1)]?.impactLow ?? 0);
    return { ...row, slow: slow / Math.max(1, row.affix.length - 1), words: rng.shuffle(row.words.slice()) };
  });
  rng.shuffle(rows);
  // An affix rests for two rounds. Never practised ones come first among the rotating half.
  let free = rows.filter((row) => (last.get(affixId(row)) ?? 99) > 2);
  if (free.length < many) free = rows;
  const chosen = free.filter((row) => row.slow > 0).sort((a, b) => b.slow - a.slow).slice(0, Math.floor(many / 2));
  const rest = free.filter((row) => !chosen.includes(row))
    .sort((a, b) => (last.get(affixId(b)) ?? 99) - (last.get(affixId(a)) ?? 99));
  chosen.push(...rest.slice(0, many - chosen.length));
  rng.shuffle(chosen);
  // A word that also carries another affix of this round would be scored for the wrong one.
  const names = chosen.map(affixId);
  for (const row of chosen) {
    const own = row.words.filter((w) => affixOwner(w, names) === affixId(row));
    if (own.length) row.words = own;
  }

  const items = [], used = new Set(), block = Math.max(4, Math.floor(count * 0.7 / many));
  const take = (row, repeat) => {
    const i = row.words.findIndex((w) => !used.has(w));
    if (i < 0 && !repeat) return null;
    const word = i < 0 ? row.words[rng.nextInt(row.words.length)] : row.words.splice(i, 1)[0];
    if (i >= 0) row.words.push(word);
    used.add(word);
    return { word, id: affixId(row) };
  };
  for (const row of chosen) {
    for (let i = 0; i < 2 && items.length < count; i++) items.push({ word: row.affix, id: affixId(row) });
    for (let i = 2; i < Math.min(block, row.words.length + 2) && items.length < count; i++) items.push(take(row, true));
  }
  // The mix never shows the same affix twice in a row.
  const mix = [];
  for (let i = 0; items.length + mix.length < count; i++) mix.push(take(chosen[i % chosen.length], true));
  for (let i = 0; i + chosen.length <= mix.length; i += chosen.length) {
    const part = rng.shuffle(mix.slice(i, i + chosen.length));
    if (i && part[0].id === mix[i - 1].id) part.reverse();
    mix.splice(i, part.length, ...part);
  }
  items.push(...mix);
  const mask = [];
  for (const { word } of items) {
    if (mask.length) mask.push(false);
    const id = affixOwner(word, names), at = affixStart(id, word), size = id.length - id.indexOf(':') - 1;
    for (let j = 0; j < word.length; j++) mask.push(j >= at && j < at + size);
  }
  const text = items.map((item) => item.word).join(' ');
  return { mode: 'affix', text, parts: 't'.repeat(text.length), focus: names, highlightMask: mask,
    cold: false, manual: false, drill: false, idle: null, drillWords: [], why: Object.create(null), seed: seed >>> 0 };
}
// How the affixes of a round went: time per key and mistakes inside each of them.
export function affixStats(record) {
  const stats = new Map((record.focus || []).map((id) => [id, { latSum: 0, latN: 0, err: 0, n: 0 }]));
  const owner = [];
  let start = 0;
  for (const word of record.text.split(' ')) {
    const id = affixOwner(word, record.focus || []);
    if (id) for (let j = 0, at = affixStart(id, word); j < id.length - id.indexOf(':') - 1; j++) owner[start + at + j] = [id, j];
    start += word.length + 1;
  }
  for (const e of record.events) {
    if (!e.ft || e.bs) continue;
    if (!owner[e.p]) continue;
    const [id, j] = owner[e.p], st = stats.get(id);
    st.n++;
    if (!e.ok) st.err++;
    else if (j > 0 && e.lat > 0 && e.lat < 2000) { st.latSum += e.lat; st.latN++; }
  }
  return stats;
}

// Letter groups. `keys_random` deals every key evenly and nothing can be guessed from habit.
// `keys_smooth` follows the letter sequences of the word bank.
const LETTER_GROUP_BLOCK=/fuck|shit|cunt|nig|fag|rape|dick|cock|slut|whor|twat|jizz|porn|nazi|kike|cum|tits|anus|piss/;
let _chain=null;
function letterChain() {
  if(_chain) return _chain;
  const start=new Float64Array(676),next=new Float64Array(17576);
  WORDS.forEach((w,i)=>{
    const at=j=>w.charCodeAt(j)-97,f=wordFreqWeight(i);
    if(w.length>1) start[at(0)*26+at(1)]+=f;
    for(let j=2;j<w.length;j++) next[(at(j-2)*26+at(j-1))*26+at(j)]+=f;
  });
  return _chain={start,next,words:new Set(WORDS)};
}
const _pieces=new Map();
function piecesWith(code) {
  if(_pieces.has(code)) return _pieces.get(code);
  const list=[],key=String.fromCharCode(code+97);
  WORDS.forEach((word,at)=>{
    for(const size of [4,5]) for(let i=0;i+size<=word.length;i++) {
      const text=word.slice(i,i+size);
      if(text.includes(key)) list.push({text,weight:wordFreqWeight(at)});
    }
  });
  _pieces.set(code,list);
  return list;
}
function generateKeys({scope,seed=1,count=40,impact,mode='letter',focus,states={},drillWords=[],strength,cold}) {
  const track='keys',{schemeId}=scope,smooth=schemeId==='keys_smooth',test=mode==='test',plan=focusPlan(strength);
  mode=test?'test':'letter';
  count=test?360:Number.isSafeInteger(count)?Math.max(1,Math.min(count,10000)):40;
  focus=test?[]:(focus||[]).filter(k=>validFocus(track,mode,k));
  const manual=focus.length>0;
  if(test) drillWords=[];
  cold=!manual&&!test&&!drillWords.length&&(cold??impact?.health.regularSeq<COLD_SESSIONS);
  if(!manual&&impact&&!test&&!cold) focus=selectFocusV3Filtered(impact,states,mode);
  const mine=k=>validFocus(track,'letter',k);
  let idle=null;
  if(!focus.length&&impact&&!test&&!cold) {
    idle={done:[],rest:[]};
    for(const k of Object.keys(states).sort()) {
      if(!mine(k)) continue;
      const bucket=states[k].flags?.resting?idle.rest:states[k].phase==='Done'?idle.done:null;
      if(bucket&&bucket.length<4) bucket.push(k);
    }
  }
  const due=test||drillWords.length?[]:Object.keys(states).sort().filter(k=>mine(k)&&checkReady(states[k],impact?.health,1));
  const rng=new Lcg32(mixSeed(seed>>>0,7)),{start,next,words}=letterChain();
  const codes=focus.map(k=>k.charCodeAt(0)-97),alphabet=Array.from({length:26},(_,i)=>i);
  const all=[],aimed=[];
  // Shuffled decks give every key its turn. The same key never comes twice in a row.
  function deal(deck,letters,last) {
    for(let round=0;round<2;round++) {
      for(let i=deck.length-1;i>=0;i--) if(deck[i]!==last) return deck.splice(i,1)[0];
      deck.unshift(...rng.shuffle(letters.slice()));
    }
    return -1;
  }
  function randomGroup(share,must) {
    const size=4+rng.nextInt(2),at=must<0?-1:rng.nextInt(size),out=[];
    let placed=must<0;
    for(let i=0;i<size;i++) {
      const last=out.length?out[i-1]:-1;
      let c=-1;
      if(!placed&&i>=at&&last!==must) {c=must;placed=true;}
      if(c<0&&share>0&&rng.nextFloat()<share) c=deal(aimed,codes,last);
      out.push(c<0?deal(all,alphabet,last):c);
    }
    return out;
  }
  function weighted(size,mass) {
    let total=0,last=-1;
    for(let i=0;i<size;i++) total+=mass(i);
    if(!(total>0)) return -1;
    let x=rng.nextFloat()*total;
    for(let i=0;i<size;i++) {
      const w=mass(i);
      if(!(w>0)) continue;
      last=i;
      if((x-=w)<0) return i;
    }
    return last;
  }
  function smoothGroup(boost) {
    const gain=c=>codes.includes(c)?boost:1;
    for(let attempt=0;attempt<60;attempt++) {
      const size=4+rng.nextInt(2);
      const pair=weighted(676,i=>start[i]*gain(Math.floor(i/26))*gain(i%26));
      const out=[Math.floor(pair/26),pair%26];
      while(out.length<size) {
        const a=out.at(-2),b=out.at(-1),row=(a*26+b)*26;
        const c=weighted(26,i=>a===b&&i===b?0:next[row+i]*gain(i));
        if(c<0) break;
        out.push(c);
      }
      if(out.length===size&&out.some(c=>[0,4,8,14,20,24].includes(c))) return out;
    }
    return randomGroup(boost>1?plan.keys:0,-1);
  }
  // A piece of a real word is natural by construction, even around a rare key.
  const boosted=new Map();
  function pieceWith(must,boost) {
    const id=must*2+Number(boost>1);
    let list=boosted.get(id);
    if(!list) {
      list=piecesWith(must).map(({text,weight})=>{
        for(let i=0;i<text.length;i++) if(codes.includes(text.charCodeAt(i)-97)) weight*=boost;
        return {text,weight};
      });
      boosted.set(id,list);
    }
    return Array.from(list[weighted(list.length,i=>list[i].weight)].text,c=>c.charCodeAt(0)-97);
  }
  const used=new Set();
  function group(aim,must=-1) {
    let text='';
    for(let attempt=0;attempt<20;attempt++) {
      const out=!smooth?randomGroup(aim?plan.keys:0,must):must>=0?pieceWith(must,aim?plan.boost:1):smoothGroup(aim?plan.boost:1);
      text=String.fromCharCode(...out.map(c=>c+97));
      if(!used.has(text)&&!words.has(text)&&!LETTER_GROUP_BLOCK.test(text)) break;
    }
    used.add(text);
    return text;
  }
  const rows=[];
  if(drillWords.length) for(let i=0;i<count;i++) rows.push({word:drillWords[i%drillWords.length],part:'t'});
  else {
    const extra=test?0:Math.round(count*.1),left=due.reduce((n,k)=>n+checksLeft(states[k]),0);
    const checks=due.length?Math.max(1,extra,Math.min(Math.ceil(left/15),Math.floor(count*.25))):0;
    // Natural groups hardly contain rare keys, so some groups go to the keys seen least.
    const covers=!smooth||test?0:cold?Math.floor(count*.8):checks?Math.max(1,Math.floor(extra/2)):extra;
    const seen=k=>impact?.units?.[k]?.rawAttempts??0;
    const scarce=covers?rng.shuffle(alphabet.map(c=>String.fromCharCode(c+97))).sort((a,b)=>seen(a)-seen(b)):[];
    const probes=focus.length?Math.min(count-checks-covers,Math.round(count*plan.probe)+(checks||covers?0:extra)):count-checks-covers;
    for(let i=0;i<probes;i++) rows.push({word:group(false),part:'p'});
    for(let i=0;i<covers;i++) rows.push({word:group(false,scarce[i%26].charCodeAt(0)-97),part:'e'});
    for(let i=0;i<checks;i++) {
      const id=due[((seed>>>0)+i)%due.length];
      rows.push({word:group(false,id.charCodeAt(0)-97),part:'e',verifyKey:id});
    }
    const musts=smooth?Math.round((count-rows.length)*plan.group):0;
    for(let i=0;rows.length<count;i++) rows.push({word:group(true,i<musts?deal(aimed,codes,-1):-1),part:'t'});
    rng.shuffle(rows);
    // The first key of a round has no interval, so it cannot verify anything.
    const at=rows[0].verifyKey?rows.findIndex(row=>!row.verifyKey):0;
    if(at>0) [rows[0],rows[at]]=[rows[at],rows[0]];
  }
  const prepared=prepareText(rows,schemeId),probePlan=[];
  let parts='';
  for(const row of rows) {
    const start=parts.length+(parts?1:0);
    parts+=(parts?row.part:'')+row.part.repeat(row.word.length);
    probePlan.push({start,end:parts.length,part:row.part,availableWords:3,holdout:!!row.verifyKey,...(row.verifyKey&&{verifyKey:row.verifyKey})});
  }
  return {prepared,...prepared,...focusMask(track,prepared,focus),manual,warning:'',skippedWords:0,text:prepared.targetKeys,parts,probePlan,
    focus,idle,cold,layout:scope.layout??'qwerty',mode,track,schemeId,drillWords,drill:!!drillWords.length,seed:seed>>>0,policyVersion:3,probeVersion:3,
    source:'builtin',partitionId:''};
}

export function nextSessionV3(engine,options={}) {
  const scope=engine.metrics.scope;
  if((options.bank?.sandbox?options.bank.hash:'')!==scope.partitionId) options={...options,bank:null};
  return generateV3({...options,scope,impact:engine.metrics.impact(),states:engine.states});
}

export function generateDrillV3(s,summary) {
  const track=s.track||'en',schemeId=s.schemeId||defaultSchemeForTrack(track);
  const sep=track==='code'?'\n':' ';
  const words=(s.displayText||s.text).split(sep).map(word=>({word,syllables:[]}));
  for(const u of s.units||[]) words[u.word]?.syllables.push(u.syllable);
  const selected=new Set();
  const threshold=computeHesitationThreshold(summary?.medIn||0);
  for(const e of s.events) if(e.ft&&(!e.ok||(e.lat>threshold&&e.lat<2000))&&!e.bs&&e.p>=0&&e.p<s.text.length) {
    const u=s.units?.find(v=>v.start<=e.p&&e.p<(v.start+v.length||v.end));
    const i=u?.word??s.text.slice(0,e.p).split(sep).length-1;
    if(words[i]) selected.add(words[i]);
  }
  let chosen=[...selected];
  if(chosen.length&&track==='en'&&!s.bankId&&!s.units?.length) {
    const errors=extractDrillWords(s,summary);
    if(errors.length) chosen=errors.map(word=>({word}));
  }
  const prepared=track==='code'?prepareCodeText(chosen.map(w=>w.word).join('\n'),
    !!s.displayText&&prepareCodeText(s.displayText).targetKeys!==s.text):prepareText(chosen,schemeId);
  const warning=prepared.targetKeys?'':'empty_drill';
  if(!prepared.targetKeys)chosen=[];
  return {...prepared,prepared,warning,text:prepared.targetKeys,parts:'t'.repeat(prepared.targetKeys.length),
    drill:true,drillWords:chosen.map(w=>w.word),focus:[],...focusMask(track,prepared,[]),
    mode:s.mode==='bigram'?'bigram':'letter',track,schemeId,layout:s.layout||'qwerty',
    partitionId:s.partitionId??(s.source==='sandbox'?s.bankHash||s.bankId||'sandbox':''),
    bankId:s.bankId,bankHash:s.bankHash,source:s.source||(s.bankId?'installed':'builtin'),probePlan:[],seed:0};
}
