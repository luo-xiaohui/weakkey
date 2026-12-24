#!/usr/bin/env node
/**
 * End-to-end flows in a real Chrome against the built single-file page.
 * Unit tests call functions directly. These press keys and click the visible controls, because
 * that is where the v3.0.0 regressions hid. Needs Node 22+ (WebSocket) and Chrome or Chromium.
 */
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const CHROME = [process.env.CHROME_PATH, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/usr/bin/google-chrome', '/usr/bin/chromium', '/usr/bin/chromium-browser'].find(p => p && fs.existsSync(p));
assert.ok(CHROME, 'Chrome not found. Set CHROME_PATH.');

// A movable clock makes typed rounds instant, and downloads are captured instead of saved.
const PRELUDE = `<head><script>{
  const now = performance.now.bind(performance), wall = Date.now;
  window.__skip = 0; window.__files = []; window.__errors = [];
  performance.now = () => now() + __skip;
  Date.now = () => Math.round(wall() + __skip);
  addEventListener('error', e => __errors.push(e.message));
  addEventListener('unhandledrejection', e => __errors.push(String(e.reason)));
  const create = URL.createObjectURL;
  URL.createObjectURL = blob => { __files.push(blob); return create.call(URL, blob); };
  HTMLAnchorElement.prototype.click = function () { __files.at(-1).fileName = this.download; };
}</script>`;
const HELPERS = `{
  window.typeRound = (options = {}) => {
    const { engine } = __app, { miss = 0, stop = 0, slow = {} } = options;
    let n = 0;
    while (engine.state !== 'done' && !(stop && engine.pos >= stop)) {
      const ch = engine.record.text[engine.pos], shift = /[A-Z~!@#$%^&*()_+{}|:"<>?]/.test(ch);
      const press = key => {
        if (shift) dispatchEvent(new KeyboardEvent('keydown', { key: 'Shift', code: 'ShiftLeft' }));
        dispatchEvent(new KeyboardEvent('keydown', { key, shiftKey: shift, bubbles: true, cancelable: true }));
      };
      __skip += 110 + 13 * (n % 5) + (slow[ch] || 0);
      if (miss && ++n % miss === 0) press(ch === 'x' ? 'z' : 'x');
      press(ch === '\\n' ? 'Enter' : ch);
      n++;
    }
  };
  window.pickTrack = (track, scheme) => { __app.selectTrack(track); if (scheme) __app.selectScheme(scheme); };
  window.button = (root, label) => [...document.querySelectorAll(root + ' button')].find(b => b.textContent === label);
  window.drop = async (selector, files) => {
    const data = new DataTransfer();
    for (const f of files) data.items.add(new File([f], f.fileName || 'x.json'));
    const input = document.querySelector(selector);
    input.files = data.files;
    input.dispatchEvent(new Event('change'));
    await new Promise(r => setTimeout(r, 300));
  };
}`;

async function openPage() {
  let html = fs.readFileSync(process.env.WEAKKEY_PAGE || path.join(ROOT, 'web/dist/index.html'), 'utf8').replace('<head>', PRELUDE);
  html = html.replace(/const app ?= ?new WeakKeyApp\(\);/, m => m.replace('const app', 'const app=window.__app'));
  assert.ok(html.includes('window.__app'), 'app hook');
  const server = http.createServer((_, res) => {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
    res.end(html);
  });
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const url = `http://127.0.0.1:${server.address().port}/`;
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'weakkey-flow-'));
  const chrome = spawn(CHROME, ['--headless=new', '--remote-debugging-port=0', '--no-first-run',
    '--no-default-browser-check', '--no-sandbox', '--window-size=1280,800', `--user-data-dir=${profile}`, 'about:blank'],
  { stdio: ['ignore', 'ignore', 'pipe'] });
  const endpoint = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(Error('Chrome did not start')), 30000);
    chrome.stderr.on('data', d => {
      const m = String(d).match(/listening on (ws:\S+)/);
      if (m) { clearTimeout(timer); resolve(m[1]); }
    });
  });
  const targets = await (await fetch(endpoint.replace('ws:', 'http:').replace(/\/devtools.*/, '/json/list'))).json();
  const socket = new WebSocket(targets.find(x => x.type === 'page').webSocketDebuggerUrl);
  await new Promise(r => { socket.onopen = r; });
  const waiting = new Map();
  let id = 0;
  socket.onmessage = ({ data }) => {
    const reply = JSON.parse(data), done = waiting.get(reply.id);
    if (!done) return;
    waiting.delete(reply.id);
    if (reply.error) done.reject(Error(reply.error.message));
    else done.resolve(reply.result);
  };
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    waiting.set(++id, { resolve, reject });
    socket.send(JSON.stringify({ id, method, params }));
  });
  const run = async expression => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
    return r.result.value;
  };
  const load = async () => {
    await send('Page.navigate', { url });
    for (let i = 0; i < 200; i++) {
      await new Promise(r => setTimeout(r, 50));
      if (await run('Boolean(window.__app?.engine.record)').catch(() => false)) break;
    }
    await run(HELPERS);
    await run(`localStorage.length || __app._updateSettings({ lang: 'en' })`);
  };
  const size = (width, height) =>
    send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
  const reset = async () => {
    await run(`(async () => { await __app.repo.clearAll(); localStorage.clear(); })()`);
    await load();
  };
  const close = async () => {
    socket.close();
    await new Promise(r => { chrome.once('exit', r); chrome.kill(); });
    server.close();
    fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
  };
  await load();
  return { run, size, reset, load, close };
}

const page = await openPage();
let passed = 0, failed = 0;
async function flow(name, body) {
  try {
    await page.reset();
    await body(page);
    assert.deepEqual(await page.run('__errors'), [], 'page errors');
    passed++;
    console.log(`  [PASS] ${name}`);
  } catch (err) {
    failed++;
    console.error(`  [FAIL] ${name}\n${err.stack}`);
  }
}

// Text a reader should never see: missing numbers and names of translation keys.
const BROKEN = /NaN|undefined|\[object|[—-] ?ms\b|(?:^|\s)(?:result|stats|overview|errors|metric|detail|scatter|trend|filter|col|err|track|layout|focus|practice|weakness|records|zh)\.[a-z_]{3,}/;

await flow('English practice leaves Chinese statistics intact', async ({ run }) => {
  await run(`pickTrack('zh-quanpin'); for (let i = 0; i < 4; i++) { typeRound({ miss: 15 }); __app.startNewSession(); }`);
  await run(`pickTrack('en'); for (let i = 0; i < 4; i++) { typeRound({ slow: { r: 200 } }); __app.startNewSession(); }`);
  await run(`document.getElementById('bNavStats').click();
    { const s = document.querySelector('[data-scope=track]'); s.value = 'zh-quanpin'; s.dispatchEvent(new Event('change')); }`);
  const [speed, accuracy] = await run(`[...document.querySelectorAll('.spanel .box')][0].innerText.match(/[\\d.]+/g).map(Number)`);
  assert.ok(speed > 20, `Chinese speed ${speed}`);
  assert.ok(accuracy > 80, `Chinese accuracy ${accuracy}`);
  await run(`document.querySelector('[data-tab=records]').click()`);
  assert.ok(!(await run(`document.querySelector('.spanel tbody').innerText`)).includes('— / 0'), 'records keep their numbers');
});

await flow('Every track finishes a round, and code keeps its random line', async ({ run }) => {
  for (const [track, scheme] of [['en'], ['zh-quanpin', 'quanpin'], ['zh-shuangpin', 'microsoft'], ['code', 'code_cpp'], ['code', 'code_symbols'],
      ['keys', 'keys_random'], ['keys', 'keys_smooth']]) {
    await run(`pickTrack('${track}', ${JSON.stringify(scheme ?? '')}); for (let i = 0; i < 5; i++) { __app.startNewSession(); typeRound({ miss: 11, slow: { '(': 300, h: 150 } }); }`);
    const rounds = await run(`__app.realSessions.filter(s => (s.track || 'en') === '${track}' && (!'${scheme ?? ''}' || s.schemeId === '${scheme}'))
      .map(s => [s.text, __app.summaries.get(s.id).hasProbe])`);
    assert.equal(rounds.length, 5, track);
    if (track === 'code') {
      for (const [text, probe] of rounds) {
        const lines = text.split('\n');
        assert.ok(probe && lines.every((l, i) => l !== lines[i - 1]), `${scheme}: ${text}`);
      }
    }
  }
});

await flow('Letter groups are a mode of their own', async ({ run, load }) => {
  await run(`__app._updateSettings({ mode: 'bigram' }); document.getElementById('bDeck').click();
    document.querySelector('[data-track-cat=keys]').click()`);
  const look = await run(`({ track: __app.settings.track, scheme: __app.settings.schemeId, mode: __app.settings.mode,
    modes: [...document.getElementById('selMode').options].map(o => o.value), text: __app.engine.record.text })`);
  assert.deepEqual([look.track, look.scheme, look.mode, look.modes], ['keys', 'keys_random', 'letter', ['letter', 'test']]);
  assert.match(look.text, /^([a-z]{4,5} )+[a-z]{4,5}$/);
  await run(`for (let i = 0; i < 3; i++) { __app.startNewSession(); typeRound({ slow: { q: 400 }, miss: 13 }); }`);
  const [english, focus] = await run(`[Object.keys(__app.aggCache.letters).length, __app.startNewSession() ?? __app.engine.record.focus]`);
  assert.equal(english, 0, 'English statistics stay untouched');
  assert.ok(focus.includes('q'), `slow key becomes the focus: ${focus}`);
  await load();
  assert.equal(await run(`__app.settings.track + __app.realSessions.length`), 'keys3');
  await run(`document.getElementById('bDeck').click(); document.querySelector('[data-track-cat=en]').click()`);
  assert.equal(await run(`__app.settings.mode`), 'bigram', 'English keeps its own mode');
});

await flow('Affix rounds are kept in the history but out of the weak-key model', async ({ run, load }) => {
  await run(`{ const m = document.getElementById('selMode'); m.value = 'affix'; m.dispatchEvent(new Event('change')); }`);
  const first = await run(`({ focus: __app.engine.record.focus, words: __app.engine.record.text.split(' ') })`);
  assert.equal(first.focus.length, 4);
  assert.equal(first.words[0], first.words[1], 'the affix comes alone first');
  const result = await run(`(async () => {
    for (let i = 0; i < 3; i++) { typeRound({ miss: 17 }); await new Promise(r => setTimeout(r, 30)); if (i < 2) __app.startNewSession(); }
    return __app.dom.resultPanel.innerText;
  })()`);
  assert.match(result, /Affixes this round/);
  assert.doesNotMatch(result, /NaN|undefined|prefix:|suffix:|root:/);
  const [rounds, letters] = await run(`[__app.realSessions.map(s => s.mode), Object.keys(__app.aggCache.letters).length]`);
  assert.deepEqual([rounds, letters], [['affix', 'affix', 'affix'], 0]);
  await load();
  assert.equal(await run(`__app.settings.mode + __app.realSessions.length`), 'affix3', 'mode and rounds survive a reload');
  for (const tab of ['overview', 'trend', 'weakness', 'errors', 'records']) {
    const text = await run(`__app._updateSettings({ statsTab: '${tab}' }); __app.setView('stats'); document.querySelector('.spanel').innerText`);
    assert.equal(text.match(BROKEN)?.[0], undefined, tab);
  }
  await run(`__app.setView('practice'); pickTrack('zh-quanpin')`);
  assert.equal(await run(`[...document.getElementById('selMode').options].some(o => o.value === 'affix')`), false, 'English only');
});

const TRACKS = [['en'], ['zh-quanpin', 'quanpin'], ['zh-shuangpin', 'xiaohe'], ['code', 'code_cpp'], ['keys', 'keys_random']];

for (const lang of ['zh', 'en']) {
  await flow(`Results and statistics are complete on every track (${lang})`, async ({ run, load }) => {
    await run(`__app._updateSettings({ lang: '${lang}' })`);
    await load();
    for (const [track, scheme = ''] of TRACKS) {
      const result = await run(`(async () => {
        pickTrack('${track}', '${scheme}');
        for (let i = 0; i < 5; i++) { __app.startNewSession(); typeRound({ miss: 9, slow: { '(': 300, h: 150, e: 60 } }); await new Promise(r => setTimeout(r, 20)); }
        const panel = __app.dom.resultPanel;
        const empty = [...panel.querySelectorAll('.res-advice-body, h4, h4 + *')].filter(el => !el.textContent.trim()).length;
        return { text: panel.innerText, empty };
      })()`);
      assert.ok(result.text.length > 80, `${track}: result shown`);
      assert.equal(result.text.match(BROKEN)?.[0], undefined, `${track} result`);
      assert.equal(result.empty, 0, `${track}: empty result section`);
      for (const tab of ['overview', 'trend', 'weakness', 'errors', 'records']) {
        const text = await run(`__app._updateSettings({ statsTab: '${tab}' }); __app.setView('stats'); document.querySelector('.spanel').innerText`);
        assert.ok(text.length > 20, `${track} ${tab}`);
        assert.equal(text.match(BROKEN)?.[0], undefined, `${track} ${tab}`);
      }
      await run(`__app.setView('practice')`);
    }
    const overview = `__app._updateSettings({ statsTab: 'overview' }); __app.setView('stats'); document.querySelector('.spanel').innerText`;
    const before = await run(overview);
    await load();
    assert.equal(await run(overview), before, 'statistics after a reload');
  });
}

await flow('The first weak keys are revealed once, with the round that found them', async ({ run }) => {
  const seen = await run(`(async () => {
    const seen = [];
    for (let i = 0; i < 5; i++) {
      __app.startNewSession();
      typeRound({ miss: 9, slow: { r: 300, th: 200 } });
      await new Promise(r => setTimeout(r, 50));
      seen.push(__app.dom.statusLeft.textContent.includes('Calibration done'));
    }
    return seen;
  })()`);
  assert.equal(seen.filter(Boolean).length, 1, seen.join());
  assert.equal(seen.at(-1), false);
});

await flow('The display menu shows the pace of the round on screen', async ({ run }) => {
  const [before, menu, pace] = await run(`(() => {
    const open = () => { document.getElementById('bDisp').click(); const m = document.getElementById('dispMenu').textContent.match(/Auto (\\d+) WPM/)?.[1];
      document.getElementById('bDisp').click(); return Number(m); };
    typeRound(); const before = open();
    for (let i = 0; i < 4; i++) { __app.startNewSession(); typeRound(); }
    __app.startNewSession();
    return [before, open(), __app.engine.record.pace];
  })()`);
  assert.ok(before > 0);
  assert.equal(menu, pace);
});

await flow('Keystroke and summary exports match the history', async ({ run }) => {
  const [[csvName, csv], [jsonName, json], rounds] = await run(`(async () => {
    typeRound(); __app.startNewSession(); typeRound({ miss: 12 });
    pickTrack('zh-quanpin'); __app.startNewSession(); typeRound();
    await new Promise(r => setTimeout(r, 50));
    document.getElementById('bData').click();
    __files.length = 0;
    for (const b of document.querySelectorAll('#dataDialog .btn.primary ~ .btn')) b.click();
    return [...await Promise.all(__files.map(async f => [f.fileName, await f.text()])),
      __app.realSessions.map(s => [s.id, s.events.length])];
  })()`);
  assert.match(csvName, /keystrokes.*\.csv$/);
  assert.match(jsonName, /summary.*\.json$/);
  assert.equal(rounds.length, 3);
  assert.equal(csv.trim().split('\n').length - 1, rounds.reduce((n, r) => n + r[1], 0), 'one CSV line per keystroke');
  JSON.parse(json);
});

await flow('Backup buttons produce files that restore the same history', async ({ run, reset }) => {
  await run(`pickTrack('zh-quanpin'); typeRound(); __app.selectTrack('en'); typeRound(); __app._updateSettings({ paceLock: 85, highlightFocus: false });
    document.getElementById('bData').click();`);
  const files = await run(`(async () => {
    __files.length = 0;
    document.querySelector('#dataDialog .btn.primary').click();
    document.querySelector('.v2-compat-trigger').click();
    document.querySelector('.v2-compat-preview .primary').click();
    return Promise.all(__files.map(async f => [f.fileName, await f.text()]));
  })()`);
  assert.equal(files.length, 2);
  for (const [name, text] of files) {
    await reset();
    await run(`document.getElementById('bData').click(); drop('#dataDialog input[type=file]', [new Blob([${JSON.stringify(text)}])])`);
    const state = await run(`({ n: __app.realSessions.length, bad: __app.dataDialog.reportError, pace: __app.settings.paceLock, hl: __app.settings.highlightFocus })`);
    if (name.includes('v2')) assert.deepEqual([state.n, state.bad], [1, false], name);
    else assert.deepEqual(state, { n: 2, bad: false, pace: 85, hl: false }, name);
  }
});

await flow('A history beyond one file is split and restored from all parts at once', async ({ run }) => {
  const result = await run(`(async () => {
    typeRound();
    const base = __app.realSessions[0], last = base.events.at(-1);
    __app.realSessions = Array.from({ length: 1900 }, (_, i) => ({ ...base, id: 'h' + i, startedAt: base.startedAt - (1900 - i) * 60000,
      events: [...base.events, ...Array.from({ length: 270 - base.events.length }, () => ({ ...last, ft: 0 }))] }));
    document.getElementById('bData').click();
    __files.length = 0;
    document.querySelector('#dataDialog .btn.primary').click();
    const early = __app.settings.backupTs;
    for (let i = 0; i < 2; i++) document.querySelectorAll('.backup-parts button')[i].click();
    const names = __files.map(f => f.fileName), parts = __files.slice().reverse();
    await __app.repo.clearAll();
    __app.realSessions = [];
    __app.dataDialog.render();
    await drop('#dataDialog input[type=file]', parts);
    for (let i = 0; i < 100 && __app.realSessions.length < 1900; i++) await new Promise(r => setTimeout(r, 100));
    return { early, marked: __app.settings.backupTs > 0, names, restored: __app.realSessions.length, bad: __app.dataDialog.reportError, stored: (await __app.repo.loadAllSessions()).length };
  })()`);
  assert.deepEqual([result.early, result.marked], [0, true], 'backed up only after every part');
  assert.deepEqual(result.names.map(n => n.match(/-\dof\d\.json$/)?.[0]), ['-1of2.json', '-2of2.json']);
  assert.deepEqual([result.restored, result.stored, result.bad], [1900, 1900, false]);
});

await flow('The Chinese caret stays on the typed row at spaces', async ({ run }) => {
  for (const rubyLayout of ['pinyin_top', 'hanzi_top']) {
    const [before, at] = await run(`(async () => {
      pickTrack('zh-quanpin');
      __app._updateSettings({ rubyLayout: '${rubyLayout}' });
      __app.practiceView.applyRubySettings();
      __app.startNewSession();
      const space = __app.engine.record.text.indexOf(' ');
      const caret = async () => { await new Promise(r => setTimeout(r, 700)); const c = document.querySelector('.caret-main').getBoundingClientRect(); return [c.top, c.width]; };
      typeRound({ stop: space - 1 });
      const before = await caret();
      typeRound({ stop: space });
      return [before, await caret()];
    })()`);
    assert.ok(Math.abs(before[0] - at[0]) <= 1, `${rubyLayout}: caret jumps from ${before[0]} to ${at[0]}`);
    assert.ok(at[1] >= 6, `${rubyLayout}: caret width ${at[1]}`);
  }
});

await flow('No page scrolls sideways between phone and wide desktop', async ({ run, size }) => {
  await run(`__app.enterDemoMode()`);
  for (const width of [390, 800, 1280, 1920]) {
    await size(width, 800);
    for (const tab of ['practice', 'overview', 'trend', 'weakness', 'errors', 'records']) {
      await run(tab === 'practice' ? `__app.setView('practice')` : `__app._updateSettings({ statsTab: '${tab}' }); __app.setView('stats')`);
      assert.equal(await run('document.documentElement.scrollWidth > innerWidth'), false, `${tab} at ${width}px`);
    }
  }
  await size(1280, 800);
});

await page.close();
console.log(`Browser flows: ${passed} passed, ${failed} failed.`);
if (failed) process.exit(1);
