#!/usr/bin/env node
// Expanding-window, one session ahead. Each eligible transition votes
// once, so its weight is its empirical frequency in the held-out stream.
import fs from 'node:fs';
import {EngineV3,computeImpact} from '../web/src/core/metrics_engine.js';
import {bigramCategory,physicalLeaf} from '../web/src/core/keyboard_layout.js';
import {Lcg32,expBounded} from '../web/src/core/deterministic_math.js';
import {ascii26} from '../web/src/core/key_domain.js';

function heterogeneous() {
  const rng=new Lcg32(20261221), domain=ascii26();
  const median=[145,165,255,365,125,180,155,245,220,320,125,175,265];
  return Array.from({length:32},(_,i)=>{
    const text=Array.from({length:401},()=>domain.scalarAt(rng.nextInt(domain.size))).join('');
    const events=Array.from(text,(t,p)=>{
      let z=-6;
      for(let j=0;j<12;j++) z+=rng.nextFloat();
      const lat=p?Math.round(median[physicalLeaf(text[p-1],t)]*expBounded(.18*z)):null;
      return {p,t,k:t,ft:1,ok:1,lat};
    });
    return {id:String(i),text,events,mode:'bigram'};
  });
}
function evaluate(name,sessions,limit) {
  const engine=new EngineV3(),prefix=[];
  let n=0,old=0,current=0;
  for(const s of sessions) {
    if(s.mode==='custom'||s.drill) continue;
    if(prefix.length>=3) {
      const v2=computeImpact(prefix), v3=engine.impact();
      let dirty=-2;
      for(const e of s.events) {
        if(!e.ok || e.bs) {dirty=e.p;continue;}
        if(!e.ft || !(e.lat>0) || e.p-dirty<=1 || !e.p) continue;
        const pair=s.text.slice(e.p-1,e.p+1);
        if(!/^[a-z]{2}$/.test(pair)) continue;
        const actual=Math.max(20,Math.min(2000,e.lat));
        const category=bigramCategory(...pair);
        const a=v2.bigrams[pair]?.latS??v2.categories[category].expectedLatMs;
        const b=v3.units[pair]?.predicted??v3.health.medIn;
        old+=Math.abs(actual-a);
        current+=Math.abs(actual-b);
        n++;
      }
    }
    engine.append(s);
    prefix.push(s);
  }
  console.log(name,{n,v2:old/n,v3:current/n,ratio:current/old});
  if(!n || !(current/old<limit)) process.exitCode=1;
}
evaluate('DS-2',heterogeneous(),.85);
evaluate('ui_demo',JSON.parse(fs.readFileSync(new URL('../tests/fixtures/ui_demo.json',import.meta.url))).sessions
  .sort((a,b)=>a.startedAt-b.startedAt),1);
