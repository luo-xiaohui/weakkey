import {
  MIN_EFFECTIVE_N,
  MIN_EXCESS_LOW_MS,
  thresholdMs,
  accTenths,
  isAdaptiveSession,
  isEnBaselineSession,
  isLowerLetter,
} from './constants.js';
import { HistoryCache } from './metrics_engine.js';
import { FINALS_34, INITIALS_23, ZERO_INITIAL_ID } from './pinyin_tables.js';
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
  if (mode === 'custom' || mode === 'affix') return [];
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
  if (mode === 'custom' || mode === 'affix') return Object.create(null);
  const modeSessions = [];
  const runs = new Map();

  for (let i = 0; i < sessions.length; i++) {
    const session = sessions[i];
    if (!isEnBaselineSession(session) || session.drill || session.mode !== mode) continue;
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
  const adaptive = sessions.filter(s => isAdaptiveSession(s) &&
    ((!settings?.track || settings.track==='en')&&!settings?.activeBankId?isEnBaselineSession(s):
      s.track===settings.track && s.schemeId===settings.schemeId && s.layout===settings.layout &&
      (!settings.activeBankHash||s.bankHash===settings.activeBankHash)&&
      (s.source==='sandbox'?s.bankId===settings.activeBankId:!settings.activeBankId||s.bankId===settings.activeBankId)));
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

export function reduceFocus(state, e) {
  const s = {phase:'Active',stage:0,slipRetries:0,errors:0,maxObservedDay:0,maxObservedTsMs:0,
    pendingDay:0,pendingRound:0,dueDay:0,...state,
    flags:{resting:false,stale:false,limitedCoverage:false,...state?.flags},words:{...state?.words}};
  s.maxObservedTsMs=Math.max(s.maxObservedTsMs,e.tsMs||0);
  const day=s.maxObservedDay=Math.max(s.maxObservedDay,e.currentDay||0);
  if (s.phase==='Done' && day>=s.dueDay) s.phase='ReviewDue';
  if (!(e.attempts>0) || s.flags.resting || s.phase==='Done') return s;
  if (s.phase==='Active'||s.phase==='Relapsed') {
    if (e.ready && e.speedPassed) Object.assign(s,{phase:'PendingVerify',pendingDay:day,
      pendingRound:e.regularSeq||0,words:{},slipRetries:0,errors:0});
    return s;
  }
  if (day<=s.pendingDay && (e.regularSeq||0)<s.pendingRound+3) return s;
  s.flags.limitedCoverage=(e.availableWords??3)<3;
  for (const w of e.holdout||[]) s.words[w]=Math.min(2,(s.words[w]||0)+1);
  s.errors+=e.errors||0;
  if (e.errors===1 && e.attempts>=4 && e.isolatedError && e.speedPassed && !s.slipRetries) {
    s.slipRetries++;
    return s;
  }
  const n=Object.values(s.words).reduce((a,b)=>a+b,0);
  if (n<2*Math.max(2,Math.min(3,e.availableWords??3)) || !e.holdout?.length) return s;
  if (!e.speedPassed || s.errors>s.slipRetries) {
    s.phase=s.phase==='ReviewDue'?'Relapsed':'Active';
    s.stage=0;
  } else {
    s.dueDay=day+[1,3,7,21][s.stage];
    s.stage=Math.min(3,s.stage+1);
    s.phase='Done';
  }
  return Object.assign(s,{words:{},errors:0,slipRetries:0});
}

const isCodeSymbolChar = (c) => typeof c === 'string' && c.length === 1 && c > ' ' && c <= '~' && !/[a-z0-9]/i.test(c);

export function validFocus(track,mode,k) {
  if(typeof k!=='string'||!['letter','bigram'].includes(mode)) return false;
  const single=mode==='letter';
  if(track==='code') {
    if(single) return k.length===5 && k.startsWith('sym:') && isCodeSymbolChar(k[4]);
    return k.length===8 && k.startsWith('cpair:') && isCodeSymbolChar(k[6]) && isCodeSymbolChar(k[7]);
  }
  if(track==='keys') return single&&isLowerLetter(k);
  if(track==='en') return k.length===(single?1:2)&&/^[a-z]+$/.test(k);
  if(single&&k.length===1)return track==='zh-quanpin'?isLowerLetter(k):track==='zh-shuangpin'&&(isLowerLetter(k)||k===';');
  if(track==='zh-quanpin') return k.startsWith(single?'dim:':'syl:');
  return track==='zh-shuangpin'&&(single?k.startsWith('final:'):/^(in_syllable|cross_syllable):/.test(k));
}
// "Key h" and "Initial h" are one keystroke. Automatic focus should not spend two slots on it.
export function focusKeyOf(track,k) {
  if(k.length===1) return k;
  if(track==='zh-quanpin'&&k.startsWith('dim:')) {
    const id=Number(k.slice(4)),name=id<ZERO_INITIAL_ID?INITIALS_23[id]:FINALS_34[id-ZERO_INITIAL_ID-1];
    return name?.length===1?name:'';
  }
  return track==='zh-shuangpin'&&k.startsWith('final:')?k[6]:'';
}
export function selectFocusV3(impact,mode='letter',states={}) {
  return selectFocusV3Filtered(impact,states,mode);
}
export function selectFocusV3Filtered({units,health,scope},states={},mode='letter') {
  const len=mode==='letter'?1:2, cap=len+2;
  const seen=new Set();
  const keys=Object.keys(units).filter(k=>validFocus(scope?.track??'en',mode,k) && units[k].tier==='train' &&
    (!states[k]||(!states[k].flags?.resting&&['Active','Relapsed'].includes(states[k].phase))))
    .sort((a,b)=>compareImpact(units[a],a,units[b],b))
    .filter(k=>{
      const key=focusKeyOf(scope?.track??'en',k);
      return !key||(!seen.has(key)&&seen.add(key));
    });
  if(keys.length>cap) {
    const best=keys.slice(cap-1).reduce((a,b)=>units[a].latencyDeltaMs>=units[b].latencyDeltaMs?a:b);
    if(units[best].latencyDeltaMs>=2*Math.max(8,.04*health.medIn)) keys[cap-1]=best;
  }
  return keys.slice(0,cap);
}

import {EngineV3,compareImpact,sessionChannels,unitExcess} from './metrics_engine.js';


export class TrainingEngineV3 {
  constructor(scope,source) {
    this.metrics=new EngineV3(scope,source);
    this.states={};
    this.runs = new Map();
    this.startExcess = {};
  }
  advanceClock(tsMs,day) {
    const h=this.metrics.health;
    h.maxObservedTsMs=Math.max(h.maxObservedTsMs,tsMs);
    h.maxObservedDay=Math.max(h.maxObservedDay,day);
    for(const key of Object.keys(this.states))
      this.states[key]=reduceFocus(this.states[key],{tsMs:h.maxObservedTsMs,currentDay:h.maxObservedDay});
  }
  // A read-only copy with its own clock. Do not append to it: the history totals are shared.
  // Taking the snapshot now keeps the copy unchanged when the original appends more rounds.
  at(tsMs,day) {
    this.metrics.impact();
    const view=Object.assign(Object.create(TrainingEngineV3.prototype),this,{states:{...this.states},
      runs:new Map([...this.runs].map(([k,run])=>[k,{...run}])),startExcess:{...this.startExcess}});
    view.metrics=Object.assign(Object.create(EngineV3.prototype),this.metrics,{health:{...this.metrics.health}});
    view.advanceClock(tsMs,day);
    return view;
  }
  append(s) {
    const starts=s.drill?[]:(s.focus||[]).filter(k=>validFocus(s.track??'en',s.mode,k)&&!this.runs.get(k)?.rounds);
    const prior=starts.length?this.metrics.impact().units:null;
    if(!this.metrics.append(s)) return false;
    for(const k of starts) {
      const u=prior[k];
      if(u?.hasSamples)this.startExcess[k]=unitExcess(u);
      else delete this.startExcess[k];
    }
    const h=this.metrics.health;
    this.advanceClock(h.maxObservedTsMs,h.maxObservedDay);
    if(s.drill || !['letter','bigram'].includes(s.mode)) return true;
    for(const k of s.focus||[]) if(validFocus(s.track??"en",s.mode,k)) this.states[k]??=reduceFocus(null,{});
    if(!Object.keys(this.states).length) return true;
    // Track all focused attempts independently of holdout-only verification.
    const focused = new Map();
    for (const key of s.focus || []) {
      if (this.states[key]) focused.set(key, { attempts: 0, errors: 0, timed: 0, sum: 0 });
    }
    const median=this.metrics.medianLatency(),samples={};
    const channels=sessionChannels(s);
    let plan=0,dirty=-2;
    for(const ev of s.events) {
      const p=ev.p;
      if(ev.bs || !ev.ft || p<0 || p>=s.text.length) continue;
      while(s.probePlan?.[plan]?.end<=p) plan++;
      const entry=s.probePlan?.[plan];
      const held=entry?.holdout && p>=entry.start && p<entry.end;
      for(const key of channels[p]) {
        const state=this.states[key];
        if(!state) continue;
        const verifying=['PendingVerify','ReviewDue'].includes(state.phase);
        const timed = ev.ok && dirty !== p-1 && ev.lat > 0;
        const latency = timed ? Math.max(20,Math.min(2000,ev.lat)) : 0;
        const stats = focused.get(key);
        if (stats) {
          stats.attempts++;
          if (!ev.ok) stats.errors++;
          if (timed) stats.timed++;
          stats.sum += latency;
        }
        if (verifying ? (!held || (entry.verifyKey && entry.verifyKey!==key)) : !stats) continue;
        const e=samples[key]??={attempts:0,errors:0,holdout:[],sum:0,n:0};
        e.attempts++;
        if(!ev.ok) e.errors++;
        if(held) {
          e.availableWords=entry.availableWords??3;
          e.holdout.push(s.text.slice(entry.start,entry.end));
        }
        if(timed) {
          e.sum+=latency;
          e.n++;
        }
      }
      if(!ev.ok) dirty=p;
    }
    for(const [key,e] of Object.entries(samples)) {
      this.states[key]=reduceFocus(this.states[key],{...e,currentDay:h.maxObservedDay,
        tsMs:h.maxObservedTsMs,regularSeq:h.regularSeq,ready:e.attempts>=4&&!e.errors,
        isolatedError:e.errors===1,speedPassed:e.n>0 && e.sum/e.n<=median+thresholdMs(median)});
    }
    for (const [key, state] of Object.entries(this.states)) {
      const run = this.runs.get(key) ?? { rounds: 0, stalled: 0, away: 0, errorRate: -1, latency: 0 };
      this.runs.set(key, run);
      const stats = focused.get(key);
      if (!stats) {
        run.rounds = run.stalled = 0;
        run.errorRate = -1;
        if (++run.away >= 4) state.flags.resting = false;
        continue;
      }
      run.away = 0;
      run.rounds++;
      run.stalled++;
      if (stats.attempts) {
        const rate = stats.errors / stats.attempts;
        const latency = stats.timed ? stats.sum / stats.timed : 0;
        if (run.errorRate < 0 || rate < run.errorRate ||
            (rate === run.errorRate && latency > 0 && (run.latency === 0 || latency < run.latency))) {
          if (run.errorRate >= 0) run.stalled = 0;
          run.errorRate = rate;
          run.latency = latency;
        }
      }
      if (run.rounds >= 8 || run.stalled >= 4) state.flags.resting = true;
    }
    return true;
  }
}
