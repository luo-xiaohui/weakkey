#!/usr/bin/env node
/**
 * Generates the shared 26-session Demo fixture (tests/fixtures/ui_demo.json)
 * used by both Desktop and Web Demo Mode so visual parity QA runs on identical data.
 */
import fs from 'node:fs';
import assert from 'node:assert/strict';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { areAdjacent } from '../web/src/core/keyboard_layout.js';
import { aggregate, computeImpact } from '../web/src/core/metrics_engine.js';
import { generatePractice, generateStandardTest } from '../web/src/core/session_gen.js';
import { TypingEngine } from '../web/src/core/typing_engine.js';
import { exportBackupJson, parseBackupJson } from '../web/src/storage/backup_codec.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const OUT_PATH = path.join(ROOT, 'tests', 'fixtures', 'ui_demo.json');

// Deterministic Mulberry32 PRNG (avoid student-ID-like 10-digit 20xx literals)
function makeRng(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function makeNormal(rng, stdDev) {
  let spare = null;
  return () => {
    if (spare !== null) {
      const v = spare;
      spare = null;
      return v * stdDev;
    }
    let u = 0;
    let v = 0;
    while (u <= 1e-12) u = rng();
    v = rng();
    const mag = Math.sqrt(-2 * Math.log(u));
    spare = mag * Math.sin(2 * Math.PI * v);
    return mag * Math.cos(2 * Math.PI * v) * stdDev;
  };
}

const LETTER_PENALTY = {
  b: 78, y: 62, p: 54, v: 46, q: 40, x: 36, k: 28, w: 22,
};
const BIGRAM_PENALTY = {
  ed: 85, ce: 70, un: 58, my: 52, br: 48, ol: 44, ki: 40,
};
const ERROR_RATE = {
  b: 0.085, y: 0.065, v: 0.05, p: 0.045, x: 0.04,
};

function wrongKeyFor(target, rng) {
  const neighbours = [];
  for (let c = 97; c <= 122; c++) {
    const ch = String.fromCharCode(c);
    if (ch !== target && areAdjacent(target, ch, 'qwerty')) neighbours.push(ch);
  }
  if (!neighbours.length) return target === 'e' ? 'r' : 'e';
  return neighbours[Math.floor(rng() * neighbours.length)];
}

const PLAN = [
  'letter', 'letter', 'letter',
  'letter', 'letter', 'bigram', 'letter', 'test',
  'bigram', 'letter', 'letter', 'bigram', 'letter',
  'test', 'bigram', 'letter', 'bigram', 'letter',
  'letter', 'bigram', 'test', 'letter', 'bigram',
  'letter', 'bigram', 'letter',
];

// This migration fixture was recorded with the 2.1 bank and adaptive policy.
// Replay its actual lessons, including retries and timer cutoffs. Regeneration
// with today's policy is a separate, explicit write operation.
function checkDemo() {
  const raw=fs.readFileSync(OUT_PATH,'utf8');
  const parsed=parseBackupJson(raw);
  assert.ok(parsed.ok && !parsed.invalidSkipped);
  assert.deepEqual(parsed.sessions.map(s=>s.mode),PLAN);
  for (const s of parsed.sessions) {
    let now=0;
    const engine=new TypingEngine(()=>now);
    engine.startNewSession(s,null,s.layout);
    for (const e of s.events) {
      now=e.ts;
      assert.ok(engine.handlePrintableKey(e.k).accepted,s.id);
    }
    if (s.mode==='test') {now=60000;engine.checkTestTimeout();}
    assert.equal(engine.state,'done');
    assert.equal(engine.record.pos,s.pos);
    assert.deepEqual(engine.record.events,s.events);
  }
  console.log('Legacy demo replay verified:',PLAN.length,'sessions');
}

function main() {
  if(process.argv.includes('--check')) return checkDemo();
  const rng = makeRng(0x574b3231);
  const jitter = makeNormal(rng, 22);
  let now = 86400 * 1000;
  const engine = new TypingEngine(() => now);
  const sessions = [];

  const settings = {
    len: 30,
    target: 96,
    manualLetter: [],
    manualBigram: [],
  };

  // Fixed anchor timestamp (rebased relative to current time when loaded into Demo Mode)
  const ANCHOR_MS = 1797000000000;
  const SPAN_MS = 14 * 24 * 3600 * 1000;

  for (let i = 0; i < PLAN.length; i++) {
    const mode = PLAN[i];
    const progress = i / (PLAN.length - 1);
    const agg = aggregate(sessions);
    const impact = computeImpact(sessions);
    const gen =
      mode === 'test'
        ? generateStandardTest({ rng })
        : generatePractice(mode, { settings, sessions, aggregate: agg, impact, rng, lang: 'en' });
    if (!gen.text) continue;

    engine.startNewSession(gen, null, 'qwerty');

    const skill = 1.0 - 0.45 * progress;
    const base = 172.0 - 26.0 * progress;
    let previous = ' ';

    for (let step = 0; step < gen.text.length * 2; step++) {
      if (engine.pos >= gen.text.length || engine.state === 'done') break;
      const target = gen.text[engine.pos];
      let latency = base + jitter();
      if (previous === ' ' && target !== ' ') latency += 58.0;
      if (LETTER_PENALTY[target]) latency += LETTER_PENALTY[target] * skill;
      const isLower = (ch) => ch >= 'a' && ch <= 'z';
      if (isLower(previous) && isLower(target)) {
        const bg = previous + target;
        if (BIGRAM_PENALTY[bg]) latency += BIGRAM_PENALTY[bg] * skill;
      }
      latency = Math.max(70, Math.min(900, latency));

      let errP = 0.011;
      if (ERROR_RATE[target]) errP = ERROR_RATE[target] * skill;
      if (isLower(target) && rng() < errP) {
        now += Math.round(latency * 0.8);
        const badOut = engine.handlePrintableKey(wrongKeyFor(target, rng));
        if (badOut.finished) break;
        latency = Math.max(70, Math.min(900, 240 + jitter()));
      }
      now += Math.round(latency);
      const out = engine.handlePrintableKey(target);
      previous = target;
      if (out.finished) break;
    }

    if (engine.state === 'running') {
      now += 61 * 1000;
      engine.checkTestTimeout();
    }
    if (engine.state !== 'done') continue;

    const rec = engine.finalizeRecord();
    rec.id = `demo-${i + 1}`;
    rec.startedAt = Math.round(ANCHOR_MS - SPAN_MS + progress * SPAN_MS - 25 * 60 * 1000);
    sessions.push(rec);
    now += 3 * 60 * 1000;
  }

  const rawJson = exportBackupJson(sessions, { appVersion: '2.1.0', exportedAtMs: ANCHOR_MS });
  const json = JSON.stringify(JSON.parse(rawJson));
  // Self-check round-trip through backup codec
  const parsed = parseBackupJson(json);
  if (!parsed.ok || parsed.sessions.length !== PLAN.length) {
    throw new Error(
      `Demo fixture verification failed: ok=${parsed.ok}, count=${parsed.sessions?.length}, err=${parsed.errorMessage}`
    );
  }

  fs.writeFileSync(OUT_PATH, json + '\n', 'utf8');
  console.log(`Generated ${path.relative(ROOT, OUT_PATH)}: ${sessions.length} sessions, ${json.length} bytes`);
}

main();
