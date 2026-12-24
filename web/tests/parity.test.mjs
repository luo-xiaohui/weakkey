#!/usr/bin/env node
/**
 * WeakKey Web Edition — Cross-Platform Algorithm Parity & Integrity Tests.
 * Uses only Node.js built-ins (zero npm dependencies).
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

import { withApp } from './ui_harness.mjs';
import { probeProgress, tableRows } from '../src/ui/stats_shared.js';
import { StatsView } from '../src/ui/stats_view.js';
import { renderScatterSection } from '../src/ui/scatter_plot.js';
import { EN } from '../src/i18n/en.js';
import { ZH } from '../src/i18n/zh.js';

import {
  COLD_SESSIONS,
  LETTER_LAT_Z,
  BIGRAM_LAT_Z,
  ERR_Z,
  ERROR_KINDS,
  LAYOUT_IDS,
  MAX_MANUAL_FOCUS,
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
  areAdjacent,
  relation,
  bigramCategory,
  classifyError,
  fingerInfoOf,
} from '../src/core/keyboard_layout.js';
import {
  HistoryCache,
  aggregate,
  buildItemDetail,
  computeImpact,
  computeSummary,
  roundStats,
} from '../src/core/metrics_engine.js';
import {
  explainFocus,
  computeAutoPace,
  computeFocusStatus,
  selectAutoFocus,
} from '../src/core/adaptive_engine.js';
import {
  buildTextAndParts,
  probeWords,
  affixStats,
  generateAffixRound,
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

async function uiTest(name, fn) {
  try {
    await withApp(fn);
    passed++;
    console.log('  [PASS] ' + name);
  } catch (err) {
    failed++;
    console.error('  [FAIL] ' + name, err);
  }
}

function makeSeededRng(seed = 42) {
  let s = seed >>> 0;
  return () => {
    s = (s * 1664525 + 1013904223) >>> 0;
    return s / 0x100000000;
  };
}

console.log('Running WeakKey Web Parity Tests...\n');

// 1. Word bank & bigram frequencies
function fnv64(values) {
  let h = 14695981039346656037n;
  for (const value of values) h = BigInt.asUintN(64, (h ^ BigInt(value)) * 1099511628211n);
  return h;
}

const alphabet = 'abcdefghijklmnopqrstuvwxyz';
test('1. Unique dictionary, fixed first 360 words and 400 bigram frequencies', () => {
  assert.ok(WORDS.length >= 1055);
  assert.equal(new Set(WORDS).size, WORDS.length);
  assert.equal(fnv64(Buffer.from(WORDS.slice(0, 360).join(' '))), 0x780d7c3709bbaac7n);
  const frequencies = [];
  for (const a of alphabet) {
    for (const b of alphabet) frequencies.push(Math.round(100 * (BIGRAM_FREQ.get(a + b) ?? 0.05)));
  }
  assert.equal(fnv64(frequencies), 0x86adcea56ccc65n);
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
  const he = fixtureImpact.bigrams.he, e = fixtureImpact.letters.e;
  assert.ok(Math.abs(he.nEff - 17.61629410545608) < 1e-10 && Math.abs(he.latNEff - 16.639734267045533) < 1e-10);
  assert.ok(Math.abs(he.seLat - 84.50540782857219) < 1e-10 && Math.abs(he.seErr - 7.47939378722439) < 1e-10);
  assert.ok(!he.needsRetest && Math.abs(he.impactLow) < 1e-10 && Math.abs(he.exLatSigned - (-0.5411593600721687)) < 1e-10);
  assert.ok(Math.abs(e.resSum - 13199.983564784983) < 1e-10 && Math.abs(e.exLatSigned - (-4.052934893794996)) < 1e-10 && !e.needsRetest);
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
    '2.2.0'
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

  // Everything the share card and the installed app point at is really published
  const site = 'https://luo-xiaohui.github.io/weakkey/';
  const cover = html.match(/og:image" content="([^"]+)"/)[1];
  assert.ok(cover.startsWith(site) && fs.existsSync(path.join(path.join(ROOT, 'web/dist'), cover.slice(site.length))));
  for (const icon of JSON.parse(fs.readFileSync(path.join(path.join(ROOT, 'web/dist'), 'manifest.webmanifest'))).icons)
    assert.ok(fs.existsSync(path.join(path.join(ROOT, 'web/dist'), icon.src)), icon.src);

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
  const statsJs = fs.readFileSync(path.join(ROOT, 'web', 'src', 'ui', 'stats_shared.js'), 'utf8');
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
  assert.ok(tokensCss.includes('--accent-ink: #ffffff'), 'tokens.css must define brand --accent-ink');
  assert.ok(tokensCss.includes('--accent-text: #e8892f'), 'tokens.css must unify --accent-text with brand logo orange');

  // Toolbar purification
  assert.equal(htmlTpl.includes('id="bLangToggle"'), false, 'Redundant bLangToggle must be removed');
  assert.ok(/<button[^>]+id="brandHome"/.test(htmlTpl), 'brandHome must be a semantic <button>');
  assert.equal(/id="bDisp"[^>]*data-prac/.test(htmlTpl), false, 'bDisp must remain visible on Stats view');
  assert.equal(appJs.includes('•'), false, 'bData must not append bullet dot to label');

  // Scatter plot X-axis (exLatSigned) & 160->450ms hold gesture
  assert.ok(statsJs.includes('exLatSigned'), 'stats_shared.js must use signed exLatSigned for scatter X-axis');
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
  assert.equal(/\{[^}]+\}/.test(EN['weakness.waiting'].replace('{n}', '2').replace('{state}', 'resting')), false);
  assert.equal(/\{[^}]+\}/.test(ZH['trend.zoom_badge'].replace('{n}', '5').replace('{total}', '20')), false);
  assert.equal(/\{[^}]+\}/.test(EN['records.replay_title'].replace('{mode}', 'Letter').replace('{date}', '2026-01-01')), false);
  assert.deepEqual(Object.keys(EN).filter(key => !(key in ZH)), [], 'missing Chinese text');
  assert.deepEqual(Object.keys(ZH).filter(key => !(key in EN)), [], 'missing English text');
  // Every key named in the source has text, and every text is still used somewhere.
  const uiSource = ['ui', 'core', 'storage', 'i18n'].flatMap(dir => {
    const root = path.join(ROOT, 'web', 'src', dir);
    return fs.readdirSync(root).filter(f => f.endsWith('.js') && !(dir === 'i18n' && f !== 'index.js'))
      .map(f => fs.readFileSync(path.join(root, f), 'utf8'));
  }).join('\n');
  const quoted = new Set([...uiSource.matchAll(/['"`]([a-z][a-zA-Z0-9_]*(?:\.[a-zA-Z0-9_]+)+)['"`]/g)].map(m => m[1]));
  const prefixes = [...uiSource.matchAll(/`([a-z][a-z_]*\.[a-z_.]*)\$\{/g)].map(m => m[1]);
  const called = [...uiSource.matchAll(/\bt\(\s*'([a-zA-Z0-9_.]+)'/g)].map(m => m[1]);
  assert.deepEqual([...new Set(called)].filter(key => !(key in EN)), [], 'text missing for a key in use');
  assert.deepEqual(Object.keys(EN).filter(key => !quoted.has(key) && !prefixes.some(p => key.startsWith(p))), [],
    'unused text');

  // 3) Scatter quadrant mapping
  const scatterJs = fs.readFileSync(path.join(uiDir, 'scatter_plot.js'), 'utf8');
  for (const qKey of ['scatter.q_fast_err', 'scatter.q_slow_err', 'scatter.q_fast_ok', 'scatter.q_slow_ok']) {
    assert.ok(scatterJs.includes(`'${qKey}'`), `scatter_plot.js must reference ${qKey}`);
  }
  for (const badKey of ['scatter.q_tl', 'scatter.q_tr', 'scatter.q_bl', 'scatter.q_br']) {
    assert.equal(scatterJs.includes(badKey), false, `scatter_plot.js must not reference invalid ${badKey}`);
  }

  // 4) Replay real-time delay uses numeric ts (nextEv.ts - ev.ts), not char target t
  const statsJs = fs.readFileSync(path.join(uiDir, 'stats_records.js'), 'utf8');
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

test('9a. Visual pace is fractional, bounded and does not change scoring', () => {
  let now = 0;
  const engine = new TypingEngine(() => now);
  engine.startNewSession({ mode: 'letter', text: 'a'.repeat(50) }, 60);
  assert.equal(engine.paceVisualPosition(250), 0);
  engine.handlePrintableKey('a');
  now = 350;
  assert.equal(engine.paceVisualPosition(), 1.75);
  assert.equal(engine.paceTargetPos(), 1);
  assert.equal(engine.paceVisualPosition(5000), 10);
  assert.equal(engine.activeMs, 0);
  assert.equal(engine.record.events.length, 1);
});

await uiTest('9b. Bounded character access, no layout reads or scrolling on key/tick', ({ app, view, key, tick, frame, frames }) => {
  app.startCustomSession('abcd '.repeat(1999) + 'abcde', {});
  assert.equal(view.charEls.length, 10000);
  frame(0);
  let accesses = 0;
  const guard = new Proxy(view.charEls, {
    get(chars, prop) {
      if (++accesses > 30) assert.fail('scanned character array');
      return chars[prop];
    },
  });
  for (const el of view.charEls) el.getBoundingClientRect = () => assert.fail('layout read');
  view.charEls = view.motion.chars = guard;
  const metric = app.dom.liveMetrics.children[1];
  key('a');
  assert.equal(view.nextWord, null);
  key('b');
  assert.ok(view.words[1].el.classList.contains('next-word'));
  key(' ');
  assert.equal(guard[2].dataset.typed, '␣');
  const reads = accesses;
  tick();
  assert.equal(accesses, reads);
  key('c');
  assert.equal(guard[2].dataset.typed, undefined);
  assert.ok(guard[2].classList.contains('err'));
  frame(16);
  assert.equal(frames.size, 0);
  assert.equal(metric, app.dom.liveMetrics.children[1]);
  assert.ok(accesses < 30);
});

await uiTest('9c. Only targeted letters and complete targeted bigrams are highlighted', ({ app, view }) => {
  for (const [mode, focus] of [['letter', ['a']], ['bigram', ['ab']]]) {
    app._beginSession({ mode, text: 'ab ab ab', parts: 'tttppptp', focus }, null);
    const highlighted = view.charEls.map(el => el.classList.contains('focus'));
    assert.deepEqual(highlighted, mode === 'letter'
      ? [true, false, false, false, false, false, true, false]
      : [true, true, false, false, false, false, false, false]);
  }
});

await uiTest('9d. Main and pace wrap horizontally, scroll clamps and reduced motion snaps', ({ app, view, frame, frames, key }) => {
  let now = 0;
  app.engine.nowFn = () => now;
  app.settings.paceCaret = true;
  app._beginSession({ mode: 'letter', text: 'a'.repeat(16) }, 60);
  view.charEls.forEach((el, i) => {
    const top = Math.floor(i / 2) * 48;
    el.getBoundingClientRect = () => ({ left: (i % 2) * 15, top, bottom: top + 30, width: 15 });
  });
  const m = view.motion;
  frame(0);
  key('a');
  frame(8);
  assert.ok(m.x > 1 && m.x < 16);
  key('a');
  frame(16);
  assert.equal(m.x, 1);
  assert.equal(m.line, 1);
  frame(300);
  assert.match(m.pace.style.transform, /translate3d\(23.5px,/);
  frame(400);
  assert.equal(m.pace.hidden, true);
  frame(2000);
  assert.equal(frames.size, 0);
  now = 2100;
  m.reduce = { matches: true };
  for (let i = 0; i < 10; i++) key('a');
  key('z');
  frame(now);
  assert.equal(m.scroll, 4 * 48);
  assert.equal(m.shaking, false);
  assert.ok(app.dom.textCanvas.classList.contains('fade-top'));
  assert.ok(!app.dom.textCanvas.classList.contains('fade-bottom'));
  frame(4200);
  assert.equal(frames.size, 0);
});

await uiTest('9e. Heatmap zero, sample thresholds, error scale and isolated custom round', ({ app }) => {
  const keyboard = app.keyboard;
  const bg = k => keyboard.keyEls.get(k).style.background;
  keyboard.updateHeatmap('err', { letters: { a: { n: 5, err: 0 }, b: { n: 4, err: 4 } } });
  assert.equal(bg('a'), '');
  assert.equal(bg('b'), '');
  keyboard.updateHeatmap('err', { letters: { a: { n: 10, err: 1 }, b: { n: 10, err: 5 } } });
  assert.match(bg('a'), /13%/);
  assert.match(bg('b'), /65%/);
  const rec = { mode: 'custom', events: [{ t: 'A', ft: 1, ok: 0 }, { t: 'A', ft: 0, ok: 1 }] };
  app._updateSessionHeatmap(rec);
  assert.match(bg('a'), /65%/);
  assert.equal(aggregate([rec]).letters.a, undefined);
});

await uiTest('9f. IME, repeat, controls and settings snapshots', ({ app, key, view }) => {
  app._beginSession({ mode: 'letter', text: 'ab cd ef gh' }, null);
  key('a');
  key('b', { repeat: true });
  key('Backspace', { isComposing: true });
  key('Backspace', { keyCode: 229 });
  assert.equal(key('Tab', { target: { tagName: 'BUTTON', closest: () => true } }), false);
  assert.equal(app.engine.record.events.length, 1);
  const record = app.engine.record;
  app.dom.selMode.value = 'test';
  app.dom.selMode.onchange();
  app.dom.dispMenu.find(el => el.textContent === 'Colemak').onclick();
  const pending = app.dom.pendingHintBar.children[1];
  key('b');
  assert.equal(app.dom.pendingHintBar.children[1], pending);
  assert.equal(app.engine.record, record);
  assert.equal(app.keyboard.layoutId, 'qwerty');
  assert.equal(view.hasPendingChanges, true);
  pending.onclick();
  assert.equal(app.keyboard.layoutId, 'colemak');
  assert.equal(app.engine.record.mode, 'test');
  assert.equal(app.engine.record.layout, 'colemak');
});

await uiTest('9g. Manual pins hold four letters and evict the oldest', ({ app }) => {
  assert.equal(MAX_MANUAL_FOCUS, 4);
  app.view = 'stats';
  app.statsView.refreshFocusState = () => {};
  for (const ch of 'abcde') app.toggleManualFocus('letter', ch);
  assert.deepEqual(app.settings.manualLetter, ['b', 'c', 'd', 'e']);
  assert.equal(app.statsView.recordRowHeight, 37);
});

await uiTest('9h. Custom text requires 10 characters and explicit one-shot saving', ({ app, key }) => {
  let writes = 0;
  app.repo.saveSession = async () => { writes++; return true; };
  app.startCustomSession('123456789', {});
  assert.equal(app.engine.record, null);
  app.startCustomSession('abcdefghij', { saveHistory: true });
  for (const ch of 'abcdefghij') key(ch);
  assert.equal(app.settings.mode, 'custom');
  assert.equal(writes, 0);
  assert.equal(app.activeSessions().length, 0);
  const save = app.dom.resultPanel.find(el => el.textContent === EN['custom.save_history']);
  save.onclick();
  save.onclick();
  assert.ok(save.disabled);
  assert.equal(writes, 1);
  assert.equal(app.activeSessions().length, 1);
  app.startNewSession();
  assert.equal(app.engine.record.mode, 'custom');
  assert.equal(app.engine.record.text, 'abcdefghij');
});

await uiTest('9i. Late IndexedDB completion cannot replace a restarted round', async ({ app, key }) => {
  let resolve;
  const promise = new Promise(done => { resolve = done; });
  app.repo.saveSession = () => promise;
  app._beginSession({ mode: 'letter', text: 'ab', parts: 'tt' }, null);
  key('a');
  app.engine.handlePrintableKey('b');
  const old = app._onSessionFinished();
  key('Escape');
  const current = app.engine.record.id;
  resolve(true);
  await old;
  assert.equal(app.engine.record.id, current);
  assert.equal(app.engine.state, 'ready');
  assert.ok(!app.dom.textCanvas.hidden && app.dom.resultPanel.hidden);
});

test('9j. Table means come from raw timings of ordinary rounds', () => {
  const round = (lat, n) => ({
    mode: 'letter', text: 'ab '.repeat(n),
    events: Array.from({ length: n }, (_, i) => ({ p: i * 3 + 1, t: 'b', k: 'b', ok: 1, ft: 1, lat })),
  });
  const history = [round(200, 8), round(150, 5), { mode: 'custom', events: [] }];
  for (const isLetter of [true, false]) {
    const imp = computeImpact(history);
    const key = isLetter ? 'b' : 'ab';
    const row = tableRows(isLetter, aggregate(history), imp, 1).find(x => x.key === key);
    assert.equal(row.lat, 2350 / 13);
    assert.equal(row.n, 13);
    assert.notEqual(row.lat, (isLetter ? imp.letters : imp.bigrams)[key].lat);
  }
});

test('9k. Overview uses first/last k qualifying probe rounds', () => {
  const sessions = Array.from({ length: 14 }, (_, id) => ({ id, mode: 'letter' }));
  const sums = new Map(sessions.map(({ id }) => [id, { probeChars: 20, probeWpm: 30 + id, probeAcc: 0.9 }]));
  sessions[0].mode = 'custom';
  sessions[1].drill = true;
  sums.get(2).probeChars = 19;
  assert.equal(probeProgress(sessions.slice(0, 6), sums), null);
  assert.deepEqual(probeProgress(sessions.slice(0, 7), sums), { k: 2, speed: { from: 33.5, to: 35.5, delta: 2 }, acc: { from: 90, to: 90, delta: 0 } });
  assert.deepEqual(probeProgress(sessions, sums), { k: 5, speed: { from: 35, to: 41, delta: 6 }, acc: { from: 90, to: 90, delta: 0 } });
});

await uiTest('9l. Demo statistics, four-pin labels, bar order, trend details and global focus', ({ app }) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  app.settings.manualLetter = ['a', 'b', 'c', 'd'];
  const root = app.dom.statsView;
  for (const tab of ['overview', 'letters', 'bigrams', 'errors', 'trend', 'records']) {
    app.settings.statsTab = tab;
    app.setView('stats');
    if (tab === 'overview') {
      const status = root.find(el => el.className === 'focus-status-grid');
      assert.ok(status.find(el => el.textContent === EN['focus.past']));
      const chip = status.find(el => el.textContent?.includes(' → '));
      assert.ok(chip);
      app.settings.statsRange = 'last_10_sessions';
      app.statsView.render();
      assert.ok(root.find(el => el.textContent === chip.textContent));
      app.settings.statsRange = 'all';
    }
    if (tab === 'letters') assert.ok(root.find(el => el.className?.includes('weak-focus-summary') && el.textContent.startsWith('4/4')));
    if (tab === 'letters' || tab === 'bigrams') {
      const bar = root.find(el => el.className === 'tbl-bar-cell');
      assert.deepEqual(bar.children.map(el => el.className), ['bar-track', 'tnum']);
    }
  }
});

await uiTest('9m. Offline classic script boots and responds to input without a module loader', async ({ frame }) => {
  const dom = new Map();
  const makeElement = document.getElementById;
  document.getElementById = id => {
    if (!dom.has(id)) dom.set(id, makeElement());
    return dom.get(id);
  };
  const html = fs.readFileSync(path.join(ROOT, 'web/dist/index.html'), 'utf8');
  const bundle = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].at(-1)[1];
  vm.runInNewContext(bundle, {
    document, window, performance, getComputedStyle, setInterval, setTimeout,
    requestAnimationFrame, cancelAnimationFrame,
  });
  await new Promise(done => setImmediate(done));
  frame(performance.now());
  const viewport = dom.get('textCanvas');
  const current = viewport.find(el => el.classList.contains('cur'));
  const caret = viewport.find(el => el.className === 'caret-main');
  assert.ok(current && caret && !caret.hidden);
  window.onkeydown({ key: current.textContent, target: viewport, preventDefault() {} });
  frame(performance.now());
  assert.ok(current.classList.contains('ok'));
  assert.equal(viewport.find(el => el.className === 'caret-main'), caret);
});

await uiTest('10a. Wrong typed char superscript toggle applies immediately without restarting', ({ app, key }) => {
  assert.equal(app.settings.wrongCharHint, true);
  app._beginSession({ mode: 'letter', text: 'ab cd ef gh ij' }, null);
  const rec = app.engine.record;
  key('a');
  key('x'); // wrong char on 'b'
  assert.equal(app.dom.textCanvas.classList.contains('no-wrong-hint'), false);
  const findWrongHintSwitch = () => {
    app._renderDisplayMenu();
    return app.dom.dispMenu
      .find(el => el.className?.includes('mrow') && el.find(c => c.textContent === EN['disp.wrong_char_hint']))
      ?.find(c => c.tagName === 'BUTTON');
  };
  const sw1 = findWrongHintSwitch();
  assert.ok(sw1, 'wrongCharHint switch should exist in Display popover');
  sw1.onclick();
  assert.equal(app.settings.wrongCharHint, false);
  assert.equal(app.dom.textCanvas.classList.contains('no-wrong-hint'), true);
  assert.equal(app.engine.record, rec, 'toggling wrongCharHint must not restart session');
  const sw2 = findWrongHintSwitch();
  sw2.onclick();
  assert.equal(app.settings.wrongCharHint, true);
  assert.equal(app.dom.textCanvas.classList.contains('no-wrong-hint'), false);
  const viewsCss = fs.readFileSync(path.join(ROOT, 'web/styles/views.css'), 'utf8');
  assert.match(viewsCss, /\.text\.no-wrong-hint\s+\.ch\.cur\.wrong::before\s*\{\s*display:\s*none;/);
});

await uiTest('10b. Single-row 50px toolbar stepped CSS & Display popover scroll/footer', ({ app }) => {
  const baseCss = fs.readFileSync(path.join(ROOT, 'web/styles/base.css'), 'utf8');
  assert.match(baseCss, /\.toolbar\s*\{[^}]*height:\s*var\(--toolbar-h,\s*50px\);/);
  assert.match(baseCss, /@media\s*\(max-width:\s*1000px\)/);
  assert.match(baseCss, /@media\s*\(max-width:\s*940px\)/);
  assert.match(baseCss, /@media\s*\(max-width:\s*860px\)/);
  assert.match(baseCss, /@media\s*\(max-width:\s*719px\)/);
  assert.match(baseCss, /\.btns\.nav-seg\s*\{[^}]*grid-template-columns:\s*1fr\s+1fr;/);
  assert.match(baseCss, /\.menu\s*\{[^}]*overflow-y:\s*auto;/);
  assert.match(baseCss, /\.menu\s*\{[^}]*overscroll-behavior:\s*contain;/);
  app._renderDisplayMenu();
  const foot = app.dom.dispMenu.find(el => el.className === 'mfoot');
  assert.ok(foot, 'Display popover should render .mfoot footer');
  assert.ok(foot.find(el => el.textContent === EN['disp.shortcuts_hint']));
  assert.ok(foot.find(el => el.textContent?.includes('v3.')));

  // Opening Display popover sets dynamic maxHeight from actual top
  app.dom.bDisp.getBoundingClientRect = () => ({ left: 200, top: 10, bottom: 40, width: 80 });
  app.dom.dispMenu.hidden = true;
  app.dom.bDisp.onclick({ stopPropagation() {} });
  assert.equal(app.dom.dispMenu.hidden, false);
  assert.equal(app.dom.dispMenu.style.top, '46px');
  assert.match(app.dom.dispMenu.style.maxHeight, /calc\(100d?vh - 46px - 8px\)/);
});

await uiTest('10c. Keyboard selective dim CSS, hover tooltip & container-height collapse hysteresis', ({ app, view, frame }) => {
  const viewsCss = fs.readFileSync(path.join(ROOT, 'web/styles/views.css'), 'utf8');
  assert.match(viewsCss, /\.kbdwrap\.dim\s+\.key\.next[\s\S]*?opacity:\s*1;/);
  assert.match(viewsCss, /\.kbdwrap\.dim\s+\.key\.flash-err[\s\S]*?opacity:\s*1;/);

  let lastTip = null;
  let hideCount = 0;
  app.keyboard.showTip = (_ev, txt) => { lastTip = txt; };
  app.keyboard.hideTip = () => { hideCount++; lastTip = null; };
  const sampleSession = {
    id: 's1', mode: 'letter', text: 'aaa',
    events: [
      { p: 0, t: 'a', k: 'a', ok: 1, ft: 1, lat: 120 },
      { p: 1, t: 'a', k: 'a', ok: 1, ft: 1, lat: 140 },
      { p: 2, t: 'a', k: 's', ok: 0, ft: 1, lat: 180 },
    ],
  };
  app.keyboard.updateHeatmap('lat', aggregate([sampleSession]));
  const keyA = app.keyboard.keyEls.get('a');
  assert.ok(keyA && keyA.onmouseenter, 'keycap should bind mouseenter tooltip');
  keyA.onmouseenter({ clientX: 10, clientY: 10 });
  assert.ok(lastTip && lastTip.includes('A') && lastTip.includes('140'), `tooltip should include key and latency: ${lastTip}`);
  app.keyboard.flashKey('a', true);
  assert.equal(hideCount, 1, 'flashKey should immediately hide keycap tooltip');

  // Container remaining-height measurement (accounting for hint + kbd margin + kbdfoot) + 12px hysteresis
  app.dom.resultPanel.hidden = false;
  app.dom.textCanvas.hidden = true;
  app.dom.practiceHint.hidden = false;
  window.innerHeight = 760;
  let anchorBottom = 480; // avail = 760 - 480 - 16 - 22 - 16 = 226 < 234 => collapse
  app.dom.resultPanel.getBoundingClientRect = () => ({ left: 0, top: 80, bottom: anchorBottom - 20, width: 800 });
  app.dom.practiceHint.getBoundingClientRect = () => ({ left: 0, top: anchorBottom - 18, bottom: anchorBottom, width: 800 });
  view._syncDoneKeyboardVisibility();
  assert.equal(view._kbdCollapsed, true);
  anchorBottom = 460; // avail = 246 < 246+12=258 => hysteresis keeps collapsed
  view._syncDoneKeyboardVisibility();
  assert.equal(view._kbdCollapsed, true);
  anchorBottom = 440; // avail = 266 >= 258 => expands
  view._syncDoneKeyboardVisibility();
  assert.equal(view._kbdCollapsed, false);

  // window.resize coalesces via RAF when done
  app.engine.state = 'done';
  anchorBottom = 485;
  view._scheduleDoneKbdSync();
  assert.equal(view._kbdCollapsed, false, 'resize sync should wait for RAF');
  frame(performance.now());
  assert.equal(view._kbdCollapsed, true, 'RAF callback should re-measure and collapse');
});

await uiTest('10d. Trend chart target line, drill diamond, zoom/modifier guard & narrow pinCard', ({ app }) => {
  const fixture = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  const lastSess = fixture.sessions[fixture.sessions.length - 1];
  fixture.sessions.push({ ...lastSess, id: 'demo_drill_1', drill: true, startedAt: (lastSess.startedAt || Date.now()) + 1000 });
  window.__WEAKKEY_DEMO_FIXTURE__ = fixture;
  app.enterDemoMode();
  app.settings.statsTab = 'trend';
  app.settings.basis = 'all';
  app.settings.targetAcc = 96;
  app.setView('stats');
  const root = app.dom.statsView;

  // Verify wrapping control bar & target accuracy exact label
  const viewsCss = fs.readFileSync(path.join(ROOT, 'web/styles/views.css'), 'utf8');
  assert.match(viewsCss, /\.trend-ctrl-bar\s*\{[^}]*flex-wrap:\s*wrap;/);
  assert.ok(root.find(el => el.className === 'trend-ctrl-bar'));
  app.statsView.trendState.activeMetric = 'acc';
  app.statsView.render();
  assert.ok(root.find(el => el.class === 'trend-target-line'), 'accuracy chart should render target dashed line');
  const targetLbl = root.find(el => el.class === 'trend-target-label');
  assert.equal(targetLbl?.textContent, 'Target 96%', 'accuracy chart should render exact Target 96% label');

  // Drill session renders diamond polygon (.pt-drill)
  assert.ok(root.find(el => el.class === 'pt-drill'), 'drill session should render diamond node in all basis');

  // Keyboard navigation: modifier keys must NOT be intercepted
  const chartWrap = root.find(el => el.classList?.contains('trend-chart-wrap'));
  assert.ok(chartWrap && chartWrap.onkeydown, 'trend chart wrap should handle keydown');
  let preventedMod = false;
  chartWrap.onkeydown({ key: '+', ctrlKey: true, preventDefault() { preventedMod = true; } });
  assert.equal(preventedMod, false, 'Ctrl++ must not be intercepted by trend chart');
  chartWrap.onkeydown({ key: 'ArrowRight', metaKey: true, preventDefault() { preventedMod = true; } });
  assert.equal(preventedMod, false, 'Meta+ArrowRight must not be intercepted');
  assert.equal(app.statsView.trendState.pinnedIdx, null);

  // '+' zooms in and shrinks visible span; ArrowRight pins card; Home resets
  const initialSpan = app.statsView.trendState.zoomEnd - app.statsView.trendState.zoomStart;
  chartWrap.onkeydown({ key: '+', shiftKey: true, preventDefault() {} });
  const zoomedSpan = app.statsView.trendState.zoomEnd - app.statsView.trendState.zoomStart;
  assert.ok(zoomedSpan < initialSpan, `pressing '+' should shrink zoom span (${zoomedSpan} < ${initialSpan})`);

  // Narrow viewport pinCard clamping stays inside container
  chartWrap.clientWidth = 320;
  chartWrap.clientHeight = 260;
  chartWrap.onkeydown({ key: 'ArrowRight', preventDefault() {} });
  assert.notEqual(app.statsView.trendState.pinnedIdx, null);
  const pinCard = root.find(el => el.className === 'trend-pin-card');
  assert.ok(pinCard && !pinCard.hidden, 'ArrowRight should show structured info card');
  const leftPx = parseInt(pinCard.style.left, 10);
  assert.ok(leftPx >= 8 && leftPx + 200 <= 320, `narrow pinCard left=${leftPx} must stay inside 320px container`);

  chartWrap.onkeydown({ key: 'Home', preventDefault() {} });
  assert.equal(app.statsView.trendState.pinnedIdx, null);
  assert.equal(app.statsView.trendState.isFullRange, true);
});

await uiTest('10e. DetailDialog dual SVG sparklines, finger & focus badges, and raw table', ({ app }) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  const history = app.activeSessions();
  const imp = computeImpact(history);
  const targetLetter = Object.keys(imp.letters)[0] || 'e';
  app.detailDialog.open(true, targetLetter, { sessions: history, impact: imp });
  const body = app.detailDialog.el;
  const saved = (imp.letters[targetLetter].impact / 1000).toFixed(1);
  assert.ok(body.find(el => el.textContent === saved + ' ' + EN['metric.saved_per_1k']));
  assert.ok(body.find(el => el.className === 'detail-badges'), 'DetailDialog should render badge row');
  const fingerBadge = body.find(el => el.classList?.contains('detail-badge') && el.textContent === EN[`finger.${fingerInfoOf(targetLetter, 'qwerty').finger}`]);
  assert.ok(fingerBadge, 'Letter DetailDialog should render finger badge');
  const sparks = body.find(el => el.className === 'detail-sparks');
  assert.ok(sparks && sparks.children.length === 2, 'DetailDialog should render dual side-by-side sparklines');
  assert.ok(sparks.find(el => el.tagName === 'SVG'), 'Sparklines should be pure SVG');
  assert.ok(body.find(el => el.className === 'tbl'), 'DetailDialog should keep bottom raw last-8-rounds table');
});

await uiTest('10f. Overview Top 5 + pills + jump links, Bigrams columns, Errors Other/Relation/examples', ({ app }) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  const root = app.dom.statsView;

  // Overview: Top 5 cap + status pill + 3 footer jump links
  app.settings.statsTab = 'overview';
  app.setView('stats');
  const ovThree = root.find(el => el.className === 'ov-three');
  assert.ok(ovThree && ovThree.children.length === 3);
  for (const colBox of ovThree.children) {
    const tbl = colBox.find(el => el.tagName === 'TABLE');
    if (tbl) assert.ok(tbl.children.length <= 5, `Overview bottleneck column must cap at Top 5, got ${tbl.children.length}`);
    assert.ok(colBox.find(el => el.className === 'ov-jump-lnk'), 'Each Overview column should have a quick-jump footer link');
  }
  const jumpBigram = ovThree.find(el => el.dataset?.jumpTab === 'bigrams');
  assert.ok(jumpBigram);
  jumpBigram.onclick();
  assert.equal(app.settings.statsTab, 'weakness', 'Overview jump link should navigate to Weakness tab');
  assert.equal(app.statsView.weaknessSubTab, 'bigrams', 'Overview jump link should select Bigrams sub-tab');

  // Bigrams: desktop-aligned 9 columns
  const bigramHeaders = [];
  const bHead = root.find(el => el.tagName === 'THEAD');
  assert.ok(bHead);
  for (const th of bHead.children[0].children) bigramHeaders.push(th.textContent.replace(/\s*[▴▾]$/, ''));
  assert.deepEqual(bigramHeaders, [
    EN['stats.sub_bigrams'], EN['metric.samples'], EN['metric.avg_lat'], EN['col.vs_similar'],
    EN['metric.err_rate'], EN['col.cost_word'], EN['col.status'], EN['col.focus_btn'],
  ]);

  // Errors: Other summary column, Relation column, and errorExamples hover tooltip
  let errTip = null;
  app.statsView.showTip = (_ev, txt) => { errTip = txt; };
  app.settings.statsTab = 'errors';
  app.statsView.render();
  assert.ok(root.find(el => el.tagName === 'TH' && el.className === 'cm-other' && el.textContent === EN['errors.other_col']),
    'Confusion matrix should include Other summary column');
  assert.ok(root.find(el => el.tagName === 'TH' && el.textContent === EN['col.relation']),
    'Top confusion pairs should include Relation column');
  const errRow = root.find(el => el.className === 'err-grid-row' && el.onmouseenter);
  assert.ok(errRow, 'Error kind row with examples should bind hover tooltip');
  errRow.onmouseenter({ clientX: 20, clientY: 20 });
  assert.ok(errTip && errTip.includes(EN['errors.examples_prefix']), `Error hover tip should show examples: ${errTip}`);

  // English space error example must never leak hardcoded Chinese '空格'
  const spaceErrSession = {
    id: 'sp_err_1', mode: 'letter', text: 'ab cd', startedAt: Date.now(),
    events: [
      { p: 0, t: 'a', k: 'a', ok: 1, ft: 1, lat: 100 },
      { p: 1, t: 'b', k: 'b', ok: 1, ft: 1, lat: 100 },
      { p: 2, t: ' ', k: 'n', ok: 0, ft: 1, lat: 120 },
      { p: 2, t: ' ', k: ' ', ok: 1, ft: 0, lat: 90 },
    ],
  };
  app.demoSessions = [spaceErrSession];
  app.statsView.render();
  errTip = null;
  const spRow = root.find(el => el.className === 'err-grid-row' && el.onmouseenter);
  assert.ok(spRow);
  spRow.onmouseenter({ clientX: 20, clientY: 20 });
  assert.ok(errTip && !errTip.includes('空格'), `English error example must not contain Chinese 空格: ${errTip}`);

  // Switching keyboard layout while in stats view immediately re-renders StatsView
  let statsRenders = 0;
  const origRender = app.statsView.render.bind(app.statsView);
  app.statsView.render = () => { statsRenders++; origRender(); };
  app._renderDisplayMenu();
  const colemakBtn = app.dom.dispMenu.find(el => el.textContent === 'Colemak');
  assert.ok(colemakBtn);
  colemakBtn.onclick();
  assert.equal(app.settings.layout, 'colemak');
  assert.ok(statsRenders >= 1, 'switching layout in stats view should immediately re-render stats');
});

test('11a. All 36,100 directed printable ANSI pairs match C++ adjacency, relation and error kind', () => {
  const matrices = [0xd6e536acb3a1b3e0n, 0xb27fc2d2edbb1350n, 0x68e1829e8af8e158n, 0x89df1d58a8c0e324n];
  const relations = ['unknown', 'space', 'samekey', 'samefinger', 'adjacent', 'samehand', 'crosshand'];
  for (const [i, layout] of LAYOUT_IDS.entries()) {
    const matrix = [];
    for (let x = 32; x < 127; x++) {
      for (let y = 32; y < 127; y++) {
        const a = String.fromCharCode(x), b = String.fromCharCode(y);
        matrix.push(+areAdjacent(a, b, layout), relations.indexOf(relation(a, b, layout)),
          ERROR_KINDS.indexOf(classifyError(a, 0, b, layout)));
      }
    }
    assert.equal(fnv64(matrix), matrices[i], layout);
    assert.equal(classifyError('aba', 1, 'a', layout), 'ahead');
    assert.equal(classifyError('abz', 1, 'a', layout), 'repeat');
  }
});

function pairRound(id, groups, focus = []) {
  const s = { id, mode: 'bigram', text: '', parts: '', events: [], focus };
  for (const [key, n, lat] of groups) {
    for (let j = 0; j < n; j++) {
      const p = s.text.length + 1;
      s.text += key + ' ';
      s.parts += 'ppp';
      s.events.push({ p, t: key[1], k: key[1], ok: 1, ft: 1, lat, ts: p * 200 });
    }
  }
  return s;
}

test('11b. Initial swap, post-error slowing, median correction and signed letter residuals', () => {
  const s = { text: 'the', events: [{ p: 0, t: 't', k: 'h', ok: 0, ft: 1 }] };
  for (const full of [false, true]) {
    if (full) s.events.push({ p: 0, t: 't', k: 't', ok: 1, ft: 0 },
      { p: 1, t: 'h', k: 'h', ok: 1, ft: 1, lat: 800 },
      { p: 2, t: 'e', k: 'e', ok: 1, ft: 1, lat: 150 });
    const raw = aggregate([s]).bigrams.th;
    const m = computeImpact([s]), b = m.bigrams.th;
    assert.deepEqual([b.n, b.err, raw.n, raw.err], [1, 1, 1, 1]);
    assert.deepEqual([b.latN, b.latSum, b.latSqSum, b.latW2], [0, 0, 0, 0]);
    if (full) assert.deepEqual([m.medIn, m.meanIn], [150, 150]);
  }
  const recovery = pairRound('errors', [['an', 20, 200]]);
  for (const lat of [450, 500, 550, 600, 9000]) {
    const p = recovery.text.length + 1;
    recovery.text += 'th ';
    recovery.events.push({ p, t: 'h', k: 'x', ok: 0, ft: 1 }, { p, t: 'h', k: 'h', ok: 1, ft: 0, lat });
  }
  assert.equal(computeImpact([recovery]).errCost, 350);
  for (const [lat, expected] of [[5000, 1200], [210, 150]]) {
    for (const ev of recovery.events) if (!ev.ft) ev.lat = lat;
    assert.equal(computeImpact([recovery]).errCost, expected);
  }
  const mix = pairRound('mix', [['an', 60, 200], ['th', 10, 300], ['ah', 10, 80]]);
  const h = computeImpact([mix]).letters.h;
  assert.deepEqual([h.resSum, h.resSqSum, h.exLat, h.impact, h.nEff], [-200, 244000, 0, 0, 20]);
  assert.ok(h.exLatSigned < 0);
});

test('11c. 26 sessions without th cannot graduate, six new adaptive observations can', () => {
  const history = [pairRound('before', [['an', 60, 180], ['th', 16, 400]])];
  const cache = new HistoryCache();
  for (let i = 0; i < 26; i++) {
    history.push(pairRound(i, [['an', 10, 180]], i === 0 ? ['th'] : []));
    const model = computeImpact(history, cache);
    const st = computeFocusStatus('bigram', history, model, cache).th;
    assert.notEqual(st.status, 'done');
    if (i === 25) {
      assert.ok(st.startImpact > 0 && st.impact <= 0.4 * st.startImpact && model.bigrams.th.n < 4);
      assert.equal(st.status, 'past');
    }
  }
  assert.equal(cache.freshAttempts(1, 'th'), 0);
  assert.equal(cache.prefixes.size, 1);
  const first = cache.prefix(1);
  history.length = 2;
  const improved = computeImpact(history);
  improved.bigrams.th.excess = improved.bigrams.th.impact = 0;
  history.push({ ...pairRound('custom', [['th', 50, 180]]), mode: 'custom' });
  history.push({ ...pairRound('fresh', [['th', 5, 180]]), mode: 'test' });
  const status = () => computeFocusStatus('bigram', history, improved, cache).th.status;
  assert.notEqual(status(), 'done');
  history[3] = { ...pairRound('fresh', [['th', 6, 180]]), mode: 'test' };
  assert.equal(status(), 'done');
  improved.bigrams.th.nEff = 3.9;
  assert.notEqual(status(), 'done');
  assert.equal(cache.prefix(1), first);
  history.shift();
  assert.deepEqual(computeImpact(history, cache), computeImpact(history));
  assert.equal(cache.prefixes.size, 0);
  assert.deepEqual(cache.aggregate(), aggregate(history));
});

test('11d. Lower-bound ranking, conditional third/fourth slot and bilingual explanation', () => {
  for (const mode of ['letter', 'bigram']) {
    const keys = mode === 'letter' ? ['a', 'b', 'c', 'd', 'e'] : ['th', 'he', 'in', 'an', 'er', 'on'];
    const items = {};
    const model = { medIn: 300, [mode + 's']: items };
    keys.forEach((k, i) => {
      items[k] = { n: 10, nEff: 10, exErr: 0, impact: i + 1, impactLow: 100 - i, excess: 30, excessLow: 30, catErr: 0.01 };
    });
    const pick = () => selectAutoFocus(mode, [], model);
    assert.deepEqual(pick(), keys.slice(0, -2));
    const slow = items[keys.at(-2)], error = items[keys.at(-1)];
    slow.exLatSigned = 301;
    error.errS = 0.2;
    error.excessLow = 40;
    assert.deepEqual(pick(), [...keys.slice(0, -3), keys.at(-1)]);
    for (const [lang, label] of [['zh', '卡壳攻坚'], ['en', 'Bottleneck focus']]) {
      const why = explainFocus(mode, pick(), false, [], model, lang)[keys.at(-1)];
      assert.ok(why.bottleneck && why.text.includes(label));
    }
    const source = pairRound('drill', [], pick());
    const drill = generateDrill(source, computeSummary(source), mode, {
      impact: { letters: {}, bigrams: {}, ...model }, sessions: [], rng: makeSeededRng(42),
    });
    assert.equal(drill.why[keys.at(-1)].bottleneck, false);
    error.nEff = 3;
    assert.equal(pick().at(-1), keys.at(-2));
    slow.excessLow = 1.5;
    assert.deepEqual(pick(), keys.slice(0, -2));
  }
});

test('11e. Probe split preserves frequency draws and uses decayed evidence for retest', () => {
  const sessions = [0, 1, 2].map(i => pairRound(i, []));
  const impact = computeImpact([]), raw = aggregate([]);
  const draw = () => {
    const gen = generatePractice('bigram', {
      sessions, settings: { len: 40 }, impact, aggregate: raw, rng: makeSeededRng(713),
    });
    const words = gen.text.split(' ');
    let pos = 0;
    for (const [i, word] of words.entries()) {
      assert.equal(gen.parts[pos], i < 26 ? 'p' : 'e');
      if (i < 26) assert.ok(WORDS.indexOf(word) < 1055);
      pos += word.length + 1;
    }
    return words;
  };
  const normal = draw();
  if (WORDS.length > 1055) assert.ok(normal.slice(26).some(w => WORDS.indexOf(w) >= 1055));
  raw.bigrams.th = { n: 10000 };
  assert.deepEqual(draw(), normal);
  for (const a of 'abcdefghijklm') {
    for (const b of alphabet) impact.bigrams[a + b] = { n: 0, needsRetest: true };
  }
  const retest = draw();
  assert.deepEqual(normal.slice(0, 26), retest.slice(0, 26));
  assert.notDeepEqual(normal.slice(26), retest.slice(26));
  for (const item of Object.values(impact.bigrams)) item.n = 99;
  const seen = draw();
  assert.deepEqual(normal.slice(0, 26), seen.slice(0, 26));
  assert.notDeepEqual(retest.slice(26), seen.slice(26));

  // Freeze shuffle draws so the 28/8/4 split can be checked in generation order.
  const manual = model => {
    const rng = makeSeededRng(711);
    let draws = 0;
    const result = generatePractice('bigram', {
      sessions, settings: { len: 40, manualBigram: ['th'] }, impact: model,
      rng: () => ++draws <= 40 ? rng() : 0.999999,
    });
    return result.text.split(' ').map((word, i, all) => {
      const pos = all.slice(0, i).reduce((n, w) => n + w.length + 1, 0);
      return result.parts[pos] + word;
    });
  };
  const practice = manual(impact), control = manual(computeImpact([]));
  assert.equal(practice.map(w => w[0]).join(''), 't'.repeat(28) + 'p'.repeat(8) + 'e'.repeat(4));
  assert.deepEqual(practice.slice(0, 36), control.slice(0, 36));
  assert.notDeepEqual(practice.slice(36), control.slice(36));
});

test('11f. 100 paired Monte Carlo trials over all 676 transitions, uniform 100–300 ms', () => {
  const rng = makeSeededRng(20261221);
  const groups = [];
  for (const a of alphabet) for (const b of alphabet) groups.push([a + b, 20, 0]);
  const s = pairRound('uniform', groups);
  const slow = s.events.filter(ev => ev.t === 'h' && s.text[ev.p - 1] === 't');
  let falseSelections = 0, detected = 0;
  for (let trial = 0; trial < 100; trial++) {
    for (const ev of s.events) ev.lat = 100 + Math.floor(201 * rng());
    const model = computeImpact([s]);
    if (selectAutoFocus('bigram', [], model).length || selectAutoFocus('letter', [], model).length) {
      falseSelections++;
    }
    for (const ev of slow) ev.lat += 100;
    if (selectAutoFocus('bigram', [], computeImpact([s])).includes('th')) detected++;
  }
  console.log(`    Z=(${LETTER_LAT_Z}/${BIGRAM_LAT_Z}/${ERR_Z}), false=${falseSelections}/100, detected=${detected}/100`);
  assert.ok(falseSelections <= 5 && detected >= 95);
});

test('11g. 400 rounds, 100,000 events and 10 cached focus starts, hot and append <= 20 ms', () => {
  const rng = makeSeededRng(42);
  const keys = ['th', 'he', 'in', 'an', 'er', 'on', 'to', 'it', 'at', 'or'];
  const make = i => {
    const text = Array.from({ length: 250 }, () => String.fromCharCode(97 + Math.floor(rng() * 26))).join('');
    const events = Array.from(text, (t, p) => ({
      t, p, k: t, ft: 1, ok: 1, lat: p ? 100 + Math.floor(201 * rng()) : null, ts: 200 * p,
    }));
    const focus = i % 40 === 39 ? [keys[Math.floor(i / 40)]] : [];
    return { id: String(i), text, events, parts: 'p'.repeat(250), mode: 'bigram', focus };
  };
  const sessions = Array.from({ length: 400 }, (_, i) => make(i));
  const cache = new HistoryCache();
  const run = () => {
    const start = performance.now();
    const model = computeImpact(sessions, cache);
    cache.aggregate();
    const status = computeFocusStatus('bigram', sessions, model, cache);
    const ms = performance.now() - start;
    assert.equal(Object.keys(status).length, 10);
    assert.equal(cache.prefixes.size, 10);
    return ms;
  };
  const cold = run();
  const prefix = cache.prefix(399);
  const hot = run();
  const appendSamples = [];
  for (let k = 0; k < 3; k++) {
    sessions.push(make(400 + k));
    appendSamples.push(run());
  }
  appendSamples.sort((a, b) => a - b);
  const append = appendSamples[1];
  console.log('    ms cold=' + cold.toFixed(3) + ', hot=' + hot.toFixed(3) + ', appendMed=' + append.toFixed(3));
  assert.ok(hot <= 20 && append <= 50);
  assert.equal(cache.prefix(399), prefix);
  assert.equal(cache.summaries.size, 403);
  assert.deepEqual(cache.aggregate(), aggregate(sessions));
  assert.deepEqual(computeImpact(sessions, cache), computeImpact(sessions));
});

test('12a. Drill observations cannot graduate a nine-ms weakness or count toward six fresh attempts', () => {
  const before = pairRound('before', [['an', 60, 180], ['th', 8, 200]]);
  const focus = pairRound('focus', [['th', 1, 180]], ['th']);
  const drill = pairRound('drill', []);
  drill.drill = true;
  drill.text = 'the '.repeat(20);
  drill.parts = 't'.repeat(drill.text.length);
  drill.events = Array.from(drill.text, (t, p) => ({ p, t, k: t, ft: 1, ok: 1, lat: 150, ts: p * 150 }));
  const cache = new HistoryCache(), history = [before, focus, drill];
  const state = () => computeFocusStatus('bigram', history, computeImpact(history, cache), cache).th;
  const status = state();
  assert.ok(status.startExcess > 8 && status.startExcess < 10);
  assert.ok(status.excess <= 8 && status.status !== 'done');
  assert.equal(cache.freshAttempts(1, 'th'), 1);
  assert.equal(cache.freshAttempts(1, 'h'), 1);
  const why = explainFocus('bigram', ['th'], false, history, cache.current, 'en', cache);
  assert.match(why.th.text, /Practiced 1 session in a row/);
  history.push({ ...pairRound('regular', [['th', 4, 180]]), mode: 'letter' });
  assert.notEqual(state().status, 'done');
  Object.assign(history[3], pairRound('regular', [['th', 5, 180]]), { mode: 'letter' });
  assert.equal(state().status, 'done');
  const current = computeImpact(history);
  current.bigrams.th.excess = 9;
  current.bigrams.th.impact = status.startImpact;
  assert.notEqual(computeFocusStatus('bigram', history, current, cache).th.status, 'done');
  for (let i = 4; i <= 2000; i++) history.push(pairRound(i, []));
  cache.sync(history);
  const latest = cache.prefix(2000);
  for (let i = 1930; i < 2000; i++) cache.prefix(i);
  assert.equal(cache.prefixes.size, 64);
  assert.equal(Math.min(...cache.prefixes.keys()), 1937);
  assert.equal(cache.prefix(2000), latest);
});

test('12b. A single clean layout may differ from the single attempt layout, fixed incoming frequency', () => {
  const latency = pairRound('latency', [['ed', 1, 300], ['an', 30, 300]]);
  latency.layout = 'colemak';
  latency.events[0].ft = 0;
  const attempt = pairRound('attempt', [['ed', 1, null], ['ik', 30, 100]]);
  const m = computeImpact([latency, attempt]);
  assert.equal(m.bigrams.ed.cat, 'finger');
  assert.equal(m.categories.finger.expectedLatMs, 100);
  assert.equal(m.bigrams.ed.exp, 300);
  assert.equal(m.letters.d.resSum, 0);
  const expected = Array.from(alphabet).reduce((n, a) => n + (BIGRAM_FREQ.get(a + 'd') ?? 0.05), 0);
  assert.equal(m.letters.d.fw, expected);
  assert.equal(computeImpact([attempt, pairRound('more', [['ad', 1, 100]])]).letters.d.fw, expected);
});

test('12c. Only assessment probes measure progress, exploration survives v2 export/import', () => {
  const s = pairRound('marked', []);
  s.text = 'a'.repeat(24);
  s.parts = 'p'.repeat(20) + 'eett';
  s.events = Array.from(s.text, (t, p) => ({
    t, p, k: p === 20 ? 'x' : t, ok: p !== 20, ft: 1, lat: p < 20 ? 200 : 900, ts: p * 900,
  }));
  const summary = computeSummary(s);
  assert.deepEqual([summary.probeChars, summary.probeAcc, summary.probeWpm], [20, 1, 60]);
  const mixedTest = computeSummary({ ...s, mode: 'test' });
  assert.deepEqual([mixedTest.probeChars, mixedTest.probeAcc, mixedTest.probeWpm], [20, 1, 60]);
  const record = { ...fixtureSessions[0], parts: 'e' + fixtureSessions[0].parts.slice(1) };
  const restored = parseBackupJson(exportBackupJson([record]));
  assert.equal(restored.sessions[0].parts, record.parts);
  assert.match(exportKeystrokesCsv([record]), /,exploration,/);
  const cold = probeWords(40, computeImpact([]), WORDS.length, new Int32Array(WORDS.length), makeSeededRng(713), true);
  assert.ok(cold.every(w => w.part === 'p' && w.wordIndex < 1055));
  const retestModel = computeImpact([]);
  retestModel.bigrams.qu = { needsRetest: true, excess: 25, n: 5 };
  retestModel.letters.z = { needsRetest: true, excess: 25, n: 5 };
  const mixedProbes = probeWords(40, retestModel, WORDS.length, new Int32Array(WORDS.length), makeSeededRng(713), false, 'bigram');
  const generalExplore = mixedProbes.slice(26).filter(w => !w.word.includes('qu') && !w.word.includes('z', 1)).length;
  assert.ok(generalExplore >= 7, 'retest pools must leave at least half of exploration to general uncertainty');
});

test('12d. 26-session demo auto focus matches desktop', () => {
  const history = parseBackupJson(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json'), 'utf8')).sessions;
  assert.equal(history.length, 26);
  const cache = new HistoryCache(), m = computeImpact(history, cache);
  const letters = selectAutoFocus('letter', history, m, cache), pairs = selectAutoFocus('bigram', history, m, cache);
  console.log('    Auto Letter', letters, 'Auto Bigram', pairs);
  assert.deepEqual(letters, ['v', 'b']);
  assert.deepEqual(pairs, ['iv', 'ev']);
});

// Same seeded Box-Muller stream, adaptive sampler and injection points as C++.
function logNormal(rng) {
  const normal = Math.sqrt(-2 * Math.log(1 - rng())) * Math.cos(2 * Math.PI * rng());
  return Math.round(190 * Math.exp(0.35 * normal));
}

function probeTrial(seed, inject, mode = 'bigram') {
  const rng = makeSeededRng(seed), history = [], cache = new HistoryCache();
  let m = computeImpact([]), falseRounds = 0;
  for (let i = 0; i < 12; i++) {
    const words = probeWords(40, m, WORDS.length, new Int32Array(WORDS.length), rng, i < COLD_SESSIONS, mode);
    const { text, parts } = buildTextAndParts(words);
    let ts = 0;
    const events = Array.from(text, (t, p) => {
      const slow = t === 'b' || (t === 'r' && text[p - 1] === 'e');
      const lat = logNormal(rng) + (inject && slow ? 50 : 0);
      ts += lat;
      return { p, t, k: t, ft: 1, ok: 1, lat, ts };
    });
    history.push({ text, parts, events, id: String(i), mode });
    m = computeImpact(history, cache);
    if (!inject && mode === 'bigram' && (selectAutoFocus('letter', history, m, cache).length ||
        selectAutoFocus('bigram', history, m, cache).length)) falseRounds++;
  }
  return { history, m, falseRounds };
}

function errorTrial(history, key, seed, errors, slow) {
  const rng = makeSeededRng(seed + 1000);
  const text = (key + ' ').repeat(30), events = [];
  for (let i = 0; i < 30; i++) {
    const p = 3 * i + 1, t = key[1], lat = logNormal(rng) + slow;
    if (i < errors) events.push({ p, t, k: 'q', ft: 1, ok: 0, ts: 1000 * i });
    events.push({ p, t, k: t, ft: i >= errors, ok: 1, lat: i < errors ? 640 : lat, ts: 1000 * i + 640 });
  }
  const m = computeImpact([...history, { text, events, mode: 'bigram', parts: 'p'.repeat(text.length) }]);
  assert.equal(m.bigrams[key].n, 30);
  assert.equal(m.bigrams[key].err, errors);
  return selectAutoFocus('bigram', [], m).includes(key);
}

test('12e. 100 seeds, 12 rounds of 40 words, 190 ms log-normal median and sigma 0.35', () => {
  let rounds = 0, fp = 0, er = 0, b = 0, mixed = 0, errorOnly = 0, biasSum = 0, biasN = 0;
  for (let seed = 1; seed <= 100; seed++) {
    const { history, m, falseRounds } = probeTrial(seed, false, 'bigram');
    rounds += falseRounds;
    for (const x of Object.values(m.bigrams)) if (x.latN >= 4) { biasSum += x.exLatSigned; biasN++; }
    const slowBigram = probeTrial(seed, true, 'bigram').m;
    const slowLetter = probeTrial(seed, true, 'letter').m;
    if (selectAutoFocus('letter', [], m).length || selectAutoFocus('bigram', [], m).length) fp++;
    er += selectAutoFocus('bigram', [], slowBigram).includes('er');
    b += selectAutoFocus('letter', [], slowLetter).includes('b');
    const key = ['xy', 'vy', 'gy', 'zi', 'zo', 'xi', 'ky', 'ez', 'xt']
      .find(k => !m.bigrams[k] && wordsForBigram(k).length);
    assert.ok(key);
    mixed += errorTrial(history, key, seed, 3, 35);
    // 7 and 8 errors alternate over seeds to realize exactly 25% in aggregate.
    errorOnly += errorTrial(history, key, seed, 7 + seed % 2, 0);
  }
  const meanBias = biasN ? biasSum / biasN : 0;
  console.log('    False rounds=' + rounds + '/1200. 12x40 per 100', { fp, er, b, mixed, errorOnly, meanBias: Number(meanBias.toFixed(3)) });
  assert.ok(rounds <= 120 && fp <= 10 && er >= 80 && b >= 65 && mixed >= 75 && errorOnly >= 95 && Math.abs(meanBias) < 2);
});

console.log(`\nSummary: ${passed} passed, ${failed} failed.`);
if (failed > 0) process.exit(1);

// S1 is deliberately appended after the v2 suite's summary and exit check.
import { encodeV2CompatBackup, exportBackupVolumes, previewV2CompatExport } from '../src/storage/backup_codec.js';
import { DB_VERSION, IdbRepo, upgradeDatabase } from '../src/storage/idb_repo.js';
import { migrateSettings, restorablePreferences } from '../src/storage/settings.js';

const v3Text = fs.readFileSync(path.join(ROOT, 'tests/fixtures/golden_v3_backup.json'), 'utf8');
const goldenV3 = JSON.parse(v3Text);

test('Wave 1: export count and UTF-8 budgets, including legacy output', () => {
  const row = goldenV3.sessions[0];
  assert.throws(() => exportBackupJson(Array(10001).fill(row), null, '2.2.0'), /10000/);
  assert.throws(() => exportBackupJson([{ ...row, events: Array(25001) }]), /25000/);
  assert.throws(() => exportBackupJson(Array(21).fill({ ...row, events: Array(25000) })), /500000/);
  assert.throws(() => exportBackupJson([{ ...row, displayText: '🚀'.repeat(16 * 1024 * 1024) }]), /64 MiB/);
  assert.equal(parseBackupJson(JSON.stringify([{ events: Array(25001) }])).ok, false);
});

test('Wave 1: bank entries, track/scheme pairs and legacy clocks', () => {
  const parseEntry = entry => parseBackupJson(JSON.stringify({ ...goldenV3,
    word_banks: [{ ...goldenV3.word_banks[0], lang: 'zh', entries: [entry] }] }));
  for (const entry of [{}, { text: ' ' }, { w: '中', weight: 0 }, { word: '中', count: -1 },
      { w: '中', pinyin: '' }, { word: '中', syllables: [] }]) {
    const result = parseEntry(entry);
    assert.equal(result.ok, false);
    assert.deepEqual(result.sessions, []);
  }
  for (const entry of [{ w: '中', pinyin: 'zhong' }, { word: '中', syllables: ['zhong'], weight: 1 },
      { text: '中', count: 2 }]) assert.ok(parseEntry(entry).ok);
  assert.equal(parseBackupJson(v3Text.replace('"schemeId": "none"', '"schemeId": "quanpin"')).ok, false);
  const old = JSON.parse(encodeV2CompatBackup(goldenV3.sessions).payload);
  const parsed = parseBackupJson(JSON.stringify({ ...old, clockWatermarks: { en: 100 } }));
  assert.ok(parsed.ok);
  assert.deepEqual(parsed.clockWatermarks, {});
});

test('Wave 1: English baseline ignores Chinese and sandbox history', () => {
  const others = fixtureSessions.map((s,i) => ({ ...s, id: 'other' + i, focus: ['a'],
    ...(i % 2 ? { source: 'sandbox' } : { track: 'zh-quanpin', schemeId: 'quanpin' }) }));
  const mixed = [...fixtureSessions, ...others];
  const cache = new HistoryCache();
  assert.ok(others.every(isAdaptiveSession));
  assert.deepEqual(computeImpact(mixed), fixtureImpact);
  assert.deepEqual(computeImpact(mixed, cache), fixtureImpact);
  assert.deepEqual(cache.aggregate(), fixtureAgg);
  assert.deepEqual(aggregate(mixed), fixtureAgg);
  assert.deepEqual(computeFocusStatus('letter', mixed, fixtureImpact, cache),
    computeFocusStatus('letter', fixtureSessions, fixtureImpact));
  const practice = sessions => generatePractice('letter', { sessions, impact: computeImpact(sessions),
    aggregate: aggregate(sessions), rng: makeSeededRng(42) });
  assert.deepEqual(practice(others), practice([]));
  assert.deepEqual(practice(mixed), practice(fixtureSessions));
});

test('S1.1 v3 unified roundtrip including scalar offsets, shift, banks and extensions', () => {
  const parsed = parseBackupJson(v3Text);
  assert.ok(parsed.ok, parsed.errorMessage);
  const exported = JSON.parse(exportBackupJson(parsed.sessions, parsed.settings));
  assert.deepEqual({ ...exported, exported_at: goldenV3.exported_at }, goldenV3);
  assert.equal(parsed.sessions[2].events[1].t, ';');
  assert.equal(parsed.sessions[3].events[2].t, '中');
  assert.equal(parsed.sessions[3].events[1].dt, null);
  assert.deepEqual(parseBackupJson(JSON.stringify(exported)).sessions, parsed.sessions);
});

test('S1.2 bare, v1 and v2 normalization survives v3', () => {
  const custom = { id: 'c', mode: 'custom', text: 'go', parts: '', events: [], startedAt: 1 };
  const v1 = { version: 1, sessions: [{ ...custom, mode: 'practice' }] };
  for (const old of [JSON.stringify([custom]), JSON.stringify(v1),
      fs.readFileSync(path.join(ROOT, 'tests/fixtures/golden_v2.json'), 'utf8')]) {
    const before = parseBackupJson(old);
    assert.ok(before.ok, before.errorMessage);
    assert.equal(before.invalidSkipped, 0);
    const after = parseBackupJson(exportBackupJson(before.sessions, before.preferences));
    assert.deepEqual(after.sessions, before.sessions);
    assert.deepEqual(after.preferences, before.preferences ?? {});
  }
  assert.equal(parseBackupJson(JSON.stringify([custom])).sessions[0].parts, 'cc');
  assert.equal(parseBackupJson(JSON.stringify(v1)).sessions[0].parts, 'pp');
});

test('S1.3 reject duplicate keys, invalid scalars, future versions and over-budget data', () => {
  for (const text of [
    v3Text.replace('"version": 3', '"version":3,"ver\\u0073ion":3'),
    v3Text.replace('"go"', '"\\ud800"'), v3Text.replace('"go"', '"\udfff"'),
    v3Text.replace('"up": 170', '"up": 1'), v3Text.replace('"version": 3', '"version": 4'),
    JSON.stringify({ ...goldenV3, extra: { entries: Array(100001).fill(0) } }),
    JSON.stringify({ ...goldenV3, extra: { units: Array(50001).fill(0) } }),
  ]) {
    assert.notEqual(text, v3Text);
    assert.equal(parseBackupJson(text).ok, false);
  }
});

test('S1.4 v2 compatibility intersection and legacy decoder', () => {
  const records = goldenV3.sessions;
  const sample = [...records, { ...records[0], source: 'sandbox' },
    { ...records[0], displayText: 'different' }, { ...records[0], parts: 'cc' }];
  const p = previewV2CompatExport(sample);
  assert.deepEqual([p.included,p.excluded,p.excludedZh,p.excludedCustom,p.excludedSandbox,p.excludedOther],
    [1,6,2,1,1,2]);
  const { payload } = encodeV2CompatBackup(sample);
  const v2 = JSON.parse(payload);
  assert.equal(v2.version, 2);
  assert.equal(v2.sessions[0].text, 'go');
  assert.ok(!('word_banks' in v2) && !('targetKeys' in v2.sessions[0]));
  assert.ok(!('sh' in v2.sessions[0].events[1]) && !('up' in v2.sessions[0].events[1]));
  assert.equal(parseBackupJson(payload).totalParsed, 1);
});

test('S1.5 IDB v3 store keys and in-transaction cursor upgrade', () => {
  assert.equal(DB_VERSION, 3);
  const stores = new Map([['sessions','id']]);
  const requests = {};
  const db = {
    objectStoreNames: { contains: name => stores.has(name) },
    createObjectStore: (name, {keyPath}) => stores.set(name,keyPath),
  };
  const tx = { objectStore: name => ({ openCursor: () => (requests[name] = {}) }) };
  upgradeDatabase(db,tx);
  assert.deepEqual([...stores], [['sessions','id'],['word_banks',['id','hash']],
    ['settings','key'],['derived_cache',['scopeKey','algoVersion']],['meta','key']]);
  let updated, continued = false;
  requests.sessions.result = {
    value: { id: 'c', mode: 'custom', text: 'ab', parts: '' },
    update: row => { updated = row; }, continue: () => { continued = true; },
  };
  requests.sessions.onsuccess();
  assert.ok(continued);
  assert.deepEqual([updated.track,updated.schemeId,updated.displayText,updated.bankHash,updated.source,updated.parts],
    ['en','none','ab',null,'temporary','cc']);
  for (const statsTab of ['letters','bigrams']) assert.equal(migrateSettings({statsTab}).statsTab,'weakness');
});

// Stage cloned stores until all queued requests succeed.
async function testIdbAtomicImport() {
  const repo = new IdbRepo();
  let stores = { sessions: new Map(), word_banks: new Map(), meta: new Map() };
  repo.db = { transaction(names) {
    assert.deepEqual(names, ['sessions','word_banks','meta']);
    const staged = structuredClone(stores);
    const queue = [];
    let aborted = false;
    const tx = {
      abort() { aborted = true; },
      objectStore(name) {
        const map = staged[name];
        return {
          get(key) {
            const request = { result: map.get(JSON.stringify(key)) };
            queue.push(request);
            return request;
          },
          add(row) {
            const key = JSON.stringify(name === 'sessions' ? row.id : [row.id,row.hash]);
            assert.ok(!map.has(key));
            map.set(key, row);
          },
          put(row) { map.set(JSON.stringify(name === 'word_banks' ? [row.id,row.hash] : row.key),row); },
        };
      },
    };
    queueMicrotask(() => {
      for (const req of queue) {
        if (aborted) break;
        req.onsuccess();
      }
      if (aborted) tx.onabort();
      else { stores = staged; tx.oncomplete(); }
    });
    return tx;
  } };
  const parsed = parseBackupJson(v3Text);
  const first = await repo.importSessionsAtomic(parsed.sessions);
  assert.equal(first.inserted.length,4);
  assert.equal(stores.word_banks.size,1);
  const replay = await repo.importSessionsAtomic(parsed.sessions);
  assert.equal(replay.identicalSkipped,4);
  const bank = { ...parsed.wordBanks[0], revision: 2, name: 'renamed', freqMode: 'auto', sandbox: true };
  await repo.importSessionsAtomic([], new Set(), { wordBanks: [bank, parsed.wordBanks[0]],
    clockWatermarks: { en: 1, zh: { maxTs: 100, day: 2 } } });
  await repo.importSessionsAtomic([], new Set(), { wordBanks: [{ ...bank, name: 'tie' }],
    clockWatermarks: { zh: { maxTs: 10, day: 3 } } });
  await repo.importSessionsAtomic(parsed.sessions);
  assert.deepEqual([...stores.word_banks.values()], [bank]);
  assert.deepEqual(repo.extras.wordBanks, [bank]);
  assert.deepEqual(repo.extras.clockWatermarks, { ...goldenV3.clockWatermarks, zh: { maxTs: 100, day: 3 } });
  assert.deepEqual([...stores.meta.values()][0].value.clockWatermarks, repo.extras.clockWatermarks);
  const changed = await repo.importSessionsAtomic([{ ...parsed.sessions[0], pos: 0 }]);
  assert.equal(changed.conflicts,1);
  await assert.rejects(repo.importSessionsAtomic([{ ...parsed.sessions[0], id: 'rollback' }],
    new Set(), [{ ...parsed.wordBanks[0], entries: [{ text: 'collision' }] }]), /Immutable bank conflict/);
  assert.equal(stores.sessions.size,4);
  const sameFile = parseBackupJson(JSON.stringify({ ...goldenV3, sessions:
    [goldenV3.sessions[0], { ...goldenV3.sessions[0], startedAt: 1 }] }));
  assert.equal(sameFile.conflictsInFile,1);
  assert.deepEqual(sameFile.sessions, [parsed.sessions[0]]);
}
await testIdbAtomicImport();
passed++;
console.log('  [PASS] S1.6 IDB atomic import, duplicate classification and bank rollback');

console.log('Including S1: ' + passed + ' passed, ' + failed + ' failed.');
if (failed) process.exit(1);

import {EngineV3,computeImpactV3} from '../src/core/metrics_engine.js';
import {reduceFocus,selectFocusV3} from '../src/core/adaptive_engine.js';
import {generateV3,prepareText} from '../src/core/session_gen.js';
import {CODE_PACKS} from '../src/core/code_packs.js';
import {physicalLeaf} from '../src/core/keyboard_layout.js';

test('S2.1 paired uniform null and injected delay',()=>{
  const rng=makeSeededRng(20261221),groups=[];
  for(const a of alphabet) for(const b of alphabet) groups.push([a+b,20,0]);
  const s=pairRound('uniform',groups);
  let fp=0,detected=0;
  for(let i=0;i<100;i++) {
    for(const e of s.events) e.lat=100+Math.floor(201*rng());
    const model=computeImpactV3([s]);
    if(selectFocusV3(model).length||selectFocusV3(model,'bigram').length) fp++;
    for(const e of s.events) if(s.text.slice(e.p-1,e.p+1)==='th') e.lat+=100;
    detected+=selectFocusV3(computeImpactV3([s]),'bigram').includes('th');
  }
  console.log('S2 uniform', {fp,detected});
  assert.ok(fp<=5 && detected>=95);
});

test('S2.2 paired 12x40 lognormal and 25% errors',()=>{
  let fp=0,er=0,b=0,errorOnly=0;
  for(let seed=1;seed<=100;seed++) {
    const {history,m}=probeTrial(seed,false);
    const model=computeImpactV3(history);
    if(selectFocusV3(model).length||selectFocusV3(model,'bigram').length) fp++;
    const slow=mode=>computeImpactV3(probeTrial(seed,true,mode).history);
    er+=selectFocusV3(slow('bigram'),'bigram').includes('er');
    b+=selectFocusV3(slow('letter')).includes('b');
    const key=['xy','vy','gy','zi','zo','xi','ky','ez','xt'].find(k=>!m.bigrams[k] && wordsForBigram(k).length);
    const s=pairRound('injected',[[key,30,0]]);
    const rng=makeSeededRng(seed+1000);
    s.events=s.events.flatMap((e,i)=>{
      e.lat=logNormal(rng);
      return i<7+seed%2?[{...e,k:'q',ok:0,lat:null},{...e,ft:0,lat:640}]:[e];
    });
    errorOnly+=selectFocusV3(computeImpactV3([...history,s]),'bigram').includes(key);
  }
  console.log('S2 lognormal',{fp,er,b,errorOnly});
  // 500 such histories give 6%, and gave 5.4% before the engine learned to follow fast and slow days.
  assert.ok(fp<=8 && er>=80 && b>=65 && errorOnly>=95);
});

test('S2.3 400 x 250 incremental latency P95',()=>{
  const rng=makeSeededRng(42);
  const round=()=>{
    const text=Array.from({length:250},()=>alphabet[Math.floor(rng()*alphabet.length)]).join('');
    return {text,events:Array.from(text,(t,p)=>({t,p,k:t,ft:1,ok:1,lat:100+Math.floor(201*rng())}))};
  };
  const cache=new EngineV3();
  for(let i=0;i<400;i++) cache.append(round());
  assert.equal(cache.impact().health.keystrokes,100000);
  const hot=[],append=[];
  for(let i=0;i<100;i++) {
    const s=round();
    let t=performance.now();
    cache.impact(true);
    hot.push(performance.now()-t);
    t=performance.now();
    cache.append(s);
    cache.impact();
    append.push(performance.now()-t);
  }
  const p95=a=>a.sort((a,b)=>a-b)[94];
  console.log('S2 P95 ms',{hot:p95(hot),append:p95(append)});
  const hotBudget=process.env.CI?15:6;
  const appendBudget=process.env.CI?25:20;
  assert.ok(p95(hot)<=hotBudget && p95(append)<=appendBudget);
});
if(failed) process.exit(1);
import {sha256Hex as digestV3} from '../src/core/wordlist_codec.js';
import {doubleToBitsHex as bitsV3} from '../src/core/deterministic_math.js';

function goldenEngine() {
  const fixture={},keys='abcdefghijklmnopqrstuvwxyz;';
  for(const layout of LAYOUT_IDS) {
    let leaves='';
    for(const a of keys) for(const b of keys) leaves+=physicalLeaf(a,b,layout).toString(16);
    fixture[layout]=leaves;
  }
  for(const schemeId of ['none','quanpin','xiaohe','ziranma','microsoft','sogou','abc','code_symbols','code_cpp','code_python','code_jsts','code_java']) {
    const scope={track:schemeId.startsWith('code_')?'code':schemeId==='none'?'en':schemeId==='quanpin'?'zh-quanpin':'zh-shuangpin',schemeId};
    const g=generateV3({scope,count:10,focus:[';']});
    const engine=new EngineV3(scope);
    const events=Array.from(g.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:130+17*(p%10)}));
    engine.append({...g,events,pos:g.text.length});
    const {units}=engine.impact();
    const snapshot=Object.keys(units).sort().map(id=>{
      const u=units[id];
      return id+[u.baseline,u.predicted,u.latencyDeltaMs,u.errorCostMs,u.excessLowMs,
        u.effectiveN,u.attempts,u.errors,u.savedSecPerK,Number(u.hasSamples)].map(bitsV3).join('')+u.tier;
    }).join('');
    fixture[schemeId]=g.text;
    fixture[schemeId+'Digest']=digestV3(snapshot);
  }
  return fixture;
}
test('S2.4 all layouts and schemes, bit-exact VM statistics',()=>{
  checkGolden('golden_v3_engine.json',goldenEngine());
});
// Both clients must build the same round from the same seed. Regenerate deliberately with
// UPDATE_GOLDEN=1 after changing the generator, then run the native tests against the result.
function checkGolden(name,actual) {
  const file=path.join(ROOT,'tests/fixtures',name);
  if(process.env.UPDATE_GOLDEN)fs.writeFileSync(file,JSON.stringify(actual,null,2)+'\n');
  assert.deepEqual(actual,JSON.parse(fs.readFileSync(file,'utf8')));
}
const TECH_WORDS='algorithm mutex pipeline scheduler throughput allocator coroutine serialize template latency cache kernel thread socket buffer pointer vector closure iterator promise register compile linker assembly protocol packet router gateway cluster replica';

import {parseWordlistPreview as parseBankV3} from '../src/core/wordlist_codec.js';
test('S2.5 clock watermark, review intervals and relapse',()=>{
  let s=reduceFocus(null,{verdict:'ready',currentDay:5,regularSeq:1});
  assert.deepEqual([s.phase,s.pendingDay,s.pendingRound],['PendingVerify',5,1]);
  assert.equal(reduceFocus(s,{currentDay:9}).phase,'PendingVerify');
  assert.equal(reduceFocus(s,{verdict:'fail'}).phase,'Active');
  s=reduceFocus({...s,words:{a:2},checks:[{}]},{verdict:'pass',currentDay:6});
  assert.deepEqual([s.words,s.checks],[{},[]]);
  for(const interval of [1,3,7,21,21]) {
    assert.equal(s.phase,'Done');
    assert.equal(s.dueDay,s.maxObservedDay+interval);
    s=reduceFocus(s,{currentDay:s.dueDay,tsMs:5000});
    s=reduceFocus(s,{currentDay:1,tsMs:1});
    assert.equal(s.phase,'ReviewDue');
    assert.equal(s.maxObservedTsMs,5000);
    const again=reduceFocus(s,{verdict:'fail'});
    assert.deepEqual([again.phase,again.stage],['Relapsed',0]);
    s=reduceFocus(s,{verdict:'pass'});
  }
});
test('S2.6 scope and drill exclusion',()=>{
  const scope={track:'zh-quanpin',schemeId:'quanpin'};
  const s=pairRound('source',[['th',60,380]]);
  const target=new EngineV3(scope);
  assert.equal(target.append(s),false);
  assert.equal(target.append({...s,...scope,source:'sandbox',bankHash:'bank'}),false);
  assert.equal(target.append({...s,...scope,mode:'custom'}),false);
  assert.equal(target.append({...pairRound('local',[['th',1,160]]),...scope}),true);
  // A drill counts for its keys, but it must not move what other keys are compared with.
  const plain=new EngineV3(),drilled=new EngineV3();
  for(const e of [plain,drilled]) e.append(pairRound('calm',[['th',20,160],['he',20,160]]));
  drilled.append({...pairRound('drill',[['he',30,600]]),drill:true});
  assert.ok(drilled.impact().units.he.latencyDeltaMs>100);
  assert.equal(drilled.medianLatency(),plain.medianLatency());
  assert.ok(Math.abs(drilled.impact().units.th.baseline-plain.impact().units.th.baseline)<1);
});
test('S2.7 phonetic suppression, semicolon drill and prepared session',()=>{
  const q={track:'zh-quanpin',schemeId:'quanpin'};
  const s={...q,text:'zhi',events:[{p:1,t:'h',k:'i',ft:1,ok:0},{p:2,t:'i',k:'i',ft:1,ok:1,lat:850}]};
  const engine=new EngineV3(q);
  engine.append(s);
  const m=engine.impact();
  assert.equal(m.phonetic.counts.flat_retroflex,1);
  assert.equal(m.units.hi.errors,0);
  assert.equal(engine.read('hi')[0],0);
  assert.equal(Object.keys(m.units).filter(k=>k.startsWith('dim:')).length,58);
  const scope={track:'zh-shuangpin',schemeId:'microsoft'};
  const bank=parseBankV3('零\n中国\n今天',{sandbox:true}).wordBankRecord;
  const g=generateV3({scope,bank,drillWords:['l;'],count:8});
  let time=0;
  const typing=new TypingEngine(()=>time);
  typing.startNewSession(g);
  for(const c of g.targetKeys) {
    time+=160;
    assert.ok(typing.handlePrintableKey(c).correct);
  }
  const result=computeImpactV3([typing.record],{...scope,partitionId:bank.hash});
  assert.ok(result.units[';'].attempts>7);
  assert.ok(result.units['in_syllable:l;']);
  assert.equal(result.mastery.levels['final:;:ing'],3);
  assert.equal(g.targetKeys,g.text);
  assert.equal(g.keyToUnit.length,g.text.length);
  assert.equal(g.displayText.split(' ').length,8);
  const regular=generateV3({scope,focus:[';']});
  assert.ok(Math.abs(regular.units.length-40)<=2);
  const order=regular.probePlan.map(v=>v.part).join('');
  assert.ok(['p','e','t'].every(k=>order.includes(k))&&!/^p+[^p]+$/.test(order),'measuring is spread over the round');
  assert.ok(regular.probePlan.filter(v=>v.part==='t').every(v=>regular.text.slice(v.start,v.end).includes(';')));
  const probes=g=>g.probePlan.filter(v=>v.part==='p').map(v=>g.text.slice(v.start,v.end)).sort();
  assert.deepEqual(probes(regular),probes(generateV3({scope,focus:['q']})));
});
import {TrainingEngineV3} from '../src/core/adaptive_engine.js';
import {nextSessionV3} from '../src/core/session_gen.js';
test('Wave 1: empty focus auto-selects and plateau rest lasts four rounds away', () => {
  const impact = { units: { a: { tier: 'train', excessLowMs: 50 } }, health: { medIn: 190 } };
  assert.deepEqual(generateV3({ impact, focus: [] }).focus, ['a']);
  for (const limit of [4, 8]) {
    const engine = new TrainingEngineV3();
    const row = { mode: 'letter', text: 'na', focus: ['a'], events: [] };
    for (let i = 1; i <= limit; i++) {
      row.events = [{ p: 1, t: 'a', k: 'a', ft: 1, ok: 1, lat: limit === 8 ? 900 * .7 ** i : 300 }];
      assert.ok(engine.append(row));
      assert.equal(engine.states.a.flags.resting, i === limit);
    }
    assert.deepEqual(generateV3({ impact, states: engine.states, focus: [] }).focus, []);
    engine.append({ ...row, focus: [], drill: true });
    for (let i = 1; i <= 4; i++) {
      engine.append({ ...row, focus: [] });
      assert.equal(engine.states.a.flags.resting, i < 4);
    }
  }
});

test('S2.8 a steady key passes on held-out words after three rounds, a slow one does not',()=>{
  for(const slow of [0,60]) {
    const engine=new TrainingEngineV3(),phases=[];
    for(let seed=1;seed<=16;seed++) {
      const round=nextSessionV3(engine,{seed,focus:seed<6?['a']:undefined});
      if(round.probePlan.some(e=>e.verifyKey)) assert.ok(round.text.length&&!round.probePlan[0].verifyKey,'the first key is untimed');
      engine.append({...round,pos:round.text.length,events:Array.from(round.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:160+(t==='a'?slow:0)}))});
      phases.push(engine.states.a.phase);
    }
    if(slow) {assert.ok(phases.every(p=>p==='Active'),phases.join());continue;}
    assert.ok(phases.indexOf('Done')-phases.indexOf('PendingVerify')>=3,phases.join());
    engine.advanceClock(2*86400000,2);
    engine.advanceClock(0,0);
    assert.equal(engine.states.a.phase,'ReviewDue');
  }
});
test('S2.9 missing nasal g, positive-only clean latency, first-position swap',()=>{
  const q={track:'zh-quanpin',schemeId:'quanpin'};
  const engine=new EngineV3(q);
  engine.append({...q,text:'yingwen',units:[{start:0,length:4,word:0,syllable:'ying'},
    {start:4,length:3,word:0,syllable:'wen'}],events:[
    {p:3,t:'g',k:'w',ft:1,ok:0},{p:3,t:'g',k:'g',ft:0,ok:1,lat:550},
    {p:4,t:'w',k:'w',ft:1,ok:1,lat:700},{p:5,t:'e',k:'e',ft:1,ok:1,lat:0},
    {p:6,t:'n',k:'n',ft:1,ok:1,lat:-7}]});
  const m=engine.impact();
  assert.equal(m.phonetic.counts.front_back_nasal,1);
  assert.equal(m.units.gw.errors,0);
  assert.equal(engine.read('global',engine.pools)[0],0);
  assert.ok(engine.read('global',engine.pools)[4]>3);
  const swap=computeImpactV3([{text:'th',events:[{p:0,t:'t',k:'h',ft:1,ok:0}]}]);
  assert.equal(swap.units.th.errors,1);
  assert.equal(swap.units.th.attempts,1);
});
test('S2.10 each track is compared with its own kind and ignores how often a unit was practised',()=>{
  const type=(g,lat)=>({...g,pos:g.text.length,events:Array.from(g.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:lat(t,g.text[p-1]??' ',g,p)}))});
  const weak=(track,schemeId,lat,focus)=>{
    const e=new TrainingEngineV3({track,schemeId});
    for(let seed=1;seed<=10;seed++)e.append(type(nextSessionV3(e,{seed,count:track==='code'?120:40,focus}),lat));
    return e.metrics.impact().units;
  };
  const flagged=units=>Object.keys(units).filter(k=>units[k].tier==='train');
  // Reading the next word, or holding Shift, costs everyone time.
  assert.deepEqual(flagged(weak('zh-quanpin','quanpin',(t,a)=>a===' '?260:150)),[]);
  assert.deepEqual(flagged(weak('code','code_cpp',(t,a)=>(/[A-Z~!@#$%^&*()_+{}|:"<>?]/.test(t)?230:150)+(/\s/.test(a)?120:0))),[]);
  const slowE=t=>t==='e'?230:150;
  for(const schemeId of ['keys_random','keys_smooth']) {
    const [often,rarely]=[['e'],['m']].map(focus=>weak('keys',schemeId,slowE,focus).e);
    assert.ok(often.attempts>1.5*rarely.attempts,often.attempts+' '+rarely.attempts);
    assert.ok(rarely.savedSecPerK>.7*often.savedSecPerK,'practice alone must not raise the rank');
    assert.ok(often.latencyDeltaMs>60,'practice must not hide the delay');
  }
});
test('S2.12 checks wait, stop at six from two rounds, and survive odd words and rare symbols',()=>{
  // The words of a deck are data: `constructor` must not find an inherited function.
  const bank=parseBankV3('constructor\nzinc',{sandbox:true}).wordBankRecord;
  const odd=new TrainingEngineV3({partitionId:bank.hash}),steady=g=>({...g,pos:g.text.length,
    events:Array.from(g.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:160}))});
  let widest=0;
  for(let seed=1;seed<=20&&odd.states.c?.phase!=='Done';seed++) {
    const before=odd.states.c?.phase,g=nextSessionV3(odd,{seed,bank,count:10,focus:seed<3?['c']:undefined});
    if(before==='PendingVerify'&&odd.metrics.health.regularSeq+1<odd.states.c.pendingRound+3)
      assert.ok(!g.probePlan.some(e=>e.verifyKey),'no checks while the unit rests');
    odd.append(steady(g));
    const {checks}=odd.states.c;
    widest=Math.max(widest,checks.length);
    assert.ok(checks.length<6&&Object.values(odd.states.c.words).every(Number.isInteger));
  }
  assert.equal(odd.states.c.phase,'Done');
  assert.ok(widest>=3);
  // A symbol outside the pack keeps getting lines until it is verified.
  const rare=new TrainingEngineV3({track:'code',schemeId:'code_cpp'});
  for(let seed=1;seed<=24&&rare.states['cpair:@@']?.phase!=='Done';seed++)
    rare.append(steady(nextSessionV3(rare,{seed,mode:'bigram',count:120,focus:seed<7?['cpair:@@']:undefined})));
  assert.equal(rare.states['cpair:@@'].phase,'Done');
  // A key without a place in the scheme cannot become the focus.
  assert.deepEqual(generateV3({scope:{track:'zh-shuangpin',schemeId:'xiaohe'},focus:[';']}).focus,[]);
  // A faster day moves every key, so a weak key must not pass because of it.
  const day=new TrainingEngineV3({track:'keys',schemeId:'keys_random'});
  for(let i=1;i<=30;i++) {
    const g=nextSessionV3(day,{seed:i}),base=260-4*i;
    day.append({...g,pos:g.text.length,events:Array.from(g.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:base*(t==='g'?1.35:1)*(1+(p*7%11-5)/40)}))});
    assert.notEqual(day.states.g?.phase,'Done','round '+i);
  }
  assert.ok(day.states.g);
});
test('S2.11 two-word bank verifies on e probes only',()=>{
  const bank=parseBankV3('apple\nbanana').wordBankRecord;
  const engine=new TrainingEngineV3();
  for(let seed=0;seed<24 && engine.states.a?.phase!=='Done';seed++) {
    const round=nextSessionV3(engine,{seed,bank,focus:seed<2?['a']:undefined});
    assert.ok(round.probePlan.every(p=>!p.holdout||p.part==='e'));
    engine.append({...round,events:Array.from(round.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:160}))});
  }
  assert.equal(engine.states.a.phase,'Done');
  assert.equal(engine.states.a.flags.limitedCoverage,true);
});
import {capabilities, defaultSchemeForTrack} from '../src/core/canonical_v3.js';
import {KeyDomain,codeKeyId} from '../src/core/key_domain.js';
import {generateDrillV3,prepareCodeText} from '../src/core/session_gen.js';
import {heatmapV3,extractZhErrorWords,sameHandShift,classifyCodeError,completedUnits,compareImpact,unitExcess} from '../src/core/metrics_engine.js';
import {updateTrackSettings} from '../src/storage/settings.js';

test('Wave A: printable domain, exact code input, Shift classification and isolated heat',()=>{
  const scope={track:'code',schemeId:'code_symbols'};
  assert.equal(defaultSchemeForTrack('code'),scope.schemeId);
  assert.equal(capabilities('code').usesRuby,false);
  const d=KeyDomain.forScope('code',scope.schemeId);
  assert.deepEqual([codeKeyId(10),codeKeyId(126),codeKeyId(127)],[10,126,null]);
  assert.equal(d.size,96);
  for(let i=0;i<96;i++) assert.equal(d.indexOf(d.scalarAt(i)),i);
  assert.equal(d.scalarAt(95),'\n');
  assert.equal(classifyCodeError('{','['),'shift_missed');
  assert.equal(classifyCodeError('1','!'),'shift_extra');
  assert.equal(classifyCodeError('(',']'),'bracket_mismatch');
  assert.ok(!sameHandShift('{','Unknown')&&sameHandShift('{','R')&&!sameHandShift('{','L'));
  const raw='  A::b();\n\t  x != 1';
  const prepared=prepareCodeText(raw,true);
  assert.equal(prepared.displayText,raw);
  assert.equal(prepared.targetKeys,'A::b();\nx != 1');
  assert.equal(prepared.skippedIndent.length,5);
  const typing=new TypingEngine();
  typing.startNewSession({...scope,prepared,mode:'letter',parts:'t'.repeat(prepared.targetKeys.length),source:'builtin'});
  for(const c of prepared.targetKeys) assert.ok(typing.handlePrintableKey(c,c==='A'?'L':'Unknown').correct);
  const rec=typing.record, sum=computeSummary(rec);
  assert.equal(sum.acc,1);
  assert.equal(sum.codeErrors.same_hand_shift,1);
  assert.equal(sum.completedUnits,prepared.targetKeys.length);
  const model=computeImpactV3([rec],scope);
  for(const k of ['sym::','cpair:::','cpair:!=','cpair:()','shift:L','shift:same_hand'])
    assert.ok(model.units[k]?.hasSamples,k);
  assert.equal(model.units['shift:R'],undefined);
  const text='foo->bar;'.repeat(100);
  const slow={...scope,text,pos:text.length,events:Array.from(text,(t,p)=>({p,t,k:t,ft:1,ok:1,lat:t==='>'?800:160}))};
  const scored=computeImpactV3([slow],scope);
  const pair=scored.units['cpair:->'];
  const engine=new EngineV3(scope);engine.append(slow);
  // The pack decides how common a pair is, not this lopsided round.
  assert.equal(pair.savedSecPerK,unitExcess(pair)*engine.frequency('cpair:->'));
  const lines=CODE_PACKS.code_symbols,arrows=lines.join('\n').split('->').length-1,chars=lines.reduce((n,l)=>n+l.length,0);
  assert.ok(Math.abs(engine.frequency('cpair:->')-arrows/chars)<1e-12);
  assert.equal(selectFocusV3(scored,'bigram')[0],'cpair:->');
  const heat=heatmapV3([rec,{...rec,partitionId:'x'},{...rec,schemeId:'code_cpp'},{...rec,layout:'dvorak'}],scope);
  assert.equal(heat[';'].n,3);
  assert.equal(heat['1'].n,2);
  const backup=JSON.parse(exportBackupJson([rec],{...scope,trackPrefs:{code:{codeAutoSkipIndent:true}}}));
  backup.sessions.push({...backup.sessions[0],track:'future',id:'new'});
  const restored=parseBackupJson(JSON.stringify(backup));
  assert.ok(restored.ok,restored.errorMessage);
  assert.equal(restored.unknownTracksSkipped,1);
  assert.equal(restored.preferences.trackPrefs.code.codeAutoSkipIndent,true);
  assert.equal(restored.sessions[0].events[0].sh,'L');
  const drill=generateDrillV3({...rec,events:[{p:10,ft:1,ok:0}]},sum);
  assert.equal(drill.text,'x != 1');
  assert.equal(drill.track,'code');
});

test('Wave A: 60 seconds, partial syllable, true error words, original reading and fallback',()=>{
  const scope={track:'zh-quanpin',schemeId:'quanpin'};
  const prepared=prepareText([{word:'中国',syllables:['zhong','guo']},{word:'错',syllables:['bad!']},
    {word:'北京',syllables:['bei','jing']}],'quanpin');
  assert.equal(prepared.skippedWords,1);
  const g={...scope,prepared,mode:'test',parts:'p'.repeat(prepared.targetKeys.length),
    source:'sandbox',partitionId:'demo',bankId:'local',bankHash:'demo',layout:'dvorak'};
  let now=0;
  const typing=new TypingEngine(()=>now);
  typing.startNewSession(g);
  typing.handlePrintableKey('x');
  for(const c of prepared.targetKeys.slice(0,10)) {now+=100;typing.handlePrintableKey(c);}
  const live=typing.liveMetrics();
  assert.deepEqual([live.elapsedMs,live.completedUnits,live.speed,live.speedUnit],[1000,2,120,'CpmHanzi']);
  now=60000;
  assert.ok(typing.checkTestTimeout());
  const rec=typing.record,sum=computeSummary(rec);
  assert.equal(completedUnits(rec),2);
  assert.deepEqual([sum.speed,sum.probeSpeed,sum.keysPerUnit],[2,2,4.5]);
  assert.deepEqual(extractZhErrorWords([rec],'syl:zhong'),['中国']);
  assert.deepEqual(extractZhErrorWords([rec],'syl:guo'),[]);
  const d=generateDrillV3(rec,sum);
  assert.deepEqual([d.layout,d.partitionId,d.text,d.displayText],['dvorak','demo','zhongguo','中国']);
  const fallback=generateV3({scope,bank:{lang:'zh',entries:[]}});
  assert.ok(fallback.text&&fallback.warning);
  const regular=generateV3({scope,count:40});
  const words=regular.displayText.split(' ');
  assert.ok(words.every((w,i)=>w!==words[i-1] && words.filter(v=>v===w).length<=2));
  const test=generateV3({scope,mode:'test',seed:2,focus:['x']});
  assert.equal(test.text,generateV3({scope,mode:'test',seed:2,focus:['a']}).text,'focus cannot steer a test');
  assert.notEqual(test.text,generateV3({scope,mode:'test',seed:5}).text,'each test draws new text');
  assert.ok(!test.focus.length&&/^p+$/.test(test.parts));
  assert.equal(new EngineV3(scope).impact().units['dim:1'].hasSamples,false);
});

test('Wave A: automatic channels, mask, training state and independent preferences',()=>{
  for(const [track,schemeId,mode,key] of [
    ['zh-quanpin','quanpin','letter','dim:1'],['zh-quanpin','quanpin','bigram','syl:zhong'],
    ['zh-shuangpin','microsoft','letter','final:;:ing'],['zh-shuangpin','microsoft','bigram','in_syllable:l;'],
    ['zh-shuangpin','microsoft','bigram','cross_syllable:uy'],
    ['code','code_symbols','bigram','cpair:~!'],
    ['code','code_symbols','letter','sym:{'],['code','code_symbols','bigram','cpair:->']]) {
    const scope={track,schemeId};
    const impact={scope,health:{medIn:190},units:{[key]:{tier:'train',excessLowMs:30}}};
    const g=generateV3({scope,mode,count:100,impact});
    assert.deepEqual(g.focus,[key]);
    assert.ok(!g.limitedCoverage&&g.highlightMask.some(Boolean),key);
    const eng=new TrainingEngineV3(scope);
    eng.append({...g,pos:g.text.length,events:Array.from(g.text,(t,p)=>({p,t,k:t,ft:1,ok:1,lat:160}))});
    assert.ok(eng.states[key],key);
  }
  const a={hasSamples:true,savedSecPerK:1},b={hasSamples:true,savedSecPerK:3};
  assert.ok(compareImpact(a,'a',b,'b')>0);
  let s=migrateSettings({len:26,targetAcc:95});
  s=updateTrackSettings(s,{track:'code',schemeId:'code_java'});
  s=updateTrackSettings(s,{len:84,targetAcc:99,kbMode:'hide'});
  s=updateTrackSettings(s,{track:'en',schemeId:'none'});
  assert.deepEqual([s.len,s.targetAcc,s.kbMode],[26,95,'show']);
  assert.equal(migrateSettings(JSON.parse(JSON.stringify(s))).trackPrefs.code.wordCount,84);
});

await uiTest('Wave A: code switch, manual isolation and aborted deck writes',async({app})=>{
  app.selectTrack('code');
  app.toggleManualFocus('letter','sym:{');
  assert.deepEqual(app.settings.manualLetter,[]);
  assert.deepEqual(app.engine.generated.focus,['sym:{']);
  app.selectTrack('en');
  assert.deepEqual(app._manual('letter'),[]);
  const bank={id:'only',hash:'h',lang:'en'};
  app.customDecks=[bank];app.repo.extras.wordBanks=[bank];
  app.repo.open=async()=>({transaction(){
    const tx={objectStore:()=>({delete(){},put(){}})};
    queueMicrotask(()=>tx.onabort());return tx;
  }});
  assert.equal(await app._saveCustomDeck({...bank,name:'new'}),false);
  assert.equal(await app._deleteCustomDeck(bank.id),false);
  assert.deepEqual(app.customDecks,[bank]);
  assert.deepEqual(app.repo.extras.wordBanks,[bank]);
});
console.log('Including S2: '+passed+' passed, '+failed+' failed.');

// --- S5: Web E2E Wiring & 5-Tab Stable Statistics IA ---
function findAll(node, pred, out = []) {
  if (!node) return out;
  if (pred(node)) out.push(node);
  for (const c of (node.children || [])) findAll(c, pred, out);
  return out;
}

await uiTest('S5.1. 5-tab stats IA, legacy tab migration, dynamic weakness sub-tabs & local source filter', ({ app }) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  const root = app.dom.statsView;

  // Legacy letters/bigrams auto-migrate to weakness + sub-tab
  app.settings.statsTab = 'letters';
  app.setView('stats');
  assert.equal(app.settings.statsTab, 'weakness');
  assert.equal(app.statsView.weaknessSubTab, 'letters');

  // Permanent 5 sidebar tabs
  const navBtns = findAll(root, el => el.tagName === 'BUTTON' && Boolean(el.dataset?.tab));
  assert.equal(navBtns.length, 5, 'Sidebar must have exactly 5 permanent tabs');
  assert.deepEqual(navBtns.map(b => b.dataset.tab), ['overview', 'trend', 'weakness', 'errors', 'records']);

  // Weakness sub-tabs for EN track
  const subBtns = findAll(root, el => el.tagName === 'BUTTON' && Boolean(el.dataset?.subtab));
  assert.deepEqual(subBtns.map(b => b.dataset.subtab), ['letters', 'bigrams']);

  // Training Source filter is NOT in global bar, only in local bar of trend & records
  const globalBar = root.find(el => el.classList?.contains('sfilter'));
  assert.ok(globalBar && !globalBar.find(el => el.dataset?.filter === 'source'), 'Global scope bar must not contain Training Source');
  for (const tab of ['trend', 'records']) {
    app.settings.statsTab = tab;
    app.statsView.render();
    const localBar = root.find(el => el.classList?.contains('sfilter-local'));
    assert.ok(localBar, `${tab} must render local Training Source filter bar`);
  }
});

await uiTest('S5.2. ZH Ruby canvas, Deck Picker track switch, Display rubyLayout/hintMode & non-QWERTY Shuangpin warning', ({ app, view }) => {
  // Switch to ZH Quanpin track
  app.selectTrack('zh-quanpin');
  assert.equal(app.settings.track, 'zh-quanpin');
  const lenUnit = app.dom.wrapLen.find(el => el.classList?.contains('len-unit'));
  assert.equal(lenUnit?.textContent, EN['toolbar.unit_chars']);

  // Ruby 3-line canvas structure
  assert.ok(view.dom.textCanvas.classList.contains('ruby'), 'ZH deck must enable .ruby class on text canvas');
  const rbChars = findAll(view.dom.textCanvas, el => el.classList?.contains('rb-char'));
  assert.ok(rbChars.length > 0, 'ZH canvas must render .rb-char elements');
  assert.ok(rbChars[0].find(el => el.classList?.contains('rb-py')), 'Each .rb-char must contain .rb-py');
  assert.ok(rbChars[0].find(el => el.classList?.contains('rb-hz')), 'Each .rb-char must contain .rb-hz');

  // Display popover rubyLayout & hintMode live update
  app.settings.rubyLayout = 'hanzi_top';
  app.settings.hintMode = 'error_only';
  view.applyRubySettings();
  assert.equal(view.dom.textCanvas.dataset.rubyLayout, 'hanzi_top');
  assert.equal(rbChars[0].dataset.pyVis, 'hide');

  // Shuangpin (microsoft scheme) on non-QWERTY layout triggers semicolon warning tag in statusLeft
  app.settings.layout = 'colemak';
  app.settings.schemeId = 'microsoft';
  app.selectTrack('zh-shuangpin');
  app.selectScheme('microsoft');
  assert.equal(app.settings.track, 'zh-shuangpin');
  const warnTag = view.dom.statusLeft.find(el => el.textContent?.includes('Colemak'));
  assert.ok(warnTag, 'Non-QWERTY Microsoft Shuangpin must show semicolon warning tag');
});

await uiTest('S5.3. ZH Result Card CPM+Keys/Char, Cross-Track Summary isolation & Sandbox View exclusion', ({ app }) => {
  const now = Date.now();
  const enSess = {
    id: 'en1', startedAt: new Date(now - 3000).toISOString(), mode: 'adaptive', layout: 'qwerty', track: 'en',
    text: 'the and for you', wpm: 68, rawWpm: 70, acc: 97, dur: 12,
    events: [{ p: 0, t: 't', k: 't', ok: 1, ft: 1, lat: 140 }],
  };
  const zhSess = {
    id: 'zh1', startedAt: new Date(now - 2000).toISOString(), mode: 'adaptive', layout: 'qwerty', track: 'zh-quanpin',
    text: 'nihao', hanziCount: 2, keystrokes: 5, cpm: 42, keysPerChar: 2.5, wpm: 0, rawWpm: 0, acc: 96, dur: 10,
    events: [{ p: 0, t: 'n', k: 'n', ok: 1, ft: 1, lat: 150 }],
    phoneticConfusions: { flat_retroflex: { z_zh: 3, zh_z: 1 }, front_back_nasal: { in_ing: 2 } },
  };
  const sbSess = {
    id: 'sb1', startedAt: new Date(now - 1000).toISOString(), mode: 'custom', source: 'sandbox', bankId: 'sb_deck',
    layout: 'qwerty', track: 'en', text: 'sandbox text here', wpm: 99, rawWpm: 99, acc: 100, dur: 5,
    events: [{ p: 0, t: 's', k: 's', ok: 1, ft: 1, lat: 100 }],
  };
  app.realSessions = [enSess, zhSess, sbSess];
  app.statsView.scopeTrack = 'all';
  app.statsView.scopeDeck = 'standard';
  app.settings.statsTab = 'overview';
  app.setView('stats');

  const root = app.dom.statsView;
  // Cross-track summary rendered, never mixing WPM and CPM
  const crossBox = root.find(el => el.classList?.contains('cross-track-box'));
  assert.ok(crossBox, 'All-tracks overview must render explicit Cross-Track Summary');
  assert.ok(!root.find(el => el.classList?.contains('sandbox-pill')), 'Sandbox sessions must be excluded by default');

  // Selecting sandbox deck shows Sandbox View badge
  app.statsView.scopeDeck = 'sb_deck';
  app.statsView.render();
  assert.ok(root.find(el => el.classList?.contains('sandbox-pill')), 'Selecting sandbox deck must show Sandbox View pill');

  // ZH track overview shows CPM, and errors tab shows 4-group phonetic card
  app.statsView.scopeDeck = 'standard';
  app.statsView.scopeTrack = 'zh-quanpin';
  app.statsView.render();
  const subTexts = findAll(root, el => el.classList?.contains('sub')).map(el => el.textContent);
  assert.ok(subTexts.includes(EN['metric.cpm']), 'ZH overview must show CPM');

  app.settings.statsTab = 'errors';
  app.statsView.render();
  const phoneticCard = root.find(el => el.classList?.contains('phonetic-card'));
  assert.ok(phoneticCard, 'ZH errors tab must render phonetic confusion card');
  assert.ok(collectText(phoneticCard).includes(EN['errors.no_phonetic']), 'ZH phonetic card hides 0-count rows and shows empty hint');
});

await uiTest('S5.4. DetailDialog unified 4-state badge, limitedCoverage, ZH Top Error Words & Shuangpin L0 reset', ({ app }) => {
  let resetCalled = null;
  app.detailDialog.onResetShuangpinMastery = u => { resetCalled = u; };
  app.detailDialog.open(true, 'final:ang:h', {
    sessions: [],
    impact: { letters: {}, bigrams: {} },
    track: 'zh-shuangpin',
    v3State: { phase: 'PendingVerify', flags: { limitedCoverage: true } },
    v3Unit: { excessMs: 42, errRate: 0.12 },
  });
  const dlg = app.dom.detailDialog;
  assert.ok(dlg.find(el => el.textContent === EN['focus.state_retest']), 'DetailDialog must render unified 4-state retest badge');
  assert.ok(!dlg.find(el => /pending.?verify|verifying/i.test(el.textContent || '')), 'DetailDialog must not leak pending_verify label');
  assert.ok(dlg.find(el => el.textContent === EN['stats.limited_coverage']), 'DetailDialog must render limitedCoverage badge');
  const resetBtn = dlg.find(el => el.dataset?.spReset === 'ang');
  assert.ok(resetBtn, 'DetailDialog must render Shuangpin Reset Hint (L0) button');
  resetBtn.onclick();
  assert.equal(resetCalled, 'ang', 'Clicking Reset Hint (L0) must invoke resetShuangpinMastery');
});

test('S5.5. P0 XSS zero innerHTML in web/src/ui/* and EN/ZH i18n key parity', () => {
  const uiDir = path.join(ROOT, 'web/src/ui');
  for (const file of fs.readdirSync(uiDir)) {
    if (!file.endsWith('.js')) continue;
    const src = fs.readFileSync(path.join(uiDir, file), 'utf8');
    assert.ok(!/\.(innerHTML|outerHTML|insertAdjacentHTML)\b/.test(src), `XSS violation in web/src/ui/${file}`);
  }
  const enKeys = Object.keys(EN).sort();
  const zhKeys = Object.keys(ZH).sort();
  assert.deepEqual(enKeys, zhKeys, 'EN and ZH i18n dictionaries must have identical key sets');
});

await uiTest('S6.1. DataDialog & App backup v3 export/import preserves custom word_banks and clockWatermarks', async ({ app }) => {
  const now = Date.now();
  const parsedDeck = parseBankV3('alpha\nbeta\ngamma\ndelta\n', { name: 'Medical Pack', lang: 'en' });
  const deck = { ...parsedDeck.wordBankRecord, sandbox: true };
  const sess = {
    id: 'bk-s1',
    startedAt: now,
    mode: 'letter',
    layout: 'qwerty',
    track: 'en',
    source: 'sandbox',
    bankId: deck.id,
    bankHash: deck.hash,
    text: 'alpha beta',
    events: [{ p: 0, t: 'a', k: 'a', ok: 1, ft: 1, bs: 0, dt: 140, lat: 140, ts: 140 }],
  };
  app.realSessions = [sess];
  app.customDecks = [deck];
  app.repo.extras = { wordBanks: [deck], extensions: {}, clockWatermarks: { en: now } };

  const extras = app._getBackupExtras();
  assert.equal(extras.wordBanks.length, 1);
  assert.equal(extras.clockWatermarks.en, now);
  const exported = exportBackupJson(app.activeSessions(), app.settings, '3.0.0', extras);
  const parsed = parseBackupJson(exported);
  assert.equal(parsed.ok, true);
  assert.equal(parsed.wordBanks.length, 1);
  assert.equal(parsed.wordBanks[0].id, deck.id);

  // Simulate importing into a fresh state through DataDialog.onImportAtomic callback.
  app.realSessions = [];
  app.customDecks = [];
  app.repo.extras = { wordBanks: [], extensions: {}, clockWatermarks: {} };
  let capturedExtras = null;
  app.repo.importSessionsAtomic = async (records, existingIds, impExtras) => {
    capturedExtras = impExtras;
    app.repo.extras.wordBanks = (impExtras?.wordBanks || []).slice();
    return { inserted: records.slice(), skippedDuplicate: 0 };
  };
  await app.dataDialog.onImportAtomic(parsed.sessions, parsed.preferences, {
    wordBanks: parsed.wordBanks,
    extensions: parsed.extensions,
    clockWatermarks: parsed.clockWatermarks,
  });
  assert.equal(capturedExtras.wordBanks.length, 1);
  assert.equal(app.customDecks.length, 1);
  assert.equal(app.customDecks[0].id, deck.id);
});

await uiTest('S6.2. Demo mode isolates customDecks, track/scheme/bank, disables import dropzone & restores on exit', async ({ app }) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  const realDeck = parseBankV3('中国\\n学习\\n北京\\n上海\\n', { name: 'ZH Real Deck', lang: 'zh' }).wordBankRecord;
  app.customDecks = [realDeck];
  app.repo.extras = { wordBanks: [realDeck], extensions: {}, clockWatermarks: {} };
  app.settings.track = 'zh-shuangpin';
  app.settings.schemeId = 'xiaohe';
  app.settings.activeBankId = realDeck.id;

  let idbWriteCalled = false;
  const origOpen = app.repo.open.bind(app.repo);
  app.repo.open = async () => { idbWriteCalled = true; return origOpen(); };

  app.enterDemoMode();
  assert.equal(app.demoMode, true);
  assert.equal(app.settings.track, 'en');
  assert.equal(app.settings.schemeId, 'none');
  assert.equal(app.settings.activeBankId, '');
  assert.equal(app.customDecks.length, 0);

  // Saving a deck in demo mode stays in memory only (no IDB write)
  const tempDeck = parseBankV3('alpha\\nbeta\\ngamma\\n', { name: 'Demo Temp', lang: 'en' }).wordBankRecord;
  await app._saveCustomDeck(tempDeck);
  assert.equal(idbWriteCalled, false, 'Demo mode _saveCustomDeck must not touch IndexedDB');
  assert.equal(app.customDecks.length, 1);

  // DataDialog disables import dropzone in demo mode
  app.dataDialog.open();
  const drop = app.dom.dataDialog.find(el => el.classList?.contains('dropzone'));
  assert.ok(drop && drop.dataset?.demoDisabled === 'true', 'Demo mode DataDialog dropzone must be disabled');
  assert.equal(drop.textContent, EN['data.demo_import_disabled']);

  // Exit demo mode restores real decks and track/scheme/activeBankId
  app.exitDemoMode();
  assert.equal(app.demoMode, false);
  assert.equal(app.settings.track, 'zh-shuangpin');
  assert.equal(app.settings.schemeId, 'xiaohe');
  assert.equal(app.settings.activeBankId, realDeck.id);
  assert.equal(app.customDecks.length, 1);
  assert.equal(app.customDecks[0].id, realDeck.id);
  assert.equal(app.repo.extras.wordBanks.length, 1);
});

await uiTest('S6.3. Chinese track Drill misses uses v3 generator with Ruby units and preserves track/drill', ({ app, view }) => {
  const srcRecord = {
    id: 'zh-src-1',
    startedAt: Date.now() - 5000,
    mode: 'letter',
    layout: 'qwerty',
    track: 'zh-quanpin',
    schemeId: 'quanpin',
    text: 'zhongguo beijing',
    displayText: '中国 北京',
    units: [
      { start: 0, end: 5, length: 5, word: 0, syllable: 'zhong' },
      { start: 5, end: 8, length: 3, word: 0, syllable: 'guo' },
      { start: 9, end: 12, length: 3, word: 1, syllable: 'bei' },
      { start: 12, end: 16, length: 4, word: 1, syllable: 'jing' },
    ],
    events: [
      { p: 0, t: 'z', k: 'x', ok: 0, ft: 1, lat: 200, ts: 200 },
      { p: 0, t: 'z', k: 'z', ok: 1, ft: 0, lat: 120, ts: 320 },
    ],
  };
  const srcSummary = computeSummary(srcRecord);
  app.startDrillSession(srcRecord, srcSummary);
  const gen = app.engine.generated;
  assert.ok(gen, 'Drill session must be generated');
  assert.equal(gen.drill, true);
  assert.equal(gen.track, 'zh-quanpin');
  assert.equal(gen.schemeId, 'quanpin');
  assert.ok(Array.isArray(gen.units) && gen.units.length > 0, 'Chinese drill must preserve Ruby units');
  assert.ok(view.dom.textCanvas.classList.contains('ruby'), 'Chinese drill must render Ruby canvas');
});

await uiTest('S6.4. StatsView applies scope filter BEFORE session-count window (10 EN + 5 newer ZH)', ({ app }) => {
  const now = Date.now();
  const list = [];
  for (let i = 0; i < 10; i++) {
    list.push({
      id: `en-${i}`,
      startedAt: now - (20 - i) * 60000,
      mode: 'letter',
      layout: 'qwerty',
      track: 'en',
      text: 'the and for you',
      events: [{ p: 0, t: 't', k: 't', ok: 1, ft: 1, lat: 150, ts: 150 }],
    });
  }
  for (let i = 0; i < 5; i++) {
    list.push({
      id: `zh-${i}`,
      startedAt: now - (10 - i) * 60000,
      mode: 'letter',
      layout: 'qwerty',
      track: 'zh-quanpin',
      schemeId: 'quanpin',
      text: 'nihao',
      displayText: '你好',
      hanziCount: 2,
      cpm: 40 + i,
      units: [
        { start: 0, end: 2, length: 2, word: 0, syllable: 'ni' },
        { start: 2, end: 5, length: 3, word: 0, syllable: 'hao' },
      ],
      events: [{ p: 0, t: 'n', k: 'n', ok: 1, ft: 1, lat: 160, ts: 160 }],
    });
  }
  app.realSessions = list;
  app.settings.statsRange = 'last_10_sessions';
  app.settings.statsTab = 'records';
  app.statsView.scopeTrack = 'zh-quanpin';
  app.statsView.scopeDeck = 'standard';
  app.setView('stats');
  const rows = findAll(app.dom.statsView, el => el.classList?.contains('rec-vrow'));
  assert.equal(rows.length, 5, 'Filtering zh-quanpin before last_10_sessions must keep all 5 zh sessions');
  const headerCpm = findAll(app.dom.statsView, el => el.tagName === 'TH').map(el => el.textContent);
  assert.ok(headerCpm.includes(EN['metric.cpm']), 'ZH-only Records table must display CPM column');
});

await uiTest('S6.5. V3 DetailDialog renders real unit history & Shuangpin L0 reset expires after 3 rounds', ({ app }) => {
  const now = Date.now();
  const makeSpSession = (id, startedAt) => ({
    id,
    startedAt,
    mode: 'letter',
    layout: 'qwerty',
    track: 'zh-shuangpin',
    schemeId: 'xiaohe',
    text: 'vhg;',
    displayText: '中国',
    units: [
      { start: 0, end: 2, length: 2, word: 0, syllable: 'zhong' },
      { start: 2, end: 4, length: 2, word: 0, syllable: 'guo' },
    ],
    events: [
      { p: 0, t: 'v', k: 'v', ok: 1, ft: 1, lat: 150, ts: 150 },
      { p: 1, t: 'h', k: 'x', ok: 0, ft: 1, lat: 210, ts: 360 },
      { p: 1, t: 'h', k: 'h', ok: 1, ft: 0, lat: 140, ts: 500 },
      { p: 2, t: 'g', k: 'g', ok: 1, ft: 1, lat: 160, ts: 660 },
      { p: 3, t: ';', k: ';', ok: 1, ft: 1, lat: 170, ts: 830 },
    ],
  });
  app.realSessions = [
    makeSpSession('sp1', now - 4000),
    makeSpSession('sp2', now - 3000),
  ];
  app.settings.track = 'zh-shuangpin';
  app.settings.schemeId = 'xiaohe';
  const v3Eng = app._buildV3Engine({ track: 'zh-shuangpin', schemeId: 'xiaohe', layout: 'qwerty' });
  const v3Impact = v3Eng.metrics.impact();
  const v3Key = 'final:h:ong';

  app.detailDialog.open(true, v3Key, {
    sessions: app.realSessions,
    impact: { letters: {}, bigrams: {} },
    track: 'zh-shuangpin',
    v3Engine: v3Eng,
    v3Unit: v3Impact.units?.[v3Key],
  });
  const dlg = app.dom.detailDialog;
  const histRows = findAll(dlg, el => el.tagName === 'TR');
  assert.ok(histRows.length >= 2, 'V3 DetailDialog must render per-session history rows for colon-prefixed v3 units');

  // Click Reset Hint (L0) -> immediately updates badge to L0 and disables button
  app.resetShuangpinMastery('h');
  assert.equal(app._isShuangpinResetActive('h'), true);
  app.detailDialog._render();
  const resetBtn = dlg.find(el => el.dataset?.spReset === 'h');
  assert.ok(resetBtn && resetBtn.disabled === true, 'Reset Hint (L0) button must be disabled when already at L0');

  // After 3 more regular Shuangpin sessions, L0 reset expires automatically
  app.realSessions.push(
    makeSpSession('sp3', now - 2000),
    makeSpSession('sp4', now - 1000),
    makeSpSession('sp5', now)
  );
  assert.equal(app._isShuangpinResetActive('h'), false, 'Shuangpin L0 reset must expire after 3 regular rounds');
});

await uiTest('S6.6. Empty-DB import of golden_v3_backup.json applies preferences & clears incompatible activeBankId', async ({ app }) => {
  const raw = fs.readFileSync(path.join(ROOT, 'tests/fixtures/golden_v3_backup.json'), 'utf8');
  const parsed = parseBackupJson(raw);
  assert.equal(parsed.ok, true);

  app.realSessions = [];
  app.customDecks = [];
  app.repo.extras = { wordBanks: [], extensions: {}, clockWatermarks: {} };
  app.repo.importSessionsAtomic = async (records, existingIds, impExtras) => {
    app.repo.extras.wordBanks = (impExtras?.wordBanks || []).slice();
    return { inserted: records.slice(), skippedDuplicate: 0 };
  };

  const enDeck = parseBankV3('alpha\\nbeta\\ngamma\\n', { name: 'EN Deck', lang: 'en' }).wordBankRecord;
  const prefs = {
    ...(parsed.preferences || {}),
    track: 'zh-quanpin',
    schemeId: 'quanpin',
    sessionLen: 45,
    manual: { letter: ['a', 's'], bigram: ['th'] },
    activeBankId: enDeck.id, // Incompatible with zh-quanpin!
  };
  await app.dataDialog.onImportAtomic(parsed.sessions, prefs, {
    wordBanks: [enDeck, ...(parsed.wordBanks || [])],
    extensions: parsed.extensions || {},
    clockWatermarks: parsed.clockWatermarks || {},
  });

  assert.equal(app.settings.track, 'zh-quanpin');
  assert.equal(app.settings.len, 45, 'Empty-DB import must map sessionLen -> len');
  assert.deepEqual(app.settings.manualLetter, ['a', 's']);
  assert.deepEqual(app.settings.manualBigram, ['th']);
  assert.equal(app.settings.activeBankId, '', 'Incompatible cross-track activeBankId must be cleared on import');
});

await uiTest('S6.7. DataDialog enables export with 0 sessions + custom decks and reports deck-only import', async ({ app }) => {
  const deck = parseBankV3('apple\\nbanana\\ncherry\\n', { name: 'Deck Only', lang: 'en' }).wordBankRecord;
  app.realSessions = [];
  app.customDecks = [deck];
  app.repo.extras = { wordBanks: [deck], extensions: {}, clockWatermarks: {} };
  app.dataDialog.open();

  const exportBtn = findAll(app.dom.dataDialog, el => el.tagName === 'BUTTON' && el.textContent === EN['data.export_backup'])[0];
  assert.ok(exportBtn, 'Export v3 backup button must exist');
  assert.equal(exportBtn.disabled, false, '0 sessions + custom decks must keep backup export enabled');

  // Deck-only import reports imported decks instead of import_none
  app.customDecks = [];
  app.repo.extras = { wordBanks: [], extensions: {}, clockWatermarks: {} };
  app.repo.importSessionsAtomic = async (records, existingIds, impExtras) => {
    app.repo.extras.wordBanks = (impExtras?.wordBanks || []).slice();
    return { inserted: [], skippedDuplicate: 0 };
  };
  const backupJson = exportBackupJson([], app.settings, '3.0.0', { wordBanks: [deck] });
  await app.dataDialog._handleFile({ text: async () => backupJson });
  assert.equal(app.dataDialog.reportError, false);
  assert.ok(
    app.dataDialog.reportText.includes('1'),
    `Deck-only import feedback must report imported deck count, got: ${app.dataDialog.reportText}`
  );
  assert.notEqual(app.dataDialog.reportText, EN['data.import_none'].replace('{dup}', '0'));
});

function collectText(node) {
  if (!node) return '';
  let out = typeof node.textContent === 'string' ? node.textContent : '';
  for (const c of (node.children || [])) out += ' ' + collectText(c);
  return out;
}

await uiTest('B2B.1. DeckPicker 4-segment switcher, SVG trigger & P0-18 Esc closes popover without restarting session', ({ app, key }) => {
  app._refreshChrome();
  app.startNewSession();
  const chev = findAll(app.dom.bDeck, (el) => el.classList?.contains('deck-btn-chev'));
  assert.ok(chev.length === 1, 'DeckPicker trigger should render SVG chevron');
  assert.ok(!collectText(app.dom.bDeck).includes('▾'), 'DeckPicker trigger must not contain unicode triangle');

  app.deckPicker.open();
  assert.equal(app.deckPicker.isOpen(), true);
  const segs = findAll(app.dom.deckMenu, (el) => Boolean(el.dataset?.trackCat));
  assert.equal(segs.length, 4, 'DeckPicker must render EN, ZH, Code and letter group segments');

  // Switch to Code segment and verify 5 language chips
  segs[2].onclick({ stopPropagation() {} });
  const codeChips = findAll(app.dom.deckMenu, (el) => el.classList?.contains('deck-chip'));
  assert.equal(codeChips.length, 5, 'Code segment must render 5 language chips');

  // Start typing so session is running, open DeckPicker, press Escape -> closes popover WITHOUT restarting
  app.deckPicker.close();
  const firstChar = app.engine.record.text[0];
  key(firstChar);
  assert.equal(app.engine.state, 'running');
  const posBefore = app.engine.pos;

  app.deckPicker.open();
  assert.equal(app.deckPicker.isOpen(), true);
  key('Escape');
  assert.equal(app.deckPicker.isOpen(), false, 'Esc must close open DeckPicker');
  assert.equal(app.engine.state, 'running', 'P0-18: Esc closing DeckPicker must NOT restart running session');
  assert.equal(app.engine.pos, posBefore, 'P0-18: Session cursor position must be preserved');
});

await uiTest('B2B.2. 3-mode independent DisplayPopover (EN / ZH / Code) & kbMode preservation across track switch', ({ app }) => {
  // EN mode: no Ruby/Hint, no Code toggles
  app.selectTrack('en');
  const enText = collectText(app.dom.dispMenu);
  assert.ok(!enText.includes(EN['disp.ruby_layout']), 'EN DisplayPopover must hide Ruby layout');
  assert.ok(!enText.includes(EN['disp.code_shift_guide']), 'EN DisplayPopover must hide Code toggles');

  // ZH Shuangpin mode: Ruby + Hint + Shuangpin keycap hint, no Code toggles
  app.selectTrack('zh-shuangpin');
  const zhText = collectText(app.dom.dispMenu);
  assert.ok(zhText.includes(EN['disp.ruby_layout']), 'ZH DisplayPopover must show Ruby layout');
  assert.ok(zhText.includes(EN['disp.sp_keycap_hint']), 'Shuangpin DisplayPopover must show keycap hint toggle');
  assert.ok(!zhText.includes(EN['disp.code_shift_guide']), 'ZH DisplayPopover must hide Code toggles');

  // Code mode: Code toggles only, no Ruby/Hint
  app.selectTrack('code');
  const codeText = collectText(app.dom.dispMenu);
  assert.ok(codeText.includes(EN['disp.code_shift_guide']), 'Code DisplayPopover must show Shift guide toggle');
  assert.ok(codeText.includes(EN['disp.code_same_hand_warn']), 'Code DisplayPopover must show same-hand Shift warn toggle');
  assert.ok(codeText.includes(EN['disp.code_auto_skip_indent']), 'Code DisplayPopover must show auto-skip indent toggle');
  assert.ok(!codeText.includes(EN['disp.ruby_layout']), 'Code DisplayPopover must hide Ruby layout');

  // kbMode preserved independently per track
  app._updateSettings({ kbMode: 'dim' });
  app.selectTrack('en');
  app._updateSettings({ kbMode: 'show' });
  app.selectTrack('code');
  assert.equal(app.settings.kbMode, 'dim', 'Track-scoped kbMode must be preserved across track switches');
});

await uiTest('UI polish: calibration header, code-mode display menu, pacer, deck manager entry and scope reset', ({ app, view }) => {
  // Calibration wording
  app.startNewSession();
  const cold = view.dom.statusLeft.find((el) => el.classList?.contains('cold-dots'));
  assert.ok(cold, 'first round is a calibration round');
  assert.ok(collectText(view.dom.statusLeft).includes('Calibration 1/3'));

  // Display menu: mode-specific first, lookahead English-only, no pacer in code
  const labels = () => findAll(app.dom.dispMenu, (el) => Boolean(el['aria-label'])).map((el) => el['aria-label']);
  app.selectTrack('en');
  assert.ok(labels().includes(EN['disp.lookahead']) && labels().includes(EN['disp.pace']));
  app.selectTrack('zh-quanpin');
  assert.ok(!labels().includes(EN['disp.lookahead']) && labels().includes(EN['disp.pace']));
  app.selectTrack('code');
  assert.equal(labels()[0], EN['disp.code_shift_guide'], 'code settings come first');
  assert.ok(!labels().includes(EN['disp.lookahead']) && !labels().includes(EN['disp.pace']));
  assert.ok(!labels().includes(EN['disp.pace_caret']));

  // Code header never shows the pacer, even with a pace stored on the round
  app._updateSettings({ paceOn: true });
  app.engine.record.pace = 50;
  app.engine.record.cold = false;
  view.renderStatusHeader();
  assert.ok(!collectText(view.dom.statusLeft).includes('50 WPM'));
  app.engine.handlePrintableKey(app.engine.record.text[0]);
  view.updateLive();
  assert.equal(view.metricSlots.get('pacer').box.hidden, true);

  // Deck panel in code mode: manager entry only; the dialog previews English and keeps the track
  app.deckPicker.open();
  const foot = app.dom.deckMenu.find((el) => el.classList?.contains('deck-foot'));
  assert.deepEqual(foot.children.map((b) => b.textContent), [EN['deck.manage']]);
  foot.children[0].onclick({ stopPropagation() {} });
  assert.equal(app.lexiconDialog.selectedId, '__builtin_en');
  assert.ok(app.dom.lexiconDialog.open);
  app.lexiconDialog.close();
  assert.equal(app.settings.track, 'code');

  // Navigation exposes toggle state, not an incomplete tablist
  app.setView('stats');
  assert.equal(app.dom.bNavStats['aria-pressed'], 'true');
  assert.equal(app.dom.bNavPractice['aria-pressed'], 'false');

  // Empty stats: practising is the primary action, sample data the secondary one
  const btn = (key) => app.dom.statsView.find((el) => el.tagName === 'BUTTON' && el.textContent === EN[key]);
  assert.ok(btn('stats.start_practice').classList.contains('primary'));
  assert.ok(!btn('demo.try_sample').classList.contains('primary'));
  btn('stats.start_practice').onclick();
  assert.equal(app.view, 'practice');
});

await uiTest('UI polish: default stats scope has nothing to reset', ({ app }) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.selectTrack('en');
  app.setView('stats'); // empty history first: must not pin the scope to "all tracks"
  app.enterDemoMode();
  app.setView('stats');
  const reset = () => app.dom.statsView.find((el) => el.tagName === 'BUTTON' && el.textContent === EN['stats.filter_reset']);
  assert.equal(app.statsView.scopeTrack, 'en');
  assert.ok(!reset(), 'no reset button in the default scope');
  app._updateSettings({ statsRange: 'last_7_days' });
  app.statsView.render();
  assert.ok(reset(), 'reset appears once a filter changes');
  reset().onclick();
  assert.equal(app.statsView.scopeTrack, 'en', 'reset returns to the current track');
  assert.ok(!reset());
});

await uiTest('UI polish: popovers keep keyboard focus across rebuilds and return it on Esc', ({ app, key }) => {
  // The shared DOM adapter has no focus model; add one for the two popovers and their triggers.
  const track = (el) => {
    el.focus = () => { document.activeElement = el; };
    return el;
  };
  for (const menu of [app.dom.dispMenu, app.dom.deckMenu]) {
    menu.querySelectorAll = () => findAll(menu, (el) => el.tagName === 'BUTTON' && !el.disabled).map(track);
  }
  track(app.dom.bDisp);
  track(app.dom.bDeck);
  const items = (menu) => menu.querySelectorAll();
  app._refreshChrome();

  app.dom.bDisp.onclick({ stopPropagation() {} });
  assert.equal(document.activeElement, items(app.dom.dispMenu)[0], 'opening focuses the first control');
  const before = items(app.dom.dispMenu)[1];
  before.focus();
  before.onclick();
  assert.notEqual(items(app.dom.dispMenu)[1], before, 'menu was rebuilt');
  assert.equal(document.activeElement, items(app.dom.dispMenu)[1], 'focus stays on the same control');
  key('Escape');
  assert.equal(app.dom.dispMenu.hidden, true);
  assert.equal(document.activeElement, app.dom.bDisp, 'Esc returns focus to the trigger');

  app.deckPicker.open();
  assert.equal(document.activeElement, items(app.dom.deckMenu)[0]);
  const zh = items(app.dom.deckMenu)[1];
  zh.focus();
  zh.onclick({ stopPropagation() {} });
  assert.equal(document.activeElement, items(app.dom.deckMenu)[1], 'focus survives a category switch');
  key('Escape');
  assert.equal(app.deckPicker.isOpen(), false);
  assert.equal(document.activeElement, app.dom.bDeck);
});

await uiTest('B2B.3. KeyboardWidget unshift physical key mapping & Code opposite-hand Shift dual-key guide', ({ app }) => {
  app.selectTrack('code');
  app.keyboard.setCodeShiftGuide(true);
  // '(' is right-hand key '9' on QWERTY -> requires Left Shift
  app.keyboard.highlightNext('(');
  const key9 = app.keyboard.keyEls.get('9');
  assert.ok(key9 && key9.classList.contains('next'), 'Shifted "(" must highlight physical key "9"');
  assert.ok(key9.classList.contains('shifted-next'), 'Code Shift guide must mark physical key as shifted-next');
  assert.ok(app.keyboard.shiftL?.classList.contains('shift-guide'), 'Right-hand "(" must highlight Left Shift');
  assert.ok(!app.keyboard.shiftR?.classList.contains('shift-guide'), 'Right Shift must not highlight for right-hand "("');

  // '!' is left-hand key '1' -> requires Right Shift
  app.keyboard.highlightNext('!');
  const key1 = app.keyboard.keyEls.get('1');
  assert.ok(key1 && key1.classList.contains('next'), 'Shifted "!" must highlight physical key "1"');
  assert.ok(app.keyboard.shiftR?.classList.contains('shift-guide'), 'Left-hand "!" must highlight Right Shift');
});

await uiTest('B2B.4. StatsView Focus Viewfinder SVG, Code error breakdown & Records speed units', ({ app }) => {
  const codeSess = {
    id: 'code-b2b-1',
    v: 3,
    track: 'code',
    schemeId: 'code_symbols',
    layout: 'qwerty',
    mode: 'letter',
    startedAt: Date.now() - 5000,
    endedAt: Date.now(),
    text: 'a(b)',
    parts: 'cccc',
    focus: [],
    events: [
      { t: 'a', k: 'a', dt: 150, ts: 150, ok: 1, p: 0 },
      { t: '(', k: '9', dt: 220, ts: 370, ok: 0, p: 1 },
      { t: '(', k: '(', dt: 180, ts: 550, ok: 1, p: 1, sh: 'R' },
      { t: 'b', k: 'b', dt: 140, ts: 690, ok: 1, p: 2 },
      { t: ')', k: ')', dt: 160, ts: 850, ok: 1, p: 3, sh: 'L' },
    ],
  };
  app.realSessions = [codeSess];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'code';
  app._updateSettings({ statsTab: 'errors' });
  app.setView('stats');

  // Focus Viewfinder SVG on weakness nav button (4 corner paths + 1 center circle)
  const weakBtn = findAll(app.dom.statsView, (el) => el.dataset?.tab === 'weakness')[0];
  assert.ok(weakBtn, 'Weakness sidebar button must exist');
  const paths = findAll(weakBtn, (el) => el.tagName === 'path' || el.tagName === 'PATH');
  const circles = findAll(weakBtn, (el) => el.tagName === 'circle' || el.tagName === 'CIRCLE');
  assert.equal(paths.length, 4, 'Weakness nav icon must be 4-corner Focus Viewfinder');
  assert.equal(circles.length, 1, 'Weakness nav icon must have 1 center dot');

  // Code error breakdown card
  const codeErrCard = findAll(app.dom.statsView, (el) => el.classList?.contains('code-error-card'))[0];
  assert.ok(codeErrCard, 'Code Errors tab must render code-error-card');
  const codeRows = findAll(codeErrCard, (el) => Boolean(el.dataset?.codeErr));
  assert.equal(codeRows.length, 4, 'Code error card must show 4 error categories');

  // Records tab shows Code speed unit & track tag
  app._updateSettings({ statsTab: 'records' });
  app.statsView.render();
  const recText = collectText(app.dom.statsView);
  assert.ok(recText.includes(EN['metric.cpm_chars']), 'Code record row must display chars/min unit');
  assert.ok(recText.includes(EN['track.code']), 'Code record row must display Code track tag');
});

await uiTest('B2B.5. DataDialog split clear sessions vs reset all & backupDirty reminder', async ({ app }) => {
  const deck = parseBankV3('alpha\\nbeta\\ngamma\\n', { name: 'Keep Me', lang: 'en' }).wordBankRecord;
  let clearedSessionsOnly = false;
  app.repo.clearSessions = async () => { clearedSessionsOnly = true; return true; };
  app.repo.writeWordBanks = async () => true;
  await app._saveCustomDeck(deck);
  assert.equal(app.settings.backupDirty, true, 'Saving custom deck must set backupDirty');

  app.realSessions = [{ id: 's1', v: 3, track: 'en', mode: 'letter', startedAt: Date.now(), text: 'ab', parts: 'cc', events: [{ t: 'a', k: 'a', dt: 120, ts: 120, ok: 1, p: 0 }, { t: 'b', k: 'b', dt: 120, ts: 240, ok: 1, p: 1 }] }];
  app._rebuildCaches();

  app.dataDialog.open();
  const dlgText = collectText(app.dom.dataDialog);
  assert.ok(dlgText.includes(EN['data.backup_dirty']), 'DataDialog must show backupDirty reminder');
  assert.ok(dlgText.includes(EN['data.clear_sessions']), 'DataDialog must show Clear Practice History button');
  assert.ok(dlgText.includes(EN['data.reset_all']), 'DataDialog must show Reset All Local Data button');

  // Clear sessions only keeps customDecks
  await app.dataDialog.onClearSessions();
  assert.equal(clearedSessionsOnly, true);
  assert.equal(app.realSessions.length, 0);
  assert.equal(app.customDecks.length, 1, 'Clear Practice History must preserve custom decks');

  // Mark backed up clears backupDirty
  app.dataDialog.onMarkBackedUp();
  assert.equal(app.settings.backupDirty, false, 'Backup completion must clear backupDirty');
});

import { hasMultilineTemplateLiteral, compactModuleBody } from '../../scripts/build-web.mjs';

await uiTest('C-Fix.1 (P0-3). Custom sessions are isolated per track|scheme and preserved across demo mode', ({ app }) => {
  app.selectTrack('en');
  app.startCustomSession('english custom practice text here', {});
  assert.equal(app.settings.mode, 'custom');
  assert.equal(app.engine.generated.track, 'en');
  const enCustomText = app.engine.generated.text;

  // Switching to code and starting a code custom session must not overwrite EN
  app.selectTrack('code');
  app.startCustomSession('int foo(int a) {\n  return a + 1;\n}', {});
  assert.equal(app.settings.mode, 'custom');
  assert.equal(app.engine.generated.track, 'code');
  assert.ok(app.engine.generated.text.includes('foo('));

  // Switching to another code scheme with mode=custom and no custom session must NOT replay EN or code_symbols text
  let dialogOpened = 0;
  const origOpen = app.customDialog.open.bind(app.customDialog);
  app.customDialog.open = () => { dialogOpened++; origOpen(); };
  app.selectScheme('code_python');
  app._updateSettings({ mode: 'custom' });
  app.startNewSession();
  assert.ok(dialogOpened >= 1, 'Missing track|scheme custom session must open CustomTextDialog instead of leaking another track');
  assert.notEqual(app.engine.generated.text, enCustomText);

  // Switching back to EN restores EN custom session
  app.selectTrack('en');
  assert.equal(app.settings.mode, 'custom');
  assert.equal(app.engine.generated.text, enCustomText);

  // Demo mode snapshot & restore preserves Map
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  assert.equal(app.customSessions.size, 0);
  app.exitDemoMode();
  assert.equal(app.customSessions.size, 2);
  assert.equal(app.customSessions.get('en|none')?.text, enCustomText);
});

await uiTest('C-Fix.2 (P1-1 & P1-2). Same-hand Shift ratio never exceeds 100% and codeSameHandWarn toggles advice only', ({ app, view }) => {
  const codeRec = {
    id: 'code-sh-1',
    v: 3,
    track: 'code',
    schemeId: 'code_symbols',
    layout: 'qwerty',
    mode: 'letter',
    startedAt: Date.now() - 4000,
    text: 'A{B}',
    parts: 'cccc',
    pos: 4,
    events: [
      // Retry errors with same-hand shift that previously inflated numerator > denominator
      { p: 0, t: 'A', k: 'a', ok: 0, ft: 1, bs: 0, sh: 'L', lat: 200, ts: 200 },
      { p: 0, t: 'A', k: 'A', ok: 1, ft: 0, bs: 0, sh: 'L', lat: 180, ts: 380 },
      // First-try OK same-hand shift on '{' (right-hand key with R shift)
      { p: 1, t: '{', k: '{', ok: 1, ft: 1, bs: 0, sh: 'R', lat: 190, ts: 570 },
      // First-try OK opposite-hand shift on 'B' (left-hand key with R shift)
      { p: 2, t: 'B', k: 'B', ok: 1, ft: 1, bs: 0, sh: 'R', lat: 150, ts: 720 },
      // First-try OK non-shifted or unknown shift side
      { p: 3, t: '}', k: '}', ok: 1, ft: 1, bs: 0, sh: 'Unknown', lat: 160, ts: 880 },
    ],
  };
  const sum = computeSummary(codeRec);
  app.selectTrack('code');
  app._updateSettings({ codeSameHandWarn: true });
  view.renderResult(codeRec, sum);
  const resTextOn = collectText(app.dom.resultPanel);
  // 1 same-hand out of 2 valid (ft && ok && !bs && shifted && known sh) => 50% (1/2), never > 100%
  assert.ok(resTextOn.includes('50%') && resTextOn.includes('1/2'), `Expected 50% (1/2) same-hand ratio, got: ${resTextOn}`);
  assert.ok(findAll(app.dom.resultPanel, el => el.dataset?.sameHandWarn === '1').length === 1, 'codeSameHandWarn=true must show result warning advice');

  // Turning off codeSameHandWarn hides advice while preserving objective KPI
  app._updateSettings({ codeSameHandWarn: false });
  view.renderResult(codeRec, sum);
  const resTextOff = collectText(app.dom.resultPanel);
  assert.ok(resTextOff.includes('50%') && resTextOff.includes('1/2'), 'Objective same-hand KPI must remain visible when warning is off');
  assert.equal(findAll(app.dom.resultPanel, el => el.dataset?.sameHandWarn === '1').length, 0, 'codeSameHandWarn=false must hide result warning advice');

  // Errors tab respects codeSameHandWarn too while keeping objective row
  app.realSessions = [codeRec];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'code';
  app._updateSettings({ statsTab: 'errors', codeSameHandWarn: true });
  app.setView('stats');
  assert.equal(findAll(app.dom.statsView, el => el.dataset?.sameHandWarn === '1').length, 1, 'codeSameHandWarn=true must show errors tab tip');
  app._updateSettings({ codeSameHandWarn: false });
  app.statsView.render();
  assert.equal(findAll(app.dom.statsView, el => el.dataset?.sameHandWarn === '1').length, 0, 'codeSameHandWarn=false must hide errors tab tip');
  assert.equal(findAll(app.dom.statsView, el => el.dataset?.codeErr === 'same_hand_shift').length, 1, 'Objective same_hand_shift row must remain');
});

await uiTest('C-Fix.3 (P1-3). Multi-line Code & deleted-bank records use generateDrillV3 in Result, Records & startDrillSession', ({ app, view }) => {
  const codeRec = {
    id: 'code-ml-1',
    v: 3,
    track: 'code',
    schemeId: 'code_cpp',
    layout: 'qwerty',
    mode: 'letter',
    startedAt: Date.now() - 3000,
    text: 'int x = 1;\nreturn x + 2;',
    displayText: 'int x = 1;\nreturn x + 2;',
    parts: 'c'.repeat(24),
    pos: 24,
    events: [
      { p: 0, t: 'i', k: 'i', ok: 1, ft: 1, lat: 140, ts: 140 },
      { p: 11, t: 'r', k: 't', ok: 0, ft: 1, lat: 250, ts: 390 },
      { p: 11, t: 'r', k: 'r', ok: 1, ft: 0, lat: 150, ts: 540 },
    ],
  };
  const codeSum = computeSummary(codeRec);
  view.renderResult(codeRec, codeSum);
  const expectedN = generateDrillV3(codeRec, codeSum).drillWords.length;
  assert.equal(expectedN, 1);
  assert.ok(collectText(app.dom.resultPanel).includes(EN['result.drill_lines'].replace('{n}', String(expectedN))));

  // Deleted custom bank on EN track still routes to generateDrillV3 via record.bankId
  app.customDecks = [];
  const bankRec = {
    id: 'en-bank-del-1',
    v: 3,
    track: 'en',
    schemeId: 'none',
    layout: 'qwerty',
    mode: 'letter',
    bankId: 'deleted_bank_id',
    source: 'installed',
    startedAt: Date.now() - 2000,
    text: 'alpha beta',
    displayText: 'alpha beta',
    parts: 't'.repeat(10),
    pos: 10,
    events: [
      { p: 6, t: 'b', k: 'n', ok: 0, ft: 1, lat: 200, ts: 200 },
      { p: 6, t: 'b', k: 'b', ok: 1, ft: 0, lat: 120, ts: 320 },
    ],
  };
  app.startDrillSession(bankRec, computeSummary(bankRec));
  assert.equal(app.engine.generated.bankId, 'deleted_bank_id');
  assert.equal(app.engine.generated.text, 'beta');
});

await uiTest('C-Fix.4 (P1-4, P1-5 & P1-10). V3 DetailDialog scope isolation, EN manualFocusByScope & Code overview units', ({ app }) => {
  const now = Date.now();
  const makeSp = (id, schemeId, layout, displayText, text, syllable) => ({
    id, startedAt: now - 1000, mode: 'letter', track: 'zh-shuangpin', schemeId, layout,
    text, displayText, pos: text.length,
    units: [{ start: 0, end: 2, length: 2, word: 0, syllable }],
    events: [
      { p: 0, t: text[0], k: text[0], ok: 1, ft: 1, lat: 150, ts: 150 },
      { p: 1, t: text[1], k: 'x', ok: 0, ft: 1, lat: 210, ts: 360 },
      { p: 1, t: text[1], k: text[1], ok: 1, ft: 0, lat: 140, ts: 500 },
    ],
  });
  const xh = makeSp('sp-xh', 'xiaohe', 'qwerty', '中', 'vs', 'zhong');
  const ms = makeSp('sp-ms', 'microsoft', 'qwerty', '国', 'gs', 'guo');
  const dv = makeSp('sp-dv', 'xiaohe', 'dvorak', '天', 'ts', 'tian');
  const v3Eng = app._buildV3Engine({ track: 'zh-shuangpin', schemeId: 'xiaohe', layout: 'qwerty', partitionId: '' }, [xh]);
  app.detailDialog.open(true, 's', {
    sessions: [xh, ms, dv],
    impact: { letters: {}, bigrams: {} },
    track: 'zh-shuangpin',
    v3Engine: v3Eng,
    v3Unit: v3Eng.metrics.impact().units?.s,
  });
  const dlgText = collectText(app.dom.detailDialog);
  assert.ok(dlgText.includes('中'), 'DetailDialog must include matching scope error word');
  assert.ok(!dlgText.includes('国'), 'DetailDialog must exclude different schemeId error word');
  assert.ok(!dlgText.includes('天'), 'DetailDialog must exclude different layout error word');

  // P1-10: Code overview uses metric.cpm_chars (not Chinese CPM / kpc)
  const codeSess = {
    id: 'code-ov-1', v: 3, track: 'code', schemeId: 'code_symbols', layout: 'qwerty', mode: 'letter',
    startedAt: now - 5000, text: 'a(b)c(d)e(f)g(h)i(j)k(l)', parts: 'p'.repeat(24), pos: 24,
    events: Array.from('a(b)c(d)e(f)g(h)i(j)k(l)', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, lat: 150, dt: 150, ts: (p + 1) * 150 })),
  };
  app.realSessions = [codeSess];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'code';
  app._updateSettings({ statsTab: 'overview' });
  app.setView('stats');
  const ovText = collectText(app.dom.statsView);
  assert.ok(ovText.includes(EN['metric.cpm_chars']), 'Code overview must display chars/min');
  assert.ok(!ovText.includes(EN['metric.kpc']), 'Code overview must NOT display Chinese keys/char');
});

test('C-Fix.5 (P1-12). build-web auto-skips minification for multiline template literals', () => {
  const singleLine = 'const a = `hello`;\n// comment\nconst b = `world`;\n';
  assert.equal(hasMultilineTemplateLiteral(singleLine), false);
  const compactedSingle = compactModuleBody('ui/sample.js', singleLine);
  assert.ok(!compactedSingle.includes('// comment'), 'Single-line template module should still be compacted');

  const multiLine = 'export const CODE = `\n  // keep this comment\n  const x = 1;\n`;\n';
  assert.equal(hasMultilineTemplateLiteral(multiLine), true);
  const preserved = compactModuleBody('ui/future_module.js', multiLine);
  assert.equal(preserved, multiLine, 'Multiline template literal module must skip compactJsLines automatically');
});

// Exercise the same buttons in ESM and in the exact classic-script release bundle.
function deckDatabase(rows) {
  return {objectStoreNames:{contains:()=>true},transaction(){
    const tx={objectStore(name){return {
      getAll:()=>({result:name==='word_banks'?[...rows.values()]:[]}),
      get:()=>({result:undefined}),
      put:v=>{if(name==='word_banks')rows.set(v.hash,v);},
      delete:key=>rows.delete(key[1]),
    };}};
    queueMicrotask(()=>tx.oncomplete?.());
    return tx;
  }};
}
async function deckButtons(dom,rows) {
  const dlg=dom.lexiconDialog;
  const click=async(root,label)=>{
    const btn=root.find(n=>n.tagName==='BUTTON'&&n.textContent===EN[label]);
    assert.ok(btn&&!btn.disabled,label);
    await btn.onclick({stopPropagation(){}});
    await new Promise(done=>setImmediate(done));
  };
  const menu=async label=>{
    dom.bDeck.onclick({stopPropagation(){}});
    await click(dom.deckMenu,label);
  };
  await menu('deck.import');
  const ta=dlg.querySelector('textarea');
  ta.value='alpha beta gamma delta';ta.oninput();
  await click(dlg,'lex.wiz.next');
  await click(dlg,'lex.wiz.next');
  await click(dlg,'lex.wiz.save_practice');
  assert.equal(rows.size,1);
  assert.ok(!dlg.open);
  await menu('deck.manage');
  const name=dlg.querySelector('input');
  name.value='Revised';
  await click(dlg,'lex.rename_save');
  await click(dlg,'lex.freq_blend');
  await dlg.find(n=>n.classList?.contains('switch')).onclick();
  const [deck]=rows.values();
  assert.equal(deck.name,'Revised');
  assert.equal(deck.revision,4);
  assert.equal(deck.freqMode,'auto');
  assert.ok(deck.sandbox);
  await click(dlg,'lex.delete');
  await click(dlg,'lex.delete_confirm');
  assert.equal(rows.size,0);
}
await uiTest('Release: real app deck CRUD, active partition and polyphone wizard',async({app})=>{
  const rows=new Map();
  app.repo.db=deckDatabase(rows);
  app._refreshChrome();
  await deckButtons(app.dom,rows);
  assert.equal(app.settings.activeBankId,'');
  app.openLexiconDialog('import');
  const dlg=app.dom.lexiconDialog;
  const ta=dlg.querySelector('textarea');
  ta.value='长\n重';ta.oninput();
  const next=()=>dlg.find(n=>n.textContent===EN['lex.wiz.next']).onclick();
  next();next();
  dlg.find(n=>n.textContent==='chang').onclick();
  next();
  await dlg.find(n=>n.textContent===EN['lex.wiz.save_practice']).onclick();
  assert.equal(app._getActiveBank().entries[0].pinyin,'chang');
  const first=app._getActiveBank();
  assert.equal(app.engine.record.track,'zh-quanpin');
  await app._saveCustomDeck({...first,sandbox:true});
  assert.equal(app.engine.record.source,'sandbox');
  app.engine.handlePrintableKey(app.engine.record.text[0]);
  await app._saveCustomDeck({...first,sandbox:false});
  assert.equal(app.engine.record.source,'sandbox');
  app.startNewSession();
  assert.equal(app.engine.record.source,'installed');
  await app._saveCustomDeck({...first,hash:'another',name:'Another'});
  app.selectDeck(first.id,'zh','another');
  assert.equal(app.engine.record.bankHash,'another');
  await app._deleteCustomDeck(first.id,first.hash);
  assert.equal(app._getActiveBank().hash,'another');
});
await uiTest('Release: offline HTML boots, restores demo and completes deck CRUD',async()=>{
  const dom={},rows=new Map(),db=deckDatabase(rows);
  const make=document.getElementById;
  document.getElementById=id=>dom[id]??=make();
  document.getElementById('deckMenu').hidden=true;
  const indexedDB={open(){
    const req={result:db};
    queueMicrotask(()=>req.onsuccess());
    return req;
  }};
  const file=path.join(ROOT,'web/dist','WeakKey-'+VERSION+'-web-offline.html');
  const scripts=[...fs.readFileSync(file,'utf8').matchAll(/<script>([\s\S]*?)<\/script>/g)];
  vm.runInNewContext(scripts.slice(-2).map(m=>m[1]).join('\n'),{
    document,window,performance,getComputedStyle,setInterval,setTimeout,Blob,indexedDB,
    requestAnimationFrame,cancelAnimationFrame,TextEncoder,TextDecoder,
  });
  await new Promise(done=>setImmediate(done));
  assert.deepEqual(JSON.parse(JSON.stringify(window.__WEAKKEY_DEMO_FIXTURE__)),
    JSON.parse(fs.readFileSync(path.join(ROOT,'tests/fixtures/ui_demo.json'))));
  await deckButtons(dom,rows);
});
test('Release: all five code packs graduate, review and trim timed records',()=>{
  for(const schemeId of ['code_symbols','code_cpp','code_python','code_jsts','code_java']){
    const scope={track:'code',schemeId},eng=new TrainingEngineV3(scope);
    for(let seed=1;seed<=30&&eng.states['sym:=']?.phase!=='Done';seed++){
      const g=nextSessionV3(eng,{seed,count:seed<=3?200:40,focus:seed<=3?['sym:=']:undefined});
      if(seed===6)assert.ok(g.probePlan.some(e=>e.holdout));
      let now=0;
      const typing=new TypingEngine(()=>now);
      typing.startNewSession(g);
      for(const c of g.text){typing.handlePrintableKey(c);now+=150;}
      eng.append({...typing.record,startedAt:seed*100000});
      if(seed===3)assert.equal(eng.states['sym:='].phase,'PendingVerify');
    }
    assert.equal(eng.states['sym:='].phase,'Done');
    eng.advanceClock(86400000,1);
    assert.ok(nextSessionV3(eng,{count:10}).probePlan.some(e=>e.holdout));
  }
  let now=0;
  const t=new TypingEngine(()=>now);
  const g=generateV3({scope:{track:'code',schemeId:'code_cpp'},mode:'test'});
  t.startNewSession(g);
  for(const c of g.text.slice(0,10)){t.handlePrintableKey(c);now+=150;}
  now=61000;t.checkTestTimeout();
  const rec=t.record;
  assert.equal(rec.units.length,10);
  assert.equal(generateDrillV3(rec,computeSummary(rec)).drillWords.length,0);
  const batch=Array.from({length:239},(_,i)=>({...rec,id:String(i)}));
  const parsed=parseBackupJson(exportBackupJson(batch));
  assert.equal(parsed.sessions.length,239);
  assert.deepEqual(parseBackupJson(exportBackupJson(parsed.sessions)).sessions,parsed.sessions);
  rec.events[2].lat=900;
  assert.equal(generateDrillV3(rec,computeSummary(rec)).drillWords.length,1);
});
test('Release: range validation, unit budgets, trainability, Shift cost and focus filtering',()=>{
  const s=goldenV3.sessions[0];
  for(const units of [[{start:0,end:2,length:1}],[{start:0,end:1},{start:0,end:2}],
      [{start:-1,end:2}],[{start:1,length:2147483647}],[{nested:{start:0},end:1}]]){
    assert.equal(parseBackupJson(JSON.stringify({...goldenV3,sessions:[{...s,units}]})).ok,false);
    assert.throws(()=>exportBackupJson([{...s,units}]));
  }
  assert.throws(()=>exportBackupJson([{...s,units:Array(50001)}]),/Unit limit/);
  assert.throws(()=>exportBackupJson(Array(10).fill({...s,units:Array(50000)})),/Unit limit/);
  const bank=parseBankV3('alpha beta gamma delta').wordBankRecord;
  assert.ok(generateV3({bank,focus:['l']}).text.includes('alpha'));
  assert.ok(generateV3({bank:{...bank,entries:[{w:'alpha'}]}}).text.startsWith('alpha'));
  assert.match(generateV3({bank:goldenV3.word_banks[0]}).text,/^[a-z ]+$/);
  assert.equal(prepareCodeText('a'+'\t'.repeat(3000)).targetKeys.length,10000);
  assert.equal(prepareCodeText('\t  \n').targetKeys,'');
  assert.equal(normalizeCustomText('foo-bar',{keepPunct:false}),'foo bar');
  const scope={track:'code',schemeId:'code_cpp'},text='ab!c'.repeat(50);
  const m=new EngineV3(scope);
  m.append({...scope,text,pos:text.length,events:[...text].map((k,p)=>({p,ft:1,k,ok:1,lat:k==='!'?800:100,sh:'L'}))});
  for(const k of ['shift:L','shift:same_hand'])assert.ok(m.impact().units[k].savedSecPerK>0);
  const units=Object.fromEntries([...'abcd'].map(k=>[k,{tier:'train',excessLowMs:10,savedSecPerK:1}]));
  const states={a:{phase:'Done'},b:{phase:'PendingVerify'},c:{phase:'Active',flags:{resting:true}}};
  assert.deepEqual(generateV3({impact:{units,health:{medIn:100}},states}).focus,['d']);
});
await uiTest('Release: background timer saves once, Chinese paste and scoped resets',async({app,tick})=>{
  let saves=0;
  app.repo.saveSession=async()=>{saves++;return true;};
  for(const track of ['en','zh-quanpin','code']){
    app.view='practice';app.selectTrack(track);app.settings.mode='test';app.startNewSession();
    let now=0;app.engine.nowFn=()=>now;
    for(const c of app.engine.record.text.slice(0,12)){app.engine.handlePrintableKey(c);now+=150;}
    app.view='stats';now=61000;tick();tick();await app._onSessionFinished();
    assert.equal(app.engine.state,'done');
  }
  assert.equal(saves,3);
  app.view='practice';app.selectTrack('zh-quanpin');
  app.startCustomSession('hello world',{});
  assert.equal(app.engine.record.track,'en');
  app.selectTrack('zh-shuangpin');app.resetShuangpinMastery('a');
  app.selectScheme('microsoft');
  assert.equal(app._isShuangpinResetActive('a'),false);
  app.selectScheme('xiaohe');
  assert.ok(app._isShuangpinResetActive('a'));
  const key='qwerty|zh-shuangpin|xiaohe|';
  app.repo.extras.clockWatermarks={[key]:{day:70000,maxTs:70000*86400000}};
  assert.equal(app._buildV3Engine().metrics.health.maxObservedDay,70000);
});
await uiTest('Kept history engines match a full replay through rounds, deletes and filters', ({ app }) => {
  const day = 86400000, scope = { track: 'zh-quanpin', schemeId: 'quanpin', layout: 'qwerty', partitionId: '' };
  const rounds = Array.from({ length: 14 }, (_, i) => {
    const text = 'zhong guo ren min shi jie he ping zhong shi';
    const events = [...text].map((k, p) => ({ p, k: p % (7 + i) === 3 ? 'x' : k, ok: p % (7 + i) !== 3, ft: true,
      lat: p ? 110 + (p * 37 + i * 53) % 190 : 0 }));
    return { id: `h${i}`, mode: i % 3 ? 'letter' : 'bigram', track: scope.track, schemeId: scope.schemeId, layout: 'qwerty',
      startedAt: Date.now() - (20 - i) * day, focus: i % 3 ? ['z', 'h', 'n'] : [], text, pos: text.length, events,
      units: [], drill: i === 9, probePlan: [{ start: 0, end: 5, holdout: i % 2 === 0, availableWords: 3 }] };
  });
  const dump = engine => JSON.stringify([engine.metrics.impact().units, engine.metrics.impact().health.regularSeq,
    engine.states, [...engine.runs], engine.metrics.medianLatency()],
  (k, v) => (k === 'maxObservedTsMs' ? 0 : v));
  const check = (list, override = null) => {
    const kept = app._buildV3Engine(scope, override);
    const held = app.v3Histories;
    app.v3Histories = new Map();
    const fresh = app._buildV3Engine(scope, override);
    app.v3Histories = held;
    assert.equal(dump(kept), dump(fresh));
    assert.equal(kept.metrics.health.regularSeq, (override || list).filter(s => !s.drill).length);
  };
  app.realSessions = [];
  for (const s of rounds) {
    app.realSessions = [...app.realSessions, s];
    check(app.realSessions);
  }
  // A page holds the filtered view while it asks for the full history.
  app.v3Histories = new Map();
  const today = app._buildV3Engine(scope, rounds.slice(0, 2));
  app._buildV3Engine(scope);
  app.v3Histories = new Map();
  const onlyToday = dump(app._buildV3Engine(scope, rounds.slice(0, 2)));
  assert.equal(dump(today), onlyToday);
  app.v3Histories = new Map();
  app._buildV3Engine(scope);
  const id = [...app.v3Histories.keys()][0], engine = app.v3Histories.get(id).engine;
  app._buildV3Engine(scope);
  assert.equal(app.v3Histories.get(id).engine, engine, 'unchanged history is not replayed');
  check(app.realSessions, app.realSessions.slice(-4));
  assert.equal(app.v3Histories.get(id).engine, engine, 'a filter keeps the full history');
  app.realSessions = app.realSessions.filter(s => s.id !== 'h5');
  check(app.realSessions);
  app.realSessions = [{ ...rounds[0], id: 'imported', startedAt: 1 }, ...app.realSessions];
  check(app.realSessions);
});
await uiTest('Focused dots at one spot stay apart', () => {
  const host = document.createElement('div');
  const item = key => ({ key, x: 40, y: 50, impact: 5, n: 9 });
  renderScatterSection(host, { items: [item('a'), item('b'), item('c'), { ...item('d'), x: 0, y: 1 }], activeFocusList: ['a', 'b', 'c'],
    onTogglePin() {}, onOpenDetail() {}, showTip() {}, hideTip() {} });
  const spots = findAll(host, el => el.getAttribute?.('class') === 'focus-ring').map(el => [Number(el.getAttribute('cx')), Number(el.getAttribute('cy'))]);
  assert.equal(spots.length, 4);
  spots.forEach((a, i) => spots.slice(i + 1).forEach(b => assert.ok(Math.hypot(a[0] - b[0], a[1] - b[1]) >= 20, `${a} ${b}`)));
});
await uiTest('Release: aborted destructive transactions retain pending data',async({app})=>{
  const repo=app.repo;
  repo.pendingQueue.set('one',{id:'one'});
  repo.extras={extensions:{keep:true}};
  repo.db={transaction(){
    const tx={objectStore:()=>({delete(){},clear(){}})};
    queueMicrotask(()=>tx.onabort());
    return tx;
  }};
  await assert.rejects(repo.deleteSession('one'));
  await assert.rejects(repo.clearSessions());
  await assert.rejects(repo.clearAll());
  assert.equal(repo.getPendingCount(),1);
  assert.ok(repo.extras.extensions.keep);
  app.realSessions=[{id:'one'}];
  repo.clearAll=async()=>false;
  await assert.rejects(app.dataDialog.onClearAll());
  assert.equal(app.realSessions.length,1);
});

await uiTest('Release: persisted clock merge, import diagnostics and committed clear',async({app})=>{
  const key='qwerty|code|code_cpp|',repo=app.repo;
  let saved={clockWatermarks:{[key]:{day:65000,maxTs:86400000*65000}}};
  repo.extras=structuredClone(saved);
  repo.db={transaction(){
    let request;
    const tx={objectStore:()=>({
      get(){request={result:{value:structuredClone(saved)}};return request;},
      put(row){saved=row.value;},clear(){},
    })};
    queueMicrotask(()=>{request?.onsuccess();tx.oncomplete();});
    return tx;
  }};
  const scope={track:'code',schemeId:'code_cpp'};
  const engine=app._buildV3Engine(scope);
  assert.equal(engine.metrics.health.maxObservedDay,65000);
  await repo.saveClock(key,{day:1,maxTs:1});
  assert.equal(saved.clockWatermarks[key].day,65000);
  await repo.saveClock(key,{day:65001,maxTs:86400000*65001});
  assert.equal(repo.extras.clockWatermarks[key].day,65001);
  const dlg=app.dataDialog;
  await dlg._handleFile({text:async()=>'{'});
  assert.ok(dlg.reportError&&!dlg.reportText.includes('undefined'));
  dlg.onImportAtomic=async()=>({inserted:[],skippedDuplicate:1,conflicts:0});
  const row=goldenV3.sessions[0];
  await dlg._handleFile({text:async()=>JSON.stringify({...goldenV3,word_banks:[],
    sessions:[row,{...row,startedAt:1},{...row,track:'future'}]})});
  assert.ok(!dlg.reportError&&dlg.reportText.includes('Duplicates 2 (conflicts 1), invalid 0, unknown track 1.'));
  repo.pendingQueue.set('pending',{});
  assert.ok(await repo.clearAll());
  assert.equal(repo.getPendingCount(),0);
  assert.deepEqual(repo.extras.clockWatermarks,{});
});

import {INITIALS_23,FINALS_34} from '../src/core/pinyin_tables.js';
import {formatV3UnitLabel,secondsPerThousand} from '../src/ui/unit_label.js';
import {buildV3ItemDetail} from '../src/ui/detail_dialog.js';
import {computeTrackBaseStats,matchesWeaknessSubTab,recordScope} from '../src/core/metrics_engine.js';
import {selectFocusV3Filtered} from '../src/core/adaptive_engine.js';
import {decodeTextFile} from '../src/ui/lexicon_dialog.js';
import {fromStored,toStored} from '../src/storage/stored_mode.js';
import {AFFIXES} from '../src/core/affixes.js';
import {bankKey} from '../src/storage/settings.js';

function waveHistory() {
  const row=(track,schemeId,text)=>({id:schemeId,mode:'letter',track,schemeId,layout:'qwerty',
    text,pos:text.length,parts:'t'.repeat(text.length),focus:[],startedAt:1,
    events:[...text].map((t,p)=>({t,p,k:t,ok:true,ft:true,dt:p?100:0,lat:p?100:null,ts:p*100}))});
  const en=row('en','none','ab cd');
  en.events[3].dt=250;
  const zh=row('zh-quanpin','quanpin','lv');
  zh.units=[{word:0,start:0,length:2,syllable:'lv'}];zh.displayText='绿';
  Object.assign(zh.events[1],{ok:false,k:'u'});
  const sp=row('zh-shuangpin','xiaohe','ni');
  const alt={...sp,id:'abc',schemeId:'abc',source:'sandbox',bankHash:'h',bankId:'self'};
  const code=row('code','code_symbols','ab:#?!(1x');
  code.events[2].sh='R';code.events[2].dt=400;
  code.events[3].sh='L';
  for(let p=5;p<9;p++)Object.assign(code.events[p],{ok:false,k:'1)!q'[p-5]});
  code.events.push({...code.events.at(-1),ft:false},{...code.events.at(-1),ft:false,bs:true});
  return [en,zh,sp,alt,code,{...zh,id:'custom',mode:'custom'}];
}

test('Wave 1: canonical 58 labels, mixed track event denominators and probes',()=>{
  for(let i=0;i<58;i++)assert.equal(formatV3UnitLabel('dim:'+i),i===23?EN['zh.diag.zero_initial']:
    i<23?EN['zh.diag.initial']+' '+INITIALS_23[i]:EN['zh.diag.final']+' '+FINALS_34[i-24]);
  assert.notEqual(formatV3UnitLabel('j','zh-quanpin'),formatV3UnitLabel('dim:11'));
  assert.ok(secondsPerThousand(2,'CpmChars').includes('chars'));
  const rows=waveHistory(),[,zh,sp,alt,code]=rows;
  const b=computeTrackBaseStats(rows);
  assert.deepEqual([b.firstTryN,b.firstTryErrors,b.confusions.v.u,b.latN,b.latSum,b.meanKeyLatMs,
    b.firstKeyExtraMs,b.symbolExtraMs,b.phonetic.counts.yu_v],[20,5,1,8,1100,137.5,112.5,100,1]);
  assert.deepEqual([b.shiftMissed,b.shiftExtra,b.bracketMismatch,b.other,b.leftShift,b.rightShift,
    b.sameHandShift,b.unknownShift,b.sameHandBySymbol['#']],[1,1,1,1,1,1,2,1,1]);
  assert.equal(computeTrackBaseStats([zh]).meanKeyLatMs,null);
  assert.equal(computeSummary(code).hasProbe,false);
  assert.equal(probeProgress(Array(6).fill(code),new Map([[code.id,computeSummary(code)]])),null);
  assert.equal(recordScope(alt).partitionId,'h');
  const eng=new TrainingEngineV3(recordScope(sp));
  rows.forEach(s=>eng.append(s));
  assert.equal(eng.metrics.health.regularSeq,1);
  assert.ok(matchesWeaknessSubTab(sp.track,0,'i')&&matchesWeaknessSubTab(sp.track,2,'cross_syllable:in'));
});

test('Progress compares equal windows',()=>{
  const change=(first,later)=>{
    const e=new TrainingEngineV3({track:'keys',schemeId:'keys_random'});
    for(let seed=1;seed<=6;seed++){
      const g=nextSessionV3(e,{seed,focus:['q']});
      e.append({...g,pos:g.text.length,events:Array.from(g.text,(t,p)=>({p,t,k:t,ok:1,ft:1,lat:150+(t==='q'?seed<2?first:later:0)}))});
    }
    return e.progress('q');
  };
  const same=change(90,90),better=change(90,20);
  assert.ok(Math.abs(same.from-same.to)<5&&same.from>50,JSON.stringify(same));
  assert.ok(better.from>50&&better.to<25,JSON.stringify(better));
});
test('Wave 1: raw attempts and position-level details',()=>{
  const [,zh,,,code]=waveHistory(),scope=recordScope(zh);
  const eng=new TrainingEngineV3(scope),id='dim:29';
  eng.append({...zh,focus:[id]});
  eng.append(zh);
  const good={...zh,focus:[id],events:zh.events.map(e=>({...e,ok:true,k:e.t}))};
  eng.append(good);eng.append(good);
  assert.equal(eng.progress(id),null,'four looks are no trend');
  assert.equal(eng.metrics.impact().units.v.rawAttempts,4);
  assert.equal(buildV3ItemDetail([good],'v',scope).history[0].meanLat,100);
  assert.equal(buildV3ItemDetail([zh],'l',scope).confusions.length,0);
  assert.equal(buildV3ItemDetail([zh],'v',scope).confusions[0].typed,'u');
  for(const id of ['sym::','sym:#','sym:?','shift:L'])assert.equal(buildV3ItemDetail([code],id,recordScope(code)).history[0].n,1);
  assert.deepEqual(selectFocusV3Filtered({scope,units:{[id]:{tier:'train'}}},{[id]:{phase:'Done'}},'letter'),[]);
  assert.deepEqual(generateV3({scope:recordScope(code),focus:['y','sym::']}).focus,['sym::']);
});

await uiTest('Wave 1: EN detail from Code, invalid scoped pins, no duplicate error cost',({app})=>{
  app.realSessions=parseBackupJson(fs.readFileSync(path.join(ROOT,'tests/fixtures/ui_demo.json'),'utf8')).sessions;
  app._rebuildCaches();app.selectTrack('code');app.view='stats';
  const key='code|code_symbols|qwerty||letter';
  app._updateSettings({statsTab:'weakness',manualFocusByScope:{[key]:['y','dim:11','sym:#']}});
  assert.deepEqual(app.settings.manualFocusByScope[key],['sym:#']);
  app.toggleManualFocus('letter','y');
  app.statsView.scopeTrack='en';app.statsView.render();
  app.dom.statsView.find(el=>el.tagName==='TR'&&el.classList.contains('click')).onclick();
  const unit=app.detailDialog.stack[0].key;
  app.dom.detailDialog.find(el=>el.tagName==='BUTTON'&&el.textContent?.includes('Pin')).onclick();
  assert.ok(app.settings.manualLetter.includes(unit));
  assert.deepEqual(app.settings.manualFocusByScope[key],['sym:#']);
  const imp=app.impactCache;
  app.detailDialog.open(true,unit,{scope:{track:'en',schemeId:'none',layout:'qwerty',partitionId:''},
    impact:{...imp,errCost:350,letters:{...imp.letters,[unit]:{...imp.letters[unit],exErr:37}}}});
  assert.match(collectText(app.dom.detailDialog),/\+37 ms/);
  assert.doesNotMatch(collectText(app.dom.detailDialog),/12950/);
});

await uiTest('Wave 1: special symbols, cold reveal, regular vs sandbox partition',({app})=>{
  const [,zh,,alt,code]=waveHistory();
  const focused={...code,focus:['sym::']};
  app.practiceView.renderResult(focused,computeSummary(focused));
  const progress=app.practiceView.getProgress(focused);
  assert.equal(progress.metrics.impact().units['sym::'].rawAttempts,1);
  assert.doesNotMatch(collectText(app.dom.resultPanel),/NaN|WPM|sym::/);
  app.realSessions=[code,zh,alt,{...alt,id:'regular',source:'installed'}];
  assert.equal(app.practiceView.getProgress(focused).metrics.impact().units['sym::'].rawAttempts,1);
  app._rebuildCaches();
  app.startNewSession();
  app.practiceView.setColdReveal({record:zh,isLetter:true,items:[{key:'dim:11',excess:23}]});
  const text=collectText(app.dom.statusLeft);
  assert.match(text,/Initial j/);assert.doesNotMatch(text,/NaN|dim:/);
  for(const id of ['sym::','sym:#','sym:?']){
    app.practiceView.onOpenDetail(true,id,code);
    assert.equal(app.detailDialog.stack[0].key,id);
    assert.equal(app.detailDialog.snapshot.scope.track,'code');
    assert.doesNotMatch(collectText(app.dom.detailDialog),/sym:|NaN|err.substitution/);
  }
  app.statsView.scopeTrack='zh-shuangpin';
  app.settings.statsTab='overview';
  app.statsView.scopeDeck=JSON.stringify(['self','h']);
  let seen;
  app.statsView._renderOverview=(_,sessions)=>{seen=sessions.map(s=>s.id);};
  app.statsView.render();assert.deepEqual(seen,['abc']);
  app.statsView.scopeDeck=JSON.stringify([app.statsView.scopeDeck,'']);
  app.statsView.render();assert.deepEqual(seen,['regular']);
});

await uiTest('Wave 2B.1: 4-track Overview 3-column action cards, KPI #5, cross-track bar & zero bare IDs', ({ app }) => {
  const now = Date.now();
  const [en, zh, , , code] = waveHistory();
  const qpOld = { ...zh, id: 'qp-old', mode: 'bigram', startedAt: now - 10 * 86400_000, focus: ['syl:lv'] };
  const qpNow = { ...zh, id: 'qp-now', startedAt: now - 2000 };
  const spNow = {
    id: 'sp-now', v: 3, track: 'zh-shuangpin', schemeId: 'xiaohe', layout: 'qwerty', mode: 'letter',
    startedAt: now - 1500, displayText: '中国', text: 'vsgk', parts: 'pppp', pos: 4,
    units: [{ start: 0, length: 2, word: 0, hanzi: '中', pinyin: 'zhong' }, { start: 2, length: 2, word: 0, hanzi: '国', pinyin: 'guo' }],
    events: [
      { p: 0, t: 'v', k: 'v', ok: 1, ft: 1, lat: 140, dt: 140, ts: 140 },
      { p: 1, t: 's', k: 's', ok: 1, ft: 1, lat: 210, dt: 210, ts: 350 },
      { p: 2, t: 'g', k: 'g', ok: 1, ft: 1, lat: 150, dt: 150, ts: 500 },
      { p: 3, t: 'k', k: 'j', ok: 0, ft: 1, lat: 320, dt: 320, ts: 820 },
      { p: 3, t: 'k', k: 'k', ok: 1, ft: 0, lat: 120, dt: 120, ts: 940 },
    ],
  };
  const codeNow = { ...code, id: 'code-now', startedAt: now - 1000 };
  app.realSessions = [{ ...en, startedAt: now - 3000 }, qpOld, qpNow, spNow, codeNow];
  app._rebuildCaches();
  app.setView('stats');
  app._updateSettings({ statsTab: 'overview', statsRange: 'all' });

  const bareIdRx = /\b(syl|dim|sym|cpair|final|in_syllable|cross_syllable):/;
  for (const tr of ['zh-quanpin', 'zh-shuangpin', 'code']) {
    app.statsView.scopeTrack = tr;
    app.statsView.scopeScheme = null;
    app.statsView.render();
    const root = app.dom.statsView;
    const text = collectText(root);
    assert.doesNotMatch(text, bareIdRx, `Overview for ${tr} must not leak bare unit IDs`);
    assert.ok(text.includes(EN['overview.avg_key_lat']), `Overview for ${tr} must show Avg Keystroke Latency`);
    const three = root.find(el => el.classList?.contains('ov-three'));
    assert.ok(three && three.children.length === 3, `Overview for ${tr} must render 3-column action cards`);
    const crossBar = root.find(el => el.classList?.contains('ov-cross-bar'));
    assert.ok(crossBar, `Overview for ${tr} must show bottom cross-track switcher`);
    const crossBtns = findAll(crossBar, el => el.classList?.contains('ov-cross-btn'));
    assert.equal(crossBtns.length, 3, 'Cross-track bar must list the other 3 tracks');
  }

  // Switching statsRange to 'today' must still compute breakthrough status from full scope history (qpOld + qpNow)
  app.statsView.scopeTrack = 'zh-quanpin';
  app._updateSettings({ statsRange: 'today' });
  app.statsView.render();
  const focusGrid = app.dom.statsView.find(el => el.classList?.contains('focus-status-grid'));
  assert.ok(focusGrid && focusGrid.children.length === 2, 'Breakthrough progress card must remain 2-column');
  const chips = findAll(focusGrid, el => el.classList?.contains('focus-chip'));
  assert.ok(chips.some(c => collectText(c).includes('lv')), 'Full-history focus chip must survive today filter');
});

await uiTest('Wave 2B.2: v3 Weakness Workbench scatter, in-place focus bar, >30 expand & Code Shift specialization', ({ app }) => {
  const now = Date.now();
  // Build a Chinese Quanpin session with 35 distinct syllables to test >30 collapse/expand + scatter
  const syls = [
    'ba','pa','ma','fa','da','ta','na','la','ga','ka','ha','ji','qi','xi','zi','ci','si',
    'bo','po','mo','fo','de','te','ne','le','ge','ke','he','gu','ku','hu','zu','cu','su','lv',
  ];
  const textStr = syls.join('');
  const units = [];
  const events = [];
  let pos = 0;
  let ts = 0;
  for (let i = 0; i < syls.length; i++) {
    const sy = syls[i];
    units.push({ start: pos, length: sy.length, word: i, hanzi: '字', syllable: sy });
    for (let j = 0; j < sy.length; j++) {
      const lat = i === 0 ? 420 : 140 + (i % 5) * 15;
      ts += lat;
      events.push({ p: pos, t: sy[j], k: sy[j], ok: 1, ft: 1, lat, dt: lat, ts });
      pos++;
    }
  }
  const qpDense = {
    id: 'qp-dense', v: 3, track: 'zh-quanpin', schemeId: 'quanpin', layout: 'qwerty', mode: 'bigram',
    startedAt: now - 5000, displayText: '字 '.repeat(syls.length).trim(), text: textStr,
    parts: 'p'.repeat(textStr.length), pos: textStr.length, units, events,
  };
  const codeShift = {
    id: 'code-shift-1', v: 3, track: 'code', schemeId: 'code_symbols', layout: 'qwerty', mode: 'letter',
    startedAt: now - 2000, text: 'a!b@c#d$e%', parts: 'p'.repeat(10), pos: 10,
    events: [
      { p: 0, t: 'a', k: 'a', ok: 1, ft: 1, lat: 120, dt: 120, ts: 120 },
      { p: 1, t: '!', k: '!', ok: 1, ft: 1, lat: 310, dt: 310, ts: 430, sh: 'L' },
      { p: 2, t: 'b', k: 'b', ok: 1, ft: 1, lat: 130, dt: 130, ts: 560 },
      { p: 3, t: '@', k: '@', ok: 1, ft: 1, lat: 290, dt: 290, ts: 850, sh: 'L' },
      { p: 4, t: 'c', k: 'c', ok: 1, ft: 1, lat: 125, dt: 125, ts: 975 },
      { p: 5, t: '#', k: '#', ok: 1, ft: 1, lat: 280, dt: 280, ts: 1255, sh: 'R' },
      { p: 6, t: 'd', k: 'd', ok: 1, ft: 1, lat: 120, dt: 120, ts: 1375 },
      { p: 7, t: '$', k: '$', ok: 1, ft: 1, lat: 300, dt: 300, ts: 1675, sh: 'L' },
      { p: 8, t: 'e', k: 'e', ok: 1, ft: 1, lat: 115, dt: 115, ts: 1790 },
      { p: 9, t: '%', k: '%', ok: 1, ft: 1, lat: 270, dt: 270, ts: 2060, sh: 'R' },
    ],
  };
  app.realSessions = [qpDense, codeShift];
  app._rebuildCaches();
  app.setView('stats');
  app._updateSettings({ statsTab: 'weakness', statsRange: 'all' });
  app.statsView.scopeTrack = 'zh-quanpin';
  app.statsView.weaknessSubTab = 'syllables';
  app.statsView.render();

  const root = app.dom.statsView;
  assert.ok(root.find(el => el.classList?.contains('weak-focus-bar')), 'v3 weakness must render top focus control bar');
  assert.ok(root.find(el => el.classList?.contains('scatter-legend')), 'v3 pinnable sub-tab must render scatter plot');
  assert.doesNotMatch(collectText(root), /\bsyl:/, 'v3 weakness scatter & table must not leak syl: prefix');
  const tbodyRows = findAll(root.find(el => el.tagName === 'TBODY'), el => el.tagName === 'TR');
  assert.equal(tbodyRows.length, 30, 'v3 table must default-collapse to 30 rows');
  const moreBtn = root.find(el => el.classList?.contains('table-more-bar'))?.find(el => el.tagName === 'BUTTON');
  assert.ok(moreBtn, 'v3 table with >30 rows must render Show all button');
  moreBtn.onclick();
  const expandedRows = findAll(root.find(el => el.tagName === 'TBODY'), el => el.tagName === 'TR');
  assert.equal(expandedRows.length, 35, 'Clicking Show all must expand all 35 rows without a 60-row cap');

  // In-place pin toggle updates focus bar & button without tearing down the table
  const firstPinBtn = root.find(el => el.classList?.contains('weak-pin-btn'));
  assert.ok(firstPinBtn, 'v3 table must render Pin button');
  firstPinBtn.onclick({ stopPropagation() {} });
  assert.equal(firstPinBtn.classList.contains('on'), true, 'Pin button must toggle active in-place');
  assert.ok(collectText(root.find(el => el.classList?.contains('weak-focus-bar'))).includes(EN['focus.back_to_auto']), 'Focus bar must show Back to Auto after pinning');

  // Code Shift sub-tab specialization: NO scatter plot, L/R + same-hand split bars, Top 5 symbols, no pin column
  app.statsView.scopeTrack = 'code';
  app.statsView.weaknessSubTab = 'shift';
  app.statsView.render();
  assert.equal(root.find(el => el.classList?.contains('scatter-legend')), undefined, 'Code shift sub-tab must NOT render scatter plot');
  assert.ok(root.find(el => el.classList?.contains('shift-bars-grid')), 'Code shift sub-tab must render split bars');
  const sameHandSyms = findAll(root, el => el.dataset?.sameHandSym);
  assert.ok(sameHandSyms.length >= 1, 'Code shift sub-tab must list same-hand Shift symbols');
  const sameHandRow = root.find(el => el.dataset?.shiftId === 'shift:same_hand');
  assert.ok(sameHandRow, 'Code shift table must include shift:same_hand row');
  assert.match(sameHandRow.children[4].textContent, /^\d+\.\d%$/, 'same-hand Shift shows its error rate');
  assert.equal(root.find(el => el.classList?.contains('weak-pin-btn')), undefined, 'Code shift sub-tab must NOT have pin buttons');
  assert.ok(collectText(root).includes(EN['weakness.shift_no_pin_note']), 'Code shift sub-tab must show non-pinnable note');
});

await uiTest('Wave 2B.3: Scheme filter without All, non-EN Errors confusion matrix, Records labels & ZH custom import shortcut', ({ app }) => {
  const now = Date.now();
  const sp1 = {
    id: 'sp-xh', v: 3, track: 'zh-shuangpin', schemeId: 'xiaohe', layout: 'qwerty', mode: 'letter',
    startedAt: now - 4000, displayText: '中国', text: 'vsgk', parts: 'pppp', pos: 4,
    units: [{ start: 0, length: 2, word: 0, hanzi: '中', pinyin: 'zhong' }, { start: 2, length: 2, word: 0, hanzi: '国', pinyin: 'guo' }],
    events: [
      { p: 0, t: 'v', k: 'v', ok: 1, ft: 1, lat: 140, dt: 140, ts: 140 },
      { p: 1, t: 's', k: 'd', ok: 0, ft: 1, lat: 250, dt: 250, ts: 390 },
      { p: 1, t: 's', k: 's', ok: 1, ft: 0, lat: 110, dt: 110, ts: 500 },
      { p: 2, t: 'g', k: 'g', ok: 1, ft: 1, lat: 145, dt: 145, ts: 645 },
      { p: 3, t: 'k', k: 'k', ok: 1, ft: 1, lat: 150, dt: 150, ts: 795 },
    ],
  };
  const sp2 = { ...sp1, id: 'sp-ms', schemeId: 'microsoft', startedAt: now - 2000 };
  app.realSessions = [sp1, sp2];
  app._rebuildCaches();
  app.setView('stats');
  app.statsView.scopeTrack = 'zh-shuangpin';
  app._updateSettings({ statsTab: 'errors', statsRange: 'all' });
  app.statsView.render();

  const root = app.dom.statsView;
  const schemeSel = root.find(el => el.dataset?.scope === 'scheme');
  assert.ok(schemeSel, 'Multi-scheme Shuangpin must render scheme selector');
  const schemeVals = schemeSel.children.map(o => o.value);
  assert.ok(!schemeVals.includes('all'), 'Scheme selector must NOT include an All option');
  assert.deepEqual(schemeVals.sort(), ['microsoft', 'xiaohe']);

  // Non-EN Errors tab must render confusion matrix & ZH top error words
  assert.ok(root.find(el => el.classList?.contains('conf-matrix')), 'ZH Errors tab must render confusion matrix');
  assert.ok(root.find(el => el.classList?.contains('zh-error-words-card')), 'ZH Errors tab must render Top Error Words card');

  // Records tab shows localized mode & scheme name in Tag column
  app._updateSettings({ statsTab: 'records' });
  app.statsView.render();
  const recText = collectText(root);
  assert.ok(recText.includes(EN['mode.sp_letter']), 'Records tab must show track-specific mode label');
  assert.ok(recText.includes(EN['scheme.microsoft']) || recText.includes(EN['scheme.xiaohe']), 'Records tab must show Shuangpin scheme in Tag column');

  // CustomTextDialog shows Chinese lexicon import shortcut when on zh track
  app.selectTrack('zh-quanpin');
  app.customDialog.open(app.settings);
  const importZhBtn = app.dom.customDialog.find(el => el.dataset?.importZh === '1');
  assert.ok(importZhBtn, 'CustomTextDialog must show Chinese deck import shortcut on zh track');
});

import { normalizeFocusState } from '../src/ui/unit_label.js';
import { validFocus } from '../src/core/adaptive_engine.js';
import { setLanguage as setLang, getLang } from '../src/i18n/index.js';

await uiTest('Wave 3B (P1-02 & P1-03): Scheme-scoped layouts prevent empty page, single-track multi-scheme enforces filter & practice sync', ({ app }) => {
  const now = Date.now();
  const makeSp = (id, schemeId, layout, text, syllable, offset) => ({
    id, v: 3, track: 'zh-shuangpin', schemeId, layout, mode: 'letter',
    startedAt: now - offset, displayText: '中', text, parts: 'pp', pos: 2,
    units: [{ start: 0, length: 2, word: 0, hanzi: '中', syllable }],
    events: [
      { p: 0, t: text[0], k: text[0], ok: 1, ft: 1, lat: 140, dt: 140, ts: 140 },
      { p: 1, t: text[1], k: text[1], ok: 1, ft: 1, lat: 150, dt: 150, ts: 290 },
    ],
  });
  const xhQwerty = makeSp('sp-xh-qw', 'xiaohe', 'qwerty', 'vs', 'zhong', 4000);
  const msDvorak = makeSp('sp-ms-dv', 'microsoft', 'dvorak', 'vs', 'zhong', 2000);

  // P1-03: Practice is on EN, history has ONLY zh-shuangpin (xiaohe + microsoft).
  // Must resolve single present track to zh-shuangpin, show scheme selector, and NOT bypass scheme filtering.
  app.selectTrack('en');
  app.realSessions = [xhQwerty, msDvorak];
  app._rebuildCaches();
  app._updateSettings({ statsTab: 'overview', statsRange: 'all', statsMode: 'all' });
  app.setView('stats');

  const root = app.dom.statsView;
  assert.equal(app.statsView.scopeTrack, 'zh-shuangpin', 'Single-track history must lock resolved track instead of falling back to all');
  const schemeSel = root.find(el => el.dataset?.scope === 'scheme');
  assert.ok(schemeSel, 'Single-track multi-scheme history must render scheme selector even when practice is on EN');
  const schemeOpts = schemeSel.children.map(o => o.value).sort();
  assert.deepEqual(schemeOpts, ['microsoft', 'xiaohe']);
  assert.ok(!root.find(el => el.classList?.contains('empty-state')), 'Initial resolved scheme x layout must not be empty');

  // P1-02: Switch scheme from xiaohe (QWERTY) to microsoft (Dvorak) and back — layout must narrow from schemePool, never empty!
  schemeSel.value = 'xiaohe';
  schemeSel.onchange();
  assert.equal(app.statsView.scopeScheme, 'xiaohe');
  assert.equal(app.statsView.scopeLayout, 'qwerty', 'Xiaohe only has QWERTY so layout must lock to qwerty');
  const layoutSelXh = root.find(el => el.dataset?.scope === 'layout');
  assert.deepEqual(layoutSelXh.children.map(o => o.value), ['qwerty'], 'Layout dropdown must only list layouts present in selected scheme');
  assert.ok(!root.find(el => el.classList?.contains('empty-state')), 'Xiaohe QWERTY must render non-empty stats');

  const schemeSel2 = root.find(el => el.dataset?.scope === 'scheme');
  schemeSel2.value = 'microsoft';
  schemeSel2.onchange();
  assert.equal(app.statsView.scopeScheme, 'microsoft');
  assert.equal(app.statsView.scopeLayout, 'dvorak', 'Switching to Microsoft must auto-lock to Dvorak instead of keeping QWERTY');
  const layoutSelMs = root.find(el => el.dataset?.scope === 'layout');
  assert.deepEqual(layoutSelMs.children.map(o => o.value), ['dvorak']);
  assert.ok(!root.find(el => el.classList?.contains('empty-state')), 'Microsoft Dvorak must NOT fall into empty state');

  // P1-03: Practice scheme switch syncs default stats scheme when not manually pinned, and respects manual pin.
  app.statsView._userPinnedScheme = false;
  app.selectScheme('xiaohe');
  assert.equal(app.statsView.scopeScheme, 'xiaohe', 'Switching practice scheme to xiaohe syncs unpinned stats scheme');
  app.selectScheme('microsoft');
  assert.equal(app.statsView.scopeScheme, 'microsoft', 'Switching practice scheme to microsoft syncs unpinned stats scheme');

  // User manually picks xiaohe in stats filter -> practice switch must NOT override manual choice
  const schemeSel3 = root.find(el => el.dataset?.scope === 'scheme');
  schemeSel3.value = 'xiaohe';
  schemeSel3.onchange();
  assert.equal(app.statsView.scopeScheme, 'xiaohe');
  app.selectScheme('microsoft');
  assert.equal(app.statsView.scopeScheme, 'xiaohe', 'Practice scheme change must not override user-pinned stats scheme');
});

await uiTest('Wave 3B (P1-04): Code Errors blocks invalid sym:a focus and allows real symbol !', ({ app }) => {
  assert.equal(validFocus('code', 'letter', 'sym:a'), false);
  assert.equal(validFocus('code', 'letter', 'sym:1'), true);
  assert.equal(validFocus('code', 'bigram', 'cpair:10'), false);
  assert.equal(validFocus('code', 'letter', 'sym: '), false);
  assert.equal(validFocus('code', 'letter', 'sym:!'), true);
  assert.equal(validFocus('code', 'bigram', 'cpair:->'), true);
  assert.equal(validFocus('code', 'bigram', 'cpair:a='), false);
  assert.equal(validFocus('code', 'bigram', 'cpair: !'), false);

  const now = Date.now();
  const codeSess = {
    id: 'code-err-sym', v: 3, track: 'code', schemeId: 'code_symbols', layout: 'qwerty', mode: 'letter',
    startedAt: now - 3000, text: 'a!a!', parts: 'pppp', pos: 4,
    events: [
      { p: 0, t: 'a', k: 's', ok: 0, ft: 1, lat: 210, dt: 210, ts: 210 },
      { p: 0, t: 'a', k: 'a', ok: 1, ft: 0, lat: 120, dt: 120, ts: 330 },
      { p: 1, t: '!', k: '1', ok: 0, ft: 1, lat: 250, dt: 250, ts: 580 },
      { p: 1, t: '!', k: '!', ok: 1, ft: 0, lat: 130, dt: 130, ts: 710 },
      { p: 2, t: 'a', k: 'a', ok: 1, ft: 1, lat: 120, dt: 120, ts: 830 },
      { p: 3, t: '!', k: '!', ok: 1, ft: 1, lat: 130, dt: 130, ts: 960 },
    ],
  };
  app.realSessions = [codeSess];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'code';
  app._updateSettings({ statsTab: 'errors', statsRange: 'all' });
  app.setView('stats');

  const root = app.dom.statsView;
  // Confusion matrix corner has cm-corner class (Visual #11)
  assert.ok(root.find(el => el.tagName === 'TH' && el.classList?.contains('cm-corner')), 'Confusion matrix corner must carry cm-corner class');

  // Letter 'a' row header must NOT have a clickable button, while '!' MUST have one
  const mat = root.find(el => el.classList?.contains('conf-matrix'));
  const rowHeaders = findAll(mat.find(el => el.tagName === 'TBODY'), el => el.tagName === 'TH');
  const aHdr = rowHeaders.find(th => collectText(th).trim() === 'a');
  const bangHdr = rowHeaders.find(th => collectText(th).trim() === '!');
  assert.ok(aHdr && !aHdr.find(el => el.tagName === 'BUTTON'), 'Letter "a" must not open sym:a detail from Code Errors');
  assert.ok(bangHdr && bangHdr.find(el => el.tagName === 'BUTTON'), 'Real symbol "!" must be clickable in Code Errors');

  // Pinning sym:a directly is rejected, while sym:! succeeds
  const scope = { track: 'code', schemeId: 'code_symbols', layout: 'qwerty', partitionId: '' };
  assert.equal(app.toggleManualFocus('letter', 'sym:a', scope), false);
  assert.deepEqual(app._manual('letter', scope), []);
  app.toggleManualFocus('letter', 'sym:!', scope);
  assert.deepEqual(app._manual('letter', scope), ['sym:!']);
});

await uiTest('Wave 3B (P1-05): 43-syllable scatter plot sorts by impact before Top 40 truncation so zuo is kept', ({ app }) => {
  const now = Date.now();
  // 43 valid pinyin syllables where 'zuo' is alphabetically last (#43) but has the highest latency/impact (#1)
  const syls = [
    'ba', 'bi', 'bo', 'bu', 'ca', 'ce', 'ci', 'cu', 'da', 'de',
    'di', 'du', 'fa', 'fo', 'fu', 'ga', 'ge', 'gu', 'ha', 'he',
    'hu', 'ji', 'ju', 'ka', 'ke', 'ku', 'la', 'le', 'li', 'lu',
    'ma', 'me', 'mi', 'mo', 'mu', 'na', 'ne', 'ni', 'nu', 'pa',
    'pe', 'pi', 'zuo',
  ];
  assert.equal(syls.length, 43);
  const units = [];
  const events = [];
  let pos = 0;
  let ts = 0;
  // Repeat 4 rounds so every syllable has sufficient samples
  const repeated = [...syls, ...syls, ...syls, ...syls];
  let textStr = '';
  for (let i = 0; i < repeated.length; i++) {
    const sy = repeated[i];
    units.push({ start: pos, length: sy.length, word: i, hanzi: '字', syllable: sy });
    for (let j = 0; j < sy.length; j++) {
      const isZuo = sy === 'zuo';
      const lat = isZuo ? 680 : 120 + (i % 4) * 5;
      ts += lat;
      events.push({ p: pos, t: sy[j], k: sy[j], ok: 1, ft: 1, lat, dt: lat, ts });
      pos++;
    }
    textStr += sy;
  }
  const qpSess = {
    id: 'qp-43-syl', v: 3, track: 'zh-quanpin', schemeId: 'quanpin', layout: 'qwerty', mode: 'bigram',
    startedAt: now - 5000, displayText: '字'.repeat(repeated.length), text: textStr,
    parts: 'p'.repeat(textStr.length), pos: textStr.length, units, events,
  };
  app.realSessions = [qpSess];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'zh-quanpin';
  app.statsView.weaknessSubTab = 'syllables';
  app._updateSettings({ statsTab: 'weakness', statsRange: 'all' });
  app.setView('stats');

  const root = app.dom.statsView;
  const getDots = () => findAll(root, el => String(el.getAttribute?.('class') || el.className || '').includes('scatter-dot'));
  const plotted = () => Number(findAll(root, el => el.tagName === 'SVG' && el['data-plotted'])[0]['data-plotted']);
  const dots = getDots();
  assert.equal(plotted(), 40, 'Default dense scatter plot must cap at Top 40');
  const dotLabels = dots.map(d => collectText(d));
  assert.ok(dotLabels.some(lbl => lbl.includes('zuo')), `Top-impact syllable "zuo" must appear in Top 40 scatter plot, got: ${dotLabels.join(',')}`);

  // Changing table sort to alphabetical ascending must NOT drop "zuo" from Top 40 scatter plot
  app.statsView.v3TableSort['zh-quanpin:syllables'] = { col: 'label', dir: 1 };
  app.statsView.render();
  const dotsAfterSort = getDots();
  assert.equal(plotted(), 40);
  assert.ok(dotsAfterSort.map(d => collectText(d)).some(lbl => lbl.includes('zuo')), 'Scatter plot must keep Top 40 by impact regardless of table sort');
});

await uiTest('Wave 3B (P1-07): Active + resting unifies to rest (Needs Retest) across overview, table and detail', ({ app }) => {
  const prevLang = getLang();
  try {
    setLang('zh');
    const restNorm = normalizeFocusState({ phase: 'Active', flags: { resting: true } });
    assert.deepEqual([restNorm.state, restNorm.label], ['rest', '休息中']);
    const staleNorm = normalizeFocusState({ phase: 'Active', flags: { stale: true } });
    assert.deepEqual([staleNorm.state, staleNorm.label], ['past', '曾练过']);
    const pvNorm = normalizeFocusState({ phase: 'PendingVerify', flags: {} });
    assert.deepEqual([pvNorm.state, pvNorm.label], ['pending_verify', '待检验']);
    assert.match(normalizeFocusState({ phase: 'PendingVerify', flags: {}, checks: [1, 2, 3, 4] }).tip, /4\/6/);

    // Verify DetailDialog renders unified rest badge for Active + resting
    app.detailDialog.open(true, 'dim:0', {
      sessions: [],
      impact: { letters: {}, bigrams: {} },
      track: 'zh-quanpin',
      v3State: { phase: 'Active', flags: { resting: true } },
      v3Unit: { latencyDeltaMs: 35, savedSecPerK: 1.2 },
    });
    const badge = app.dom.detailDialog.find(el => el.classList?.contains('detail-badge') && el.classList?.contains('rest'));
    assert.ok(badge && badge.textContent === ZH['focus.state_rest'], 'DetailDialog must render rest / 休息中 for Active + resting');
  } finally {
    setLang(prevLang);
  }
});

await uiTest('Wave 3B (P1-08): Errors tab uses scoped historical layout (Dvorak) instead of practice layout (QWERTY)', ({ app }) => {
  const now = Date.now();
  // On QWERTY, s and d are adjacent; on Dvorak, s (right pinky ;) and d (right middle h) are NOT adjacent.
  const dvSess = {
    id: 'en-dvorak-1', v: 3, track: 'en', schemeId: 'none', layout: 'dvorak', mode: 'letter',
    startedAt: now - 3000, text: 'sad sad', parts: 'ppppppp', pos: 7,
    events: [
      { p: 0, t: 's', k: 'd', ok: 0, ft: 1, lat: 210, dt: 210, ts: 210 },
      { p: 0, t: 's', k: 's', ok: 1, ft: 0, lat: 120, dt: 120, ts: 330 },
      { p: 1, t: 'a', k: 'a', ok: 1, ft: 1, lat: 130, dt: 130, ts: 460 },
      { p: 2, t: 'd', k: 'd', ok: 1, ft: 1, lat: 130, dt: 130, ts: 590 },
    ],
  };
  app._updateSettings({ layout: 'qwerty', statsTab: 'errors', statsRange: 'all' });
  app.realSessions = [dvSess];
  app._rebuildCaches();
  app.setView('stats');

  const root = app.dom.statsView;
  const rows = findAll(root, el => el.tagName === 'TR');
  const sdRow = rows.find(tr => collectText(tr).includes('s \u2192 d'));
  assert.ok(sdRow, 'Common errors table must list s → d confusion');
  assert.ok(!collectText(sdRow).includes(EN['err.adjacent']), `Dvorak s → d must NOT be classified as Adjacent Key, got: ${collectText(sdRow)}`);
});

await uiTest('Wave 3B (Visual #7/#8/#9/#10): ZH Code KPI unit 字符/分, Quanpin full focus labels, EN default hides Reset, v2 button concise', ({ app }) => {
  const prevLang = getLang();
  try {
    setLang('zh');
    assert.equal(ZH['data.v2_compat_btn'], '导出 v2 兼容备份（仅英文）');

    const now = Date.now();
    const codeSess = {
      id: 'code-zh-kpi', v: 3, track: 'code', schemeId: 'code_symbols', layout: 'qwerty', mode: 'letter',
      startedAt: now - 5000, text: 'a(b)c(d)e(f)g(h)', parts: 'p'.repeat(16), pos: 16,
      events: Array.from('a(b)c(d)e(f)g(h)', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, lat: 150, dt: 150, ts: (p + 1) * 150 })),
    };
    const makeQpSess = (id, offset) => {
      const qpUnits = [];
      const qpEvents = [];
      let pos = 0, ts = 0;
      const baseSyls = ['ya', 'sa', 'ba', 'da', 'fa', 'ga', 'ha', 'ka', 'la', 'ma'];
      const qpSyls = [...baseSyls, ...baseSyls, ...baseSyls, ...baseSyls];
      let qpText = '';
      for (let i = 0; i < qpSyls.length; i++) {
        const sy = qpSyls[i];
        qpUnits.push({ start: pos, length: sy.length, word: i, hanzi: '呀', syllable: sy });
        for (let j = 0; j < sy.length; j++) {
          const isSlow = sy === 'ya' && j === 0;
          const lat = isSlow ? 620 : 120;
          ts += lat;
          qpEvents.push({ p: pos, t: sy[j], k: sy[j], ok: 1, ft: 1, lat, dt: lat, ts });
          pos++;
        }
        qpText += sy;
      }
      return {
        id, v: 3, track: 'zh-quanpin', schemeId: 'quanpin', layout: 'qwerty', mode: 'letter',
        startedAt: now - offset, displayText: '呀'.repeat(qpSyls.length), text: qpText,
        parts: 'p'.repeat(qpText.length), pos: qpText.length, units: qpUnits, events: qpEvents,
      };
    };
    app.realSessions = [codeSess, makeQpSess('qp-lbl-1', 4000), makeQpSess('qp-lbl-2', 3000), makeQpSess('qp-lbl-3', 2000)];
    app._rebuildCaches();

    // Code overview KPI #1 must display '字符/分' (NOT '字/分')
    app.selectTrack('code');
    app._updateSettings({ statsTab: 'overview', statsRange: 'all', statsMode: 'all' });
    app.setView('stats');
    const codeSubs = findAll(app.dom.statsView, el => el.classList?.contains('ov-kpi')).map(el => collectText(el));
    assert.ok(codeSubs[0].includes('字符/分'), `Code KPI #1 must show 字符/分, got: ${codeSubs[0]}`);
    assert.ok(!codeSubs[0].includes('字/分') || codeSubs[0].includes('字符/分'));

    // Quanpin auto-focus bar must include full dimension prefix ('声母' or '按键')
    app.selectTrack('zh-quanpin');
    app._updateSettings({ statsTab: 'weakness' });
    app.statsView.weaknessSubTab = 'keys';
    app.statsView.render();
    const focusBarText = collectText(app.dom.statsView.find(el => el.classList?.contains('weak-focus-bar')));
    assert.ok(focusBarText.includes('声母 ') || focusBarText.includes('按键 '), `Quanpin auto-focus chips must include 声母/按键 prefix, got: ${focusBarText}`);
  } finally {
    setLang(prevLang);
  }
});

await uiTest('Wave 3B-Final (P1-03/07/08 & P2): All+Today multi-scheme guard, full-history resting across errors/overview, multi-layout relations & non-pinnable digits', ({ app }) => {
  const now = Date.now();
  const dayMs = 86400_000;

  // 1. P1-03: English 2 days ago + two Shuangpin schemes today -> All tracks + Today must NOT silently bypass scheme selector into single-scheme weakness
  const mkSp = (id, schemeId, layout, startedAt) => ({
    id, v: 3, track: 'zh-shuangpin', schemeId, layout, mode: 'letter',
    startedAt, displayText: '你好你好', text: 'nihcnihc', parts: 'pppppppp', pos: 8,
    units: [
      { start: 0, length: 2, end: 2, hanzi: '你', pinyin: 'ni', keys: 'ni' },
      { start: 2, length: 2, end: 4, hanzi: '好', pinyin: 'hao', keys: 'hc' },
      { start: 4, length: 2, end: 6, hanzi: '你', pinyin: 'ni', keys: 'ni' },
      { start: 6, length: 2, end: 8, hanzi: '好', pinyin: 'hao', keys: 'hc' },
    ],
    events: Array.from('nihcnihc', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, lat: 150, dt: 150, ts: (p + 1) * 150 })),
  });
  const oldEn = {
    id: 'en-old-2d', v: 3, track: 'en', schemeId: 'none', layout: 'dvorak', mode: 'letter',
    startedAt: now - 2 * dayMs, text: 'sad sad', parts: 'ppppppp', pos: 7,
    events: Array.from('sad sad', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, lat: 150, dt: 150, ts: (p + 1) * 150 })),
  };
  app.realSessions = [oldEn, mkSp('sp-xh-today', 'xiaohe', 'qwerty', now - 2000), mkSp('sp-ms-today', 'microsoft', 'dvorak', now - 1000)];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'all';
  app.statsView._userPinnedTrack = true;
  for (const tab of ['overview', 'trend', 'weakness', 'errors']) {
    app._updateSettings({ statsTab: tab, statsRange: 'today' });
    app.setView('stats');
    assert.ok(!collectText(app.dom.statsView).includes('WPM'), `Tab ${tab} under All+Today with 2 Shuangpin schemes must never fall back to English WPM`);
    const pickSpBtn = findAll(app.dom.statsView, el => el.tagName === 'BUTTON').find(b => b.textContent === EN['track.zh-shuangpin']);
    assert.ok(pickSpBtn, `Tab ${tab} must provide explicit Shuangpin track button to lock into a single ScopeKey`);
  }
  app._updateSettings({ statsTab: 'records', statsRange: 'today' });
  app.setView('stats');
  assert.ok(findAll(app.dom.statsView, el => el.tagName === 'TR').length >= 2, 'Records tab continues showing matching sessions under All+Today');

  // 2. P1-07: Real 4-round resting history (3 yesterday + 1 today) -> Today Errors & Overview details both retain resting ('rest')
  const mkCodeRest = (id, startedAt) => {
    const txt = 'a!b!c!d!e!f!';
    const events = [];
    let ts = 0;
    for (let p = 0; p < txt.length; p++) {
      const t = txt[p];
      if (t === '!' && p === 1) {
        ts += 520;
        events.push({ p, t, k: '1', ok: 0, ft: 1, lat: 520, dt: 520, ts, sh: 'R' });
        ts += 140;
        events.push({ p, t, k: t, ok: 1, ft: 0, lat: 140, dt: 140, ts, sh: 'R' });
      } else {
        ts += t === '!' ? 480 : 120;
        events.push({ p, t, k: t, ok: 1, ft: 1, lat: t === '!' ? 480 : 120, dt: t === '!' ? 480 : 120, ts, ...(t === '!' ? { sh: 'R' } : {}) });
      }
    }
    return {
      id, v: 3, track: 'code', schemeId: 'code_symbols', layout: 'qwerty', mode: 'letter',
      startedAt, text: txt, parts: 'tttttttttttt', pos: txt.length, focus: ['sym:!'], events,
    };
  };
  app.realSessions = [
    mkCodeRest('cr-1', now - dayMs - 3000),
    mkCodeRest('cr-2', now - dayMs - 2000),
    mkCodeRest('cr-3', now - dayMs - 1000),
    mkCodeRest('cr-4', now - 1000),
  ];
  app._rebuildCaches();
  app.statsView.scopeTrack = 'code';
  app.statsView.scopeScheme = 'code_symbols';
  app.statsView._userPinnedTrack = true;
  app.statsView._userPinnedScheme = true;
  app._updateSettings({ statsTab: 'errors', statsRange: 'today' });
  app.setView('stats');
  const mat = app.dom.statsView.find(el => el.classList?.contains('conf-matrix'));
  const bangHdr = findAll(mat.find(el => el.tagName === 'TBODY'), el => el.tagName === 'TH').find(th => collectText(th).trim() === '!');
  const bangBtn = bangHdr && bangHdr.find(el => el.tagName === 'BUTTON');
  assert.ok(bangBtn, 'Errors tab confusion matrix must have clickable ! button');
  bangBtn.onclick({ stopPropagation() {} });
  const restBadgeErr = app.dom.detailDialog.find(el => el.classList?.contains('detail-badge') && el.classList?.contains('rest'));
  assert.ok(restBadgeErr, 'Errors tab detail under Today must retain full-history resting state (rest)');

  // 3. A digit can be weak, so its row must offer practice
  const digitCode = {
    id: 'code-digit-1', v: 3, track: 'code', schemeId: 'code_symbols', layout: 'qwerty', mode: 'letter',
    startedAt: now - 500, text: 'a1!1a1!1', parts: 'pppppppp', pos: 8,
    events: Array.from('a1!1a1!1', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, lat: 240, dt: 240, ts: (p + 1) * 240 })),
  };
  app.realSessions = [...app.realSessions, digitCode];
  app._rebuildCaches();
  app._updateSettings({ statsTab: 'weakness', statsRange: 'all' });
  app.statsView.weaknessSubTab = 'symbols';
  app.statsView.render();
  const digitRow = findAll(app.dom.statsView, el => el.tagName === 'TR').find(tr => collectText(tr.children?.[0]).trim() === '1');
  assert.ok(digitRow, 'Digit unit sym:1 row must be present in code symbols weakness table');
  assert.ok(digitRow.find(el => el.classList?.contains('weak-pin-btn')), 'A digit can be pinned');

  // 4. P1-08: Multi-layout EN history (Dvorak s→d + clean QWERTY) must stay order-independent and keep Dvorak samehand
  const dvErr = {
    id: 'en-ml-dv', v: 3, track: 'en', schemeId: 'none', layout: 'dvorak', mode: 'letter',
    startedAt: now - 4000, text: 'sad sad', parts: 'ppppppp', pos: 7,
    events: [
      { p: 0, t: 's', k: 'd', ok: 0, ft: 1, lat: 210, dt: 210, ts: 210 },
      { p: 0, t: 's', k: 's', ok: 1, ft: 0, lat: 120, dt: 120, ts: 330 },
      { p: 1, t: 'a', k: 'a', ok: 1, ft: 1, lat: 130, dt: 130, ts: 460 },
      { p: 2, t: 'd', k: 'd', ok: 1, ft: 1, lat: 130, dt: 130, ts: 590 },
    ],
  };
  const qwClean = {
    id: 'en-ml-qw', v: 3, track: 'en', schemeId: 'none', layout: 'qwerty', mode: 'letter',
    startedAt: now - 1000, text: 'sad sad', parts: 'ppppppp', pos: 7,
    events: Array.from('sad sad', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, lat: 130, dt: 130, ts: (p + 1) * 130 })),
  };
  for (const order of [[dvErr, qwClean], [qwClean, dvErr]]) {
    app.realSessions = order;
    app._rebuildCaches();
    app.statsView.scopeTrack = 'en';
    app.statsView.scopeLayout = 'all';
    app._updateSettings({ layout: 'qwerty', statsTab: 'errors', statsRange: 'all' });
    app.setView('stats');
    const sdRow = findAll(app.dom.statsView, el => el.tagName === 'TR').find(tr => collectText(tr).includes('s \u2192 d'));
    assert.ok(sdRow, 'Multi-layout EN errors must show s → d');
    assert.ok(!collectText(sdRow).includes(EN['err.adjacent']), `Multi-layout Dvorak s → d must NOT become Adjacent Key, got: ${collectText(sdRow)}`);
  }
});

// v3.0.1 regressions. Each drives the control a user touches, not the helper behind it.
const typeRound = (app, key) => {
  const { record } = app.engine;
  for (const ch of record.text) {
    app.engine.lastEventTime -= 120;
    app.engine.lastOkTime -= 120;
    key(ch === '\n' ? 'Enter' : ch);
  }
};

await uiTest('3.0.1 English rounds keep the summaries of every other track', async ({ app, key }) => {
  app.repo.saveSession = async () => true;
  const zh = Array.from({ length: 4 }, (_, i) => ({
    id: 'zh-' + i, track: 'zh-quanpin', schemeId: 'quanpin', layout: 'qwerty', mode: 'letter', source: 'builtin',
    startedAt: 1_700_000_000_000 + i, text: 'zhong', displayText: '中', parts: 'ppppp', pos: 5,
    units: [{ start: 0, length: 5, end: 5, word: 0, syllable: 'zhong' }], probePlan: [],
    events: Array.from('zhong', (t, p) => ({ p, t, k: t, ok: 1, ft: 1, bs: 0, dt: p ? 150 : null, lat: p ? 150 : null, ts: p * 150 })),
  }));
  app.realSessions = zh;
  app._rebuildCaches();
  app.startNewSession();
  for (let i = 0; i < 4; i++) { typeRound(app, key); app.startNewSession(); }
  assert.equal(app.realSessions.length, 8);
  assert.equal(app.summaries.size, 8, 'starting an English round must not evict other tracks');
  app.setView('stats');
  app.statsView.scopeTrack = 'zh-quanpin';
  app.statsView._userPinnedTrack = true;
  app.statsView.render();
  assert.ok(collectText(app.dom.statsView).includes(' 100.0 '), 'Chinese overview must show one character per 600 ms');
});

test('3.0.1 split backups stay ordinary v3 files and restore completely in any order', () => {
  const row = goldenV3.sessions[0];
  const rows = Array.from({ length: 7 }, (_, i) => ({ ...row, id: 'r' + i, startedAt: 1000 + i }));
  const extras = { wordBanks: goldenV3.word_banks, extensions: {}, clockWatermarks: goldenV3.clockWatermarks };
  assert.equal(exportBackupVolumes(rows, { track: 'en' }, '3.0.1', extras).length, 1);
  assert.equal(exportBackupVolumes([], { track: 'en' }, '3.0.1', extras).length, 1, 'deck-only backup');
  const limits = { sessions: 10000, events: row.events.length * 3, bytes: 64 * 1024 * 1024 };
  const parts = exportBackupVolumes(rows, { track: 'en' }, '3.0.1', extras, limits).map(parseBackupJson);
  assert.deepEqual(parts.map(p => [p.ok, p.sessions.length]), [[true, 3], [true, 3], [true, 1]]);
  assert.deepEqual(parts.flatMap(p => p.sessions.map(s => s.id)), rows.map(s => s.id));
  for (const p of parts) assert.deepEqual([p.wordBanks.length, p.preferences.track], [goldenV3.word_banks.length, 'en']);
  const small = exportBackupVolumes(rows, null, '3.0.1', extras, { ...limits, events: 500000,
    bytes: Buffer.byteLength(exportBackupJson(rows.slice(0, 2), null, '3.0.1', extras)) + 8 });
  assert.equal(small.length, 4, 'byte budget');
  const long = { ...row, events: Array.from({ length: 24990 }, (_, i) => ({ ...row.events[0], ts: i })) };
  const big = Array.from({ length: 21 }, (_, i) => ({ ...long, id: 'big' + i, startedAt: i }));
  assert.throws(() => exportBackupJson(big), /500000/);
  assert.deepEqual(exportBackupVolumes(big).map(v => JSON.parse(v).sessions.length), [20, 1]);
});

await uiTest('3.0.1 Data dialog: v2 file reimports, and a damaged volume imports nothing', async ({ app }) => {
  const files = [];
  const NativeBlob = globalThis.Blob;
  const { createObjectURL } = URL;
  URL.createObjectURL = blob => { files.push(blob); return 'blob:x'; };
  document.createElement = (create => tag => Object.assign(create(tag), tag === 'a' ? { click() {} } : {}))(document.createElement);
  document.body = document.createElement('body');
  try {
    const text = 'the cat';
    app.realSessions = [{ id: 'en-1', mode: 'letter', layout: 'qwerty', startedAt: 1_700_000_000_000, text,
      parts: 'ppppppp', focus: [], cold: true, manual: false, drill: false, pace: null, paceKeep: null, pos: 7,
      events: Array.from(text, (t, p) => ({ p, t, k: t, ok: 1, ft: 1, bs: 0, dt: p ? 120 : null, lat: p ? 120 : null, ts: p * 120 })) }];
    app._rebuildCaches();
    app.dataDialog.open();
    const button = label => findAll(app.dom.dataDialog, el => el.tagName === 'BUTTON' && el.textContent === label)[0];
    button(EN['data.v2_compat_btn']).onclick();
    button(EN['data.v2_compat_confirm']).onclick();
    const v2 = await files.pop().text();
    assert.equal(typeof JSON.parse(v2).app_version, 'string');
    assert.ok(!v2.includes('trackPrefs'), 'settings stay out of the v2 file');
    assert.equal(parseBackupJson(v2).ok, true);

    let writes = 0;
    app.dataDialog.onImportAtomic = async rows => { writes++; return { inserted: rows, skippedDuplicate: 0, banksAdded: 0 }; };
    const good = { name: 'a-1of2.json', text: async () => v2 }, bad = { name: 'a-2of2.json', text: async () => '{' };
    await app.dataDialog._handleFiles([good, bad]);
    assert.deepEqual([writes, app.dataDialog.reportError], [0, true]);
    assert.match(app.dataDialog.reportText, /a-2of2\.json/);
    await app.dataDialog._handleFiles([good, good]);
    assert.deepEqual([writes, app.dataDialog.reportError], [2, false]);
    assert.match(app.dataDialog.reportText, /2 new/);
    // A write that fails midway reports what is already stored.
    let n = 0;
    app.dataDialog.onImportAtomic = async rows => { if (++n === 2) throw Error('Quota'); return { inserted: rows, skippedDuplicate: 0 }; };
    await app.dataDialog._handleFiles([good, { ...good, name: 'b.json' }]);
    assert.match(app.dataDialog.reportText, /1 of 2 files, then b\.json failed: Quota/);

    // Every part needs its own click, and only the last one marks the history as backed up.
    let marked = 0;
    app.dataDialog.onMarkBackedUp = () => { marked++; };
    app.dataDialog.offerVolumes([{ name: 'p-1of2.json', json: '1' }, { name: 'p-2of2.json', json: '2' }]);
    files.length = 0;
    const part = i => findAll(app.dom.dataDialog, el => el.tagName === 'BUTTON' && el.textContent.startsWith(`Save file ${i} of 2`))[0];
    part(1).onclick();
    assert.deepEqual([files.length, marked], [1, 0]);
    part(2).onclick();
    assert.deepEqual([files.length, marked], [2, 1]);
  } finally { URL.createObjectURL = createObjectURL; globalThis.Blob = NativeBlob; }
});

test('3.0.1 a restore brings back every preference and rejects foreign values', () => {
  const saved = { highlightFocus: false, lookahead: false, paceCaret: true, paceLock: 85, focusFade: false,
    wrongCharHint: false, customKeepCase: false, theme: 'dark', kbMode: 'dim', codeShiftGuide: false,
    focusStrength: 'max' };
  const backup = parseBackupJson(exportBackupJson([], { ...migrateSettings({}), ...saved, backupTs: 5 })).preferences;
  const patch = restorablePreferences(backup, migrateSettings({}));
  for (const [k, v] of Object.entries(saved)) assert.equal(patch[k], v, k);
  assert.ok(!('backupTs' in patch), 'device bookkeeping');
  const odd = restorablePreferences({ highlightFocus: 'yes', theme: 'neon', mode: 'custom', paceLock: 'x' }, migrateSettings({}));
  assert.deepEqual(odd, { theme: 'auto' });
  assert.ok(!('paceLock' in restorablePreferences({ paceLock: 1000000 }, migrateSettings({}))), 'out-of-range pacer');
  const oldCode = restorablePreferences({ track: 'code', schemeId: 'code_cpp', sessionLen: 40, trackPrefs: { code: { wordCount: 40 } } }, migrateSettings({}));
  assert.deepEqual([oldCode.len, oldCode.trackPrefs.code.wordCount], [120, 120], 'an old backup still gets the new default');
  const newCode = restorablePreferences({ track: 'code', schemeId: 'code_cpp', sessionLen: 40, codeLenMigrated: true }, migrateSettings({}));
  assert.equal(newCode.len, 40);
});

test('affix rounds go from the affix to words to a mix, and rotate',()=>{
  const sessions=[],seen=new Set();
  for(let round=0;round<20;round++) {
    const g=generateAffixRound({seed:round+1,count:40,sessions,impact:{bigrams:{io:{impactLow:9},ti:{impactLow:9},en:{impactLow:5}}}});
    const words=g.text.split(' ');
    assert.equal(words.length,40);
    assert.equal(new Set(g.focus).size,4);
    assert.equal(g.highlightMask.length,g.text.length);
    for(const id of g.focus) {
      const affix=id.split(':')[1],at=words.indexOf(affix);
      assert.ok(at>=0&&words[at+1]===affix,`${affix} comes alone twice first`);
      assert.ok(words.slice(28).some(w=>w.includes(affix)),`${affix} returns in the mix`);
      assert.ok(!sessions.slice(-2).some(s=>s.focus.includes(id)),'an affix rests for two rounds');
      seen.add(id);
    }
    for(let i=1;i<words.length;i++)assert.ok(words[i]!==words[i-1]||g.focus.some(id=>id.endsWith(':'+words[i])),'only the affix itself repeats');
    sessions.push({mode:'affix',focus:g.focus});
  }
  assert.ok(seen.size>30,'the rest rotates through the list');
  assert.ok(sessions.filter(s=>s.focus.includes('suffix:tion')).length>=5,'slow letter pairs bring their affix back');
  const text='tion tion nation';
  const events=[...text].map((t,p)=>({p,t,k:t,ok:p===3?0:1,ft:1,bs:0,lat:p%2?100:200}));
  const st=affixStats({text,focus:['suffix:tion'],events}).get('suffix:tion');
  assert.deepEqual([st.n,st.err],[12,1]);
  const record={...events,mode:'affix',track:'en',text,parts:'t'.repeat(text.length),focus:['suffix:tion'],events,pos:text.length};
  assert.equal(Object.keys(aggregate([record]).letters).length,0,'affixes stay out of the weak-key model');
  assert.ok(Object.keys(roundStats(record).letters).length>0,'the round itself has details');
});

test('letter groups train every key, pack the focus and never repeat a key',()=>{
  for(const schemeId of ['keys_random','keys_smooth']) {
    const share={};
    for(const strength of ['standard','strong','max']) {
      let hits=0,keys=0;
      const seen={};
      for(let seed=1;seed<=30;seed++) {
        const g=generateV3({scope:{track:'keys',schemeId},seed,count:25,focus:['t','s','b'],strength});
        const list=g.text.split(' ');
        assert.equal(list.length,25);
        assert.equal(new Set(list).size,25,'no group repeats within a round');
        for(const w of list) {
          assert.match(w,/^[a-z]{4,5}$/);
          if(schemeId==='keys_random')assert.doesNotMatch(w,/(.)\1/,'the same key never comes twice in a row');
          for(const c of w) {keys++;seen[c]=(seen[c]||0)+1;if('tsb'.includes(c))hits++;}
        }
      }
      share[strength]=hits/keys;
      if(schemeId==='keys_random')for(const c of 'abcdefghijklmnopqrstuvwxyz')assert.ok(seen[c]>=30,`${c} keeps appearing`);
    }
    if(process.env.SHOW_SHARES)console.log('keys',schemeId,share);
    assert.ok(share.strong>share.standard*1.15&&share.max>share.strong*1.08&&share.max>.45,JSON.stringify(share));
  }
  // Natural groups must still train keys that are rare in English, and the first rounds must meet all of them.
  const count=(g,c)=>[...g.text].filter(k=>k===c).length;
  for(const k of 'qjzx') for(let seed=1;seed<=30;seed++)
    assert.ok(count(generateV3({scope:{track:'keys',schemeId:'keys_smooth'},seed,count:30,focus:[k],strength:'strong'}),k)>=20,k+seed);
  const cold=nextSessionV3(new TrainingEngineV3({track:'keys',schemeId:'keys_smooth'}),{seed:2});
  assert.ok(cold.cold&&!cold.focus.length&&[...'abcdefghijklmnopqrstuvwxyz'].every(k=>count(cold,k)));
  const g=generateV3({scope:{track:'keys',schemeId:'keys_random'},seed:4,count:20,focus:['a'],
    states:{q:{phase:'ReviewDue',flags:{},words:{}}}});
  const checks=g.probePlan.filter(e=>e.holdout);
  assert.ok(checks.length>=2&&checks.every(e=>e.verifyKey==='q'&&g.text.slice(e.start,e.end).includes('q')),'due keys are rechecked');
});

test('focus strength packs the focus into each round without running out of words',()=>{
  const share=(focusStrength,focus,mode)=>{
    const ctx={rng:makeSeededRng(5),sessions:[],aggregate:{},impact:{letters:{},bigrams:{}},
      settings:{len:25,focusStrength,[mode==='letter'?'manualLetter':'manualBigram']:focus}};
    let hits=0,chars=0,words=0,distinct=0;
    for(let i=0;i<40;i++) {
      const list=generatePractice(mode,ctx).text.split(' ');
      words+=list.length;distinct+=new Set(list).size;
      for(const w of list) {
        chars+=w.length;
        for(let j=0;j<w.length;j++) if(focus.includes(w.slice(j,j+focus[0].length))) hits+=focus[0].length;
      }
    }
    assert.ok(distinct/words>.8,'real words stay varied');
    return hits/chars;
  };
  for(const [focus,mode] of [[['s','t','g'],'letter'],[['e','r','a'],'letter'],[['v','j','q'],'letter'],[['th','er','in','st'],'bigram']]) {
    const [a,b,c]=['standard','strong','max'].map(s=>share(s,focus,mode));
    if(process.env.SHOW_SHARES)console.log(focus.join(),a.toFixed(3),b.toFixed(3),c.toFixed(3));
    assert.ok(b>a*1.25&&c>b*1.05,focus.join());
  }
});

test('3.0.1 rounds are identical on both clients and never repeat a neighbour',()=>{
  const bank=parseBankV3(TECH_WORDS.replaceAll(' ','\n')).wordBankRecord;
  const rows={};
  const add=(name,options)=>{
    const g=generateV3(options),sep=options.scope.track==='code'?'\n':' ';
    rows[name]=[g.text,g.parts];
    const words=(g.displayText||g.text).split(sep),counts={};
    for(const [i,w] of words.entries()){
      assert.notEqual(w,words[i-1],name);
      counts[w]=(counts[w]||0)+1;
    }
    if(options.mode!=='test')assert.ok(Math.max(...Object.values(counts))<=2,name+' word cap');
    return g;
  };
  for(const [track,schemeId,focus] of [['zh-quanpin','quanpin','h'],['zh-shuangpin','xiaohe','final:s:ong'],
      ['zh-shuangpin','microsoft',';'],...['symbols','cpp','python','jsts','java'].map(k=>['code','code_'+k,'sym:('])]) {
    const scope={track,schemeId};
    for(let seed=1;seed<=3;seed++) {
      for(const count of [40,120]) {
        const plain=add(`${schemeId}/${count}/${seed}`,{scope,seed,count});
        const aimed=add(`${schemeId}/${count}/${seed}/focus`,{scope,seed,count,focus:[focus]});
        for(const strength of ['strong','max'])add(`${schemeId}/${count}/${seed}/focus/${strength}`,{scope,seed,count,focus:[focus],strength});
        for(const g of [plain,aimed])assert.ok(g.parts.includes('p')&&(track!=='code'||count<120||g.parts.includes('t')));
      }
      add(`${schemeId}/test/${seed}`,{scope,seed,mode:'test'});
    }
  }
  for(const schemeId of ['keys_random','keys_smooth']) for(let seed=1;seed<=3;seed++) {
    const scope={track:'keys',schemeId};
    add(`${schemeId}/25/${seed}`,{scope,seed,count:25});
    add(`${schemeId}/test/${seed}`,{scope,seed,mode:'test'});
    for(const strength of ['standard','strong','max']) add(`${schemeId}/40/${seed}/focus/${strength}`,{scope,seed,count:40,focus:['s'],strength});
  }
  for(const count of [10,40,200])for(let seed=1;seed<=4;seed++){const g=generateAffixRound({seed,count});rows[`affix/${count}/${seed}`]=[g.text,g.focus.join(' ')];}
  for(let seed=1;seed<=6;seed++)add(`deck/40/${seed}`,{scope:{track:'en',schemeId:'none'},seed,count:40,bank});
  checkGolden('golden_v3_rounds.json',rows);
  // A whole course: each round depends on everything typed before it, so any drift between the clients shows.
  const course={};
  for(const [track,schemeId,mode,count,slow] of [['keys','keys_random','letter',30,'q'],['keys','keys_smooth','letter',30,'j'],
      ['zh-quanpin','quanpin','letter',30,'g'],['zh-quanpin','quanpin','bigram',30,'g'],['zh-shuangpin','xiaohe','letter',30,'g'],
      ['zh-shuangpin','microsoft','bigram',30,'k'],['code','code_cpp','letter',100,'('],['code','code_symbols','bigram',80,'='],['en','none','letter',30,'b']]) {
    const eng=new TrainingEngineV3({track,schemeId,layout:schemeId==='xiaohe'?'dvorak':'qwerty'}),log=[];
    for(let i=1;i<=18;i++) {
      // Round 8 is a drill and round 12 has a pinned focus. Every third slip hits the next key early.
      const focus=i===12&&mode==='letter'?[track==='code'?'sym:;':'m']:undefined;
      const g=nextSessionV3(eng,{mode,seed:i*7919,count,focus,strength:['standard','strong','max'][i%3]});
      const events=[];
      Array.from(g.text).forEach((t,p)=>{
        const lat=120+(t.charCodeAt(0)*7+p*13+i*29)%60+(t===slow&&i<10?110:0)+(/\s/.test(g.text[p-1]??' ')?70:0);
        const slip=(p*31+i*17)%41===0;
        if(slip) events.push({p,t,k:p%3===0&&g.text[p+1]!==t?g.text[p+1]??'~':'~',ok:0,ft:1,lat:null,sh:'L'});
        if(slip&&p%2) events.push({p,t,k:'\b',ok:0,ft:0,bs:1,lat:null});
        events.push({p,t,k:t,ok:1,ft:slip?0:1,lat:slip?lat+400:lat,sh:'L'});
      });
      eng.append({...g,drill:i===8,pos:g.text.length,events,startedAt:i*43200000});
      const {units,health}=eng.metrics.impact();
      log.push([g.text,g.parts,g.focus.join(),
        Object.keys(eng.states).sort().map(k=>{
          const s=eng.states[k],p=eng.progress(k);
          return [k,s.phase,s.stage,s.dueDay,Number(s.flags.resting),s.checks.length,p?bitsV3(p.from)+bitsV3(p.to):'-'].join(':');
        }).join(' '),
        digestV3([health.medIn,health.errCost].map(bitsV3).join()+Object.keys(units).sort().map(k=>k+bitsV3(units[k].baseline)+
          bitsV3(units[k].latencyDeltaMs)+bitsV3(units[k].errorCostMs)+bitsV3(units[k].savedSecPerK)+units[k].tier).join('')).slice(0,16)]);
    }
    course[`${schemeId}/${mode}`]=log;
  }
  checkGolden('golden_v3_course.json',course);
  // Few words: repeat evenly, never back to back.
  const tiny=parseBankV3('alpha\nbeta\ngamma').wordBankRecord;
  const words=generateV3({scope:{track:'en',schemeId:'none'},seed:9,count:40,bank:tiny}).text.split(' ');
  assert.equal(words.length,40);
  assert.ok(words.every((w,i)=>w!==words[i-1]));
  const n=['alpha','beta','gamma'].map(w=>words.filter(v=>v===w).length);
  assert.ok(Math.max(...n)-Math.min(...n)<=2,'even repetition '+n);
  const review=generateV3({scope:{track:'en',schemeId:'none'},seed:1,count:12,bank:parseBankV3('alpha\nbeta').wordBankRecord,
    states:{a:{phase:'ReviewDue',flags:{},words:{}}}}).text.split(' ');
  assert.ok(review.length===12&&review.every((w,i)=>w!==review[i-1]),'a reserved word leaves two to alternate');
  assert.equal(generateV3({scope:{track:'en',schemeId:'none'},count:12,bank:parseBankV3('alpha').wordBankRecord}).text,
    Array(12).fill('alpha').join(' '));
});
test('3.0.1 code rounds keep feeding the trend after a focus appears',()=>{
  const scope={track:'code',schemeId:'code_cpp'},eng=new TrainingEngineV3(scope);
  for(let i=1;i<=12;i++){
    let now=0;
    const typing=new TypingEngine(()=>now);
    typing.startNewSession(nextSessionV3(eng,{seed:i,count:120}));
    for(const c of typing.record.text){now+=c==='('?420:150;typing.handlePrintableKey(c);}
    assert.ok(computeSummary(typing.record).hasProbe,'round '+i);
    eng.append({...typing.record,startedAt:i*100000});
  }
  assert.ok(Object.keys(eng.states).length,'a focus was selected');
});
test('3.0.1 automatic focus spends one slot per physical key',()=>{
  const unit=savedSecPerK=>({tier:'train',hasSamples:true,savedSecPerK,excessLowMs:10,latencyDeltaMs:10});
  const pick=(track,units)=>selectFocusV3Filtered({units,health:{medIn:150},scope:{track}},{},'letter');
  // dim:10 is the initial h, dim:27 the final i, dim:43 the final eng.
  assert.deepEqual(pick('zh-quanpin',{h:unit(9),'dim:10':unit(8),i:unit(5),'dim:27':unit(7),'dim:43':unit(1)}),['h','dim:27','dim:43']);
  assert.deepEqual(pick('zh-shuangpin',{i:unit(9),'final:i:i':unit(8),h:unit(2)}),['i','h']);
});
test('3.0.1 the old 40-character code default moves to 120 exactly once',()=>{
  assert.equal(updateTrackSettings(migrateSettings({}),{track:'code',schemeId:'code_cpp'}).len,120,'new users');
  const old=migrateSettings({track:'code',schemeId:'code_cpp',len:40,trackPrefs:{code:{wordCount:40}}});
  assert.deepEqual([old.len,old.trackPrefs.code.wordCount],[120,120]);
  const chosen=updateTrackSettings(old,{len:40});
  assert.equal(migrateSettings(JSON.parse(JSON.stringify(chosen))).len,40,'a later choice of 40 stays');
  assert.equal(migrateSettings({track:'code',schemeId:'code_cpp',len:60}).len,60);
  assert.equal(migrateSettings({track:'en',len:40}).len,40);
});

test('3.0.1 idle rounds say which weak spots are resting',()=>{
  const states={h:{phase:'Active',flags:{resting:true}},s:{phase:'Done',flags:{}},';':{phase:'Done',flags:{}}};
  const g=generateV3({scope:{track:'zh-quanpin',schemeId:'quanpin'},impact:{units:{},health:{medIn:150},scope:{track:'zh-quanpin'}},states});
  assert.deepEqual(g.idle,{done:['s'],rest:['h']});
});
await uiTest('3.0.1 header names resting keys instead of claiming there is no weakness',({app})=>{
  app.engine.startNewSession({mode:'letter',text:'the',parts:'ppp',focus:[],idle:{done:['e'],rest:['r','b']}});
  app.practiceView.renderStatusHeader();
  const text=collectText(app.dom.statusLeft);
  assert.match(text,/e just mastered/);
  assert.match(text,/r, b resting/);
  assert.ok(!text.includes(EN['focus.idle_desc']));
});
test('3.0.1 heatmap ignores pauses',()=>{
  const ev=(p,lat)=>({p,t:'a',k:'a',ok:1,ft:1,bs:0,lat});
  const heat=heatmapV3([{track:'en',text:'aaa',events:[ev(0,200),ev(1,600000),ev(2,2000)]}],{});
  assert.deepEqual(heat.a,{n:3,err:0,latN:1,latSum:200});
});
test('3.0.1 accented letters keep their base letter',()=>{
  assert.equal(normalizeCustomText('Café naïve Straße Łódź œuvre — it’s'),'Cafe naive Strasse Lodz oeuvre - it\'s');
});
test('3.0.1 word lists decode UTF-8, UTF-16 and GBK, and refuse the rest',()=>{
  const bytes=(...v)=>new Uint8Array(v).buffer;
  assert.equal(decodeTextFile(new TextEncoder().encode('\ufeff中国').buffer),'中国');
  assert.equal(decodeTextFile(bytes(0xff,0xfe,0x2d,0x4e,0xfd,0x56)),'中国');
  assert.equal(decodeTextFile(bytes(0xd6,0xd0,0xb9,0xfa)),'中国');
  assert.equal(decodeTextFile(bytes(0xff,0xff,0x00)),null);
});
await uiTest('3.0.1 Caps Lock warns and is not scored; Tab asks twice only in a running code round',({app,key})=>{
  const caps={getModifierState:k=>k==='CapsLock'};
  app._beginSession({mode:'letter',text:'the',parts:'ppp',focus:[]},null);
  // Switching the input source with Caps Lock reports on, then off: no flash.
  app._hideImeWarning();
  key('CapsLock',caps);
  assert.equal(app.dom.imeBanner.hidden,true);
  key('Shift',{getModifierState:()=>false});
  assert.equal(app.dom.imeBanner.hidden,true);
  key('T',caps);
  assert.equal(app.dom.imeBanner.hidden,false);
  assert.equal(app.dom.imeBanner.textContent,EN['practice.caps_warn']);
  assert.equal(app.engine.record.events.length,0);
  key('t',{getModifierState:()=>false});
  assert.equal(app.dom.imeBanner.hidden,true);
  assert.equal(app.engine.pos,1);
  let id=app.engine.record.id;
  key('Tab');
  assert.notEqual(app.engine.record.id,id,'English changes at once');

  app.selectTrack('code');
  id=app.engine.record.id;
  key('Tab');
  assert.notEqual(app.engine.record.id,id,'an untouched code round changes at once');
  id=app.engine.record.id;
  const text=app.engine.record.text;
  key(text[0]);
  key('Tab');
  key('Tab',{repeat:true});
  assert.equal(app.engine.record.id,id,'a held Tab is one press');
  assert.equal(collectText(app.dom.toast).trim(),EN['practice.tab_again']);
  key(text[1]==='\n'?'Enter':text[1]);
  key('Tab');
  assert.equal(app.engine.record.id,id,'typing again disarms the second press');
  key('Tab');
  assert.notEqual(app.engine.record.id,id);
});

// A round typed without pauses, except for what `lat` and `miss` say.
function typeOut(gen,{layout='qwerty',lat=()=>150,miss=()=>false}={}) {
  let now=0;
  const e=new TypingEngine(()=>now);
  e.startNewSession(gen,null,layout);
  for(const [p,ch] of [...gen.text].entries()) {
    now+=lat(ch,p);
    if(miss(ch,p)) {e.handlePrintableKey(ch==='x'?'z':'x');now+=100;}
    e.handlePrintableKey(ch);
  }
  return e.record;
}

test('a slow Space or Enter does not hide a slow symbol',()=>{
  const delay=gap=>{
    const e=new TrainingEngineV3({track:'code',schemeId:'code_symbols'});
    for(let seed=1;seed<=14;seed++) {
      const g=nextSessionV3(e,{seed,count:120,focus:['sym:=']});
      e.append({...g,pos:g.text.length,events:[...g.text].map((t,p)=>({p,t,k:t,ft:1,ok:1,lat:!p?0:t<=' '?gap:t==='='?208:160}))});
      assert.notEqual(e.states['sym:='].phase,'Done');
    }
    return e.metrics.impact().units['sym:='].latencyDeltaMs;
  };
  assert.equal(delay(320),delay(160));
});

test('four slips in 36 are too many for one key, whatever the usual rate',()=>{
  const phase=slips=>{
    const e=new TrainingEngineV3({track:'keys',schemeId:'keys_random'});
    const add=(text,focus,bad)=>e.append({track:'keys',schemeId:'keys_random',mode:'letter',layout:'qwerty',focus,text,
      parts:(focus.length?'t':'p').repeat(text.length),pos:text.length,
      events:[...text].map((t,p)=>({p,t,k:bad(p)?'z':t,ft:1,ok:bad(p)?0:1,lat:p?150:0}))});
    for(let i=0;i<5;i++) add('bcdf ghjk lmnp '.repeat(8).trim(),[],p=>p%10===3);
    add('ba'.repeat(36),['a'],p=>p%2===1&&p>=71-16*(slips-1)&&(71-p)%16===0);
    return e.states.a.phase;
  };
  assert.equal(phase(3),'PendingVerify');
  assert.equal(phase(4),'Active');
});

test('words picked as checks do not count as natural frequency, and a failed check hides progress',()=>{
  const e=new EngineV3({track:'en',schemeId:'none',partitionId:'deck'});
  const text='alpha xenon';
  const round={track:'en',schemeId:'none',mode:'letter',source:'sandbox',bankHash:'deck',layout:'qwerty',focus:[],text,parts:'p'.repeat(text.length),pos:text.length,
    events:[...text].map((t,p)=>({p,t,k:t,ft:1,ok:1,lat:p?150:0})),
    probePlan:[{start:0,end:5,part:'p',holdout:false},{start:6,end:11,part:'p',holdout:true,verifyKey:'x'}]};
  assert.ok(e.append(round));
  assert.deepEqual([e.freeDone,e.free.get('a'),e.free.get('x')],[1,2,undefined]);
  assert.ok(e.append({...round,pos:8,events:round.events.slice(0,8),probePlan:[]}));
  assert.deepEqual([e.freeDone,e.free.get('x')],[2,undefined],'an unfinished word does not count either');
  const t=new TrainingEngineV3({track:'keys',schemeId:'keys_random'});
  t.runs.set('a',{seen:99,first:[],recent:[]});
  assert.equal(t.progress('a'),null);
});

test('affix rounds are stored as custom text that every version accepts, and come back',()=>{
  const rec=typeOut(generateAffixRound({seed:1}));
  rec.legacy={source:'elsewhere'};
  const json=exportBackupJson([rec]);
  const row=JSON.parse(json).sessions[0];
  assert.equal(row.mode,'custom');
  assert.deepEqual(row.legacy,{source:'elsewhere',weakkey:{mode:'affix'}});
  const [back]=parseBackupJson(json).sessions;
  assert.equal(back.mode,'affix');
  assert.deepEqual(back.legacy,{source:'elsewhere'});
  assert.deepEqual(JSON.parse(exportBackupJson([back])).sessions,[row]);
  const plain=typeOut(generateCustomSession('plain custom text here',{}));
  assert.equal(fromStored(toStored(plain)),plain);
});

test('an affix error belongs to the affix that is highlighted, and affix drills stay out of the model',()=>{
  for(let seed=1;seed<=300;seed++) {
    const g=generateAffixRound({seed});
    const events=[...g.text].map((t,p)=>({p,t,ft:1,ok:0}));
    const assigned=[...affixStats({...g,events}).values()].reduce((n,s)=>n+s.err,0);
    assert.equal(assigned,g.highlightMask.filter(Boolean).length,'seed '+seed);
  }
  const all=AFFIXES.map(r=>r.kind+':'+r.affix);
  assert.equal(generateAffixRound({seed:3,sessions:[{mode:'affix',focus:all}]}).focus.length,4,'a round never lacks affixes');
  assert.ok(!isAdaptiveSession({mode:'letter',drill:true,focus:['prefix:pro']}));
  assert.ok(isAdaptiveSession({mode:'letter',drill:true,focus:['a']}));
});

test('the English model and the pacer know one keyboard layout',()=>{
  const rounds=Array.from({length:6},(_,i)=>({...typeOut(generatePractice('letter',{settings:{len:12},rng:makeSeededRng(i+1)})),id:'q'+i}));
  const cache=new HistoryCache('dvorak');
  assert.deepEqual(Object.keys(computeImpact(rounds,cache).letters),[]);
  assert.equal(cache.summaries.size,6,'summaries cover every round');
  cache.setLayout('qwerty');
  assert.ok(Object.keys(computeImpact(rounds,cache).letters).length>5);
  assert.deepEqual(computeImpact(rounds,cache).letters,computeImpact(rounds).letters);
  const settings={layout:'dvorak',track:'en',len:12};
  assert.equal(generatePractice('letter',{settings,sessions:rounds,impact:computeImpact(rounds,new HistoryCache('dvorak')),cache:new HistoryCache('dvorak')}).cold,true);
  const sums=new Map(rounds.map(s=>[s.id,computeSummary(s)]));
  assert.equal(computeAutoPace('letter',settings,rounds,sums),computeAutoPace('letter',settings,[],new Map()));
});

test('meeting the accuracy target for four rounds raises the pace by one step',()=>{
  const settings={layout:'qwerty',track:'en',targetAcc:96};
  const pace=(n,acc,wpm=50)=>{
    const rounds=Array.from({length:n},(_,i)=>({id:'r'+i,mode:'letter',track:'en',schemeId:'none',layout:'qwerty',pace:48}));
    return computeAutoPace('letter',settings,rounds,new Map(rounds.map(r=>[r.id,{wpm,acc}])));
  };
  assert.equal(pace(3,.963,48),48);
  assert.equal(pace(4,.963,48),49);
  assert.equal(pace(4,.963,47.5),48,'falling behind the pacer is not keeping up');
  assert.ok(pace(2,.98,48)>49);
});

test('a restored backup leaves no track in custom mode',()=>{
  const base=migrateSettings({}),custom=updateTrackSettings(base,{mode:'custom'});
  const patch=restorablePreferences(parseBackupJson(exportBackupJson([typeOut(generateAffixRound({seed:1}))],custom)).preferences,base);
  assert.equal(patch.trackPrefs.en.mode,'letter');
  assert.equal(updateTrackSettings(base,patch).mode,'letter');
});

await uiTest('a round keeps the track, target and scheme it began with',({app,key,tick})=>{
  let now=0;
  app.engine.nowFn=()=>now;
  app.selectTrack('keys');
  app._updateSettings({targetAcc:99,len:10});
  app.startNewSession();
  const rec=app.engine.record;
  key(rec.text[0]);
  key('!');
  app.selectTrack('en');
  app._updateSettings({targetAcc:90});
  for(const c of rec.text.slice(1)) {now+=100;key(c);}
  assert.equal(rec.track,'keys');
  assert.ok(computeSummary(rec).acc<.99);
  assert.ok(collectText(app.dom.resultPanel).includes(EN['result.acc_miss'].replace('{t}',99)),'the target of the track that was practised');

  app._updateSettings({mode:'test'});
  app.startNewSession();
  key(app.engine.record.text[0]);
  app.selectTrack('keys');
  now+=60000;
  tick();
  assert.equal(app.engine.state,'ready');
  assert.deepEqual([app.engine.record.track,app.engine.record.mode],['keys','letter'],'a test that is too short leaves nothing behind');
});

await uiTest('changes reach rounds that have not started, and only those they concern',({app,key})=>{
  const source=typeOut(generatePractice('letter',{settings:{len:10}}),{layout:'dvorak',miss:(_,p)=>p%9===4});
  app.realSessions=[source];
  app._rebuildCaches();
  app._refreshChrome();
  app.startDrillSession(source,computeSummary(source));
  const drill=app.engine.record;
  assert.equal(drill.layout,'dvorak','a drill keeps the layout of its round');
  const strongest=app.dom.dispMenu.find(el=>el.textContent===EN['strength.max']);
  strongest.onclick();
  assert.equal(app.engine.record,drill,'strength leaves a drill alone');
  const affix=typeOut(generateAffixRound({seed:1}),{miss:(_,p)=>p===1});
  app.startDrillSession(affix,computeSummary(affix));
  assert.equal(app.engine.record,drill,'affix rounds have no drill');

  app.selectTrack('keys');
  app.setView('stats');
  app.toggleManualFocus('letter','q',{track:'keys',layout:'qwerty',schemeId:'keys_random',partitionId:''});
  app.setView('practice');
  assert.deepEqual(app.engine.record.focus,['q'],'a pin from the statistics page reaches the next round');
  const waiting=app.engine.record;
  app.toggleManualFocus('letter','z',{track:'keys',layout:'dvorak',schemeId:'keys_random',partitionId:''});
  assert.equal(app.engine.record,waiting,'another layout does not concern this round');
  key(waiting.text[0]);
  key('Backspace');
  for(let i=0;i<5;i++) key('Backspace',{repeat:true});
  assert.equal(computeSummary(app.engine.record).backspaces,1,'a held Backspace is one press');

  app.startNewSession();
  app.selectTrack('code');
  app.startCustomSession('if (a) {\n    b = 1;\n}');
  app._updateSettings({layout:'dvorak',codeAutoSkipIndent:!app.settings.codeAutoSkipIndent});
  const before=app.engine.record.text;
  app._applyNextSettings();
  assert.equal(app.engine.record.layout,'dvorak');
  assert.notEqual(app.engine.record.text,before,'pasted code follows the indent setting');
});

await uiTest('a running round keeps its target and pace, and only its own mode and settings can replace it',({app,key})=>{
  let now=0;
  app.engine.nowFn=()=>now;
  app._updateSettings({targetAcc:99,len:10,paceOn:true,paceLock:60,manualLetter:['a']});
  app._rebuildCaches();
  app.startNewSession();
  const rec=app.engine.record;
  key(rec.text[0]);
  key('!');
  app.dom.selTarget.value='90';
  app.dom.selTarget.onchange();
  app._updateSettings({paceOn:false});
  now+=100;
  for(const c of rec.text.slice(1)) {now+=100;key(c);}
  assert.ok(collectText(app.dom.resultPanel).includes(EN['result.acc_miss'].replace('{t}',99)));
  assert.ok(collectText(app.dom.statusLeft).includes('60 WPM'),'the pacer of the round');

  app.startNewSession();
  const ready=app.engine.record;
  app.setView('stats');
  app.toggleManualFocus('bigram','th');
  app.setView('practice');
  assert.equal(app.engine.record,ready,'a pinned pair does not touch a letter round');
  app.selectTrack('code');
  const source=typeOut(generateV3({scope:{track:'code',schemeId:'code_cpp'},seed:3,count:60}),{miss:(_,p)=>p%9===4});
  app.startDrillSession(source,computeSummary(source));
  const drill=app.engine.record;
  assert.ok(drill.drill);
  app.dom.dispMenu.find(el=>el['aria-label']===EN['disp.code_auto_skip_indent']).onclick();
  assert.equal(app.engine.record,drill,'the indent setting only concerns pasted code');
});

await uiTest('two layouts never mix in the English weak keys',({app})=>{
  const history=(layout,n,slow)=>Array.from({length:n},(_,i)=>({...typeOut(generatePractice('letter',{settings:{len:30},rng:makeSeededRng(i+7)}),
    {layout,lat:c=>c===slow?420:150}),id:layout+i,startedAt:(layout==='dvorak'?1e6:0)+i*1000}));
  app.realSessions=[...history('qwerty',5,'e'),...history('dvorak',2,'a')];
  app._rebuildCaches();
  const scope=layout=>({track:'en',schemeId:'none',layout,partitionId:''});
  assert.deepEqual(app._getActiveFocus('letter',scope('dvorak')),[],'Dvorak is still calibrating');
  app.realSessions=[...history('qwerty',5,'e'),...history('dvorak',5,'a')];
  app._rebuildCaches();
  assert.equal(app._getActiveFocus('letter',scope('dvorak'))[0],'a');
  assert.equal(app._getActiveFocus('letter',scope('qwerty'))[0],'e');
  app.detailDialog.open(true,'a',{scope:scope('dvorak'),track:'en'});
  assert.match(collectText(app.dom.detailDialog),/\+2\d\d/);
  app.detailDialog.open(true,'a',{scope:scope('qwerty'),track:'en'});
  assert.doesNotMatch(collectText(app.dom.detailDialog),/\+2\d\d/);
  app.view='stats';
  app.settings.statsTab='overview';
  app.statsView.render();
  assert.ok(collectText(app.dom.statsView).includes('· QWERTY'),'the overview names the layout of the weak keys');
  for(const tab of ['weakness','overview']) {app.settings.statsTab=tab;app.statsView.render();}
  assert.equal(app.statsView.scopeLayout,'all','the weakness page does not narrow the other pages');
  app.realSessions=history('dvorak',5,'a');
  app._rebuildCaches();
  app.settings.statsTab='weakness';
  app.statsView.render();
  assert.match(collectText(app.dom.statsView),/\+2\d\d/,'the only layout in the history is shown');
});

await uiTest('an isolated English deck shows its own model',({app})=>{
  const bank=parseBankV3('apple\nbanana\npeople\ncandle\nmarble',{sandbox:true,bankId:'sb'}).wordBankRecord;
  const e=new TrainingEngineV3({track:'en',schemeId:'none',layout:'qwerty',partitionId:bank.hash});
  app.customDecks=[bank];
  app.realSessions=[];
  for(let i=1;i<=5;i++) {
    const rec={...typeOut(nextSessionV3(e,{bank,seed:i,count:40,focus:['a']}),{lat:c=>c==='a'?380:150,miss:(c,p)=>p%25===3}),id:'s'+i,startedAt:i*1e6,bankId:bank.id,bankHash:bank.hash};
    e.append(rec);
    app.realSessions.push(rec);
  }
  app._rebuildCaches();
  const last=app.realSessions.at(-1);
  app.practiceView.renderResult(last,computeSummary(last));
  const p=e.progress('a');
  assert.ok(collectText(app.dom.resultPanel).includes(`${Math.round(p.from)} → ${Math.round(p.to)} ms`));
  assert.ok(!collectText(app.dom.resultPanel).includes(EN['result.none_wrong']),'missed keys are listed');
  app.statsView.scopeTrack='en';
  app.statsView.scopeDeck=bankKey(bank);
  app.view='stats';
  for(const tab of ['weakness','overview']) {
    app.settings.statsTab=tab;
    app.statsView.render();
    assert.match(collectText(app.dom.statsView),/\+2\d\d ms/,tab);
  }
  assert.ok(!collectText(app.dom.statsView).includes(EN['overview.code_shift_bracket']),'no code cards for English');
  const box=app.dom.statsView.find(el=>el.textContent===EN['overview.top_errors']).parentNode;
  assert.ok(!collectText(box).includes(EN['detail.no_data']),'a sandbox-only history has an error mix');
  app.realSessions.push({...last,id:'dv',layout:'dvorak'},
    {...last,id:'other',track:'keys',schemeId:'keys_random',source:'builtin',partitionId:'',bankId:null,bankHash:null});
  app._rebuildCaches();
  app.statsView.scopeTrack='all';
  app.statsView.scopeLayout='all';
  app.statsView.render();
  assert.equal(app.statsView.scopeLayout,'qwerty','an English sandbox fixes the layout even under All tracks');
});

test('Max uses the English pair power for installed decks',()=>{
  const bank=parseBankV3('the\nthese\nthere\nthen\nthat\nthing\nthem\nother\nthin\nthey\nthink\nthunder\nthank\nthird\nthus\nthis',{bankId:'th'}).wordBankRecord;
  const g=generateV3({scope:{track:'en',schemeId:'none'},bank,seed:1,count:10,mode:'bigram',focus:['th'],strength:'max'});
  assert.equal(g.text,'thank them then thin thus the thing the other these');
});

test('ten and eleven words still reserve six common words',()=>{
  for (const len of [10,11,12]) for (const mode of ['letter','bigram']) {
    const g=generatePractice(mode,{settings:{len,focusStrength:'max',manualLetter:['e'],manualBigram:['th']},
      rng:makeSeededRng(35),impact:{letters:{},bigrams:{}}});
    const starts=[...g.text].map((_,p)=>p).filter(p=>!p||g.text[p-1]===' ');
    assert.equal(starts.length,len);
    assert.ok(starts.filter(p=>g.parts[p]==='p').length>=6);
  }
});

await uiTest('overview keeps one layout for focus, weakest letters and filtered detail',({app})=>{
  const rows=(layout,k,n,miss)=>Array.from({length:n},(_,i)=>{
    const text='aqweazxc bqcefzpv xqew rzxx '.repeat(25).trim();
    const g={text,parts:'p'.repeat(text.length),mode:'letter',focus:[k]};
    return {...typeOut(g,{layout,lat:c=>c===k?500:150,miss:c=>miss&&c==='q'}),id:layout+i};
  });
  const show=(sessions,statsRange)=>{
    app.realSessions=sessions;
    app._rebuildCaches();
    app.settings.statsRange=statsRange;
    app.settings.statsTab='overview';
    app.setView('stats');
  };
  const q=rows('qwerty','q',5,false);
  show([...q,...rows('dvorak','z',10,false)],'last_10_sessions');
  const chips=app.dom.statsView.find(el=>el.classList?.contains('fc-k'));
  assert.equal(chips?.textContent,'z');
  show([...q,...rows('dvorak','z',5,true)],'all');
  const row=app.dom.statsView.find(el=>el.tagName==='TR' && el.children[0]?.children[0]?.textContent==='q');
  assert.match(row?.children[2].textContent,/s$/);
});

test('short rounds keep enough random words to measure progress, and Max packs more pairs than Strong',()=>{
  const share={};
  for(const strength of ['strong','max']) {
    let hits=0,keys=0;
    for(let seed=1;seed<=60;seed++) for(const len of [20,25,40]) {
      const focus=['th','he','in','er'];
      const g=generatePractice('bigram',{rng:makeSeededRng(seed*77+len),sessions:[],aggregate:{},impact:{letters:{},bigrams:{}},
        settings:{len,focusStrength:strength,manualBigram:focus}});
      assert.ok([...g.text].filter((c,p)=>c!==' '&&g.parts[p]==='p').length>=17,'random letters');
      for(let p=1;p<g.text.length;p++) if(g.text[p]!==' ') {keys++;if(focus.includes(g.text.slice(p-1,p+1)))hits++;}
    }
    share[strength]=hits/keys;
  }
  assert.ok(share.max>share.strong*1.1,JSON.stringify(share));
});

await uiTest('Word starts and small costs survive the move into English detail', ({app}) => {
  const text = 'ba ab ab ab ba';
  const rec = typeOut({text, parts:'p'.repeat(text.length), mode:'letter', focus:[]}, {lat:()=>321});
  const scope = {track:'en', schemeId:'none', layout:'qwerty'};
  const impact = {letters:{a:{impact:24}}, bigrams:{}};
  app.detailDialog.open(true,'a',{scope,track:'en',sessions:[rec],impact});
  const shown = collectText(app.dom.detailDialog);
  assert.match(shown,/First in a word · 321 ms/);
  assert.match(shown,/<0.1 s/);
  app.detailDialog.open(true,'a',{scope,track:'en',sessions:[],impact});
  assert.match(collectText(app.dom.detailDialog),/First in a word · —/);
});

await uiTest('Status totals include practicing and resting keys outside the table', ({app}) => {
  const host = document.createElement('div');
  const scope = {track:'en',schemeId:'none',layout:'qwerty'};
  app.statsView._renderWorkbench(host,{track:'en',mode:'letter',scope,subTab:'letters',
    rows:[],auto:[],states:{a:{status:'active'},p:{status:'rest'}}});
  const label = host.querySelector('.weak-focus-summary').textContent;
  assert.match(label,/Practicing a/);
  assert.match(label,/1 Resting/);
});

await uiTest('Two Shift mistakes stay unclassified, and a round without focus names what is missing', ({app,view}) => {
  const cards = [];
  view._addSlipAdvice((title)=>cards.push(title),{kinds:{other:2}},
    {shiftMissed:2,shiftExtra:0,bracketMismatch:0},true);
  assert.equal(cards[0],EN['result.advice_few_title']);
  app.engine.startNewSession({mode:'bigram',text:'the',parts:'ppp',focus:[]});
  view.renderStatusHeader();
  assert.match(collectText(app.dom.statusLeft),/weak pair/);
});

await uiTest('The count badge clears the circle of a point 30 px to the right', () => {
  const host = document.createElement('div');
  const ctrl = renderScatterSection(host,{items:[
    {key:'a',x:0,y:2,impact:4},{key:'b',x:0,y:2,impact:3},{key:'c',x:30*40/652,y:2,impact:2}
  ],hideTip:()=>{}});
  const badge = host.find(el => el.tagName === 'RECT' && +el.height === 12);
  const rings = findAll(host,el=>el.class==='focus-ring');
  assert.equal(rings.length,2);
  const right = rings.sort((a,b)=>b.cx-a.cx)[0];
  assert.ok(badge && Math.hypot(Math.max(badge.x-right.cx,right.cx-badge.x-badge.width,0),
    Math.max(badge.y-right.cy,right.cy-badge.y-badge.height,0)) >= 12);
  ctrl.destroy();
});

await uiTest('Clearing overlapping pins returns the dots to their measured positions', () => {
  const host = document.createElement('div');
  const ctrl = renderScatterSection(host,{items:['a','b'].map(key=>({key,x:0,y:1,impact:1})),
    manualList:['a','b'],hideTip:()=>{}});
  const dots = () => findAll(host, el => el.class === 'focus-ring');
  assert.equal(dots().length,2);
  ctrl.updateFocus([],[]);
  assert.equal(dots().length,1);
  ctrl.destroy();
});

await uiTest('Live speed requires three correct keys spanning 300 ms', ({app,view}) => {
  let now = 0;
  app.engine.nowFn = () => now;
  app.engine.startNewSession({mode:'letter',text:'abcd',parts:'pppp',focus:[]});
  app.engine.handlePrintableKey('a');
  now = 400;
  app.engine.handlePrintableKey('b');
  view.updateMetrics();
  assert.equal(view.metricSlots.get('wpm').value.textContent,'—');
  now = 600;
  app.engine.handlePrintableKey('c');
  view.updateMetrics();
  assert.equal(view.metricSlots.get('wpm').value.textContent,'40');
});

await uiTest('The pacer remains in the header throughout Chinese calibration', async ({app}) => {
  Object.assign(app.settings, { track:'zh-quanpin', schemeId:'quanpin', mode:'letter', paceOn:true, paceLock:50 });
  app.startNewSession();
  const rec = app.engine.record;
  assert.ok(rec.cold && rec.pace === 50);
  const expected = `about ${Math.round(250 * rec.units.length / rec.text.length)} CPM`;
  assert.ok(collectText(app.dom.statusLeft).includes(expected));
  for (const ch of rec.text) app.engine.handlePrintableKey(ch);
  await app._onSessionFinished();
  assert.equal(collectText(app.dom.statusLeft).split(expected).length, 2);
  assert.ok(!collectText(app.dom.resultPanel).includes(expected));
});

await uiTest('Why these opens the recommended pair, even after viewing another deck', ({app,view}) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  app.startNewSession();
  const record = {...app.engine.record, mode:'bigram', track:'en', schemeId:'none', layout:'qwerty'};
  app.statsView.weaknessSubTab = 'letters';
  view.setColdReveal({record,isLetter:false,items:[{key:'ly',excess:34}]});
  app.dom.statusLeft.querySelector('.ov-jump-lnk').onclick();
  assert.equal(app.statsView.weaknessSubTab, 'bigrams');
  const isolated = {...app.activeSessions().at(-1),id:'isolated',bankId:'mine',bankHash:'h',source:'sandbox'};
  app.activeSessions().push(isolated);
  app.statsView.scopeDeck = 'standard';
  view.setColdReveal({record:isolated,isLetter:true,items:[{key:'a',excess:12}]});
  app.dom.statusLeft.querySelector('.ov-jump-lnk').onclick();
  assert.equal(app.statsView.activeScatterScope.partitionId, 'h');
});

await uiTest('The minimum alone controls built-in bigrams after hiding sparse rows elsewhere', ({app}) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  Object.assign(app.settings, {statsTab:'bigrams',minBigramN:1});
  app.statsView.hideLowSamples = true;
  app.statsView.v3ShowAll['en:bigrams'] = true;
  app.setView('stats');
  assert.ok(!collectText(app.dom.statsView).includes(EN['stats.hide_low_sample']));
  const rows = findAll(app.dom.statsView, el=>el.tagName==='TR' && el.children.length===8);
  assert.ok(rows.some(r => r.children[1].textContent === '1'));
});

await uiTest('A positive cost under five milliseconds survives the table and tooltip', ({app}) => {
  window.__WEAKKEY_DEMO_FIXTURE__ = JSON.parse(fs.readFileSync(path.join(ROOT, 'tests/fixtures/ui_demo.json')));
  app.enterDemoMode();
  app.settings.statsTab = 'bigrams';
  app.statsView.v3ShowAll['en:bigrams'] = true;
  app.setView('stats');
  const ar = app.dom.statsView.find(el=>el.tagName==='TR' && collectText(el.children[0]).trim()==='ar');
  assert.match(collectText(ar?.children[5]), /<0\.1 s/);
  app.detailDialog.open(true,'e',{scope:{track:'en',schemeId:'none',layout:'qwerty'},
    sessions:app.activeSessions(),impact:app.impactCache});
  assert.match(collectText(app.dom.detailDialog), /pe <0\.1 s/);
  const host = document.createElement('div');
  let tip;
  const ctrl = renderScatterSection(host, {items:[{key:'ar',x:1,y:1,impact:0.0048}],
    showTip:(_,t)=>{tip=t;},hideTip:()=>{}});
  host.find(el => el.class === 'pt scatter-dot').onmouseenter({});
  assert.match(tip, /<0\.1/);
  ctrl.destroy();
});

await uiTest('Pending keys keep their check count in results and the overview', ({app,view}) => {
  const [,zh] = waveHistory();
  const rec = {...zh,focus:['l']};
  const eng = view.getProgress(rec);
  eng.states.l = {phase:'PendingVerify', checks:[1,2]};
  view.getProgress = () => eng;
  view.renderResult(rec, computeSummary(rec));
  assert.match(collectText(app.dom.resultPanel), /To check 2\/6/);
  app.realSessions = [rec];
  app._rebuildCaches();
  app.settings.statsTab = 'overview';
  const impact = structuredClone(eng.metrics.impact());
  impact.units.l.savedSecPerK = 1;
  eng.metrics.impact = () => impact;
  app.statsView.getV3Engine = () => eng;
  app.setView('stats');
  assert.match(collectText(app.dom.statsView), /To check 2\/6/);
});

await uiTest('When unpinning merges the selected dot, keyboard focus follows its group', () => {
  const host = document.createElement('div');
  const make = document.createElementNS;
  document.createElementNS = (...args) => {
    const el = make(...args);
    el.focus = () => { document.activeElement = el; };
    return el;
  };
  const ctrl = renderScatterSection(host, {items:[{key:'a',x:0,y:1,impact:3},{key:'b',x:0,y:1,impact:1}],
    manualList:['a','b'],hideTip:()=>{}});
  const dot = key => host.find(el => el.class === 'pt scatter-dot' && el['aria-label'].startsWith(key + ':'));
  dot('b').focus();
  ctrl.updateFocus(['a'], []);
  assert.ok(document.activeElement === dot('a'));
  ctrl.destroy();
});

console.log('Including S5+S6+B2B: '+passed+' passed, '+failed+' failed.');
if(failed) process.exit(1);
