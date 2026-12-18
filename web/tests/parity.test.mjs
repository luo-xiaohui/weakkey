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
} from '../src/core/session_gen.js';
import { TypingEngine } from '../src/core/typing_engine.js';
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
  assert.ok(html.includes('synthetic-1'), 'Demo fixture must be inlined');
  assert.equal(html.includes('<script type="module">'), false, 'Built file must use classic <script> for file://');
  assert.equal(/<(script|link)[^>]+https?:\/\//i.test(html), false, 'Must have zero external CDN scripts/styles');

  // Extract the main bundle script and compile with vm.Script
  const scriptMatches = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)];
  assert.ok(scriptMatches.length >= 3, 'Expected inline scripts in built HTML');
  const mainBundle = scriptMatches[scriptMatches.length - 1][1];
  assert.equal(/^\s*(import|export)\s+/m.test(mainBundle), false, 'Bundle must have no import/export');
  new vm.Script(mainBundle, { filename: 'dist-index-bundle.js' });
});

console.log(`\nSummary: ${passed} passed, ${failed} failed.`);
if (failed > 0) process.exit(1);
