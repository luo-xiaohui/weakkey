import {
  MIN_EFFECTIVE_N,
  MIN_EXCESS_LOW_MS,
  thresholdMs,
  LAT_SMOOTHING_K,
  ERR_SMOOTHING_K,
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
  cache ??= new HistoryCache();
  const modeSessions = [];
  const runs = new Map();

  for (let i = 0; i < sessions.length; i++) {
    const session = sessions[i];
    if (!cache.covers(session) || session.drill || session.mode !== mode) continue;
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
      const seconds = item.impact / 1000;
      const cost = seconds > 0 && seconds < 0.1 ? '<0.1' : fixed(seconds, 1);
      parts.push(
        isEn
          ? `${cost} s extra per 1k words`
          : `每千词多花 ${cost} 秒`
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
    ((!settings?.track || settings.track==='en')&&!settings?.activeBankId?
      isEnBaselineSession(s)&&(!settings?.layout||(s.layout??'qwerty')===settings.layout):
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
      const kept = (n, margin) => paced.length >= n && paced.slice(-n).every((sample) =>
        Math.abs(sample.record.pace - previous) < 0.5 && accTenths(sample.summary.acc) >= target + margin);
      // Two rounds clearly above the target raise the pace. Just meeting it takes four, and then one step.
      candidate = paceAsInt(kept(2, 10) ? Math.max(previous + 2, previous * 1.05)
        : kept(4, 0) && paced.slice(-4).every((sample) => sample.summary.wpm >= previous) ? previous + 1 : previous);
    }
  }

  return Math.max(lower, Math.min(upper, candidate));
}

// How much practice counts as evidence. A unit passes on its last 36 appearances, then on six held-out ones.
const WINDOW=36,MIN_WINDOW=20,CHECKS=6,PROGRESS_MIN=48;
// Even with its allowance no finger may be more than 16% slower than similar movements: ln(1.16) is .15.
const PASS_LOG=.1,EASE_MAX=.05,CHECK_LOG=.15;
const checksPerWord=available=>available>=3?2:available===2?3:CHECKS;
export const checksLeft=state=>CHECKS-(state?.checks?.length??0);
// Words come from imported decks, so `constructor` must not find an inherited function.
export const timesSeen=(words,word)=>words&&Object.hasOwn(words,word)?words[word]:0;
// A unit that just passed its training rests for a day or two rounds before the check. `ahead` counts the
// round that is being prepared.
export const checkReady=(state,health,ahead=0)=>!state.flags?.resting && (state.phase==='ReviewDue' ||
  (state.phase==='PendingVerify' && (!health || !((health.maxObservedDay??0)<=state.pendingDay) ||
    !((health.regularSeq??0)+ahead<state.pendingRound+3))));

// `verdict` is 'ready' once training evidence suffices, then 'pass' or 'fail' for the held-out words.
export function reduceFocus(state, e) {
  const s = {phase:'Active',stage:0,maxObservedDay:0,maxObservedTsMs:0,pendingDay:0,pendingRound:0,dueDay:0,...state,
    flags:{resting:false,stale:false,limitedCoverage:false,...state?.flags},words:{...state?.words},checks:state?.checks??[]};
  s.maxObservedTsMs=Math.max(s.maxObservedTsMs,e.tsMs||0);
  const day=s.maxObservedDay=Math.max(s.maxObservedDay,e.currentDay||0);
  if (s.phase==='Done' && day>=s.dueDay) s.phase='ReviewDue';
  if (!e.verdict || s.phase==='Done') return s;
  if (s.phase==='Active'||s.phase==='Relapsed') {
    if (e.verdict==='ready') {
      Object.assign(s,{phase:'PendingVerify',pendingDay:day,pendingRound:e.regularSeq||0});
      s.flags.resting=false;
    }
  } else if (e.verdict==='pass') {
    s.dueDay=day+[1,3,7,21][s.stage];
    s.stage=Math.min(3,s.stage+1);
    s.phase='Done';
  } else if (e.verdict==='fail') {
    s.phase=s.phase==='ReviewDue'?'Relapsed':'Active';
    s.stage=0;
  }
  return Object.assign(s,{words:{},checks:[]});
}
// Little fingers, ring fingers and rows away from home may stay a little slower.
function easeOf(ch,layout) {
  const info=fingerInfoOf(ch,layout);
  if(!info) return 0;
  const reach=getLayoutSpec(layout).keyToCoord.get(unshift(ch))?.[0]===2?0:.04;
  return Math.min(EASE_MAX,(info.finger.endsWith('pinky')?.08:info.finger.endsWith('ring')?.04:0)+reach);
}
// One appearance of a unit: sums over its keys, so a long syllable counts once. `clean` is the usual chance of
// typing it without a slip. `fair` is the same with a limit per key: careless typing is no excuse.
const SLIP_MAX=.055;
const emptyLook=()=>({n:0,log:0,ease:0,mu:0,clean:1,fair:1,wrong:0,start:false});
function addKey(look,o,wrong,ease) {
  look.clean*=1-o.rate;
  look.fair*=1-Math.min(SLIP_MAX,o.rate);
  if(wrong) look.wrong=1;
  if(o.start) look.start=true;
  if(o.y>0) {look.n++; look.log+=o.y-o.mu; look.ease+=ease; look.mu+=o.mu;}
}
function tally(looks) {
  let timed=0,log=0,eased=0,mu=0,wrong=0,rate=0,fair=0;
  for(const l of looks) {
    wrong+=l.wrong; rate+=1-l.clean; fair+=1-l.fair;
    if(l.n) {timed++; log+=l.log/l.n; eased+=(l.log-l.ease)/l.n; mu+=l.mu/l.n;}
  }
  return {count:looks.length,timed,log,eased,mu,wrong,rate,fair};
}
// Slips up to one and a half times the usual rate are normal, and one slip always is. The pause before a word
// hides how slow its first key is, so later keys decide when there are enough.
function passes(looks,minTimed,speed) {
  const all=tally(looks),inside=tally(looks.filter(l=>!l.start)),t=inside.timed>=minTimed?inside:all;
  return all.wrong<=Math.max(1,Math.floor(all.fair*1.5+.5)) && t.timed>=minTimed && speed(t);
}
// The window is looked at after every round, so half a standard error keeps a slow key from passing by luck.
const trained=t=>t.eased/t.timed+.15/Math.sqrt(t.timed)<=PASS_LOG;
// At the check the latest window only has to agree.
const steady=t=>t.eased/t.timed<=PASS_LOG;
const verified=t=>t.log/t.timed<=CHECK_LOG;
function excessOf(looks,errCost) {
  const t=tally(looks);
  return (t.timed?expBounded(t.mu/t.timed)*Math.max(0,expm1Bounded(t.log/(t.timed+LAT_SMOOTHING_K))):0)+
    Math.max(0,(t.wrong-t.rate)/(t.count+ERR_SMOOTHING_K))*errCost;
}

const isCodeSymbolChar = (c) => typeof c === 'string' && c.length === 1 && c > ' ' && c <= '~' && !/[a-z0-9]/i.test(c);

export function validFocus(track,mode,k) {
  if(typeof k!=='string'||!['letter','bigram'].includes(mode)) return false;
  const single=mode==='letter';
  if(track==='code') {
    if(single) return k.length===5 && k.startsWith('sym:') && (isCodeSymbolChar(k[4])||/[0-9]/.test(k[4]));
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

import {EngineV3,compareImpact} from './metrics_engine.js';
import {expBounded,expm1Bounded} from './deterministic_math.js';
import {fingerInfoOf,getLayoutSpec,unshift} from './keyboard_layout.js';


export class TrainingEngineV3 {
  constructor(scope) {
    this.metrics=new EngineV3(scope);
    this.states={};
    this.runs = new Map();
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
      runs:new Map([...this.runs].map(([k,run])=>[k,{...run}]))});
    view.metrics=Object.assign(Object.create(EngineV3.prototype),this.metrics,{health:{...this.metrics.health}});
    view.advanceClock(tsMs,day);
    return view;
  }
  // Extra time per key when the current run of practice began and now, once both ends hold different evidence.
  progress(key) {
    const run=this.runs.get(key);
    if(!run||run.seen<PROGRESS_MIN||run.recent.length<MIN_WINDOW) return null;
    const cost=this.metrics.impact().health.errCost;
    return {from:excessOf(run.first,cost),to:excessOf(run.recent,cost)};
  }
  append(s) {
    if(!this.metrics.append(s)) return false;
    const h=this.metrics.health,layout=this.metrics.scope.layout;
    this.advanceClock(h.maxObservedTsMs,h.maxObservedDay);
    if(s.drill || !['letter','bigram'].includes(s.mode)) return true;
    const focus=(s.focus||[]).filter(k=>validFocus(s.track??'en',s.mode,k));
    for(const k of focus) this.states[k]??=reduceFocus(null,{});
    if(!Object.keys(this.states).length) return true;
    const looks=new Map(),held=new Map(),open=new Map();
    let plan=0;
    for(const o of this.metrics.lastRound) {
      while(s.probePlan?.[plan]?.end<=o.p) plan++;
      const entry=s.probePlan?.[plan],check=entry?.holdout && o.p>=entry.start?entry:null;
      for(const key of o.ids) {
        if(!this.states[key]) continue;
        const wrong=key.length>2?o.wrong:o.error,ease=easeOf(o.t,layout);
        const last=open.get(key);
        // Only units of several keys can continue from one key to the next.
        let look=last && key.length>2 && o.unit>=0 && last.unit===o.unit && last.p===o.p-1?last.look:null;
        if(!look) {
          look=emptyLook();
          if(!looks.has(key)) looks.set(key,[]);
          looks.get(key).push(look);
        }
        addKey(look,o,wrong,ease);
        open.set(key,{p:o.p,unit:o.unit,look});
        // A held-out line can check every due unit it contains, not only the one it was picked for.
        if(!check) continue;
        const word=s.text.slice(check.start,check.end);
        if(!held.has(key)) held.set(key,new Map());
        const words=held.get(key);
        if(!words.has(word)) words.set(word,{...emptyLook(),word,round:h.regularSeq,available:check.verifyKey&&check.verifyKey!==key||!(check.availableWords>0)?3:check.availableWords});
        addKey(words.get(word),o,wrong,ease);
      }
    }
    const rateCost=this.metrics.errorCost()/this.metrics.medianLatency();
    for(const key of Object.keys(this.states)) {
      const run=this.runs.get(key)??{rounds:0,stalled:0,away:0,best:null,seen:0,first:[],recent:[]};
      this.runs.set(key,run);
      const mine=looks.get(key)??[],focused=focus.includes(key);
      if(focused && !run.rounds) {run.seen=0; run.first=[];}
      run.seen+=mine.length;
      if(run.first.length<WINDOW) run.first=[...run.first,...mine].slice(0,WINDOW);
      run.recent=[...run.recent,...mine].slice(-WINDOW);
      let state=this.states[key],verdict=null;
      const clock={currentDay:h.maxObservedDay,tsMs:h.maxObservedTsMs,regularSeq:h.regularSeq};
      if(state.phase==='Active'||state.phase==='Relapsed') {
        if(mine.length && run.recent.length>=MIN_WINDOW && passes(run.recent,15,trained)) verdict='ready';
      } else if(held.has(key) && checkReady(state,h)) {
        state=reduceFocus(state,{});
        for(const [word,look] of held.get(key)) {
          state.flags.limitedCoverage=look.available<3;
          // An untimed key says nothing about speed, and a familiar word must not fill the whole test.
          const seen=timesSeen(state.words,word);
          if((!look.n&&!look.wrong)||seen>=checksPerWord(look.available)) continue;
          // Six checks decide, together with the latest window: six presses alone let too many slow keys pass.
          // The last check waits for another round.
          if(state.checks.length>=CHECKS || (state.checks.length===CHECKS-1&&state.checks[0].round===look.round)) break;
          state.words[word]=seen+1;
          state.checks=[...state.checks,look];
        }
        if(state.checks.length>=CHECKS)
          verdict=passes(state.checks,CHECKS-1,verified)&&passes(run.recent,15,steady)?'pass':'fail';
        this.states[key]=state;
      }
      if(verdict) {
        state=this.states[key]=reduceFocus(state,{...clock,verdict});
        // A failed check needs new evidence before the next one.
        if(verdict==='fail') run.recent=[];
      }
      if(!focused) {
        run.rounds=run.stalled=0;
        run.best=null;
        if(++run.away>=4) state.flags.resting=false;
        continue;
      }
      run.away=0;
      run.rounds++;
      run.stalled++;
      if(mine.length&&run.recent.length) {
        const t=tally(run.recent),score=(t.timed?t.log/t.timed:0)+t.wrong/t.count*rateCost;
        if(run.best===null||score<run.best-.02) {
          if(run.best!==null) run.stalled=0;
          run.best=score;
        }
      }
      if((state.phase==='Active'||state.phase==='Relapsed')&&(run.rounds>=8||run.stalled>=4)) state.flags.resting=true;
    }
    return true;
  }
}
