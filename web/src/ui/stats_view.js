import { bankKey } from '../storage/settings.js';
import {compareImpact} from '../core/metrics_engine.js';
import {capabilities} from '../core/canonical_v3.js';
import { STATS_RANGES, isAdaptiveSession, isAccOk, MAX_MANUAL_FOCUS } from '../core/constants.js';
import {
defaultSchemeForTrack,
weaknessSubTabsForTrack,
} from '../core/canonical_v3.js';
import {
EngineV3,
aggregate,
computeImpact,
extractDrillWords,
filterSessions,
} from '../core/metrics_engine.js';
import { computeFocusStatus, rankImpact } from '../core/adaptive_engine.js';
import { generateDrillV3 } from '../core/session_gen.js';
import { visibleChar, bigramCategory, relationKind } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';
import { renderTrendView } from './trend_chart.js';
import { renderScatterSection } from './scatter_plot.js';
import { schemeLabel } from './deck_picker.js';
const TABS = ['overview', 'trend', 'weakness', 'errors', 'records'];
const CODE_ERROR_KEYS = ['shift_missed', 'shift_extra', 'bracket_mismatch', 'same_hand_shift'];
function friendlyFocusLabel(st) {
  if (!st) return '';
  if (st.phase === 'Done') return t('focus.state_mastered');
  if (st.phase === 'PendingVerify' || st.phase === 'ReviewDue') return t('focus.state_retest');
  return t('focus.state_practicing');
}
const MODE_FILTERS = ['all', 'letter', 'bigram', 'test', 'custom'];
const ERROR_KINDS = ['ahead', 'repeat', 'samefinger', 'adjacent', 'samehand', 'crosshand', 'other'];
const PHONETIC_GROUPS = ['flat_retroflex', 'front_back_nasal', 'initial_nl', 'initial_fh'];
const PHASE_TO_STATE = {
Active: 'active',
PendingVerify: 'pending_verify',
Done: 'done',
ReviewDue: 'review_due',
Relapsed: 'relapsed',
};
const ZH_INITIALS = ['b','p','m','f','d','t','n','l','g','k','h','j','q','x','zh','ch','sh','r','z','c','s','y','w','∅'];
const ZH_FINALS = ['a','o','e','i','u','v','ai','ei','ui','ao','ou','iu','ie','ve','er','an','en','in','un','vn','ang','eng','ing','ong','ia','iao','ian','iang','iong','ua','uo','uai','uan','uang'];
function formatV3UnitLabel(id) {
if (id.startsWith('dim:')) {
const idx = Number(id.slice(4));
if (idx >= 0 && idx < ZH_INITIALS.length) return `${t('zh.diag.initial')}: ${ZH_INITIALS[idx]}`;
const fi = idx - ZH_INITIALS.length;
if (fi >= 0 && fi < ZH_FINALS.length) return `${t('zh.diag.final')}: ${ZH_FINALS[fi]}`;
return id;
}
if (id.startsWith('syl:')) return id.slice(4);
if (id.startsWith('final:')) {
const parts = id.split(':');
return `${(parts[1] || '').toUpperCase()} (${parts[2] || ''})`;
}
if (id.startsWith('in_syllable:')) return id.slice(12);
if (id.startsWith('cross_syllable:')) return id.slice(15);
return id;
}
function matchSubTabUnit(subTab, id) {
if(subTab==='symbols') return id.startsWith('sym:');
if(subTab==='operators') return id.startsWith('cpair:');
if(subTab==='shift') return id.startsWith('shift:');
if (subTab === 'keys') return id.length === 1;
if (subTab === 'initials_finals') return id.startsWith('dim:');
if (subTab === 'syllables') return id.startsWith('syl:');
if (subTab === 'key_slots') return id.startsWith('final:') || id.length === 1;
if (subTab === 'sp_pairs') return id.startsWith('in_syllable:');
if (subTab === 'cross_char') return id.startsWith('cross_syllable:');
return false;
}
const REPLAY_SPEEDS = [0.5, 1, 2, 4];
const LETTER_MIN_N = 10;
const TABLE_COLLAPSE_LIMIT = 60;
const BIGRAM_SCATTER_TOP = 40;
const RECORD_OVERSCAN = 8;
const SVG_NS = 'http://www.w3.org/2000/svg';
function makeNavIconSvg(tab) {
const mk = (tag, attrs) => {
const el = document.createElementNS(SVG_NS, tag);
for (const [k, v] of Object.entries(attrs)) el.setAttribute(k, String(v));
return el;
};
const svg = mk('svg', {
class: 'snav-ico',
width: 15,
height: 15,
viewBox: '0 0 15 15',
fill: 'none',
stroke: 'currentColor',
'stroke-width': 1.6,
'stroke-linecap': 'round',
'stroke-linejoin': 'round',
'aria-hidden': 'true',
});
if (tab === 'overview') {
for (const [x, y] of [
[1.75, 1.75],
[8.5, 1.75],
[1.75, 8.5],
[8.5, 8.5],
]) {
svg.appendChild(mk('rect', { x, y, width: 4.75, height: 4.75, rx: 1.2 }));
}
} else if (tab === 'trend') {
svg.appendChild(mk('polyline', { points: '1.75,11.25 5.25,7.5 8.25,9.5 13.25,3.75' }));
svg.appendChild(mk('polyline', { points: '10.25,3.75 13.25,3.75 13.25,6.75' }));
} else if (tab === 'weakness' || tab === 'letters') {
svg.setAttribute('stroke-width', '1.5');
svg.appendChild(mk('path', { d: 'M2 5.2 V3.2 Q2 2 3.2 2 H5.2' }));
svg.appendChild(mk('path', { d: 'M9.8 2 H11.8 Q13 2 13 3.2 V5.2' }));
svg.appendChild(mk('path', { d: 'M13 9.8 V11.8 Q13 13 11.8 13 H9.8' }));
svg.appendChild(mk('path', { d: 'M5.2 13 H3.2 Q2 13 2 11.8 V9.8' }));
svg.appendChild(mk('circle', { cx: 7.5, cy: 7.5, r: 1.85, fill: 'currentColor', stroke: 'none' }));
} else if (tab === 'bigrams') {
svg.appendChild(mk('rect', { x: 1.5, y: 2, width: 7.2, height: 7.2, rx: 1.8 }));
svg.appendChild(mk('rect', { x: 6.3, y: 5.8, width: 7.2, height: 7.2, rx: 1.8 }));
} else if (tab === 'errors') {
svg.appendChild(mk('circle', { cx: 7.5, cy: 7.5, r: 5.75 }));
svg.appendChild(mk('line', { x1: 7.5, y1: 4.6, x2: 7.5, y2: 7.9 }));
svg.appendChild(mk('circle', { cx: 7.5, cy: 10.4, r: 0.9, fill: 'currentColor', stroke: 'none' }));
} else if (tab === 'records') {
for (const y of [3.5, 7.5, 11.5]) {
svg.appendChild(mk('line', { x1: 4.75, y1: y, x2: 13.25, y2: y }));
svg.appendChild(mk('circle', { cx: 2.1, cy: y, r: 0.95, fill: 'currentColor', stroke: 'none' }));
}
}
return svg;
}
function formatDateTime(ms) {
if (!ms) return '\u2014';
const d = new Date(ms);
const pad = (n) => String(n).padStart(2, '0');
return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
}
function makeInlineBarCell(text, ratio) {
const wrap = document.createElement('span');
wrap.className = 'tbl-bar-cell';
const val = document.createElement('span');
val.className = 'tnum';
val.textContent = text;
const track = document.createElement('span');
track.className = 'bar-track';
const bar = document.createElement('span');
bar.className = 'bar';
const pct = Math.max(0, Math.min(100, (Number.isFinite(ratio) ? ratio : 0) * 100));
bar.style.width = `${pct.toFixed(1)}%`;
track.appendChild(bar);
wrap.appendChild(track);
wrap.appendChild(val);
return wrap;
}
export function probeProgress(sessions, summaries) {
const probes = sessions.filter(s => isAdaptiveSession(s) && !s.drill)
.map(s => summaries.get(s.id))
.filter(m => m?.probeChars >= 20 && Number.isFinite(m.probeSpeed ?? m.probeWpm) && Number.isFinite(m.probeAcc));
if (probes.length < 4) return null;
const k = Math.min(5, Math.floor(probes.length / 2));
const mean = (items, key) => items.reduce((sum, m) => sum + (key==='probeSpeed' ? m.probeSpeed??m.probeWpm : m[key]), 0) / k;
const delta = key => mean(probes.slice(-k), key) - mean(probes.slice(0, k), key);
return { k, wpmDelta: delta('probeSpeed'), accDelta: delta('probeAcc') * 100 };
}
export function tableRows(isLetter, agg, imp, minN, trends, layout) {
const raw = isLetter ? agg.letters : agg.bigrams;
const model = isLetter ? imp.letters : imp.bigrams;
const rows = [];
for (const [key, stat] of Object.entries(raw)) {
if (stat.n < minN || (isLetter ? !/^[a-z]$/.test(key) : key.length !== 2)) continue;
const item = model[key];
const trend = trends.get(key);
rows.push({
key, n: stat.n,
lat: stat.latN ? stat.latSum / stat.latN : null,
wordStart: stat.sLatN >= 3 ? stat.sLatSum / stat.sLatN : null,
y: 100 * stat.err / stat.n,
x: item?.latN > 0 && Number.isFinite(item.exLatSigned) ? item.exLatSigned : null,
impact: item?.impact ?? 0,
cat: isLetter ? null : item?.cat ?? bigramCategory(key[0], key[1], layout),
trend: trend?.change ?? null,
deltaMs: trend?.deltaMs,
});
}
return rows;
}
export class StatsView {
constructor(
rootEl,
{
getSessions,
getSummaries,
getSettings,
getCustomDecks,
getV3Engine,
getActiveFocus,
getManualList,
historyCache,
getGlobalImpact,
isDemoMode,
onUpdateSettings,
onTogglePin,
onClearPins,
onOpenDetail,
onStartDrill,
onDeleteSession,
onEnterDemo,
onBackToPractice,
showTip,
hideTip,
}
) {
this.root = rootEl;
this.historyCache = historyCache;
this.getGlobalImpact = getGlobalImpact;
this.recordRowHeight = parseFloat(getComputedStyle(document.documentElement).getPropertyValue('--record-row-h'));
this.getSessions = getSessions;
this.getSummaries = getSummaries;
this.getSettings = getSettings;
this.getCustomDecks = getCustomDecks || (() => []);
this.getV3Engine = getV3Engine || null;
this.getActiveFocus = getActiveFocus || (() => []);
this.getManualList = getManualList || null;
this.isDemoMode = isDemoMode;
this.onUpdateSettings = onUpdateSettings;
this.onTogglePin = onTogglePin;
this.onClearPins = onClearPins;
this.onOpenDetail = onOpenDetail;
this.onStartDrill = onStartDrill;
this.onDeleteSession = onDeleteSession;
this.onEnterDemo = onEnterDemo;
this.onBackToPractice = onBackToPractice;
this.showTip = showTip;
this.hideTip = hideTip;
this.scopeTrack = null;
this.scopeLayout = 'all';
this.scopeDeck = 'standard';
this.weaknessSubTab = null;
this.activeReplayTimer = null;
this.activeDisposers = [];
this.pendingScrollTop = null;
this.trendState = {
activeMetric: 'wpm',
zoomStart: null,
zoomEnd: null,
pinnedIdx: null,
isFullRange: true,
lastTotal: null,
};
this.selectedRecordId = null;
this.pendingDeleteId = null;
this.deleting = false;
this.showAllLetters = false;
this.showAllBigrams = false;
this.tableSort = {
letter: { col: 'impact', dir: -1 },
bigram: { col: 'impact', dir: -1 },
};
this.activeScatterMode = null;
this.activeScatterCtrl = null;
this.activeFocusButtons = new Map();
this.activeFocusChips = new Map();
}
_stopRecordReplay() {
if (this.activeReplayTimer != null) {
clearTimeout(this.activeReplayTimer);
this.activeReplayTimer = null;
}
}
_disposeActive() {
this._stopRecordReplay();
if (this.hideTip) this.hideTip();
for (const fn of this.activeDisposers) {
try {
fn();
} catch (_) {
}
}
this.activeDisposers = [];
}
teardown() {
this._disposeActive();
this.pendingDeleteId = null;
this.activeScatterMode = null;
this.activeScatterCtrl = null;
this.activeFocusButtons.clear();
this.activeFocusChips.clear();
}
_manualListFor(mode, scope = null) {
if (this.getManualList) return this.getManualList(mode, scope) || [];
const settings = this.getSettings();
return mode === 'letter' ? settings.manualLetter || [] : settings.manualBigram || [];
}
/**
* Updates scatter plot header, SVG dots, and table Focus buttons in-place
* without tearing down the DOM or shifting scroll position.
*/
refreshFocusState(mode) {
if (this.activeScatterMode !== mode || !this.activeScatterCtrl) {
this.render();
return;
}
const manualList = this._manualListFor(mode, this.activeScatterScope);
const activeFocusList = this.getActiveFocus(mode) || [];
const manualSet = new Set(manualList);
this.activeScatterCtrl.updateFocus(manualList, activeFocusList);
for (const [key, btn] of this.activeFocusButtons.entries()) {
const on = manualSet.has(key);
btn.classList.toggle('on', on);
btn.textContent = on ? '\u2713' : '+';
btn.setAttribute('aria-pressed', String(on));
}
for (const [key, chip] of this.activeFocusChips.entries()) {
chip.classList.toggle('on', manualSet.has(key));
}
}
render() {
this._disposeActive();
this.activeScatterMode = null;
this.activeScatterCtrl = null;
this.activeFocusButtons.clear();
this.activeFocusChips.clear();
const allSessions = this.getSessions();
const summaries = this.getSummaries();
const settings = this.getSettings();
let activeTab = settings.statsTab || 'overview';
if (activeTab === 'letters' || activeTab === 'bigrams') {
this.weaknessSubTab = activeTab;
activeTab = 'weakness';
this.onUpdateSettings({ statsTab: 'weakness' });
} else if (!TABS.includes(activeTab)) {
activeTab = 'overview';
}
const trackSet = new Set();
const layoutSet = new Set();
const deckMap = new Map();
for (const s of allSessions) {
if (!s) continue;
trackSet.add(s.track || 'en');
layoutSet.add(s.layout || 'qwerty');
if (s.bankId) {
const isSb = s.source === 'sandbox';
const id=bankKey({id:s.bankId,hash:s.bankHash});
if (!deckMap.has(id)) {
const found = this.getCustomDecks().find((d) => bankKey(d) === id);
deckMap.set(id, { id, name: found?.name || s.bankId, sandbox: isSb });
}
}
}
for (const d of this.getCustomDecks()) {
if (d && d.id && !deckMap.has(bankKey(d))) {
deckMap.set(bankKey(d), { id: bankKey(d), name: d.name || d.id, sandbox: Boolean(d.sandbox) });
}
}
const presentTracks = ['en', 'zh-quanpin', 'zh-shuangpin','code'].filter((tr) => trackSet.has(tr));
const presentLayouts = [...layoutSet];
const curTrack = settings.track || 'en';
const defaultTrack = trackSet.has(curTrack) ? curTrack : 'all';
// Visiting the empty page must not lock the scope to "all" before the first round exists.
if (this.scopeTrack === null || (this.scopePending && trackSet.size)) this.scopeTrack = defaultTrack;
this.scopePending = !trackSet.size;
if (this.scopeTrack !== 'all' && !trackSet.has(this.scopeTrack)) this.scopeTrack = 'all';
if (this.scopeLayout !== 'all' && !layoutSet.has(this.scopeLayout)) this.scopeLayout = 'all';
if (this.scopeDeck !== 'standard' && this.scopeDeck !== 'builtin' && !deckMap.has(this.scopeDeck)) {
this.scopeDeck = 'standard';
}
const selectedDeckMeta = deckMap.get(this.scopeDeck) || null;
const isSandboxView = Boolean(selectedDeckMeta?.sandbox);
const scopedAll = allSessions.filter((s) => {
const tr = s.track || 'en';
const ly = s.layout || 'qwerty';
if (this.scopeTrack !== 'all' && tr !== this.scopeTrack) return false;
if (this.scopeLayout !== 'all' && ly !== this.scopeLayout) return false;
if (this.scopeDeck === 'standard') {
if (s.source === 'sandbox') return false;
} else if (this.scopeDeck === 'builtin') {
if (s.source === 'sandbox' || s.bankId) return false;
} else if (bankKey({id:s.bankId,hash:s.bankHash}) !== this.scopeDeck) {
return false;
}
return true;
});
const scoped = filterSessions(scopedAll, settings.statsRange, 'all');
const filteredTracks = [...new Set(scoped.map((s) => s.track || 'en'))];
const effectiveTrack = this.scopeTrack !== 'all'
? this.scopeTrack
: filteredTracks.length === 1
? filteredTracks[0]
: 'multi';
const localFiltered =
activeTab === 'trend' || activeTab === 'records'
? filterSessions(scoped, 'all', settings.statsMode || 'all')
: scoped;
this.root.replaceChildren();
const layout = document.createElement('div');
layout.className = 'slayout';
const snav = document.createElement('nav');
snav.className = 'snav';
snav.setAttribute('aria-label', t('nav.stats'));
for (const tab of TABS) {
const b = document.createElement('button');
b.type = 'button';
b.className = `snav-btn${activeTab === tab ? ' on' : ''}`;
b.dataset.tab = tab;
if (activeTab === tab) b.setAttribute('aria-current', 'page');
b.appendChild(makeNavIconSvg(tab));
const lbl = document.createElement('span');
lbl.textContent = t(`stats.tab.${tab}`);
b.appendChild(lbl);
b.addEventListener('click', () => {
if (activeTab === tab) return;
this.pendingDeleteId = null;
this.onUpdateSettings({ statsTab: tab });
this.render();
});
snav.appendChild(b);
}
const escHint = document.createElement('div');
escHint.className = 'snav-esc';
const escKbd = document.createElement('kbd');
escKbd.className = 'snav-kbd';
escKbd.textContent = 'Esc';
const escTxt = document.createElement('span');
escTxt.textContent = t('nav.esc_back_label');
escHint.appendChild(escKbd);
escHint.appendChild(escTxt);
snav.appendChild(escHint);
layout.appendChild(snav);
const panel = document.createElement('div');
panel.className = 'spanel';
layout.appendChild(panel);
this.root.appendChild(layout);
const filterBar = document.createElement('div');
filterBar.className = 'sfilter';
const resetZoom = () => {
this.pendingDeleteId = null;
this.trendState.zoomStart = null;
this.trendState.zoomEnd = null;
this.trendState.pinnedIdx = null;
this.trendState.isFullRange = true;
};
if (presentTracks.length >= 2) {
const trackSel = document.createElement('select');
trackSel.className = 'sel-sm';
trackSel.dataset.scope = 'track';
trackSel.setAttribute('aria-label', t('filter.track_label'));
for (const [val, lbl] of [
['all', t('filter.track_all')],
...presentTracks.map((tr) => [tr, t(`track.${tr}`)]),
]) {
const opt = document.createElement('option');
opt.value = val;
opt.textContent = lbl;
opt.selected = this.scopeTrack === val;
trackSel.appendChild(opt);
}
trackSel.addEventListener('change', () => {
resetZoom();
this.scopeTrack = trackSel.value;
this.weaknessSubTab = null;
this.render();
});
filterBar.appendChild(trackSel);
}
if (presentLayouts.length >= 1) {
const layoutSel = document.createElement('select');
layoutSel.className = 'sel-sm';
layoutSel.dataset.scope = 'layout';
layoutSel.setAttribute('aria-label', t('filter.layout_label'));
for (const [val, lbl] of [
['all', t('filter.layout_all')],
...presentLayouts.map((ly) => [ly, t(`layout.${ly.replace('-', '_')}`)]),
]) {
const opt = document.createElement('option');
opt.value = val;
opt.textContent = lbl;
opt.selected = this.scopeLayout === val;
layoutSel.appendChild(opt);
}
layoutSel.addEventListener('change', () => {
resetZoom();
this.scopeLayout = layoutSel.value;
this.render();
});
filterBar.appendChild(layoutSel);
}
const deckSel = document.createElement('select');
deckSel.className = 'sel-sm';
deckSel.dataset.scope = 'deck';
deckSel.setAttribute('aria-label', t('filter.deck_label'));
const deckOpts = [
['standard', t('filter.deck_all')],
['builtin', t('source.builtin')],
...[...deckMap.values()].map((d) => [d.id, d.sandbox ? `${d.name} (${t('deck.sandbox_tag')})` : d.name]),
];
for (const [val, lbl] of deckOpts) {
const opt = document.createElement('option');
opt.value = val;
opt.textContent = lbl;
opt.selected = this.scopeDeck === val;
deckSel.appendChild(opt);
}
deckSel.addEventListener('change', () => {
resetZoom();
this.scopeDeck = deckSel.value;
this.render();
});
filterBar.appendChild(deckSel);
if (isSandboxView) {
const sbPill = document.createElement('span');
sbPill.className = 'sandbox-pill';
sbPill.textContent = t('stats.sandbox_view');
filterBar.appendChild(sbPill);
}
const rangeSel = document.createElement('select');
rangeSel.className = 'sel-sm';
rangeSel.dataset.scope = 'range';
rangeSel.setAttribute('aria-label', t('filter.range_label'));
for (const r of STATS_RANGES) {
const opt = document.createElement('option');
opt.value = r;
opt.textContent = t(`filter.${r}`);
opt.selected = settings.statsRange === r;
rangeSel.appendChild(opt);
}
rangeSel.addEventListener('change', () => {
resetZoom();
this.onUpdateSettings({ statsRange: rangeSel.value });
this.render();
});
filterBar.appendChild(rangeSel);
const countEl = document.createElement('span');
countEl.className = 'sub tnum sfilter-count';
countEl.textContent = t('stats.filter_matched', { n: localFiltered.length, total: allSessions.length });
filterBar.appendChild(countEl);
const isFiltered =
this.scopeTrack !== defaultTrack ||
this.scopeLayout !== 'all' ||
this.scopeDeck !== 'standard' ||
settings.statsRange !== 'all' ||
settings.statsMode !== 'all';
if (isFiltered) {
const resetBtn = document.createElement('button');
resetBtn.type = 'button';
resetBtn.className = 'btn btn-sm';
resetBtn.textContent = t('stats.filter_reset');
resetBtn.addEventListener('click', () => {
resetZoom();
this.scopeTrack = defaultTrack;
this.scopeLayout = 'all';
this.scopeDeck = 'standard';
this.onUpdateSettings({ statsRange: 'all', statsMode: 'all' });
this.render();
});
filterBar.appendChild(resetBtn);
}
panel.appendChild(filterBar);
if (activeTab === 'trend' || activeTab === 'records') {
const srcBar = document.createElement('div');
srcBar.className = 'sfilter-local';
const srcLbl = document.createElement('span');
srcLbl.className = 'sub';
srcLbl.textContent = t('filter.source_label');
const modeSel = document.createElement('select');
modeSel.className = 'sel-sm';
modeSel.dataset.scope = 'source';
modeSel.setAttribute('aria-label', t('filter.source_label'));
for (const m of MODE_FILTERS) {
const opt = document.createElement('option');
opt.value = m;
opt.textContent = t(`mode.${m}`);
opt.selected = (settings.statsMode || 'all') === m;
modeSel.appendChild(opt);
}
modeSel.addEventListener('change', () => {
resetZoom();
this.onUpdateSettings({ statsMode: modeSel.value });
this.render();
});
srcBar.appendChild(srcLbl);
srcBar.appendChild(modeSel);
panel.appendChild(srcBar);
}
if (!localFiltered.length) {
const empty = document.createElement('div');
empty.className = 'box empty-state';
const h3 = document.createElement('h3');
h3.textContent = t('stats.empty_title');
const p = document.createElement('p');
p.className = 'desc';
p.textContent = t('stats.empty_desc');
empty.appendChild(h3);
empty.appendChild(p);
if (!this.isDemoMode() && !allSessions.length) {
const startBtn = document.createElement('button');
startBtn.type = 'button';
startBtn.className = 'btn primary';
startBtn.textContent = t('stats.start_practice');
startBtn.addEventListener('click', () => this.onBackToPractice());
const demoBtn = document.createElement('button');
demoBtn.type = 'button';
demoBtn.className = 'btn';
demoBtn.textContent = t('demo.try_sample');
demoBtn.addEventListener('click', () => this.onEnterDemo());
const emptyActs = document.createElement('div');
emptyActs.className = 'empty-acts';
emptyActs.append(startBtn, demoBtn);
empty.appendChild(emptyActs);
}
panel.appendChild(empty);
return;
}
const cache = scoped.length === allSessions.length && effectiveTrack === 'en' ? this.historyCache : null;
const imp = computeImpact(scoped, cache);
const agg = cache ? cache.aggregate() : aggregate(scoped);
const detailSnapshot = { sessions: scoped, impact: imp, track: effectiveTrack === 'multi' ? 'en' : effectiveTrack };
if (activeTab === 'overview') {
this._renderOverview(panel, scoped, summaries, agg, imp, detailSnapshot, effectiveTrack, filteredTracks);
} else if (activeTab === 'trend') {
if (effectiveTrack === 'multi' && filteredTracks.length >= 2) {
const crossTrend = document.createElement('div');
crossTrend.className = 'box cross-track-box';
const p = document.createElement('p');
p.className = 'desc';
p.textContent = t('trend.cross_track_hint');
crossTrend.appendChild(p);
panel.appendChild(crossTrend);
} else {
const trendCtrl = renderTrendView(panel, {
sessions: localFiltered,
summaries,
basis: settings.basis,
targetAcc: settings.targetAcc,
track: effectiveTrack,
state: this.trendState,
onBasisChange: (nextBasis) => {
this.onUpdateSettings({ basis: nextBasis });
this.render();
},
showTip: this.showTip,
hideTip: this.hideTip,
});
if (trendCtrl && trendCtrl.destroy) {
this.activeDisposers.push(trendCtrl.destroy);
}
}
} else if (activeTab === 'weakness') {
this._renderWeakness(panel, scoped, agg, imp, detailSnapshot, effectiveTrack, filteredTracks);
} else if (activeTab === 'errors') {
this._renderErrors(panel, agg, detailSnapshot, scoped, effectiveTrack);
} else if (activeTab === 'records') {
this._renderRecords(panel, localFiltered, summaries);
}
}
_renderOverview(container, sessions, summaries, agg, imp, detailSnapshot, effectiveTrack = 'en', filteredTracks = ['en']) {
let wpmSum = 0;
let wpmCount = 0;
let bestWpm = 0;
let cpmSum = 0;
let cpmCount = 0;
let bestCpm = 0;
let zhCharsTotal = 0;
let zhKeysTotal = 0;
let totalKeystrokes = 0;
let totalFirstTryOk = 0;
let totalDurMs = 0;
let totalHes = 0;
let iqrSum = 0;
let iqrCount = 0;
for (const s of sessions) {
const sum = summaries.get(s.id);
if (!sum) continue;
if (Number.isFinite(sum.wpm)) {
wpmSum += sum.wpm;
wpmCount++;
if (sum.wpm > bestWpm) bestWpm = sum.wpm;
}
if (sum.speedUnit!=='Wpm' && sum.durationMs > 0) {
const cpm = sum.speed;
cpmSum += cpm;
cpmCount++;
if (cpm > bestCpm) bestCpm = cpm;
zhCharsTotal += sum.completedUnits;
zhKeysTotal += sum.keysPerUnit*sum.completedUnits;
}
if (Number.isFinite(sum.durationMs)) totalDurMs += sum.durationMs;
if (Number.isFinite(sum.hesitations)) totalHes += sum.hesitations;
const nKeys = Number.isFinite(sum.keys) && sum.keys > 0
? sum.keys
: Array.isArray(s.events)
? s.events.filter((e) => e && e.ft && !e.bs).length
: 0;
if (nKeys > 0) {
totalKeystrokes += nKeys;
if (Number.isFinite(sum.acc)) {
totalFirstTryOk += sum.acc * nKeys;
}
}
if (sum.rhythmIqr > 0 && Number.isFinite(sum.rhythmIqr)) {
iqrSum += sum.rhythmIqr;
iqrCount++;
}
}
const n = sessions.length;
const avgWpm = wpmCount ? wpmSum / wpmCount : 0;
const avgCpm = cpmCount ? cpmSum / cpmCount : 0;
const avgKpc = zhCharsTotal > 0 ? zhKeysTotal / zhCharsTotal : 0;
const avgAcc = totalKeystrokes > 0 ? (totalFirstTryOk / totalKeystrokes) * 100 : 0;
const avgIqrPct = iqrCount ? Math.round((iqrSum / iqrCount) * 100) : 0;
const targetAcc = this.getSettings().targetAcc;
const accOk = isAccOk(avgAcc / 100, targetAcc);
const totalMin = Math.max(1, Math.round(totalDurMs / 60000));
const avgHes = n ? (totalHes / n).toFixed(1) : '0.0';
const meanLatText = agg && agg.meanLat > 0 ? `${Math.round(agg.meanLat)} ms` : '\u2014';
const startDeltaText =
agg && agg.startLat > 0 && agg.meanLat > 0
? t('overview.word_start_delta', { ms: Math.max(0, Math.round(agg.startLat - agg.meanLat)) })
: '';
if (effectiveTrack === 'multi' && filteredTracks.length >= 2) {
const crossBox = document.createElement('div');
crossBox.className = 'box cross-track-box';
const head = document.createElement('div');
head.className = 'row2';
head.style.justifyContent = 'space-between';
const title = document.createElement('h4');
title.style.margin = '0';
title.textContent = t('stats.cross_track_title');
const badge = document.createElement('span');
badge.className = 'tag';
badge.textContent = `${filteredTracks.length} ${t('filter.track_label')}`;
head.appendChild(title);
head.appendChild(badge);
crossBox.appendChild(head);
const desc = document.createElement('p');
desc.className = 'desc';
desc.textContent = t('stats.cross_track_desc');
crossBox.appendChild(desc);
const kpiRow = document.createElement('div');
kpiRow.className = 'kpi-grid';
const addCrossKpi = (lbl, val, sub = '') => {
const c = document.createElement('div');
c.className = 'ov-kpi';
const v = document.createElement('div');
v.className = 'kpi-val tnum';
v.textContent = val;
const l = document.createElement('div');
l.className = 'sub';
l.textContent = lbl;
c.appendChild(v);
c.appendChild(l);
if (sub) {
const sEl = document.createElement('div');
sEl.className = 'sub tnum';
sEl.textContent = sub;
c.appendChild(sEl);
}
kpiRow.appendChild(c);
};
addCrossKpi(t('overview.sessions'), String(n), t('overview.total_min', { min: totalMin }));
addCrossKpi(t('overview.avg_acc'), `${avgAcc.toFixed(1)}%`, t('overview.target_acc', { pct: targetAcc }));
addCrossKpi(t('metric.samples'), String(totalKeystrokes));
addCrossKpi(t('overview.inword_lat'), meanLatText);
crossBox.appendChild(kpiRow);
const trRow = document.createElement('div');
trRow.className = 'row2';
trRow.style.marginTop = '10px';
for (const tr of filteredTracks) {
const cnt = sessions.filter((s) => (s.track || 'en') === tr).length;
const btn = document.createElement('button');
btn.type = 'button';
btn.className = 'btn btn-sm';
btn.textContent = `${t(`track.${tr}`)} (${cnt})`;
btn.addEventListener('click', () => {
this.scopeTrack = tr;
this.weaknessSubTab = null;
this.render();
});
trRow.appendChild(btn);
}
crossBox.appendChild(trRow);
container.appendChild(crossBox);
return;
}
const caps = capabilities(effectiveTrack);
const isZh = Boolean(caps.isChinese);
const isCode = Boolean(caps.isCode);
const kpiBox = document.createElement('div');
kpiBox.className = 'box';
const kpiRow = document.createElement('div');
kpiRow.className = 'ov-kpi-row';
const addKpi = (lbl, val, subTxt = '', valCls = '') => {
const item = document.createElement('div');
item.className = 'ov-kpi';
const v = document.createElement('div');
v.className = `kpi-val tnum${valCls ? ' ' + valCls : ''}`;
v.textContent = val;
const l = document.createElement('div');
l.className = 'sub';
l.textContent = lbl;
item.appendChild(v);
item.appendChild(l);
if (subTxt) {
const d = document.createElement('div');
d.className = 'sub tnum';
d.textContent = subTxt;
item.appendChild(d);
}
kpiRow.appendChild(item);
};
if (isZh) {
addKpi(
t('metric.cpm'),
avgCpm.toFixed(1),
avgKpc > 0 ? `${avgKpc.toFixed(2)} ${t('metric.kpc')}` : ''
);
} else if (isCode) {
addKpi(
t('metric.cpm_chars'),
avgCpm.toFixed(1)
);
} else {
addKpi(t('overview.avg_wpm'), avgWpm.toFixed(1), bestWpm > 0 ? t('overview.best_wpm', { wpm: Math.round(bestWpm) }) : '');
}
addKpi(t('overview.avg_acc'), `${avgAcc.toFixed(1)}%`, t('overview.target_acc', { pct: targetAcc }), accOk ? 'good' : '');
addKpi(t('overview.sessions'), String(n), t('overview.total_min', { min: totalMin }));
addKpi(t('overview.rhythm_iqr'), iqrCount ? `${avgIqrPct}%` : '\u2014', t('overview.avg_hes', { n: avgHes }));
addKpi(t('overview.inword_lat'), meanLatText, startDeltaText);
kpiBox.appendChild(kpiRow);
container.appendChild(kpiBox);
const progress = probeProgress(sessions, summaries);
if (progress) {
const { k, wpmDelta, accDelta } = progress;
const progBox = document.createElement('div');
progBox.className = 'box';
const h = document.createElement('h4');
h.textContent = t('overview.probe_window', { k });
progBox.appendChild(h);
const row = document.createElement('div');
row.className = 'row2';
row.style.gap = '24px';
const makeDelta = (lbl, val, unit, goodIfPositive) => {
const d = document.createElement('div');
const sign = val > 0 ? '+' : '';
const isGood = goodIfPositive ? val >= 0 : val <= 0;
const b = document.createElement('strong');
b.className = `tnum ${isGood ? 'good' : 'bad'}`;
b.textContent = `${sign}${val.toFixed(1)}${unit}`;
const s = document.createElement('span');
s.className = 'sub';
s.textContent = ` ${lbl}`;
d.appendChild(b);
d.appendChild(s);
return d;
};
const speedUnitLbl = isZh ? t('metric.cpm') : isCode ? t('metric.cpm_chars') : t('metric.wpm');
row.appendChild(makeDelta(speedUnitLbl, wpmDelta, '', true));
row.appendChild(makeDelta(t('metric.acc'), accDelta, t('overview.points'), true));
progBox.appendChild(row);
container.appendChild(progBox);
}
const settings = this.getSettings();
const isCrossTrack = effectiveTrack === 'multi' && filteredTracks.length >= 2;
const isZhTrack = (capabilities(effectiveTrack).isChinese || capabilities(effectiveTrack).isCode) && !isCrossTrack;
const isScopedSubset =
this.scopeDeck !== 'standard' ||
this.scopeLayout !== 'all';

if (!isCrossTrack && !isZhTrack) {
const focusBox = document.createElement('div');
focusBox.className = 'box';
const fh = document.createElement('h4');
fh.textContent = t('overview.focus_status');
focusBox.appendChild(fh);
const fGrid = document.createElement('div');
fGrid.className = 'focus-status-grid';
const focusHistory = isScopedSubset ? sessions : this.getSessions();
const focusImpact = isScopedSubset
? imp
: this.historyCache
? computeImpact(focusHistory, this.historyCache)
: this.getGlobalImpact?.() ?? computeImpact(focusHistory);
const focusCache = isScopedSubset ? null : this.historyCache;
const focusSnapshot = isScopedSubset ? detailSnapshot : { sessions: focusHistory, impact: focusImpact, track: 'en' };
const focusMaps = {
letter: computeFocusStatus('letter', focusHistory, focusImpact, focusCache),
bigram: computeFocusStatus('bigram', focusHistory, focusImpact, focusCache),
};
for (const mode of ['letter', 'bigram']) {
const isLetter = mode === 'letter';
const col = document.createElement('div');
col.className = 'focus-status-col';
const colTitle = document.createElement('strong');
colTitle.style.fontSize = '12.5px';
colTitle.textContent = isLetter ? t('stats.tab.letters') : t('stats.tab.bigrams');
col.appendChild(colTitle);
const items = Object.values(focusMaps[mode]);
if (!items.length) {
const empty = document.createElement('div');
empty.className = 'sub';
empty.textContent = t('overview.focus_none');
col.appendChild(empty);
} else {
for (const state of ['active', 'done', 'rest', 'past']) {
const row = document.createElement('div');
row.className = 'focus-status-row';
const lbl = document.createElement('span');
lbl.className = `focus-status-lbl st-${state}`;
lbl.textContent = t(`focus.${state}`);
row.appendChild(lbl);
const group = items.filter(st => st.status === state);
if (!group.length) row.appendChild(document.createTextNode('—'));
for (const st of group.slice(0, 6)) {
const chip = document.createElement('button');
chip.type = 'button';
chip.className = `focus-chip fc-${state}`;
const kEl = document.createElement('span');
kEl.className = 'fc-k';
kEl.textContent = st.key;
const dEl = document.createElement('span');
dEl.className = 'fc-d';
const before = st.startExcess == null ? '' : Math.round(st.startExcess) + ' → ';
dEl.textContent = before + Math.round(st.excess) + ' ms';
chip.append(kEl, dEl);
chip.addEventListener('click', () => this.onOpenDetail(isLetter, st.key, focusSnapshot));
row.appendChild(chip);
}
col.appendChild(row);
}
}
fGrid.appendChild(col);
}
focusBox.appendChild(fGrid);
container.appendChild(focusBox);
const grid = document.createElement('div');
grid.className = 'ov-three';
const appendJumpFooter = (box, labelKey, targetTab, subTab = null) => {
const foot = document.createElement('div');
foot.className = 'ov-col-foot';
const lnk = document.createElement('button');
lnk.type = 'button';
lnk.className = 'ov-jump-lnk';
lnk.dataset.jumpTab = subTab || targetTab;
lnk.textContent = t(labelKey);
lnk.addEventListener('click', () => {
if (subTab) this.weaknessSubTab = subTab;
this.onUpdateSettings({ statsTab: targetTab });
this.render();
});
foot.appendChild(lnk);
box.appendChild(foot);
};
const buildTopBox = (titleKey, isLetter, map, rawMap, focusMap, jumpKey, targetTab, subTab = null) => {
const box = document.createElement('div');
box.className = 'box';
const h = document.createElement('h4');
h.textContent = t(titleKey);
box.appendChild(h);
const ranked = rankImpact(isLetter ? 'letter' : 'bigram', imp)
.slice(0, 5)
.map(({ key }) => map[key]);
if (!ranked.length) {
const empty = document.createElement('div');
empty.className = 'sub';
empty.textContent = t('detail.no_data');
box.appendChild(empty);
appendJumpFooter(box, jumpKey, targetTab, subTab);
return box;
}
const tbl = document.createElement('table');
tbl.className = 'tbl';
for (const item of ranked) {
const tr = document.createElement('tr');
tr.className = 'click';
tr.addEventListener('click', () => this.onOpenDetail(isLetter, item.key, detailSnapshot));
const tdKey = document.createElement('td');
const chip = document.createElement('span');
chip.className = 'focus-chip';
chip.textContent = item.key;
tdKey.appendChild(chip);
const st = focusMap && focusMap[item.key];
if (st && st.status) {
const pill = document.createElement('span');
pill.className = `ov-status-pill ${st.status}`;
pill.textContent = t(`focus.${st.status}`);
tdKey.appendChild(pill);
}
const raw = rawMap && rawMap[item.key];
const errRate =
raw && raw.n > 0
? raw.err / raw.n
: item.n > 0 && Number.isFinite(item.err)
? item.err / item.n
: 0;
const signedLat =
item.exLatSigned != null && Number.isFinite(item.exLatSigned)
? item.exLatSigned
: Number.isFinite(item.excess)
? item.excess
: 0;
const tdLat = document.createElement('td');
tdLat.className = 'tnum';
tdLat.textContent = `${signedLat >= 0 ? '+' : ''}${Math.round(signedLat)}ms`;
const tdErr = document.createElement('td');
tdErr.className = 'tnum sub';
tdErr.textContent = `${(errRate * 100).toFixed(1)}%`;
tr.appendChild(tdKey);
tr.appendChild(tdLat);
tr.appendChild(tdErr);
tbl.appendChild(tr);
}
box.appendChild(tbl);
appendJumpFooter(box, jumpKey, targetTab, subTab);
return box;
};
const buildTopErrorsBox = () => {
const box = document.createElement('div');
box.className = 'box';
const h = document.createElement('h4');
h.textContent = t('overview.top_errors');
box.appendChild(h);
const kinds = agg.errorKinds || {};
const totalErrs = Object.values(kinds).reduce((a, b) => a + b, 0);
const sorted = ERROR_KINDS.map((k) => ({ kind: k, count: kinds[k] || 0 }))
.filter((x) => x.count > 0)
.sort((a, b) => b.count - a.count)
.slice(0, 5);
if (!sorted.length || !totalErrs) {
const empty = document.createElement('div');
empty.className = 'sub';
empty.textContent = t('detail.no_data');
box.appendChild(empty);
appendJumpFooter(box, 'overview.all_errors', 'errors');
return box;
}
const tbl = document.createElement('table');
tbl.className = 'tbl';
for (const item of sorted) {
const tr = document.createElement('tr');
const tdName = document.createElement('td');
tdName.textContent = t(`err.${item.kind}`);
const tdStat = document.createElement('td');
tdStat.className = 'tnum sub';
tdStat.style.textAlign = 'right';
tdStat.textContent = `${item.count} \u00b7 ${((item.count / totalErrs) * 100).toFixed(0)}%`;
tr.appendChild(tdName);
tr.appendChild(tdStat);
tbl.appendChild(tr);
}
box.appendChild(tbl);
appendJumpFooter(box, 'overview.all_errors', 'errors');
return box;
};
grid.appendChild(
buildTopBox('overview.weakest_letters', true, imp.letters, agg.letters, focusMaps.letter, 'overview.all_letters', 'weakness', 'letters')
);
grid.appendChild(
buildTopBox('overview.weakest_bigrams', false, imp.bigrams, agg.bigrams, focusMaps.bigram, 'overview.all_bigrams', 'weakness', 'bigrams')
);
grid.appendChild(buildTopErrorsBox());
container.appendChild(grid);
} else if (isZhTrack) {
const zhPick = this._pickZhScope(sessions, effectiveTrack, settings);
const v3Eng = this.getV3Engine
? this.getV3Engine({ track: effectiveTrack, schemeId: zhPick.schemeId, layout: zhPick.layout, partitionId: zhPick.partitionId }, zhPick.sessions)
: null;
const v3Impact = v3Eng ? v3Eng.metrics.impact() : { units: {} };
const v3States = v3Eng ? v3Eng.states : {};
const stateEntries = Object.entries(v3States || {});
const focusBox = document.createElement('div');
focusBox.className = 'box';
const fh = document.createElement('h4');
fh.textContent = t('overview.focus_status');
focusBox.appendChild(fh);
if (!stateEntries.length) {
const empty = document.createElement('div');
empty.className = 'sub';
empty.textContent = t('overview.focus_none');
focusBox.appendChild(empty);
} else {
const wrap = document.createElement('div');
wrap.className = 'row2';
for (const [uid, st] of stateEntries.slice(0, 12)) {
const cls = st.flags?.resting ? 'rest' : PHASE_TO_STATE[st.phase] || 'active';
const chip = document.createElement('button');
chip.type = 'button';
chip.className = `focus-chip ${cls}`;
chip.textContent = `${formatV3UnitLabel(uid)} · ${t(`focus.${cls}`)}`;
chip.addEventListener('click', () =>
this.onOpenDetail(true, uid, { ...detailSnapshot, sessions: zhPick.sessions, track: effectiveTrack, v3Engine: v3Eng, v3Unit: v3Impact.units?.[uid], v3State: st })
);
wrap.appendChild(chip);
}
focusBox.appendChild(wrap);
}
container.appendChild(focusBox);

const weakBox = document.createElement('div');
weakBox.className = 'box';
const wh = document.createElement('h4');
wh.textContent = t('stats.tab.weakness');
weakBox.appendChild(wh);
const topUnits = Object.entries(v3Impact.units || {})
.filter(([id, u]) => u && u.hasSamples && /^(sym:|cpair:|syl:|dim:|final:|in_syllable:|cross_syllable:)/.test(id))
.map(([id, u]) => ({ id, u, score: u.savedSecPerK }))
.sort((a, b) => compareImpact(a.u,a.id,b.u,b.id))
.slice(0, 6);
if (!topUnits.length) {
const empty = document.createElement('div');
empty.className = 'sub';
empty.textContent = t('detail.no_data');
weakBox.appendChild(empty);
} else {
const tbl = document.createElement('table');
tbl.className = 'tbl';
for (const item of topUnits) {
const tr = document.createElement('tr');
tr.className = 'click';
tr.addEventListener('click', () =>
this.onOpenDetail(true, item.id, { ...detailSnapshot, sessions: zhPick.sessions, track: effectiveTrack, v3Engine: v3Eng, v3Unit: item.u, v3State: v3States[item.id] || null })
);
const tdK = document.createElement('td');
const chip = document.createElement('span');
chip.className = 'focus-chip';
chip.textContent = formatV3UnitLabel(item.id);
tdK.appendChild(chip);
const tdLat = document.createElement('td');
tdLat.className = 'tnum';
const ex = Math.round(item.u.latencyDeltaMs || 0);
tdLat.textContent = `${ex >= 0 ? '+' : ''}${ex}ms`;
const tdErr = document.createElement('td');
tdErr.className = 'tnum sub';
tdErr.textContent = `${((item.u.attempts > 0 ? item.u.errors / item.u.attempts : 0) * 100).toFixed(1)}%`;
tr.appendChild(tdK);
tr.appendChild(tdLat);
tr.appendChild(tdErr);
tbl.appendChild(tr);
}
weakBox.appendChild(tbl);
}
container.appendChild(weakBox);
}
}
_pickZhScope(sessions, track, settings) {
const zhList = sessions.filter((s) => (s.track || 'en') === track);
const pool = zhList.length ? zhList : sessions;
const schemes = new Set(pool.map((s) => s.schemeId || defaultSchemeForTrack(track)));
const layouts = new Set(pool.map((s) => s.layout || 'qwerty'));
const latest = pool[pool.length - 1] || null;
const preferredScheme = settings.schemeId && schemes.has(settings.schemeId)
? settings.schemeId
: (latest?.schemeId || defaultSchemeForTrack(track));
const preferredLayout = settings.layout && layouts.has(settings.layout)
? settings.layout
: (latest?.layout || settings.layout || 'qwerty');
const filtered = pool.filter((s) => {
const sc = s.schemeId || defaultSchemeForTrack(track);
const ly = s.layout || 'qwerty';
return sc === preferredScheme && ly === preferredLayout;
});
const basePool = filtered.length ? filtered : pool;
const sample = basePool[basePool.length - 1] || latest;
const partitionId = sample?.partitionId || (sample?.source === 'sandbox' ? sample?.bankHash || '' : '');
const finalSessions = basePool.filter((s) => {
const sp = s.partitionId || (s.source === 'sandbox' ? s.bankHash || '' : '');
return sp === partitionId;
});
return {
schemeId: preferredScheme,
layout: preferredLayout,
partitionId,
sessions: finalSessions,
multiSchemeOrLayout: schemes.size > 1 || layouts.size > 1,
};
}
_renderWeakness(container, sessions, agg, imp, detailSnapshot, effectiveTrack, filteredTracks) {
if (effectiveTrack === 'multi' && filteredTracks.length >= 2) {
const box = document.createElement('div');
box.className = 'box';
const p = document.createElement('p');
p.className = 'desc';
p.textContent = t('stats.weakness_hint_cross');
box.appendChild(p);
const row = document.createElement('div');
row.className = 'row2';
for (const tr of filteredTracks) {
const btn = document.createElement('button');
btn.type = 'button';
btn.className = 'btn btn-sm';
btn.textContent = t(`track.${tr}`);
btn.addEventListener('click', () => {
this.scopeTrack = tr;
this.weaknessSubTab = null;
this.render();
});
row.appendChild(btn);
}
box.appendChild(row);
container.appendChild(box);
return;
}
const track = effectiveTrack === 'multi' ? (filteredTracks[0] || 'en') : effectiveTrack;
const subTabs = weaknessSubTabsForTrack(track);
if (!this.weaknessSubTab || !subTabs.includes(this.weaknessSubTab)) {
this.weaknessSubTab = subTabs[0];
}
const subBar = document.createElement('div');
subBar.className = 'tabs weak-subtabs seg-tabs';
for (const st of subTabs) {
const b = document.createElement('button');
b.type = 'button';
b.className = `tab${this.weaknessSubTab === st ? ' on' : ''}`;
b.dataset.subtab = st;
b.textContent = t(`stats.sub_${st}`);
b.addEventListener('click', () => {
if (this.weaknessSubTab === st) return;
this.weaknessSubTab = st;
this.render();
});
subBar.appendChild(b);
}
container.appendChild(subBar);
const settings = this.getSettings();
if (track === 'en') {
const isLetter = this.weaknessSubTab === 'letters';
const mode = isLetter ? 'letter' : 'bigram';
const selDeck = this.scopeDeck !== 'standard' && this.scopeDeck !== 'builtin'
? this.getCustomDecks().find((d) => bankKey(d) === this.scopeDeck)
: null;
const enScope = {
track: 'en',
schemeId: 'none',
layout: this.scopeLayout !== 'all' ? this.scopeLayout : (settings.layout || 'qwerty'),
partitionId: selDeck?.sandbox ? (selDeck.hash || '') : '',
};
this._renderScatterAndTable(
container,
isLetter,
sessions,
agg,
imp,
this._manualListFor(mode, enScope),
isLetter ? LETTER_MIN_N : settings.minBigramN || 10,
detailSnapshot,
enScope
);
return;
}
const zhPick = this._pickZhScope(sessions, track, settings);
if (zhPick.multiSchemeOrLayout) {
const note = document.createElement('div');
note.className = 'sub';
note.style.marginBottom = '8px';
note.textContent = t('stats.weakness_scheme_note', { scheme: schemeLabel(zhPick.schemeId), layout: zhPick.layout.toUpperCase() });
container.appendChild(note);
}
const v3Eng = this.getV3Engine
? this.getV3Engine({ track, schemeId: zhPick.schemeId, layout: zhPick.layout, partitionId: zhPick.partitionId }, zhPick.sessions)
: null;
const v3Impact = v3Eng ? v3Eng.metrics.impact() : { units: {} };
const v3States = v3Eng ? v3Eng.states : {};
const stateEntries = Object.entries(v3States || {}).filter(([uid]) => matchSubTabUnit(this.weaknessSubTab, uid));
if (stateEntries.length) {
const stBox = document.createElement('div');
stBox.className = 'box';
const h = document.createElement('h4');
h.textContent = t('overview.focus_status');
stBox.appendChild(h);
const wrap = document.createElement('div');
wrap.className = 'row2';
for (const [uid, st] of stateEntries.slice(0, 12)) {
const cls = st.flags?.resting ? 'rest' : PHASE_TO_STATE[st.phase] || 'active';
const chip = document.createElement('button');
chip.type = 'button';
chip.className = `focus-chip ${cls}`;
chip.textContent = `${formatV3UnitLabel(uid)} · ${friendlyFocusLabel(st)}`;
chip.addEventListener('click', () =>
this.onOpenDetail(true, uid, { ...detailSnapshot, sessions: zhPick.sessions, track, v3Engine: v3Eng, v3Unit: v3Impact.units?.[uid], v3State: st })
);
wrap.appendChild(chip);
if (st.flags?.limitedCoverage) {
const lim = document.createElement('span');
lim.className = 'detail-badge rest';
lim.textContent = t('stats.limited_coverage');
wrap.appendChild(lim);
}
}
stBox.appendChild(wrap);
container.appendChild(stBox);
}
const rows = Object.entries(v3Impact.units || {})
.filter(([id, u]) => u && u.hasSamples && matchSubTabUnit(this.weaknessSubTab, id))
.map(([id, u]) => ({
id,
label: formatV3UnitLabel(id),
u,
st: v3States[id] || null,
impactScore: u.savedSecPerK,
}))
.sort((a, b) => compareImpact(a.u,a.id,b.u,b.id));
const tblBox = document.createElement('div');
tblBox.className = 'box';
if (!rows.length) {
const empty = document.createElement('div');
empty.className = 'sub';
empty.textContent = t('detail.no_data');
tblBox.appendChild(empty);
container.appendChild(tblBox);
return;
}
const tbl = document.createElement('table');
tbl.className = 'tbl';
const thead = document.createElement('thead');
const htr = document.createElement('tr');
for (const lbl of [
t('col.unit'),
t('col.status'),
t('col.count'),
t('metric.avg_lat'),
t('col.excess'),
t('metric.err_rate'),
t('col.sec_per_1k_chars'),
]) {
const th = document.createElement('th');
th.textContent = lbl;
htr.appendChild(th);
}
thead.appendChild(htr);
tbl.appendChild(thead);
const tbody = document.createElement('tbody');
for (const r of rows.slice(0, 60)) {
const tr = document.createElement('tr');
tr.className = 'click';
tr.addEventListener('click', () =>
this.onOpenDetail(true, r.id, { ...detailSnapshot, sessions: zhPick.sessions, track, v3Engine: v3Eng, v3Unit: r.u, v3State: r.st })
);
const tdName = document.createElement('td');
tdName.className = 'mono';
tdName.textContent = r.label;
if (r.st?.flags?.limitedCoverage) {
const lim = document.createElement('span');
lim.className = 'ov-status-pill rest';
lim.textContent = t('stats.limited_coverage');
tdName.appendChild(lim);
}
const tdSt = document.createElement('td');
if (r.st) {
const cls = r.st.flags?.resting ? 'rest' : PHASE_TO_STATE[r.st.phase] || 'active';
const pill = document.createElement('span');
pill.className = `ov-status-pill ${cls}`;
pill.textContent = friendlyFocusLabel(r.st);
tdSt.appendChild(pill);
} else {
tdSt.textContent = '\u2014';
}
const tdN = document.createElement('td');
tdN.className = 'tnum';
tdN.textContent = String(r.u.attempts);
const tdLat = document.createElement('td');
tdLat.className = 'tnum';
tdLat.textContent = Number.isFinite(r.u.predicted) ? `${Math.round(r.u.predicted)} ms` : '\u2014';
const tdEx = document.createElement('td');
tdEx.className = 'tnum';
const ex = Math.round(r.u.latencyDeltaMs || 0);
tdEx.textContent = `${ex >= 0 ? '+' : ''}${ex} ms`;
const tdErr = document.createElement('td');
tdErr.className = 'tnum';
const er = r.u.attempts > 0 ? (r.u.errors / r.u.attempts) * 100 : 0;
tdErr.textContent = `${er.toFixed(1)}%`;
const tdImp = document.createElement('td');
tdImp.className = 'tnum';
tdImp.textContent = `${r.impactScore.toFixed(1)}`;
tr.append(tdName, tdSt, tdN, tdLat, tdEx, tdErr, tdImp);
tbody.appendChild(tr);
}
tbl.appendChild(tbody);
tblBox.appendChild(tbl);
container.appendChild(tblBox);
}
_computeTrendMap(sessions, isLetter) {
const map = new Map();
const eligible = sessions.filter(isAdaptiveSession);
if (eligible.length < 8) return map;
const earlyAgg = aggregate(eligible.slice(0, -5));
const recentAgg = aggregate(eligible.slice(-5));
const eSrc = isLetter ? earlyAgg.letters : earlyAgg.bigrams;
const rSrc = isLetter ? recentAgg.letters : recentAgg.bigrams;
for (const [k, rItem] of Object.entries(rSrc || {})) {
const eItem = eSrc && eSrc[k];
if (!eItem || eItem.latN < 8 || rItem.latN < 5) continue;
const earlier = eItem.latSum / eItem.latN;
const recent = rItem.latSum / rItem.latN;
const change = recent / earlier - 1;
if (earlier > 0 && Number.isFinite(change) && Math.abs(change) >= 0.05) {
map.set(k, { change, deltaMs: recent - earlier });
}
}
return map;
}
_renderScatterAndTable(container, isLetter, sessions, agg, imp, manualList, minN, detailSnapshot, scope = null) {
const mode = isLetter ? 'letter' : 'bigram';
this.activeScatterScope = scope;
const activeFocusList = this.getActiveFocus(mode) || [];
const trendMap = this._computeTrendMap(sessions, isLetter);
const allItems = tableRows(isLetter, agg, imp, minN, trendMap, this.getSettings().layout);
const scatterItems = allItems.filter((x) => x.x != null);
let headerExtraEl = null;
if (!isLetter) {
const wrap = document.createElement('label');
wrap.className = 'scatter-min-ctl';
const lbl = document.createElement('span');
lbl.textContent = t('stats.min_samples');
const input = document.createElement('input');
input.type = 'number';
input.min = '1';
input.max = '200';
input.value = String(minN);
const commitMinN = () => {
const raw = input.value.trim();
const num = raw === '' ? NaN : Number(raw);
const parsed = Number.isFinite(num) ? Math.max(1, Math.min(200, Math.round(num))) : 10;
if (parsed !== minN) {
this.onUpdateSettings({ minBigramN: parsed });
this.render();
} else {
input.value = String(parsed);
}
};
input.addEventListener('change', commitMinN);
input.addEventListener('keydown', (ev) => {
if (ev.key === 'Enter') {
ev.preventDefault();
commitMinN();
}
});
wrap.appendChild(lbl);
wrap.appendChild(input);
headerExtraEl = wrap;
}
this.activeScatterMode = mode;
this.activeScatterCtrl = renderScatterSection(container, {
title: isLetter ? t('stats.tab.letters') : t('stats.tab.bigrams'),
items: scatterItems,
maxVisible: isLetter ? Infinity : BIGRAM_SCATTER_TOP,
manualList,
activeFocusList,
maxPins: MAX_MANUAL_FOCUS,
headerExtraEl,
onTogglePin: (key) => {
this.onTogglePin(mode, key, scope);
},
onClearPins: () => {
this.onClearPins(mode, scope);
},
onOpenDetail: (key) => this.onOpenDetail(isLetter, key, detailSnapshot),
showTip: this.showTip,
hideTip: this.hideTip,
});
if (this.activeScatterCtrl && this.activeScatterCtrl.destroy) {
this.activeDisposers.push(this.activeScatterCtrl.destroy);
}
if (!allItems.length) return;
const sortState = this.tableSort[mode];
const sortedItems = [...allItems].sort((a, b) => {
const dir = sortState.dir;
const col = sortState.col;
if (col === 'key') return a.key.localeCompare(b.key) * dir;
if (col === 'cat') return String(a.cat || '').localeCompare(String(b.cat || '')) * dir;
const va = a[col] == null ? -Infinity : a[col];
const vb = b[col] == null ? -Infinity : b[col];
if (va === vb) return b.impact - a.impact;
return (va - vb) * dir;
});
const maxLat = Math.max(1, ...allItems.map((x) => x.lat || 0));
const maxErr = Math.max(...allItems.map(x => x.y)) || 1;
const maxImp = Math.max(1, ...allItems.map((x) => x.impact || 0));
const tblBox = document.createElement('div');
tblBox.className = 'box';
const tblWrap = document.createElement('div');
tblWrap.className = 'tblwrap';
const tbl = document.createElement('table');
tbl.className = 'tbl';
const columns = [
{ id: 'key', label: isLetter ? t('mode.letter') : t('col.bigram'), sortable: true },
...(!isLetter ? [{ id: 'cat', label: t('col.type'), sortable: true }] : []),
{ id: 'n', label: isLetter ? t('metric.samples') : t('col.count'), sortable: true },
{ id: 'lat', label: t('overview.inword_lat'), sortable: true },
{ id: 'x', label: isLetter ? t('metric.excess_lat') : t('col.vs_cat'), sortable: true },
{ id: 'y', label: t('metric.err_rate'), sortable: true },
...(isLetter ? [{ id: 'wordStart', label: t('col.word_start'), sortable: true }] : []),
{ id: 'impact', label: isLetter ? t('metric.impact') : t('col.sec_per_1k'), sortable: true },
{ id: 'trend', label: t('col.trend'), sortable: true },
{ id: 'focus', label: t('col.focus_btn'), sortable: false },
];
const thead = document.createElement('thead');
const htr = document.createElement('tr');
for (const col of columns) {
const th = document.createElement('th');
if (col.sortable) {
th.style.cursor = 'pointer';
const arrow = sortState.col === col.id ? (sortState.dir > 0 ? ' \u25b4' : ' \u25be') : '';
th.textContent = `${col.label}${arrow}`;
th.addEventListener('click', () => {
if (sortState.col === col.id) {
sortState.dir = -sortState.dir;
} else {
sortState.col = col.id;
sortState.dir = col.id === 'key' || col.id === 'cat' ? 1 : -1;
}
this.render();
});
} else {
th.textContent = col.label;
}
htr.appendChild(th);
}
thead.appendChild(htr);
tbl.appendChild(thead);
const expanded = isLetter ? this.showAllLetters : this.showAllBigrams;
const visibleItems = expanded ? sortedItems : sortedItems.slice(0, TABLE_COLLAPSE_LIMIT);
const manualSet = new Set(manualList);
const tbody = document.createElement('tbody');
for (const item of visibleItems) {
const tr = document.createElement('tr');
tr.className = 'click';
tr.addEventListener('click', () => this.onOpenDetail(isLetter, item.key, detailSnapshot));
const tdKey = document.createElement('td');
const chip = document.createElement('span');
chip.className = `focus-chip${manualSet.has(item.key) ? ' on' : ''}`;
chip.textContent = item.key;
this.activeFocusChips.set(item.key, chip);
tdKey.appendChild(chip);
tr.appendChild(tdKey);
if (!isLetter) {
const category = document.createElement('td');
category.className = 'sub';
category.textContent = t(`cat.${item.cat}`);
tr.appendChild(category);
}
const tdN = document.createElement('td');
tdN.className = 'tnum';
tdN.textContent = String(item.n);
tr.appendChild(tdN);
const tdLat = document.createElement('td');
if (item.lat != null) {
tdLat.appendChild(makeInlineBarCell(`${Math.round(item.lat)}ms`, item.lat / maxLat));
} else {
tdLat.className = 'sub';
tdLat.textContent = '\u2014';
}
tr.appendChild(tdLat);
const tdEx = document.createElement('td');
tdEx.className = 'tnum';
if (item.x != null) {
tdEx.textContent = `${item.x >= 0 ? '+' : ''}${Math.round(item.x)}ms`;
if (item.x > 12) tdEx.classList.add('bad');
else if (item.x < -8) tdEx.classList.add('good');
} else {
tdEx.textContent = '\u2014';
}
tr.appendChild(tdEx);
const tdErr = document.createElement('td');
tdErr.appendChild(makeInlineBarCell(`${item.y.toFixed(1)}%`, item.y / maxErr));
tr.appendChild(tdErr);
if (isLetter) {
const wordStart = document.createElement('td');
wordStart.className = 'tnum sub';
wordStart.textContent = item.wordStart != null ? Math.round(item.wordStart) + 'ms' : '—';
tr.appendChild(wordStart);
}
const tdImp = document.createElement('td');
tdImp.appendChild(
makeInlineBarCell(`${(item.impact / 1000).toFixed(2)}s`, item.impact / maxImp)
);
tr.appendChild(tdImp);
const tdTrend = document.createElement('td');
tdTrend.className = 'tnum';
if (item.trend != null) {
const improved = item.trend < 0;
tdTrend.classList.add(improved ? 'good' : 'bad');
const n = Math.round(Math.abs(item.trend) * 100);
tdTrend.textContent = improved ? t('col.faster', { n }) : t('col.slower', { n });
tdTrend.title = (item.deltaMs >= 0 ? '+' : '') + Math.round(item.deltaMs) + ' ms';
} else {
tdTrend.className = 'sub';
tdTrend.textContent = '\u2014';
}
tr.appendChild(tdTrend);
const tdFocus = document.createElement('td');
const pickBtn = document.createElement('button');
pickBtn.type = 'button';
const isOn = manualSet.has(item.key);
pickBtn.className = `pick${isOn ? ' on' : ''}`;
pickBtn.textContent = isOn ? '\u2713' : '+';
pickBtn.setAttribute('aria-pressed', String(isOn));
pickBtn.addEventListener('click', (ev) => {
ev.stopPropagation();
this.onTogglePin(mode, item.key, scope);
});
this.activeFocusButtons.set(item.key, pickBtn);
tdFocus.appendChild(pickBtn);
tr.appendChild(tdFocus);
tbody.appendChild(tr);
}
tbl.appendChild(tbody);
tblWrap.appendChild(tbl);
tblBox.appendChild(tblWrap);
if (sortedItems.length > TABLE_COLLAPSE_LIMIT) {
const moreBar = document.createElement('div');
moreBar.className = 'table-more-bar';
const moreBtn = document.createElement('button');
moreBtn.type = 'button';
moreBtn.className = 'btn btn-sm';
moreBtn.textContent = expanded
? t('stats.show_less')
: t('stats.show_all', { n: sortedItems.length });
moreBtn.addEventListener('click', () => {
if (isLetter) this.showAllLetters = !this.showAllLetters;
else this.showAllBigrams = !this.showAllBigrams;
this.render();
});
moreBar.appendChild(moreBtn);
tblBox.appendChild(moreBar);
}
container.appendChild(tblBox);
}
_renderErrors(container, agg, detailSnapshot, sessions = [], effectiveTrack = 'en') {
const kinds = agg.errorKinds || {};
const totalErrs = Object.values(kinds).reduce((a, b) => a + b, 0);
const zhSessions = (sessions || []).filter((s) => capabilities(s.track).isChinese);
if (zhSessions.length > 0 && capabilities(effectiveTrack).isChinese) {
const phonCounts = {
flat_retroflex: 0,
front_back_nasal: 0,
initial_nl: 0,
initial_fh: 0,
yu_v: 0,
cross_scheme: 0,
scheme_variant: 0,
};
const byScope = new Map();
for (const s of zhSessions) {
const key = `${s.track}|${s.schemeId || defaultSchemeForTrack(s.track)}|${s.layout || 'qwerty'}|${s.partitionId || ''}`;
if (!byScope.has(key)) byScope.set(key, []);
byScope.get(key).push(s);
}
for (const grp of byScope.values()) {
const first = grp[0];
const eng = new EngineV3({
layout: first.layout || 'qwerty',
track: first.track,
schemeId: first.schemeId || defaultSchemeForTrack(first.track),
partitionId: first.partitionId || '',
});
for (const s of grp) {
try { eng.append(s); } catch { /* skip */ }
}
const c = eng.metrics ? eng.metrics.impact().phonetic?.counts : eng.impact().phonetic?.counts;
if (c) {
for (const k of Object.keys(phonCounts)) phonCounts[k] += c[k] || 0;
}
}
const groups = phonCounts.yu_v > 0 ? [...PHONETIC_GROUPS, 'yu_v'] : PHONETIC_GROUPS;
const maxPh = Math.max(1, ...groups.map((g) => phonCounts[g] || 0));
const pBox = document.createElement('div');
pBox.className = 'box phonetic-card';
const ph = document.createElement('h4');
ph.textContent = t('errors.phonetic_title');
pBox.appendChild(ph);
for (const g of groups) {
const cnt = phonCounts[g] || 0;
const row = document.createElement('div');
row.className = 'phonetic-row';
row.dataset.phonetic = g;
const lbl = document.createElement('span');
lbl.textContent = t(`errors.phonetic_${g}`);
const trackEl = document.createElement('div');
trackEl.className = 'bar-track phonetic-sym';
const fill = document.createElement('span');
fill.className = 'bar';
fill.style.width = `${cnt > 0 ? Math.max(6, (cnt / maxPh) * 100).toFixed(1) : '0'}%`;
trackEl.appendChild(fill);
const val = document.createElement('span');
val.className = 'tnum sub';
val.textContent = `${cnt}\u00d7`;
row.append(lbl, trackEl, val);
pBox.appendChild(row);
}
container.appendChild(pBox);
const csTotal = (phonCounts.cross_scheme || 0) + (phonCounts.scheme_variant || 0);
if (csTotal > 0) {
const csBox = document.createElement('div');
csBox.className = 'box cross-scheme-card';
const csh = document.createElement('h4');
csh.textContent = t('errors.cross_scheme_title');
csBox.appendChild(csh);
const desc = document.createElement('div');
desc.className = 'sub';
desc.style.marginBottom = '6px';
desc.textContent = t('errors.cross_scheme_desc');
csBox.appendChild(desc);
const tbl = document.createElement('table');
tbl.className = 'tbl';
const tbody = document.createElement('tbody');
for (const [k, cnt] of [
['cross_scheme', phonCounts.cross_scheme],
['scheme_variant', phonCounts.scheme_variant],
]) {
if (!cnt) continue;
const tr = document.createElement('tr');
const td1 = document.createElement('td');
td1.textContent = k === 'cross_scheme' ? t('errors.cross_scheme_title') : t('errors.cross_scheme_col');
const td2 = document.createElement('td');
td2.className = 'tnum sub';
td2.style.textAlign = 'right';
td2.textContent = `${cnt}\u00d7`;
tr.append(td1, td2);
tbody.appendChild(tr);
}
tbl.appendChild(tbody);
csBox.appendChild(tbl);
container.appendChild(csBox);
}
}
const codeSessions = (sessions || []).filter((s) => capabilities(s.track).isCode);
if (codeSessions.length > 0 && capabilities(effectiveTrack).isCode) {
const sums = this.getSummaries ? this.getSummaries() : null;
const codeCounts = { shift_missed: 0, shift_extra: 0, bracket_mismatch: 0, same_hand_shift: 0 };
for (const s of codeSessions) {
const ce = sums?.get?.(s.id)?.codeErrors;
if (ce) {
for (const k of CODE_ERROR_KEYS) codeCounts[k] += ce[k] || 0;
}
}
const maxCodeErr = Math.max(1, ...CODE_ERROR_KEYS.map((k) => codeCounts[k] || 0));
const cBox = document.createElement('div');
cBox.className = 'box code-error-card';
const ch = document.createElement('h4');
ch.textContent = t('errors.code_title');
cBox.appendChild(ch);
for (const k of CODE_ERROR_KEYS) {
const cnt = codeCounts[k] || 0;
const row = document.createElement('div');
row.className = 'phonetic-row';
row.dataset.codeErr = k;
const lbl = document.createElement('span');
lbl.textContent = t(`errors.${k}`);
const trackEl = document.createElement('div');
trackEl.className = 'bar-track phonetic-sym';
const fill = document.createElement('span');
fill.className = 'bar';
fill.style.width = `${cnt > 0 ? Math.max(6, (cnt / maxCodeErr) * 100).toFixed(1) : '0'}%`;
trackEl.appendChild(fill);
const val = document.createElement('span');
val.className = 'tnum sub';
val.textContent = `${cnt}\u00d7`;
row.append(lbl, trackEl, val);
cBox.appendChild(row);
}
if (codeCounts.same_hand_shift > 0 && this.getSettings().codeSameHandWarn !== false) {
const warnTip = document.createElement('div');
warnTip.className = 'sub';
warnTip.style.marginTop = '8px';
warnTip.dataset.sameHandWarn = '1';
warnTip.textContent = t('errors.same_hand_warn_tip', { n: codeCounts.same_hand_shift });
cBox.appendChild(warnTip);
}
container.appendChild(cBox);
}
const kindBox = document.createElement('div');
kindBox.className = 'box';
const h = document.createElement('h4');
h.textContent = t('stats.tab.errors');
kindBox.appendChild(h);
if (!totalErrs) {
const p = document.createElement('div');
p.className = 'sub';
p.textContent = t('detail.no_data');
kindBox.appendChild(p);
container.appendChild(kindBox);
return;
}
const sortedKinds = ERROR_KINDS.map((k) => ({
kind: k,
count: kinds[k] || 0,
}))
.filter((x) => x.count > 0)
.sort((a, b) => b.count - a.count);
const errLang = getLang();
for (const item of sortedKinds) {
const pct = (item.count / totalErrs) * 100;
const row = document.createElement('div');
row.className = 'err-grid-row';
row.dataset.errKind = item.kind;
const name = document.createElement('strong');
name.textContent = t(`err.${item.kind}`);
const track = document.createElement('div');
track.className = 'bar-track';
const fill = document.createElement('span');
fill.className = 'bar';
fill.style.width = `${pct > 0 ? pct.toFixed(3) : '0'}%`;
track.appendChild(fill);
const stat = document.createElement('span');
stat.className = 'err-grid-stat';
stat.textContent = `${item.count} \u00b7 ${pct.toFixed(1)}%`;
const tip = document.createElement('span');
tip.className = 'err-grid-tip';
tip.textContent = t(`err.tip.${item.kind}`);
tip.title = tip.textContent;
const examples = (agg.errorExamples && agg.errorExamples[item.kind]) || [];
if (examples.length && this.showTip) {
const exText = examples
.slice(0, 6)
.map((ex) => {
if (ex && ex.target != null && ex.typed != null) {
const pair = `${visibleChar(ex.target, errLang)}\u2192${visibleChar(ex.typed, errLang)}`;
return ex.word ? `${ex.word} (${pair})` : pair;
}
return ex?.text || '';
})
.filter(Boolean)
.join(' \u00b7 ');
const hoverTip = `${t('errors.examples_prefix')} ${exText}`;
row.addEventListener('mouseenter', (ev) => this.showTip(ev, hoverTip));
row.addEventListener('mousemove', (ev) => this.showTip(ev, hoverTip));
row.addEventListener('mouseleave', () => this.hideTip?.());
}
row.appendChild(name);
row.appendChild(track);
row.appendChild(stat);
row.appendChild(tip);
kindBox.appendChild(row);
}
container.appendChild(kindBox);
const allConfs = Object.entries(agg.confusions || {})
.map(([pair, count]) => {
const sepIdx = pair.indexOf('>');
const expected = sepIdx >= 0 ? pair.slice(0, sepIdx) : pair;
const typed = sepIdx >= 0 ? pair.slice(sepIdx + 1) : '';
return { pair, expected, typed, count };
})
.filter((x) => x.count > 0)
.sort((a, b) => b.count - a.count);
if (allConfs.length) {
const lang = getLang();
const lowerGrid = document.createElement('div');
lowerGrid.className = 'err-split';
const rowTotals = new Map();
const colTotals = new Map();
const cellMap = new Map();
let maxCell = 1;
for (const c of allConfs) {
rowTotals.set(c.expected, (rowTotals.get(c.expected) || 0) + c.count);
colTotals.set(c.typed, (colTotals.get(c.typed) || 0) + c.count);
cellMap.set(`${c.expected}\u0000${c.typed}`, c.count);
if (c.count > maxCell) maxCell = c.count;
}
const topRows = [...rowTotals.entries()]
.sort((a, b) => b[1] - a[1])
.slice(0, 10)
.map(([k]) => k);
const topCols = [...colTotals.entries()]
.sort((a, b) => b[1] - a[1])
.slice(0, 10)
.map(([k]) => k);
if (topRows.length && topCols.length) {
const topColSet = new Set(topCols);
const otherByRow = new Map();
for (const rk of topRows) {
let otherSum = 0;
for (const c of allConfs) {
if (c.expected === rk && !topColSet.has(c.typed)) {
otherSum += c.count;
}
}
otherByRow.set(rk, otherSum);
}
const mBox = document.createElement('div');
mBox.className = 'box';
const mh = document.createElement('h4');
mh.textContent = t('errors.confusion_matrix');
mBox.appendChild(mh);
const mDesc = document.createElement('div');
mDesc.className = 'sub';
mDesc.style.marginBottom = '8px';
mDesc.textContent = t('errors.confusion_matrix_hint');
mBox.appendChild(mDesc);
const scrollWrap = document.createElement('div');
scrollWrap.style.overflowX = 'auto';
const tbl = document.createElement('table');
tbl.className = 'conf-matrix';
const thead = document.createElement('thead');
const htr = document.createElement('tr');
const corner = document.createElement('th');
corner.textContent = t('errors.matrix_axis');
htr.appendChild(corner);
for (const col of topCols) {
const th = document.createElement('th');
th.textContent = visibleChar(col, lang);
htr.appendChild(th);
}
const otherTh = document.createElement('th');
otherTh.className = 'cm-other';
otherTh.textContent = t('errors.other_col');
htr.appendChild(otherTh);
thead.appendChild(htr);
tbl.appendChild(thead);
const tbody = document.createElement('tbody');
for (const rk of topRows) {
const tr = document.createElement('tr');
const rth = document.createElement('th');
if (rk && rk.length === 1 && /^[a-z]$/.test(rk)) {
const btn = document.createElement('button');
btn.type = 'button';
btn.className = 'lnk';
btn.textContent = visibleChar(rk, lang);
btn.addEventListener('click', () => this.onOpenDetail(true, rk, detailSnapshot));
rth.appendChild(btn);
} else {
rth.textContent = visibleChar(rk, lang);
}
tr.appendChild(rth);
for (const ck of topCols) {
const td = document.createElement('td');
td.className = 'tnum';
const cnt = cellMap.get(`${rk}\u0000${ck}`) || 0;
if (cnt > 0) {
const alpha = Math.min(0.55, 0.12 + (cnt / maxCell) * 0.43);
td.style.background = `color-mix(in srgb, var(--err) ${(alpha * 100).toFixed(1)}%, var(--card))`;
td.classList.add('has-val');
td.textContent = String(cnt);
} else {
td.textContent = '\u00b7';
td.classList.add('empty-cell');
}
tr.appendChild(td);
}
const otherTd = document.createElement('td');
otherTd.className = 'tnum cm-other';
const otherCnt = otherByRow.get(rk) || 0;
if (otherCnt > 0) {
const alpha = Math.min(0.55, 0.12 + (otherCnt / maxCell) * 0.43);
otherTd.style.background = `color-mix(in srgb, var(--err) ${(alpha * 100).toFixed(1)}%, var(--card))`;
otherTd.classList.add('has-val');
otherTd.textContent = String(otherCnt);
} else {
otherTd.textContent = '\u00b7';
otherTd.classList.add('empty-cell');
}
tr.appendChild(otherTd);
tbody.appendChild(tr);
}
tbl.appendChild(tbody);
scrollWrap.appendChild(tbl);
mBox.appendChild(scrollWrap);
lowerGrid.appendChild(mBox);
}
const cBox = document.createElement('div');
cBox.className = 'box';
const ch = document.createElement('h4');
ch.textContent = t('detail.common_errors');
cBox.appendChild(ch);
const layoutId = this.getSettings().layout || 'qwerty';
const cTbl = document.createElement('table');
cTbl.className = 'tbl';
const cHead = document.createElement('thead');
const cHtr = document.createElement('tr');
for (const [label, align] of [
[t('errors.matrix_axis'), 'left'],
[t('col.relation'), 'left'],
[t('col.count'), 'right'],
]) {
const th = document.createElement('th');
th.textContent = label;
if (align === 'right') th.style.textAlign = 'right';
cHtr.appendChild(th);
}
cHead.appendChild(cHtr);
cTbl.appendChild(cHead);
const cBody = document.createElement('tbody');
for (const c of allConfs.slice(0, 14)) {
const tr = document.createElement('tr');
const clickable = c.expected && c.expected.length === 1 && /^[a-z]$/.test(c.expected);
if (clickable) {
tr.className = 'click';
tr.addEventListener('click', () => this.onOpenDetail(true, c.expected, detailSnapshot));
}
const tdPair = document.createElement('td');
tdPair.textContent = `${visibleChar(c.expected, lang)} \u2192 ${visibleChar(c.typed, lang)}`;
const rel = relationKind(c.expected, c.typed, agg.confMeta && agg.confMeta[c.pair], layoutId);
const relBase = rel.primary === 'unknown' ? t('rel.other') :
rel.primary === 'samekey' ? t('cat.same') :
rel.primary === 'adjacent' ? t('err.adjacent') : t(`rel.${rel.primary}`);
const tdRel = document.createElement('td');
tdRel.className = 'sub';
tdRel.textContent = rel && rel.aheadHeavy ? `${relBase} \u00b7 ${t('rel.ahead_heavy')}` : relBase;
const tdCnt = document.createElement('td');
tdCnt.className = 'tnum sub';
tdCnt.style.textAlign = 'right';
tdCnt.textContent = String(c.count);
tr.appendChild(tdPair);
tr.appendChild(tdRel);
tr.appendChild(tdCnt);
cBody.appendChild(tr);
}
cTbl.appendChild(cBody);
cBox.appendChild(cTbl);
lowerGrid.appendChild(cBox);
container.appendChild(lowerGrid);
}
}
_renderRecords(container, sessions, summaries) {
const list = sessions.slice().reverse();
if (!this.selectedRecordId || !list.some((s) => s.id === this.selectedRecordId)) {
this.selectedRecordId = list.length ? list[0].id : null;
}
const shell = document.createElement('div');
shell.className = 'box rec-shell';
const vscroll = document.createElement('div');
vscroll.className = 'rec-vscroll';
const tbl = document.createElement('table');
tbl.className = 'rec-tbl';
const colWidths = ['13%', '19%', '16%', '10%', '11%', '17%', '14%'];
const colgroup = document.createElement('colgroup');
for (const w of colWidths) {
const col = document.createElement('col');
col.style.width = w;
colgroup.appendChild(col);
}
tbl.appendChild(colgroup);
const speedUnits = new Set(list.map((s) => capabilities(s.track || 'en').speedUnit));
const speedHeader = speedUnits.size === 1
  ? (speedUnits.has('CpmHanzi') ? t('metric.cpm') : speedUnits.has('CpmChars') ? t('metric.cpm_chars') : t('col.wpm'))
  : (list.length > 0 ? t('col.speed') : t('col.wpm'));
const thead = document.createElement('thead');
const htr = document.createElement('tr');
for (const label of [
t('col.mode'),
t('col.date'),
t('col.focus_btn'),
speedHeader,
t('col.acc'),
t('col.rhythm'),
t('col.tag'),
]) {
const th = document.createElement('th');
th.textContent = label;
htr.appendChild(th);
}
thead.appendChild(htr);
tbl.appendChild(thead);
const tbody = document.createElement('tbody');
tbl.appendChild(tbody);
vscroll.appendChild(tbl);
shell.appendChild(vscroll);
const replayDrawer = document.createElement('div');
replayDrawer.className = 'rec-replay-drawer';
replayDrawer.hidden = true;
shell.appendChild(replayDrawer);
const foot = document.createElement('div');
foot.className = 'rec-foot';
const footLeft = document.createElement('div');
footLeft.className = 'rec-foot-left';
const replayBtn = document.createElement('button');
replayBtn.type = 'button';
replayBtn.className = 'btn btn-sm';
replayBtn.textContent = t('result.replay');
const drillBtn = document.createElement('button');
drillBtn.type = 'button';
drillBtn.className = 'btn btn-sm';
const delBtn = document.createElement('button');
delBtn.type = 'button';
delBtn.className = 'btn btn-sm';
const hintSpan = document.createElement('span');
hintSpan.className = 'sub';
hintSpan.textContent = t('records.dblclick_hint');
footLeft.appendChild(replayBtn);
footLeft.appendChild(drillBtn);
if (!this.isDemoMode() && this.onDeleteSession) {
footLeft.appendChild(delBtn);
}
footLeft.appendChild(hintSpan);
const footRight = document.createElement('span');
footRight.className = 'sub tnum';
footRight.textContent = t('records.count', { n: list.length });
foot.appendChild(footLeft);
foot.appendChild(footRight);
shell.appendChild(foot);
container.appendChild(shell);
const getSelected = () => list.find((s) => s.id === this.selectedRecordId) || null;
const updateFooter = () => {
const sel = getSelected();
const sum = sel ? summaries.get(sel.id) : null;
replayBtn.disabled = !sel;
if (sel && sum && sel.mode !== 'custom') {
const useV3Drill = (sel.track || 'en') !== 'en' || Boolean(sel.bankId);
const words = useV3Drill
? (generateDrillV3(sel, sum).drillWords || [])
: extractDrillWords(sel, sum);
if (words.length > 0) {
drillBtn.hidden = false;
drillBtn.textContent = t('result.drill_btn', { n: words.length });
} else {
drillBtn.hidden = true;
}
} else {
drillBtn.hidden = true;
}
if (!this.isDemoMode() && this.onDeleteSession) {
delBtn.disabled = !sel;
const armed = sel && this.pendingDeleteId === sel.id;
delBtn.className = armed ? 'btn btn-sm danger' : 'btn btn-sm';
delBtn.textContent = armed ? t('records.delete_armed') : t('rec.delete');
}
};
const openReplayFor = (record) => {
if (!record) return;
this._openInlineRecordReplay(record, replayDrawer);
};
replayBtn.addEventListener('click', () => {
const sel = getSelected();
if (!sel) return;
if (!replayDrawer.hidden && replayDrawer.dataset.recordId === sel.id) {
this._stopRecordReplay();
replayDrawer.hidden = true;
replayDrawer.replaceChildren();
delete replayDrawer.dataset.recordId;
return;
}
openReplayFor(sel);
});
drillBtn.addEventListener('click', () => {
const sel = getSelected();
if (!sel) return;
const sum = summaries.get(sel.id);
if (sum) this.onStartDrill(sel, sum);
});
delBtn.addEventListener('click', async () => {
if (this.deleting) return;
const sel = getSelected();
if (!sel) return;
if (this.pendingDeleteId === sel.id) {
const selIdx = list.findIndex((s) => s.id === sel.id);
const nextSel =
selIdx >= 0 && selIdx + 1 < list.length
? list[selIdx + 1].id
: selIdx > 0
? list[selIdx - 1].id
: null;
this.deleting = true;
delBtn.disabled = true;
this.pendingScrollTop = vscroll.scrollTop;
this.pendingDeleteId = null;
try {
await this.onDeleteSession(sel.id, nextSel);
} finally {
this.deleting = false;
delBtn.disabled = false;
}
} else {
this.pendingDeleteId = sel.id;
updateFooter();
}
});
const renderVisibleSlice = () => {
const total = list.length;
const scrollTop = vscroll.scrollTop || 0;
const viewH = vscroll.clientHeight || 420;
const startIdx = Math.max(0, Math.floor(scrollTop / this.recordRowHeight) - RECORD_OVERSCAN);
const endIdx = Math.min(total, Math.ceil((scrollTop + viewH) / this.recordRowHeight) + RECORD_OVERSCAN);
const frag = document.createDocumentFragment();
if (startIdx > 0) {
const topTr = document.createElement('tr');
topTr.className = 'rec-spacer';
const topTd = document.createElement('td');
topTd.colSpan = 7;
topTd.style.height = `${startIdx * this.recordRowHeight}px`;
topTr.appendChild(topTd);
frag.appendChild(topTr);
}
for (let i = startIdx; i < endIdx; i++) {
const s = list[i];
const sum = summaries.get(s.id);
const tr = document.createElement('tr');
tr.className = `rec-vrow${s.id === this.selectedRecordId ? ' sel' : ''}`;
tr.dataset.id = s.id;
const trTrack = s.track || 'en';
const rowUnit = capabilities(trTrack).speedUnit;
const focusText = Array.isArray(s.focus) && s.focus.length ? s.focus.join(' ') : '\u2014';
let speedText = '\u2014';
if (rowUnit === 'CpmHanzi') {
const cpm = sum?.speed;
speedText = cpm != null ? `${cpm.toFixed(1)} ${t('metric.cpm')}` : '\u2014';
} else if (rowUnit === 'CpmChars') {
const cpm = sum?.speed;
speedText = cpm != null ? `${cpm.toFixed(1)} ${t('metric.cpm_chars')}` : '\u2014';
} else if (sum) {
speedText = `${sum.wpm.toFixed(1)} WPM`;
}
const accText = sum ? `${(sum.acc * 100).toFixed(1)}%` : '\u2014';
const iqrPct = sum && sum.rhythmIqr > 0 ? `${Math.round(sum.rhythmIqr * 100)}%` : '\u2014';
const hesText = sum ? String(sum.hesitations) : '0';
const tagParts = [];
if (trTrack === 'zh-quanpin') tagParts.push(t('track.zh-quanpin'));
else if (trTrack === 'zh-shuangpin') tagParts.push(t('track.zh-shuangpin'));
else if (trTrack === 'code') tagParts.push(t('track.code'));
else tagParts.push('EN');
if (s.source === 'sandbox') tagParts.push(t('badge.sandbox'));
tagParts.push(s.tag || (s.layout ? s.layout.toUpperCase() : 'QWERTY'));
const tagText = tagParts.join(' · ');
const values = [
t(`mode.${s.mode}`),
formatDateTime(s.startedAt),
focusText,
speedText,
accText,
`${iqrPct} / ${hesText}`,
tagText,
];
for (let c = 0; c < values.length; c++) {
const td = document.createElement('td');
if (c === 0) {
const tag = document.createElement('span');
tag.className = 'tag';
tag.textContent = values[c];
td.appendChild(tag);
} else {
if (c === 1 || c === 6) td.className = 'sub';
td.textContent = values[c];
}
tr.appendChild(td);
}
tr.addEventListener('click', () => {
if (this.selectedRecordId !== s.id) {
this.selectedRecordId = s.id;
this.pendingDeleteId = null;
for (const row of tbody.querySelectorAll('tr.rec-vrow')) {
row.classList.toggle('sel', row.dataset.id === s.id);
}
updateFooter();
}
});
tr.addEventListener('dblclick', () => {
this.selectedRecordId = s.id;
this.pendingDeleteId = null;
for (const row of tbody.querySelectorAll('tr.rec-vrow')) {
row.classList.toggle('sel', row.dataset.id === s.id);
}
updateFooter();
openReplayFor(s);
});
frag.appendChild(tr);
}
if (endIdx < total) {
const botTr = document.createElement('tr');
botTr.className = 'rec-spacer';
const botTd = document.createElement('td');
botTd.colSpan = 7;
botTd.style.height = `${(total - endIdx) * this.recordRowHeight}px`;
botTr.appendChild(botTd);
frag.appendChild(botTr);
}
tbody.replaceChildren(frag);
};
let scrollRaf = false;
vscroll.addEventListener('scroll', () => {
if (scrollRaf) return;
scrollRaf = true;
requestAnimationFrame(() => {
scrollRaf = false;
renderVisibleSlice();
});
});
updateFooter();
renderVisibleSlice();
if (this.pendingScrollTop != null) {
const target = this.pendingScrollTop;
this.pendingScrollTop = null;
vscroll.scrollTop = Math.max(0, Math.min(target, vscroll.scrollHeight - vscroll.clientHeight));
renderVisibleSlice();
}
if (typeof ResizeObserver !== 'undefined') {
const ro = new ResizeObserver(() => renderVisibleSlice());
ro.observe(vscroll);
this.activeDisposers.push(() => ro.disconnect());
}
}
_openInlineRecordReplay(record, host) {
this._stopRecordReplay();
host.hidden = false;
host.dataset.recordId = record.id;
host.replaceChildren();
const state = {
playing: true,
mode: 'realtime',
speed: 2,
index: 0,
};
const titleEl = document.createElement('div');
titleEl.className = 'sub';
titleEl.style.marginBottom = '6px';
titleEl.textContent = t('records.replay_title', {
mode: t(`mode.${record.mode}`),
date: formatDateTime(record.startedAt),
});
host.appendChild(titleEl);
const textBox = document.createElement('div');
textBox.className = 'rec-replay-text';
const charEls = [];
for (let i = 0; i < record.text.length; i++) {
const sp = document.createElement('span');
sp.className = 'ch';
sp.textContent = record.text[i];
charEls.push(sp);
textBox.appendChild(sp);
}
host.appendChild(textBox);
const bar = document.createElement('div');
bar.className = 'replay-bar';
host.appendChild(bar);
const applyFrame = (count) => {
const ft = new Array(record.text.length).fill(null);
let pos = 0;
let wrong = false;
for (let i = 0; i < count && i < record.events.length; i++) {
const ev = record.events[i];
if (ev.bs) continue;
if (ev.p >= 0 && ev.p < ft.length && ft[ev.p] === null) ft[ev.p] = Boolean(ev.ok);
if (ev.ok) {
pos = Math.max(pos, ev.p + 1);
wrong = false;
} else {
wrong = true;
}
}
for (let i = 0; i < charEls.length; i++) {
const el = charEls[i];
el.classList.toggle('cur', i === pos && pos < record.text.length);
el.classList.toggle('wrong', i === pos && wrong);
if (i < pos) {
el.classList.toggle('ok', ft[i] === true);
el.classList.toggle('err', ft[i] === false);
} else {
el.classList.remove('ok', 'err');
}
}
};
const drawBar = () => {
bar.replaceChildren();
const playBtn = document.createElement('button');
playBtn.type = 'button';
playBtn.className = 'btn btn-sm primary';
playBtn.textContent = state.playing ? t('replay.pause') : t('replay.play');
playBtn.addEventListener('click', () => {
if (state.playing) {
state.playing = false;
this._stopRecordReplay();
drawBar();
} else {
if (state.index >= record.events.length) state.index = 0;
state.playing = true;
drawBar();
tick();
}
});
bar.appendChild(playBtn);
for (const [mk, ml] of [
['realtime', t('replay.realtime')],
['fast', t('replay.fast')],
]) {
const b = document.createElement('button');
b.type = 'button';
b.className = `btn btn-sm${state.mode === mk ? ' on' : ''}`;
b.textContent = ml;
b.addEventListener('click', () => {
state.mode = mk;
drawBar();
});
bar.appendChild(b);
}
const sel = document.createElement('select');
sel.className = 'sel-sm';
for (const sp of REPLAY_SPEEDS) {
const opt = document.createElement('option');
opt.value = String(sp);
opt.textContent = `${sp}\u00d7`;
opt.selected = state.speed === sp;
sel.appendChild(opt);
}
sel.addEventListener('change', () => {
state.speed = Number(sel.value) || 1;
});
bar.appendChild(sel);
const prog = document.createElement('div');
prog.className = 'replay-prog';
const fill = document.createElement('i');
fill.style.width = `${((state.index / Math.max(1, record.events.length)) * 100).toFixed(1)}%`;
prog.appendChild(fill);
prog.addEventListener('click', (ev) => {
const rect = prog.getBoundingClientRect();
const r = Math.max(0, Math.min(1, (ev.clientX - rect.left) / Math.max(1, rect.width)));
state.index = Math.round(r * record.events.length);
applyFrame(state.index);
fill.style.width = `${((state.index / Math.max(1, record.events.length)) * 100).toFixed(1)}%`;
});
bar.appendChild(prog);
const closeBtn = document.createElement('button');
closeBtn.type = 'button';
closeBtn.className = 'btn btn-sm';
closeBtn.textContent = t('replay.close');
closeBtn.addEventListener('click', () => {
this._stopRecordReplay();
host.hidden = true;
host.replaceChildren();
delete host.dataset.recordId;
});
bar.appendChild(closeBtn);
};
const tick = () => {
if (!state.playing) return;
if (state.index >= record.events.length) {
state.playing = false;
drawBar();
return;
}
const ev = record.events[state.index];
state.index++;
applyFrame(state.index);
const fill = bar.querySelector('.replay-prog i');
if (fill) {
fill.style.width = `${((state.index / Math.max(1, record.events.length)) * 100).toFixed(1)}%`;
}
const nextEv = record.events[state.index];
let delay = 25;
if (nextEv && state.mode === 'realtime') {
delay = Math.min(900, Math.max(12, ((nextEv.ts - ev.ts) || 60) / state.speed));
} else {
delay = Math.max(8, 36 / state.speed);
}
this.activeReplayTimer = setTimeout(tick, delay);
};
applyFrame(0);
drawBar();
tick();
}
}
