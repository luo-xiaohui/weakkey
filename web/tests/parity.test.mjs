#!/usr/bin/env node
/**
 * WeakKey v2.0 Web Edition — Cross-Platform Algorithm Parity & Integrity Tests.
 * Uses only Node.js built-ins (zero npm dependencies).
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

import { EN } from '../src/i18n/en.js';
import { ZH } from '../src/i18n/zh.js';

import {
  COLD_SESSIONS,
  WORD_CAP,
  isAdaptiveSession,
} from '../src/core/constants.js';
import {
  WORDS,
  BIGRAM_FREQ,
  wordFreqWeight,
  wordsForLetter,
  wordsForBigram,
} from '../src/core/word_bank.js';
import {
  bigramCategory,
  classifyError,
  fingerInfoOf,
} from '../src/core/keyboard_layout.js';
import {
  aggregate,
  buildItemDetail,
  computeImpact,
  computeSummary,
} from '../src/core/metrics_engine.js';
import {
  computeAutoPace,
  computeFocusStatus,
  selectAutoFocus,
} from '../src/core/adaptive_engine.js';
import {
  generateCustomSession,
  generateDrill,
  generatePractice,
  generateStandardTest,
  normalizeCustomText,
} from '../src/core/session_gen.js';
import { TypingEngine } from '../src/core/typing_engine.js';
import { DEFAULT_SETTINGS } from '../src/storage/settings.js';
import {
  exportBackupJson,
  exportKeystrokesCsv,
  exportSummaryJson,
  parseBackupJson,
} from '../src/storage/backup_codec.js';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const ROOT = path.resolve(__dirname, '../..');
const VERSION = fs.readFileSync(path.join(ROOT, 'VERSION'), 'utf8').trim();
const FIXTURE_RAW = fs.readFileSync(
  path.join(ROOT, 'tests', 'fixtures', 'synthetic_regression.json'),
  'utf8'
);

let passed = 0;
let failed = 0;

function test(name, fn) {
  try {
    fn();
    passed++;
    console.log(`  [PASS] ${name}`);
  } catch (err) {
    failed++;
    console.error(`  [FAIL] ${name}`);
    console.error(`         ${err.message}`);
  }
}

function makeSeededRng(seed = 42) {
  let s = seed >>> 0;
  return () => {
    s = (s * 1664525 + 1013904223) >>> 0;
    return s / 0x100000000;
  };
}

console.log('Running WeakKey v2.0 Web Parity Tests...\n');

// 1. Word bank & bigram frequencies
test('1. Word bank has 1,055 words & 400 bigram frequencies matching C++', () => {
  assert.equal(WORDS.length, 1055);
  assert.equal(BIGRAM_FREQ.size, 400);
  assert.equal(WORDS[0], 'the');
  assert.ok(wordFreqWeight(0) > wordFreqWeight(100));
  assert.ok(wordsForLetter('e').length > 200);
  assert.ok(wordsForBigram('th').length > 20);
});

// 2. Golden C++ parity on synthetic_regression.json
const parsedFixture = parseBackupJson(FIXTURE_RAW);
assert.equal(parsedFixture.ok, true, `Fixture parse failed: ${parsedFixture.errorMessage}`);
const fixtureSessions = parsedFixture.sessions;
const fixtureSummaries = new Map(fixtureSessions.map((s) => [s.id, computeSummary(s)]));
const fixtureAgg = aggregate(fixtureSessions);
const fixtureImpact = computeImpact(fixtureSessions);

test('2a. Synthetic regression fixture: aggregate & impact match C++ golden values', () => {
  assert.equal(fixtureSessions.length, 6);
  const totalEvents = fixtureSessions.reduce((acc, s) => acc + s.events.length, 0);
  assert.equal(totalEvents, 190);

  assert.equal(fixtureAgg.firstTryLetters, 144);
  assert.ok(Math.abs(fixtureAgg.errRate - 3 / 144) < 1e-12);
  assert.equal(fixtureAgg.bigrams.he.n, 18);
  assert.equal(fixtureAgg.bigrams.he.err, 1);
  assert.equal(fixtureAgg.bigrams.th.err, 0);
  assert.equal(fixtureAgg.confMeta['h>e'].ahead, 1);

  assert.ok(Math.abs(fixtureImpact.bigrams.he.err - Math.SQRT1_2) < 1e-9);
  assert.equal(Object.keys(fixtureImpact.categories).length, 4);
});

test('2b. Synthetic regression fixture: session summaries & autoPace match C++ golden values', () => {
  assert.equal(fixtureSummaries.get('synthetic-1').wpm, 60);
  assert.equal(fixtureSummaries.get('synthetic-2').backspaces, 1);
  assert.equal(fixtureSummaries.get('synthetic-3').hesitations, 1);
  assert.ok(Math.abs(fixtureSummaries.get('synthetic-6').wpm - 6.2) < 0.05);

  assert.equal(computeAutoPace('letter', {}, fixtureSessions, fixtureSummaries), 63);
  assert.equal(computeAutoPace('bigram', {}, fixtureSessions, fixtureSummaries), 63);
});

test('2c. Synthetic regression fixture: CSV (19 cols, 190 rows) & summary JSON match C++', () => {
  const csv = exportKeystrokesCsv(fixtureSessions);
  const lines = csv.trimEnd().split('\n');
  assert.equal(lines.length, 191); // 1 header + 190 keystroke rows
  assert.equal(lines[0].split(',').length, 19);
  assert.equal(lines[1].split(',').length, 19);

  const summaryObj = JSON.parse(
    exportSummaryJson({}, fixtureSessions, fixtureSummaries, fixtureAgg, fixtureImpact, VERSION)
  );
  assert.equal(summaryObj.overall.letter_error_rate, 0.0208);
});

// 3. Session generation & TypingEngine invariants
test('3a. Sparse bigram "lk" with 200 words strictly respects WORD_CAP = 2', () => {
  const gen = generatePractice('bigram', {
    sessions: fixtureSessions,
    settings: { len: 200, manualBigram: ['lk'], manualLetter: [] },
    aggregate: fixtureAgg,
    impact: fixtureImpact,
    rng: makeSeededRng(123),
  });
  const words = gen.text.split(' ');
  assert.equal(words.length, 200);
  const freq = new Map();
  for (const w of words) freq.set(w, (freq.get(w) || 0) + 1);
  for (const [w, c] of freq.entries()) {
    assert.ok(c <= WORD_CAP, `Word "${w}" appeared ${c} times (> WORD_CAP ${WORD_CAP})`);
  }
});

test('3b. 60s test generates 360 words; drill after test forces mode "letter"', () => {
  const testGen = generateStandardTest({ rng: makeSeededRng(7) });
  assert.equal(testGen.mode, 'test');
  assert.equal(testGen.text.split(' ').length, 360);

  const mockTestRec = {
    ...fixtureSessions[0],
    id: 'mock-test',
    mode: 'test',
  };
  const mockSum = computeSummary(mockTestRec);
  const drillGen = generateDrill(mockTestRec, mockSum, 'test', {
    sessions: fixtureSessions,
    aggregate: fixtureAgg,
    impact: fixtureImpact,
    rng: makeSeededRng(9),
  });
  assert.equal(drillGen.mode, 'letter');
  assert.equal(drillGen.drill, true);
  assert.ok(drillGen.drillWords.length <= 20);
});

test('3c. TypingEngine enforces 60s cutoff on keystroke and finite 0 WPM on 0ms elapsed', () => {
  let fakeNow = 1000;
  const eng = new TypingEngine(() => fakeNow);
  const testGen = generateStandardTest({ rng: makeSeededRng(11) });
  eng.startNewSession(testGen, null, 'qwerty');

  // 0ms WPM check before any keystroke
  assert.equal(eng.liveMetrics().wpm, 0);

  // Type 15 correct chars at t=1000..2400
  for (let i = 0; i < 15; i++) {
    fakeNow = 1000 + i * 100;
    const out = eng.handlePrintableKey(testGen.text[i]);
    assert.equal(out.accepted, true);
    assert.equal(out.correct, true);
  }
  assert.equal(eng.state, 'running');

  // Jump past 60,000ms and send a keystroke
  fakeNow = 61500;
  const expiredOut = eng.handlePrintableKey(testGen.text[15]);
  assert.equal(expiredOut.finished, true);
  assert.equal(expiredOut.accepted, false);
  assert.equal(eng.state, 'done');

  // 0ms elapsed on normal session still yields finite WPM (0)
  let zeroNow = 5000;
  const eng2 = new TypingEngine(() => zeroNow);
  eng2.startNewSession(
    { mode: 'letter', text: 'ab', parts: 'pp', focus: [] },
    null,
    'qwerty'
  );
  eng2.handlePrintableKey('a');
  eng2.handlePrintableKey('b');
  const m = eng2.liveMetrics();
  assert.equal(Number.isFinite(m.wpm), true);
  assert.equal(m.wpm, 0);
});

// 4. Custom Text isolation
test('4. 100 Custom Text sessions produce 0 delta on adaptive model & cold-start count', () => {
  const customSessions = [];
  for (let i = 0; i < 100; i++) {
    const gen = generateCustomSession('The quick brown fox jumps over the lazy dog! 12345');
    assert.equal(gen.mode, 'custom');
    assert.equal(gen.parts, 'c'.repeat(gen.text.length));
    customSessions.push({
      id: `custom-${i}`,
      mode: 'custom',
      layout: 'qwerty',
      startedAt: 1700000000000 + i * 1000,
      text: gen.text,
      parts: gen.parts,
      focus: [],
      cold: false,
      manual: false,
      drill: false,
      pace: null,
      paceKeep: null,
      pos: gen.text.length,
      events: [
        { p: 0, t: 'T', k: 'x', ok: 0, ft: 1, bs: 0, dt: null, lat: null, ts: 0 },
        { p: 0, t: 'T', k: 'T', ok: 1, ft: 0, bs: 0, dt: 400, lat: null, ts: 400 },
        { p: 1, t: 'h', k: 'h', ok: 1, ft: 1, bs: 0, dt: 500, lat: 500, ts: 900 },
      ],
    });
  }

  const combined = [...fixtureSessions, ...customSessions];
  const combinedSummaries = new Map(combined.map((s) => [s.id, computeSummary(s)]));
  const combinedImpact = computeImpact(combined);

  assert.deepEqual(combinedImpact, fixtureImpact);
  assert.deepEqual(
    selectAutoFocus('letter', combined, combinedImpact),
    selectAutoFocus('letter', fixtureSessions, fixtureImpact)
  );
  assert.deepEqual(
    selectAutoFocus('bigram', combined, combinedImpact),
    selectAutoFocus('bigram', fixtureSessions, fixtureImpact)
  );
  assert.deepEqual(
    computeFocusStatus('letter', combined, combinedImpact),
    computeFocusStatus('letter', fixtureSessions, fixtureImpact)
  );
  assert.equal(
    computeAutoPace('letter', {}, combined, combinedSummaries),
    computeAutoPace('letter', {}, fixtureSessions, fixtureSummaries)
  );
  assert.equal(
    combined.filter(isAdaptiveSession).length,
    fixtureSessions.filter(isAdaptiveSession).length
  );
});

// 5. All 4 keyboard layouts
test('5. All 4 physical layouts (qwerty/colemak/colemak-dh/dvorak) classify geometry accurately', () => {
  // QWERTY: 'e' and 'd' are same finger (left middle)
  assert.equal(bigramCategory('e', 'd', 'qwerty'), 'finger');
  assert.equal(classifyError('e', 0, 'd', 'qwerty'), 'samefinger');

  // Colemak: 'f' is on left index (home row), 't' is left index (home row) -> same finger
  assert.equal(bigramCategory('t', 'g', 'colemak'), 'finger');
  // In Colemak, 'e' is on right middle (row 2, col 7), 'd' is left middle (row 2, col 2) -> alternating hands!
  assert.equal(bigramCategory('e', 'd', 'colemak'), 'alt');

  // Colemak-DH: 'd' is left index (row 2, col 3), 'v' is left index (row 3, col 3) -> same finger
  assert.equal(fingerInfoOf('d', 'colemak-dh').finger, 'l_index');
  assert.equal(fingerInfoOf('g', 'colemak-dh').finger, 'l_index');
  assert.equal(bigramCategory('d', 'g', 'colemak-dh'), 'finger');

  // Dvorak: all vowels (a, o, e, u, i) are on left hand home row
  assert.equal(fingerInfoOf('a', 'dvorak').hand, 'left');
  assert.equal(fingerInfoOf('e', 'dvorak').hand, 'left');
  assert.equal(fingerInfoOf('h', 'dvorak').hand, 'right');
  assert.equal(bigramCategory('a', 'h', 'dvorak'), 'alt');
  assert.equal(bigramCategory('a', 'e', 'dvorak'), 'hand');
});

// 6. Backup v2 roundtrip, rejection, XSS check & built dist verification
test('6a. Backup v2 roundtrip (adaptive + custom_sessions), v3 & summary rejection, dedup', () => {
  const customRec = {
    id: 'custom-roundtrip-1',
    mode: 'custom',
    layout: 'dvorak',
    startedAt: 1700001000000,
    text: 'Hello world',
    parts: 'c'.repeat(11),
    focus: [],
    cold: false,
    manual: false,
    drill: false,
    pace: null,
    paceKeep: null,
    pos: 11,
    events: [{ p: 0, t: 'H', k: 'H', ok: 1, ft: 1, bs: 0, dt: null, lat: null, ts: 0 }],
  };
  const exported = exportBackupJson(
    [...fixtureSessions, customRec],
    { layout: 'colemak-dh', lang: 'zh' },
    VERSION
  );
  const obj = JSON.parse(exported);
  assert.equal(obj.app, 'weakkey');
  assert.equal(obj.version, 2);
  assert.equal(obj.schema_revision, 1);
  assert.equal(obj.sessions.length, 6);
  assert.equal(obj.extensions.custom_sessions.length, 1);

  const reimported = parseBackupJson(exported);
  assert.equal(reimported.ok, true);
  assert.equal(reimported.sessions.length, 7);

  // Reject version > 2
  const v3 = parseBackupJson(JSON.stringify({ app: 'weakkey', version: 3, sessions: [] }));
  assert.equal(v3.ok, false);

  // Reject summary.json
  const summaryJson = exportSummaryJson(
    {},
    fixtureSessions,
    fixtureSummaries,
    fixtureAgg,
    fixtureImpact,
    VERSION
  );
  const rejSum = parseBackupJson(summaryJson);
  assert.equal(rejSum.ok, false);

  // Deduplicate identical IDs
  const dupPayload = JSON.stringify({
    app: 'weakkey',
    version: 2,
    sessions: [fixtureSessions[0], fixtureSessions[0]],
  });
  const dupParsed = parseBackupJson(dupPayload);
  assert.equal(dupParsed.ok, true);
  assert.equal(dupParsed.sessions.length, 1);
});

test('6b. P0 XSS safety: zero innerHTML in web/src/ui/*', () => {
  const uiDir = path.join(ROOT, 'web', 'src', 'ui');
  for (const file of fs.readdirSync(uiDir)) {
    if (!file.endsWith('.js')) continue;
    const src = fs.readFileSync(path.join(uiDir, file), 'utf8');
    assert.equal(
      /\.innerHTML\s*=/.test(src),
      false,
      `Found unsafe innerHTML assignment in web/src/ui/${file}`
    );
  }
});

test('6c. Built web/dist artifacts are self-contained, valid JS, zero external CDN', () => {
  const indexPath = path.join(ROOT, 'web', 'dist', 'index.html');
  const offlinePath = path.join(ROOT, 'web', 'dist', `WeakKey-${VERSION}-web-offline.html`);
  assert.equal(fs.existsSync(indexPath), true, 'web/dist/index.html must exist');
  assert.equal(fs.existsSync(offlinePath), true, 'offline HTML must exist');

  const html = fs.readFileSync(indexPath, 'utf8');
  const offlineHtml = fs.readFileSync(offlinePath, 'utf8');
  assert.equal(html, offlineHtml);

  assert.ok(html.includes('data:image/png;base64,'), 'AppIcon PNG must be inlined');
  assert.ok(html.includes('demo-1'), 'Demo fixture must be inlined');
  assert.equal(html.includes('<script type="module">'), false, 'Built file must use classic <script> for file://');
  assert.equal(/<(script|link)[^>]+https?:\/\//i.test(html), false, 'Must have zero external CDN scripts/styles');

  // Extract the main bundle script and compile with vm.Script
  const scriptMatches = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)];
  assert.ok(scriptMatches.length >= 3, 'Expected inline scripts in built HTML');
  const mainBundle = scriptMatches[scriptMatches.length - 1][1];
  assert.equal(/^\s*(import|export)\s+/m.test(mainBundle), false, 'Bundle must have no import/export');
  new vm.Script(mainBundle, { filename: 'dist-index-bundle.js' });

  // No static <link rel="manifest"> in built offline HTML (must be dynamically injected only on http/https)
  assert.equal(/<link[^>]+rel=["']manifest["']/i.test(offlineHtml), false, 'Offline HTML must not contain static manifest link');
  assert.ok(offlineHtml.includes("location.protocol === 'http:' || location.protocol === 'https:'"));
});

// 7. Convergence Track 3: Golden v2, Cross-layout dual-weight, Custom isolation, Short 60s timeout, CSV injection, Colemak-DH
test('7a. golden_v2.json full parse, (startedAt, id) sort, c->🚀 lossless, cross-layout dual-weight baseline', () => {
  const goldenPath = path.join(ROOT, 'tests', 'fixtures', 'golden_v2.json');
  const goldenRaw = fs.readFileSync(goldenPath, 'utf8');
  const parsed = parseBackupJson(goldenRaw);
  assert.equal(parsed.ok, true, `golden_v2.json parse failed: ${parsed.errorMessage}`);
  assert.equal(parsed.invalidSkipped, 0);

  // Verify (startedAt, id) ascending sort: colemak & qwerty both have startedAt === 100
  const idsAt100 = parsed.sessions.filter((s) => s.startedAt === 100).map((s) => s.id);
  assert.deepEqual(idsAt100, ['colemak', 'qwerty']);

  // Verify non-BMP Unicode c -> 🚀 and CJK t -> 中 lossless roundtrip in backup & summary
  const agg = aggregate(parsed.sessions);
  assert.equal(agg.confusions['c>🚀'], 1);
  assert.equal(agg.confusions['t>中'], 1);
  const imp = computeImpact(parsed.sessions);
  const summaries = new Map(parsed.sessions.map((s) => [s.id, computeSummary(s)]));
  const summaryObj = JSON.parse(exportSummaryJson({}, parsed.sessions, summaries, agg, imp, VERSION));
  const rocketConf = summaryObj.confusions.find((c) => c.target === 'c' && c.typed === '🚀');
  assert.ok(rocketConf, 'Summary confusions must preserve non-BMP c -> 🚀');
  assert.equal(rocketConf.count, 1);

  // Cross-layout dual-weight baseline parity check for bigram "ed"
  // In Colemak, e->d is alt; in QWERTY, e->d is finger.
  // Test clean-latency-weighted exp vs attempt-weighted catErr when one layout has error (no clean latency)
  const makeSession = (id, layout, startedAt, latOk) => ({
    id,
    mode: 'letter',
    layout,
    startedAt,
    text: 'ed',
    parts: 'pp',
    focus: [],
    cold: false,
    manual: false,
    drill: false,
    pace: null,
    paceKeep: null,
    pos: 2,
    events: latOk
      ? [
          { p: 0, t: 'e', k: 'e', ok: 1, ft: 1, bs: 0, dt: null, lat: null, ts: 0 },
          { p: 1, t: 'd', k: 'd', ok: 1, ft: 1, bs: 0, dt: 180, lat: 180, ts: 180 },
        ]
      : [
          { p: 0, t: 'e', k: 'e', ok: 1, ft: 1, bs: 0, dt: null, lat: null, ts: 0 },
          { p: 1, t: 'd', k: 'x', ok: 0, ft: 1, bs: 0, dt: 120, lat: null, ts: 120 },
          { p: 1, t: 'd', k: 'd', ok: 1, ft: 0, bs: 0, dt: 150, lat: 270, ts: 270 },
        ],
  });
  const dualSessions = [
    makeSession('s1', 'colemak', 1000, true), // alt, has clean latency
    makeSession('s2', 'qwerty', 2000, false), // finger, error -> no clean latency
  ];
  const dualImp = computeImpact(dualSessions);
  const dualEd = dualImp.bigrams.ed;
  // Latency baseline must come 100% from alt (only clean latency), while error baseline blends alt + finger
  assert.ok(Math.abs(dualEd.exp - dualImp.categories.alt.expectedLatMs) <= 1e-6);
  const wAlt = dualEd.categoryWeights.alt;
  const wFinger = dualEd.categoryWeights.finger;
  const dualExpectedErr =
    dualImp.categories.alt.errorRate * (wAlt / dualEd.n) +
    dualImp.categories.finger.errorRate * (wFinger / dualEd.n);
  assert.ok(Math.abs(dualEd.catErr - dualExpectedErr) <= 1e-6);
});

test('7b. Custom Text zero-pollution on aggregate, detail, probe word selection & 10,000 char cap', () => {
  assert.equal(DEFAULT_SETTINGS.customSaveHistory, false, 'Default customSaveHistory must be false');
  const longText = 'a'.repeat(12000);
  assert.equal(normalizeCustomText(longText).length, 10000);

  const customSession = {
    id: 'custom-pollute-1',
    mode: 'custom',
    layout: 'qwerty',
    startedAt: 1700005000000,
    text: 'the quick brown fox',
    parts: 'c'.repeat(19),
    focus: [],
    cold: false,
    manual: false,
    drill: false,
    pace: null,
    paceKeep: null,
    pos: 19,
    events: [
      { p: 0, t: 't', k: 't', ok: 1, ft: 1, bs: 0, dt: null, lat: null, ts: 0 },
      { p: 1, t: 'h', k: 'x', ok: 0, ft: 1, bs: 0, dt: 200, lat: null, ts: 200 },
      { p: 1, t: 'h', k: 'h', ok: 1, ft: 0, bs: 0, dt: 200, lat: 400, ts: 400 },
      { p: 2, t: 'e', k: 'e', ok: 1, ft: 1, bs: 0, dt: 350, lat: 350, ts: 750 },
    ],
  };

  const withCustom = [...fixtureSessions, customSession];
  const aggClean = aggregate(fixtureSessions);
  const aggWithCustom = aggregate(withCustom);
  assert.deepEqual(aggWithCustom, aggClean, 'Custom Text must not pollute aggregate()');

  const detailClean = buildItemDetail(fixtureSessions, true, 'h');
  const detailWithCustom = buildItemDetail(withCustom, true, 'h');
  assert.deepEqual(detailWithCustom, detailClean, 'Custom Text must not pollute buildItemDetail()');

  const genClean = generatePractice('letter', {
    sessions: fixtureSessions,
    settings: { len: 30 },
    aggregate: aggClean,
    impact: fixtureImpact,
    rng: makeSeededRng(42),
  });
  const genWithCustom = generatePractice('letter', {
    sessions: withCustom,
    settings: { len: 30 },
    aggregate: aggWithCustom,
    impact: computeImpact(withCustom),
    rng: makeSeededRng(42),
  });
  assert.equal(genWithCustom.text, genClean.text, 'Custom Text must not alter probe word selection');
  assert.equal(genWithCustom.parts, genClean.parts);
});

test('7c. Short (<10 chars) 60s test timeout fully resets engine so typing can resume cleanly', () => {
  let fakeNow = 1000;
  const eng = new TypingEngine(() => fakeNow);
  const testGen = generateStandardTest({ rng: makeSeededRng(17) });
  eng.startNewSession(testGen, null, 'qwerty');

  // Type only 4 chars (< 10)
  for (let i = 0; i < 4; i++) {
    fakeNow = 1000 + i * 100;
    eng.handlePrintableKey(testGen.text[i]);
  }
  assert.equal(eng.state, 'running');
  assert.equal(eng.pos, 4);

  // Timer expires at 61500ms
  fakeNow = 61500;
  const expired = eng.checkTestTimeout();
  assert.equal(expired, true);
  assert.equal(eng.state, 'ready', 'Short 60s test must reset to ready, not done');
  assert.equal(eng.hasStart, false, 'hasStart must be reset to false');
  assert.equal(eng.pos, 0, 'pos must be reset to 0');

  // Subsequent typing must work cleanly without getting stuck
  fakeNow = 62000;
  const nextOut = eng.handlePrintableKey(testGen.text[0]);
  assert.equal(nextOut.accepted, true);
  assert.equal(nextOut.correct, true);
  assert.equal(eng.state, 'running');
  assert.equal(eng.pos, 1);
});

test('7d. CSV formula injection escaping and Colemak-DH ANSI Angle Mod finger parity', () => {
  const formulaSession = {
    id: '=CMD("calc")',
    mode: 'letter',
    layout: 'qwerty',
    startedAt: 1700000000000,
    text: '+@ -a',
    parts: 'ppppp',
    focus: [],
    cold: false,
    manual: false,
    drill: false,
    pace: null,
    paceKeep: null,
    pos: 5,
    events: [
      { p: 0, t: '+', k: '+', ok: 1, ft: 1, bs: 0, dt: null, lat: null, ts: 0 },
      { p: 1, t: '@', k: '@', ok: 1, ft: 1, bs: 0, dt: 100, lat: 100, ts: 100 },
      { p: 3, t: '-', k: '=', ok: 0, ft: 1, bs: 0, dt: 100, lat: null, ts: 200 },
    ],
  };
  const csv = exportKeystrokesCsv([formulaSession]);
  const lines = csv.split('\n');
  assert.ok(lines[1].startsWith('"\'=CMD(""calc"")",'), `Expected escaped session id, got: ${lines[1]}`);
  assert.ok(lines[1].includes(",'+,'+,"), `Expected escaped + cells, got: ${lines[1]}`);
  assert.ok(lines[2].includes(",'@,'@,"), `Expected escaped @ cells, got: ${lines[2]}`);
  assert.ok(lines[3].includes(",'-,'=,"), `Expected escaped - and = cells, got: ${lines[3]}`);

  // Colemak-DH ANSI Angle Mod row 3: xcdvzkh,./ -> fingers 1233344567
  assert.equal(fingerInfoOf('x', 'colemak-dh').finger, 'l_ring');
  assert.equal(fingerInfoOf('c', 'colemak-dh').finger, 'l_middle');
  assert.equal(fingerInfoOf('d', 'colemak-dh').finger, 'l_index');
  assert.equal(fingerInfoOf('v', 'colemak-dh').finger, 'l_index');
  assert.equal(fingerInfoOf('z', 'colemak-dh').finger, 'l_index');
  assert.equal(fingerInfoOf('k', 'colemak-dh').finger, 'r_index');
  assert.equal(fingerInfoOf('h', 'colemak-dh').finger, 'r_index');
});

// 8. Track 3 UI/UX Polish Regression Assertions
test('8a. CSS class unification, toolbar purification, scatter plot & practice summary contracts', () => {
  const htmlTpl = fs.readFileSync(path.join(ROOT, 'web', 'index.template.html'), 'utf8');
  const baseCss = fs.readFileSync(path.join(ROOT, 'web', 'styles', 'base.css'), 'utf8');
  const viewsCss = fs.readFileSync(path.join(ROOT, 'web', 'styles', 'views.css'), 'utf8');
  const tokensCss = fs.readFileSync(path.join(ROOT, 'web', 'styles', 'tokens.css'), 'utf8');
  const appJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'ui', 'app.js'), 'utf8');
  const statsJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'ui', 'stats_view.js'), 'utf8');
  const scatterJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'ui', 'scatter_plot.js'), 'utf8');
  const practiceJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'ui', 'practice_view.js'), 'utf8');
  const enJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'i18n', 'en.js'), 'utf8');
  const zhJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'i18n', 'zh.js'), 'utf8');

  // P0 CSS classes unified
  for (const sel of ['.ch.cur.wrong', '.custom-textarea', '.bar-track > .bar', '.focus-chip.on', '.slayout', '.snav', '.conf-matrix', '.res-actions']) {
    assert.ok(viewsCss.includes(sel), `views.css must define ${sel}`);
  }
  for (const sel of ['.mgrp', '.mlbl', '.chk-row', '.tag', '.sel-sm', '.tnum', '.global-banner']) {
    assert.ok(baseCss.includes(sel), `base.css must define ${sel}`);
  }
  assert.equal(baseCss.includes('.dot-badge'), false, 'base.css must not define .dot-badge');
  assert.ok(tokensCss.includes('--accent-ink: #ffffff'), 'tokens.css must define WCAG AA --accent-ink');
  assert.ok(tokensCss.includes('--accent-text: #a44e09'), 'tokens.css must define WCAG AA --accent-text');

  // Toolbar purification
  assert.equal(htmlTpl.includes('id="bLangToggle"'), false, 'Redundant bLangToggle must be removed');
  assert.ok(/<button[^>]+id="brandHome"/.test(htmlTpl), 'brandHome must be a semantic <button>');
  assert.equal(/id="bDisp"[^>]*data-prac/.test(htmlTpl), false, 'bDisp must remain visible on Stats view');
  assert.equal(appJs.includes('•'), false, 'bData must not append bullet dot to label');

  // Scatter plot X-axis (exLatSigned) & 160->450ms hold gesture
  assert.ok(statsJs.includes('exLatSigned'), 'stats_view.js must use signed exLatSigned for scatter X-axis');
  assert.ok(scatterJs.includes('HOLD_DEADZONE_MS = 160'), 'scatter_plot.js must use 160ms deadzone');
  assert.ok(scatterJs.includes('HOLD_TRIGGER_MS = 450'), 'scatter_plot.js must use 450ms hold trigger');
  assert.equal(enJs.includes('380ms'), false, 'en.js must not hardcode 380ms');
  assert.equal(zhJs.includes('380ms'), false, 'zh.js must not hardcode 380ms');

  // Stats nav & Practice summary contracts
  assert.equal(statsJs.includes('nav.back_practice'), false, 'Stats view must not render redundant back button');
  assert.ok(practiceJs.includes('isAccOk'), 'practice_view.js must use isAccOk() for target accuracy');
  assert.ok(practiceJs.includes('this.dom.textCanvas.hidden = true'), 'practice_view.js must hide textCanvas on session complete');
});

test('8b. All static i18n keys used in web/src/ui/*.js exist in both en.js and zh.js', () => {
  const uiDir = path.join(ROOT, 'web', 'src', 'ui');
  const missing = [];
  for (const file of fs.readdirSync(uiDir)) {
    if (!file.endsWith('.js')) continue;
    const src = fs.readFileSync(path.join(uiDir, file), 'utf8');
    for (const m of src.matchAll(/\bt\(\s*'([a-z0-9_.]+)'/g)) {
      const key = m[1];
      if (!(key in EN)) missing.push(`EN missing ${key} (${file})`);
      if (!(key in ZH)) missing.push(`ZH missing ${key} (${file})`);
    }
  }
  assert.deepEqual(missing, [], `Missing i18n keys:\n${missing.join('\n')}`);
});

test('8c. P1 regressions: i18n placeholder parity, scatter quadrants, replay ts timing, min-samples 0 clamp', () => {
  const uiDir = path.join(ROOT, 'web', 'src', 'ui');
  const extractPlaceholders = (str) =>
    [...String(str).matchAll(/\{([a-zA-Z0-9_]+)\}/g)].map((m) => m[1]).sort();

  // 1) EN/ZH placeholder symmetry across all shared keys
  const mismatchLocale = [];
  for (const key of Object.keys(EN)) {
    if (!(key in ZH)) continue;
    const pEn = extractPlaceholders(EN[key]);
    const pZh = extractPlaceholders(ZH[key]);
    if (pEn.join(',') !== pZh.join(',')) {
      mismatchLocale.push(`${key}: EN=[${pEn}] vs ZH=[${pZh}]`);
    }
  }
  assert.deepEqual(mismatchLocale, [], `EN/ZH placeholder mismatch:\n${mismatchLocale.join('\n')}`);

  // 2) Every static t('key', ...) call in web/src/ui/*.js must supply all required {placeholders}
  const unresolved = [];
  for (const file of fs.readdirSync(uiDir)) {
    if (!file.endsWith('.js')) continue;
    const src = fs.readFileSync(path.join(uiDir, file), 'utf8');
    for (const m of src.matchAll(/\bt\(\s*'([a-z0-9_.]+)'\s*(?:,\s*\{([\s\S]*?)\})?\s*\)/g)) {
      const key = m[1];
      const paramsBody = m[2] || '';
      const required = extractPlaceholders(EN[key] || '');
      if (!required.length) continue;
      for (const ph of required) {
        const hasProp = new RegExp(`(?:^|[,{\\s])${ph}\\s*(?:[:,}\\s]|$)`).test(paramsBody);
        if (!hasProp) {
          unresolved.push(`${file}: t('${key}') missing placeholder {${ph}}`);
        }
      }
    }
  }
  assert.deepEqual(unresolved, [], `Unresolved i18n placeholders:\n${unresolved.join('\n')}`);

  // Verify key rendered templates have zero leftover {placeholders}
  assert.equal(/\{[^}]+\}/.test(EN['scatter.auto_focus'].replace('{items}', 'e t')), false);
  assert.equal(/\{[^}]+\}/.test(ZH['trend.zoom_badge'].replace('{n}', '5').replace('{total}', '20')), false);
  assert.equal(/\{[^}]+\}/.test(EN['records.replay_title'].replace('{mode}', 'Letter').replace('{date}', '2026-01-01')), false);
  assert.ok('overview.focus_mastered' in EN && 'overview.focus_resting' in EN);
  assert.ok('overview.focus_mastered' in ZH && 'overview.focus_resting' in ZH);

  // 3) Scatter quadrant mapping
  const scatterJs = fs.readFileSync(path.join(uiDir, 'scatter_plot.js'), 'utf8');
  for (const qKey of ['scatter.q_fast_err', 'scatter.q_slow_err', 'scatter.q_fast_ok', 'scatter.q_slow_ok']) {
    assert.ok(scatterJs.includes(`'${qKey}'`), `scatter_plot.js must reference ${qKey}`);
  }
  for (const badKey of ['scatter.q_tl', 'scatter.q_tr', 'scatter.q_bl', 'scatter.q_br']) {
    assert.equal(scatterJs.includes(badKey), false, `scatter_plot.js must not reference invalid ${badKey}`);
  }

  // 4) Replay real-time delay uses numeric ts (nextEv.ts - ev.ts), not char target t
  const statsJs = fs.readFileSync(path.join(uiDir, 'stats_view.js'), 'utf8');
  assert.ok(statsJs.includes('nextEv.ts - ev.ts'), 'stats_view.js must compute replay delay with nextEv.ts - ev.ts');
  assert.equal(statsJs.includes('nextEv.t - ev.t'), false, 'stats_view.js must not use nextEv.t - ev.t');

  // 5) Min-samples 0 clamping: 0 -> 1 (not fallback 10), empty/NaN -> 10
  assert.equal(statsJs.includes('Number(input.value) || 10'), false, 'commitMinN must not coerce 0 via || 10');
  const clampMinN = (rawStr) => {
    const raw = String(rawStr).trim();
    const num = raw === '' ? NaN : Number(raw);
    return Number.isFinite(num) ? Math.max(1, Math.min(200, Math.round(num))) : 10;
  };
  assert.equal(clampMinN('0'), 1);
  assert.equal(clampMinN('-5'), 1);
  assert.equal(clampMinN('1'), 1);
  assert.equal(clampMinN('250'), 200);
  assert.equal(clampMinN(''), 10);
  assert.equal(clampMinN('abc'), 10);
});

console.log(`\nSummary: ${passed} passed, ${failed} failed.`);
if (failed > 0) process.exit(1);
