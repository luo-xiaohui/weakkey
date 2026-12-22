import { bankKey } from '../storage/settings.js';
import {
  compareImpact, recordScope, matchesWeaknessSubTab, computeTrackBaseStats,
  unitExcess, zhErrorCounts, aggregate, computeImpact, extractDrillWords, filterSessions,
} from '../core/metrics_engine.js';
import { capabilities, defaultSchemeForTrack, weaknessSubTabsForTrack } from '../core/canonical_v3.js';
import { STATS_RANGES, isAdaptiveSession, isAccOk, MAX_MANUAL_FOCUS } from '../core/constants.js';
import { computeFocusStatus, rankImpact, selectFocusV3Filtered, validFocus } from '../core/adaptive_engine.js';
import { generateDrillV3 } from '../core/session_gen.js';
import { visibleChar, bigramCategory, relationKind } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';
import { renderTrendView } from './trend_chart.js';
import { renderScatterSection } from './scatter_plot.js';
import { schemeLabel } from './deck_picker.js';
import {
  formatV3UnitLabel, formatShortV3Label, formatSavedSec, modeLabelForTrack, normalizeFocusState,
} from './unit_label.js';
const TABS = ['overview', 'trend', 'weakness', 'errors', 'records'];
const CODE_ERROR_KEYS = ['shift_missed', 'shift_extra', 'bracket_mismatch', 'other'];
const MODE_FILTERS = ['all', 'letter', 'bigram', 'test', 'custom'];
const ERROR_KINDS = ['ahead', 'repeat', 'samefinger', 'adjacent', 'samehand', 'crosshand', 'other'];
const PHONETIC_GROUPS = ['flat_retroflex', 'front_back_nasal', 'initial_nl', 'initial_fh'];
const REPLAY_SPEEDS = [0.5, 1, 2, 4];
const LETTER_MIN_N = 10;
const TABLE_COLLAPSE_LIMIT = 60;
const V3_TABLE_COLLAPSE_LIMIT = 30;
const BIGRAM_SCATTER_TOP = 40;
const RECORD_OVERSCAN = 8;
const SVG_NS = 'http://www.w3.org/2000/svg';
function flattenBaseConfusions(confObj) {
  const out = [];
  for (const [expected, inner] of Object.entries(confObj || {})) {
    for (const [typed, count] of Object.entries(inner || {})) {
      if (count > 0) out.push({ pair: `${expected}>${typed}`, expected, typed, count });
    }
  }
  return out.sort((a, b) => b.count - a.count);
}

function spMasteryLevelFor(uid, impact) {
  const levels = impact?.mastery?.levels;
  if (!levels) return null;
  if (levels[uid] != null) return levels[uid];
  const spKey = uid.startsWith('final:') ? uid.split(':')[1] : (uid.length === 1 ? uid : '');
  if (!spKey) return null;
  let lvl = null;
  for (const [k, v] of Object.entries(levels)) {
    if (k === uid || k.startsWith(`final:${spKey}:`)) lvl = lvl == null ? v : Math.min(lvl, v);
  }
  return lvl;
}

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
    .filter(m => (m?.hasProbe ?? (m?.probeChars>=20)) && Number.isFinite(m.probeSpeed ?? m.probeWpm) && Number.isFinite(m.probeAcc));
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
    this.scopeScheme = null;
    this.scopeLayout = 'all';
    this.scopeDeck = 'standard';
    this._lastPracticeTrack = null;
    this._lastPracticeScheme = null;
    this._userPinnedTrack = false;
    this._userPinnedScheme = false;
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
    this.v3ShowAll = {};
    this.v3ScatterAll = {};
    this.hideLowSamples = false;
    this.tableSort = {
      letter: { col: 'impact', dir: -1 },
      bigram: { col: 'impact', dir: -1 },
    };
    this.v3TableSort = {};
    this.activeScatterMode = null;
    this.activeScatterCtrl = null;
    this.activeScatterScope = null;
    this.activeFocusBtnKind = 'en';
    this.activeV3FocusBar = null;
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
    this.activeV3FocusBar = null;
    this.activeFocusButtons.clear();
    this.activeFocusChips.clear();
  }

  _manualListFor(mode, scope = null) {
    if (this.getManualList) return this.getManualList(mode, scope) || [];
    const settings = this.getSettings();
    return mode === 'letter' ? settings.manualLetter || [] : settings.manualBigram || [];
  }

  /**
   * Updates scatter plot header, SVG dots, focus bar, and table Focus buttons in-place
   * without tearing down the DOM or shifting scroll position.
   */
  refreshFocusState(mode) {
    if (this.activeScatterMode !== mode || !this.activeScatterCtrl) {
      this.render();
      return;
    }
    const manualList = this._manualListFor(mode, this.activeScatterScope);
    const activeFocusList = this.getActiveFocus(mode, this.activeScatterScope) || [];
    const manualSet = new Set(manualList);
    this.activeScatterCtrl.updateFocus(manualList, activeFocusList);
    if (this.activeV3FocusBar) this.activeV3FocusBar(manualList);
    const isV3Btn = this.activeFocusBtnKind === 'v3';
    for (const [key, btn] of this.activeFocusButtons.entries()) {
      const on = manualSet.has(key);
      btn.classList.toggle('on', on);
      btn.textContent = isV3Btn ? t(on ? 'weakness.pin_on' : 'weakness.pin_add') : (on ? '\u2713' : '+');
      btn.setAttribute('aria-pressed', String(on));
    }
    for (const [key, chip] of this.activeFocusChips.entries()) {
      chip.classList.toggle('on', manualSet.has(key));
    }
  }

  syncPracticeScope(prevTrack, prevScheme, nextTrack, nextScheme) {
    const pt = prevTrack || this._lastPracticeTrack;
    const ps = prevScheme || this._lastPracticeScheme;
    const nt = nextTrack || 'en';
    const ns = nextScheme || defaultSchemeForTrack(nt);
    if (pt && nt !== pt) {
      if (!this._userPinnedTrack || this.scopeTrack === pt) {
        this.scopeTrack = null;
        this.scopeScheme = null;
        this.scopeLayout = 'all';
        this._userPinnedTrack = false;
        this._userPinnedScheme = false;
      }
    } else if (ps && ns !== ps) {
      if (!this._userPinnedScheme || this.scopeScheme === ps) {
        this.scopeScheme = null;
        this.scopeLayout = 'all';
        this._userPinnedScheme = false;
      }
    }
    this._lastPracticeTrack = nt;
    this._lastPracticeScheme = ns;
  }

  render() {
    this._disposeActive();
    this.activeScatterMode = null;
    this.activeScatterCtrl = null;
    this.activeV3FocusBar = null;
    this.activeFocusBtnKind = 'en';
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
        const partitionId = recordScope(s).partitionId;
        const base = bankKey({ id: s.bankId, hash: s.bankHash });
        const found = this.getCustomDecks().find((d) => bankKey(d) === base);
        const sandbox = !!partitionId;
        const id = (found?.sandbox ?? sandbox) === sandbox && (!deckMap.has(base) || deckMap.get(base).partitionId === partitionId)
          ? base : JSON.stringify([base, partitionId]);
        deckMap.set(id, { id, base, partitionId, name: found?.name || s.bankId, sandbox });
      }
    }
    for (const d of this.getCustomDecks()) {
      if (!d?.id) continue;
      const id = bankKey(d);
      if (!deckMap.has(id)) deckMap.set(id, { id, base: id, partitionId: d.sandbox ? d.hash || d.id : '', name: d.name || d.id, sandbox: !!d.sandbox });
    }
    const presentTracks = ['en', 'zh-quanpin', 'zh-shuangpin', 'code'].filter((tr) => trackSet.has(tr));
    const curTrack = settings.track || 'en';
    const curScheme = settings.schemeId || defaultSchemeForTrack(curTrack);
    if (this._lastPracticeTrack !== null && this._lastPracticeTrack !== curTrack) {
      if (!this._userPinnedTrack || this.scopeTrack === this._lastPracticeTrack) {
        this.scopeTrack = null;
        this.scopeScheme = null;
        this.scopeLayout = 'all';
        this._userPinnedTrack = false;
        this._userPinnedScheme = false;
      }
    } else if (this._lastPracticeScheme !== null && this._lastPracticeScheme !== curScheme) {
      if (!this._userPinnedScheme || this.scopeScheme === this._lastPracticeScheme) {
        this.scopeScheme = null;
        this.scopeLayout = 'all';
        this._userPinnedScheme = false;
      }
    }
    this._lastPracticeTrack = curTrack;
    this._lastPracticeScheme = curScheme;
    const defaultTrack = trackSet.has(curTrack)
      ? curTrack
      : (presentTracks.length === 1 ? presentTracks[0] : 'all');
    if (this.scopeTrack === null || (this.scopePending && trackSet.size)) {
      this.scopeTrack = defaultTrack;
      this._userPinnedTrack = false;
    }
    this.scopePending = !trackSet.size;
    if (presentTracks.length === 1) {
      this.scopeTrack = presentTracks[0];
    } else if (this.scopeTrack !== 'all' && trackSet.size && !trackSet.has(this.scopeTrack)) {
      this.scopeTrack = defaultTrack;
    }
    const resolvedTrack = this.scopeTrack !== 'all'
      ? this.scopeTrack
      : (presentTracks.length === 1 ? presentTracks[0] : 'all');
    if (this.scopeDeck !== 'standard' && this.scopeDeck !== 'builtin' && !deckMap.has(this.scopeDeck)) {
      this.scopeDeck = 'standard';
    }
    const selectedDeckMeta = deckMap.get(this.scopeDeck) || null;
    const isSandboxView = Boolean(selectedDeckMeta?.sandbox);
    const matchDeck = (s) => {
      if (this.scopeDeck === 'standard') return !recordScope(s).partitionId;
      if (this.scopeDeck === 'builtin') return !recordScope(s).partitionId && !s.bankId;
      return bankKey({ id: s.bankId, hash: s.bankHash }) === selectedDeckMeta.base && recordScope(s).partitionId === selectedDeckMeta.partitionId;
    };
    const trackDeckPool = allSessions.filter((s) => (resolvedTrack === 'all' || (s.track || 'en') === resolvedTrack) && matchDeck(s));
    const isSchemeTrack = resolvedTrack === 'zh-shuangpin' || resolvedTrack === 'code';
    const presentSchemes = isSchemeTrack
      ? [...new Set(trackDeckPool.map((s) => s.schemeId || defaultSchemeForTrack(resolvedTrack)))]
      : [];
    const defaultScheme = isSchemeTrack
      ? (curTrack === resolvedTrack && presentSchemes.includes(curScheme)
          ? curScheme
          : (trackDeckPool.at(-1)?.schemeId || presentSchemes[0] || defaultSchemeForTrack(resolvedTrack)))
      : null;
    if (isSchemeTrack) {
      if (!this.scopeScheme || (presentSchemes.length && !presentSchemes.includes(this.scopeScheme))) {
        this.scopeScheme = defaultScheme;
      }
    } else {
      this.scopeScheme = null;
    }
    const showSchemeSel = isSchemeTrack && (presentSchemes.length >= 2 || (presentSchemes.length === 1 && curTrack === resolvedTrack && presentSchemes[0] !== curScheme));
    const schemePool = (isSchemeTrack && this.scopeScheme)
      ? trackDeckPool.filter((s) => (s.schemeId || defaultSchemeForTrack(resolvedTrack)) === this.scopeScheme)
      : trackDeckPool;
    const isNonEnSingle = resolvedTrack !== 'all' && resolvedTrack !== 'en';
    const scopeLayouts = [...new Set(schemePool.map((s) => s.layout || 'qwerty'))];
    const lockNonEnLayout = isNonEnSingle && scopeLayouts.length >= 1;
    const defaultLayout = lockNonEnLayout
      ? (scopeLayouts.length === 1
          ? scopeLayouts[0]
          : (scopeLayouts.includes(settings.layout) ? settings.layout : (schemePool.at(-1)?.layout || scopeLayouts[0])))
      : 'all';
    if (lockNonEnLayout) {
      if (this.scopeLayout === 'all' || !scopeLayouts.includes(this.scopeLayout)) {
        this.scopeLayout = defaultLayout;
      }
    } else if (this.scopeLayout !== 'all' && !scopeLayouts.includes(this.scopeLayout)) {
      this.scopeLayout = 'all';
    }
    const scopedAll = schemePool.filter((s) => {
      const ly = s.layout || 'qwerty';
      if (this.scopeLayout !== 'all' && ly !== this.scopeLayout) return false;
      return true;
    });
    const scoped = filterSessions(scopedAll, settings.statsRange || 'all', 'all');
    const filteredTracks = [...new Set(scoped.map((s) => s.track || 'en'))];
    const singleNonEnMultiScope =
      resolvedTrack === 'all' &&
      filteredTracks.length === 1 &&
      filteredTracks[0] !== 'en' &&
      new Set(scoped.map((s) => `${s.schemeId || defaultSchemeForTrack(filteredTracks[0])}|${s.layout || 'qwerty'}`)).size > 1;
    const effectiveTrack = resolvedTrack !== 'all'
      ? resolvedTrack
      : (filteredTracks.length === 1 && !singleNonEnMultiScope)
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
        this._userPinnedTrack = true;
        this._userPinnedScheme = false;
        this.scopeScheme = null;
        this.scopeLayout = 'all';
        this.weaknessSubTab = null;
        this.render();
      });
      filterBar.appendChild(trackSel);
    }
    if (showSchemeSel) {
      const schemeSel = document.createElement('select');
      schemeSel.className = 'sel-sm';
      schemeSel.dataset.scope = 'scheme';
      schemeSel.setAttribute('aria-label', t('filter.scheme_label'));
      for (const sc of presentSchemes) {
        const opt = document.createElement('option');
        opt.value = sc;
        opt.textContent = schemeLabel(sc);
        opt.selected = this.scopeScheme === sc;
        schemeSel.appendChild(opt);
      }
      schemeSel.addEventListener('change', () => {
        resetZoom();
        this.scopeScheme = schemeSel.value;
        this._userPinnedScheme = true;
        this.scopeLayout = 'all';
        this.render();
      });
      filterBar.appendChild(schemeSel);
    }
    if (scopeLayouts.length >= 1) {
      const layoutSel = document.createElement('select');
      layoutSel.className = 'sel-sm';
      layoutSel.dataset.scope = 'layout';
      layoutSel.setAttribute('aria-label', t('filter.layout_label'));
      const layoutOpts = lockNonEnLayout
        ? scopeLayouts.map((ly) => [ly, t(`layout.${ly.replace('-', '_')}`)])
        : [['all', t('filter.layout_all')], ...scopeLayouts.map((ly) => [ly, t(`layout.${ly.replace('-', '_')}`)])];
      for (const [val, lbl] of layoutOpts) {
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
      this.scopeScheme = null;
      this.scopeLayout = 'all';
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
    countEl.textContent = t('stats.filter_matched', { n: localFiltered.length, total: scopedAll.length });
    filterBar.appendChild(countEl);
    const curRange = settings.statsRange || 'all';
    const curMode = settings.statsMode || 'all';
    const isLayoutFiltered = lockNonEnLayout
      ? this.scopeLayout !== defaultLayout
      : (this.scopeLayout !== 'all' && !(scopeLayouts.length === 1 && this.scopeLayout === scopeLayouts[0]));
    const isFiltered =
      this.scopeTrack !== defaultTrack ||
      (isSchemeTrack && this.scopeScheme !== defaultScheme) ||
      isLayoutFiltered ||
      this.scopeDeck !== 'standard' ||
      curRange !== 'all' ||
      curMode !== 'all';
    if (isFiltered && scopedAll.length > 0) {
      const resetBtn = document.createElement('button');
      resetBtn.type = 'button';
      resetBtn.className = 'btn btn-sm';
      resetBtn.textContent = t('stats.filter_reset');
      resetBtn.addEventListener('click', () => {
        resetZoom();
        this._userPinnedTrack = false;
        this._userPinnedScheme = false;
        this.scopeTrack = defaultTrack;
        this.scopeScheme = null;
        this.scopeLayout = defaultLayout;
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
      const modeTrack = effectiveTrack === 'multi' ? 'en' : effectiveTrack;
      for (const m of MODE_FILTERS) {
        const opt = document.createElement('option');
        opt.value = m;
        opt.textContent = modeLabelForTrack(m, modeTrack);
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
      const p = document.createElement('p');
      p.className = 'desc';
      const emptyActs = document.createElement('div');
      emptyActs.className = 'empty-acts';
      if (!allSessions.length) {
        h3.textContent = t('stats.empty_title');
        p.textContent = t('stats.empty_desc');
        if (!this.isDemoMode()) {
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
          emptyActs.append(startBtn, demoBtn);
        }
      } else if (!scopedAll.length) {
        h3.textContent = t('stats.empty_track_title');
        p.textContent = t('stats.empty_track_desc');
        const startBtn = document.createElement('button');
        startBtn.type = 'button';
        startBtn.className = 'btn primary';
        startBtn.textContent = t('stats.start_practice');
        startBtn.addEventListener('click', () => this.onBackToPractice());
        emptyActs.appendChild(startBtn);
      } else {
        h3.textContent = t('stats.empty_filter_title');
        p.textContent = t('stats.empty_filter_desc');
        const resetBtn = document.createElement('button');
        resetBtn.type = 'button';
        resetBtn.className = 'btn primary';
        resetBtn.textContent = t('stats.filter_reset');
        resetBtn.addEventListener('click', () => {
          resetZoom();
          this.onUpdateSettings({ statsRange: 'all', statsMode: 'all' });
          this.render();
        });
        emptyActs.appendChild(resetBtn);
      }
      empty.append(h3, p);
      if (emptyActs.children.length) empty.appendChild(emptyActs);
      panel.appendChild(empty);
      return;
    }
    const cache = scoped.length === allSessions.length && effectiveTrack === 'en' ? this.historyCache : null;
    const imp = computeImpact(scoped, cache);
    const agg = cache ? cache.aggregate() : aggregate(scoped);
    const sampleRec = localFiltered.at(-1) || scopedAll.at(-1);
    const scope = {
      track: effectiveTrack === 'multi' ? 'en' : effectiveTrack,
      schemeId: effectiveTrack === 'multi' || effectiveTrack === 'en'
        ? 'none'
        : (this.scopeScheme || sampleRec?.schemeId || defaultSchemeForTrack(effectiveTrack)),
      layout: this.scopeLayout !== 'all' ? this.scopeLayout : (sampleRec?.layout || settings.layout || 'qwerty'),
      partitionId: selectedDeckMeta?.partitionId || '',
    };
    const detailSnapshot = { sessions: scoped, impact: imp, track: scope.track, scope };
    if (singleNonEnMultiScope && activeTab !== 'records') {
      this._renderScopeChooser(panel, filteredTracks);
      return;
    }
    if (activeTab === 'overview') {
      this._renderOverview(panel, scoped, summaries, agg, imp, detailSnapshot, effectiveTrack, filteredTracks, scopedAll, allSessions, presentTracks);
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
      this._renderWeakness(panel, scoped, agg, imp, detailSnapshot, effectiveTrack, filteredTracks, scopedAll);
    } else if (activeTab === 'errors') {
      this._renderErrors(panel, agg, detailSnapshot, scoped, effectiveTrack, scopedAll);
    } else if (activeTab === 'records') {
      this._renderRecords(panel, localFiltered, summaries);
    }
  }

  _renderOverview(container, sessions, summaries, agg, imp, detailSnapshot, effectiveTrack = 'en', filteredTracks = ['en'], scopedAll = sessions, allSessions = sessions, presentTracks = filteredTracks) {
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
      if (sum.speedUnit !== 'Wpm' && sum.durationMs > 0) {
        const cpm = sum.speed;
        cpmSum += cpm;
        cpmCount++;
        if (cpm > bestCpm) bestCpm = cpm;
        zhCharsTotal += sum.completedUnits;
        zhKeysTotal += sum.keysPerUnit * sum.completedUnits;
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
    const baseStats = effectiveTrack === 'en' ? null : computeTrackBaseStats(sessions);
    const keyMean = effectiveTrack === 'en' ? agg.meanLat : (baseStats?.meanKeyLatMs || 0);
    const meanLatText = keyMean > 0 ? `${Math.round(keyMean)} ms` : '\u2014';
    const startDeltaText = effectiveTrack === 'en'
      ? (agg && agg.startLat > 0 && agg.meanLat > 0
          ? t('overview.word_start_delta', { ms: Math.max(0, Math.round(agg.startLat - agg.meanLat)) })
          : '')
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
      addCrossKpi(t('overview.avg_key_lat'), meanLatText);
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
          this._userPinnedTrack = true;
          this._userPinnedScheme = false;
          this.scopeScheme = null;
          this.scopeLayout = 'all';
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
      const zhSub = [
        bestCpm > 0 ? t('overview.best_wpm', { wpm: Math.round(bestCpm) }) : '',
        avgKpc > 0 ? `${avgKpc.toFixed(2)} ${t('metric.kpc')}` : '',
      ].filter(Boolean).join(' \u00b7 ');
      addKpi(t('metric.cpm'), avgCpm.toFixed(1), zhSub);
    } else if (isCode) {
      addKpi(t('metric.cpm_chars'), avgCpm.toFixed(1), bestCpm > 0 ? t('overview.best_wpm', { wpm: Math.round(bestCpm) }) : '');
    } else {
      addKpi(t('overview.avg_wpm'), avgWpm.toFixed(1), bestWpm > 0 ? t('overview.best_wpm', { wpm: Math.round(bestWpm) }) : '');
    }
    addKpi(t('overview.avg_acc'), `${avgAcc.toFixed(1)}%`, t('overview.target_acc', { pct: targetAcc }), accOk ? 'good' : '');
    addKpi(t('overview.sessions'), String(n), t('overview.total_min', { min: totalMin }));
    addKpi(t('overview.rhythm_iqr'), iqrCount ? `${avgIqrPct}%` : '\u2014', t('overview.avg_hes', { n: avgHes }));
    if (isZh) {
      const fkSub = baseStats && baseStats.firstKeyExtraMs > 0
        ? t('overview.first_key_delta', { ms: Math.round(baseStats.firstKeyExtraMs) })
        : '';
      addKpi(t('overview.avg_key_lat'), meanLatText, fkSub);
    } else if (isCode) {
      const symSub = baseStats && baseStats.symbolExtraMs > 0
        ? t('overview.sym_extra_delta', { ms: Math.round(baseStats.symbolExtraMs) })
        : '';
      addKpi(t('overview.avg_key_lat'), meanLatText, symSub);
    } else {
      addKpi(t('overview.inword_lat'), meanLatText, startDeltaText);
    }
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
    const isV3Track = isZh || isCode;
    const fullScope = detailSnapshot.scope;
    const focusBox = document.createElement('div');
    focusBox.className = 'box';
    const fh = document.createElement('h4');
    fh.textContent = t('overview.focus_status');
    focusBox.appendChild(fh);
    const fGrid = document.createElement('div');
    fGrid.className = 'focus-status-grid';
    const STATES_ORDER = ['active', 'done', 'rest', 'past'];
    const appendBreakthroughColumn = (colTitleText, entries, onChipClick) => {
      const col = document.createElement('div');
      col.className = 'focus-status-col';
      const colTitle = document.createElement('strong');
      colTitle.style.fontSize = '12.5px';
      colTitle.textContent = colTitleText;
      col.appendChild(colTitle);
      if (!entries.length) {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('overview.focus_none');
        col.appendChild(empty);
      } else {
        for (const state of STATES_ORDER) {
          const row = document.createElement('div');
          row.className = 'focus-status-row';
          const lbl = document.createElement('span');
          lbl.className = `focus-status-lbl st-${state}`;
          lbl.textContent = normalizeFocusState(state).label;
          row.appendChild(lbl);
          const group = entries.filter((e) => e.state === state);
          if (!group.length) {
            const dash = document.createElement('span');
            dash.className = 'sub';
            dash.textContent = '\u2014';
            row.appendChild(dash);
          } else {
            for (const item of group.slice(0, 6)) {
              const chip = document.createElement('button');
              chip.type = 'button';
              chip.className = `focus-chip fc-${state}`;
              const kEl = document.createElement('span');
              kEl.className = 'fc-k';
              kEl.textContent = item.label;
              const dEl = document.createElement('span');
              dEl.className = 'fc-d';
              const before = Number.isFinite(item.startExcess) ? `${Math.round(item.startExcess)} \u2192 ` : '';
              dEl.textContent = `${before}${Math.round(item.excess)} ms`;
              chip.append(kEl, dEl);
              chip.addEventListener('click', () => onChipClick(item));
              row.appendChild(chip);
            }
            if (group.length > 6) {
              const more = document.createElement('span');
              more.className = 'fc-more';
              more.textContent = `+${group.length - 6}`;
              row.appendChild(more);
            }
          }
          col.appendChild(row);
        }
      }
      fGrid.appendChild(col);
    };
    let enFocusMaps = null;
    let v3Eng = null;
    let v3Impact = null;
    let v3States = null;
    if (!isV3Track) {
      const useGlobalCache = this.historyCache && scopedAll.length === allSessions.length;
      const focusCache = useGlobalCache ? this.historyCache : null;
      const focusImpact = focusCache ? computeImpact(scopedAll, focusCache) : computeImpact(scopedAll);
      const focusSnapshot = { ...detailSnapshot, sessions: scopedAll, impact: focusImpact };
      enFocusMaps = {
        letter: computeFocusStatus('letter', scopedAll, focusImpact, focusCache),
        bigram: computeFocusStatus('bigram', scopedAll, focusImpact, focusCache),
      };
      for (const mode of ['letter', 'bigram']) {
        const isLetter = mode === 'letter';
        const entries = Object.values(enFocusMaps[mode]).map((st) => ({
          key: st.key,
          label: st.key,
          state: normalizeFocusState(st.status).state,
          startExcess: st.startExcess,
          excess: Number.isFinite(st.excess) ? st.excess : 0,
        }));
        appendBreakthroughColumn(
          isLetter ? t('stats.tab.letters') : t('stats.tab.bigrams'),
          entries,
          (item) => this.onOpenDetail(isLetter, item.key, focusSnapshot)
        );
      }
    } else {
      const fullV3Eng = this.getV3Engine ? this.getV3Engine(fullScope, scopedAll) : null;
      const fullV3Impact = fullV3Eng ? fullV3Eng.metrics.impact() : { units: {} };
      const fullV3States = fullV3Eng ? fullV3Eng.states : {};
      const fullSnapshotBase = { ...detailSnapshot, sessions: scopedAll, track: effectiveTrack, scope: fullScope, v3Engine: fullV3Eng };
      const leftEntries = [];
      const rightEntries = [];
      for (const [uid, st] of Object.entries(fullV3States || {})) {
        const norm = normalizeFocusState(st);
        const u = fullV3Impact.units?.[uid];
        const startEx = fullV3Eng?.startExcess?.[uid] ?? st.startExcess;
        const curEx = u?.hasSamples ? unitExcess(u) : (Number.isFinite(st.lastExcess) ? st.lastExcess : 0);
        const entry = {
          key: uid,
          label: formatV3UnitLabel(uid, effectiveTrack),
          state: norm.state,
          startExcess: Number.isFinite(startEx) ? startEx : null,
          excess: Number.isFinite(curEx) ? curEx : 0,
          u,
          st,
        };
        if (validFocus(effectiveTrack, 'letter', uid)) leftEntries.push(entry);
        else if (validFocus(effectiveTrack, 'bigram', uid)) rightEntries.push(entry);
      }
      const leftTitle = effectiveTrack === 'zh-quanpin'
        ? t('overview.focus_qp_left')
        : effectiveTrack === 'zh-shuangpin'
        ? t('overview.focus_sp_left')
        : t('overview.focus_code_left');
      const rightTitle = effectiveTrack === 'zh-quanpin'
        ? t('overview.focus_qp_right')
        : effectiveTrack === 'zh-shuangpin'
        ? t('overview.focus_sp_right')
        : t('overview.focus_code_right');
      const openV3Focus = (item) => this.onOpenDetail(true, item.key, {
        ...fullSnapshotBase,
        v3Unit: item.u || null,
        v3State: item.st || null,
      });
      appendBreakthroughColumn(leftTitle, leftEntries, openV3Focus);
      appendBreakthroughColumn(rightTitle, rightEntries, openV3Focus);
      v3Eng = this.getV3Engine ? this.getV3Engine(fullScope, sessions) : null;
      v3Impact = v3Eng ? v3Eng.metrics.impact() : { units: {} };
      v3States = fullV3States;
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
    if (!isV3Track) {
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
            const norm = normalizeFocusState(st.status);
            const pill = document.createElement('span');
            pill.className = `ov-status-pill ${norm.state}`;
            pill.textContent = norm.label;
            tdKey.appendChild(pill);
          }
          const raw = rawMap && rawMap[item.key];
          const errRate = raw && raw.n > 0
            ? raw.err / raw.n
            : item.n > 0 && Number.isFinite(item.err)
            ? item.err / item.n
            : 0;
          const signedLat = item.exLatSigned != null && Number.isFinite(item.exLatSigned)
            ? item.exLatSigned
            : Number.isFinite(item.excess)
            ? item.excess
            : 0;
          const tdLat = document.createElement('td');
          tdLat.className = 'tnum';
          tdLat.textContent = `${signedLat >= 0 ? '+' : ''}${Math.round(signedLat)} ms`;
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
      grid.appendChild(buildTopBox('overview.weakest_letters', true, imp.letters, agg.letters, enFocusMaps.letter, 'overview.all_letters', 'weakness', 'letters'));
      grid.appendChild(buildTopBox('overview.weakest_bigrams', false, imp.bigrams, agg.bigrams, enFocusMaps.bigram, 'overview.all_bigrams', 'weakness', 'bigrams'));
      grid.appendChild(buildTopErrorsBox());
    } else {
      const lang = getLang();
      const v3SnapBase = { ...detailSnapshot, sessions, track: effectiveTrack, scope: fullScope, v3Engine: v3Eng };
      const unitRx = isCode ? /^(sym:|cpair:)/ : /^(syl:|dim:|final:|in_syllable:|cross_syllable:)/;
      const seenLbl = new Set();
      const topUnits = [];
      for (const [id, u] of Object.entries(v3Impact.units || {})
          .filter(([id, u]) => u && u.hasSamples && u.savedSecPerK > 0 && (unitRx.test(id) || (!isCode && id.length === 1)))
          .sort((a, b) => compareImpact(a[1], a[0], b[1], b[0]))) {
            const lbl = formatV3UnitLabel(id, effectiveTrack);
            if (seenLbl.has(lbl)) continue;
            seenLbl.add(lbl);
            topUnits.push({ id, lbl, u, st: v3States[id] || null });
            if (topUnits.length >= 5) break;
      }
      const col1 = document.createElement('div');
      col1.className = 'box';
      const h1 = document.createElement('h4');
      h1.textContent = t('overview.weakest_units');
      col1.appendChild(h1);
      if (!topUnits.length) {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('detail.no_data');
        col1.appendChild(empty);
      } else {
        const tbl = document.createElement('table');
        tbl.className = 'tbl';
        for (const item of topUnits) {
          const tr = document.createElement('tr');
          tr.className = 'click';
          tr.addEventListener('click', () => this.onOpenDetail(true, item.id, { ...v3SnapBase, v3Unit: item.u, v3State: item.st }));
          const tdKey = document.createElement('td');
          const chip = document.createElement('span');
          chip.className = 'focus-chip';
          chip.textContent = item.lbl;
          tdKey.appendChild(chip);
          if (item.st) {
            const norm = normalizeFocusState(item.st);
            const pill = document.createElement('span');
            pill.className = `ov-status-pill ${norm.state}`;
            pill.textContent = norm.label;
            tdKey.appendChild(pill);
          }
          const tdLat = document.createElement('td');
          tdLat.className = 'tnum';
          const ex = Math.round(item.u.latencyDeltaMs || 0);
          tdLat.textContent = `${ex >= 0 ? '+' : ''}${ex} ms`;
          const tdSav = document.createElement('td');
          tdSav.className = 'tnum sub';
          tdSav.style.textAlign = 'right';
          tdSav.textContent = formatSavedSec(item.u.savedSecPerK);
          tr.append(tdKey, tdLat, tdSav);
          tbl.appendChild(tr);
        }
        col1.appendChild(tbl);
      }
      appendJumpFooter(col1, 'overview.all_weakness', 'weakness', isCode ? 'symbols' : null);
      grid.appendChild(col1);
      if (isZh) {
        const col2 = document.createElement('div');
        col2.className = 'box';
        const h2 = document.createElement('h4');
        h2.textContent = t('overview.zh_error_words');
        col2.appendChild(h2);
        const errWords = [...zhErrorCounts(sessions).entries()]
          .sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0]))
          .slice(0, 5);
        if (!errWords.length) {
          const empty = document.createElement('div');
          empty.className = 'sub';
          empty.textContent = t('detail.no_data');
          col2.appendChild(empty);
        } else {
          const tbl = document.createElement('table');
          tbl.className = 'tbl';
          for (const [word, cnt] of errWords) {
            const tr = document.createElement('tr');
            const tdW = document.createElement('td');
            tdW.textContent = word;
            const tdC = document.createElement('td');
            tdC.className = 'tnum sub';
            tdC.style.textAlign = 'right';
            tdC.textContent = `${cnt}\u00d7`;
            tr.append(tdW, tdC);
            tbl.appendChild(tr);
          }
          col2.appendChild(tbl);
        }
        appendJumpFooter(col2, 'overview.all_errors', 'errors');
        grid.appendChild(col2);
        const col3 = document.createElement('div');
        col3.className = 'box';
        const h3 = document.createElement('h4');
        h3.textContent = t('overview.zh_confusions');
        col3.appendChild(h3);
        const phon = baseStats?.phonetic?.counts || {};
        const phonItems = [
          ...PHONETIC_GROUPS.map((g) => ({ lbl: t(`errors.phonetic_${g}`), cnt: phon[g] || 0 })),
          { lbl: t('errors.phonetic_yu_v'), cnt: phon.yu_v || 0 },
          { lbl: t('errors.cross_scheme_title'), cnt: phon.cross_scheme || 0 },
          { lbl: t('errors.cross_scheme_col'), cnt: phon.scheme_variant || 0 },
        ].filter((x) => x.cnt > 0).sort((a, b) => b.cnt - a.cnt).slice(0, 5);
        const fallbackConfs = phonItems.length ? [] : flattenBaseConfusions(baseStats?.confusions).slice(0, 5);
        if (!phonItems.length && !fallbackConfs.length) {
          const empty = document.createElement('div');
          empty.className = 'sub';
          empty.textContent = t('detail.no_data');
          col3.appendChild(empty);
        } else {
          const tbl = document.createElement('table');
          tbl.className = 'tbl';
          if (phonItems.length) {
            for (const item of phonItems) {
              const tr = document.createElement('tr');
              const tdL = document.createElement('td');
              tdL.textContent = item.lbl;
              const tdC = document.createElement('td');
              tdC.className = 'tnum sub';
              tdC.style.textAlign = 'right';
              tdC.textContent = `${item.cnt}\u00d7`;
              tr.append(tdL, tdC);
              tbl.appendChild(tr);
            }
          } else {
            for (const c of fallbackConfs) {
              const tr = document.createElement('tr');
              const tdL = document.createElement('td');
              tdL.className = 'mono';
              tdL.textContent = `${visibleChar(c.expected, lang)} \u2192 ${visibleChar(c.typed, lang)}`;
              const tdC = document.createElement('td');
              tdC.className = 'tnum sub';
              tdC.style.textAlign = 'right';
              tdC.textContent = `${c.count}\u00d7`;
              tr.append(tdL, tdC);
              tbl.appendChild(tr);
            }
          }
          col3.appendChild(tbl);
        }
        appendJumpFooter(col3, 'overview.all_errors', 'errors');
        grid.appendChild(col3);
      } else {
        const col2 = document.createElement('div');
        col2.className = 'box';
        const h2 = document.createElement('h4');
        h2.textContent = t('overview.code_shift_bracket');
        col2.appendChild(h2);
        const codeRows = [
          { lbl: t('errors.shift_missed'), cnt: baseStats?.shiftMissed || 0 },
          { lbl: t('errors.shift_extra'), cnt: baseStats?.shiftExtra || 0 },
          { lbl: t('errors.bracket_mismatch'), cnt: baseStats?.bracketMismatch || 0 },
          { lbl: t('errors.same_hand_shift'), cnt: baseStats?.sameHandShift || 0 },
        ].filter((x) => x.cnt > 0).sort((a, b) => b.cnt - a.cnt);
        if (!codeRows.length) {
          const empty = document.createElement('div');
          empty.className = 'sub';
          empty.textContent = t('detail.no_data');
          col2.appendChild(empty);
        } else {
          const tbl = document.createElement('table');
          tbl.className = 'tbl';
          for (const item of codeRows) {
            const tr = document.createElement('tr');
            const tdL = document.createElement('td');
            tdL.textContent = item.lbl;
            const tdC = document.createElement('td');
            tdC.className = 'tnum sub';
            tdC.style.textAlign = 'right';
            tdC.textContent = `${item.cnt}\u00d7`;
            tr.append(tdL, tdC);
            tbl.appendChild(tr);
          }
          col2.appendChild(tbl);
        }
        appendJumpFooter(col2, 'overview.all_shift', 'weakness', 'shift');
        grid.appendChild(col2);
        const col3 = document.createElement('div');
        col3.className = 'box';
        const h3 = document.createElement('h4');
        h3.textContent = t('overview.code_confusions');
        col3.appendChild(h3);
        const codeConfs = flattenBaseConfusions(baseStats?.confusions).slice(0, 5);
        if (!codeConfs.length) {
          const empty = document.createElement('div');
          empty.className = 'sub';
          empty.textContent = t('detail.no_data');
          col3.appendChild(empty);
        } else {
          const tbl = document.createElement('table');
          tbl.className = 'tbl';
          for (const c of codeConfs) {
            const tr = document.createElement('tr');
            if (c.expected && c.expected.length === 1) {
              tr.className = 'click';
              const uid = `sym:${c.expected}`;
              tr.addEventListener('click', () => this.onOpenDetail(true, uid, { ...v3SnapBase, v3Unit: v3Impact.units?.[uid] || null, v3State: v3States[uid] || null }));
            }
            const tdL = document.createElement('td');
            tdL.className = 'mono';
            tdL.textContent = `${visibleChar(c.expected, lang)} \u2192 ${visibleChar(c.typed, lang)}`;
            const tdC = document.createElement('td');
            tdC.className = 'tnum sub';
            tdC.style.textAlign = 'right';
            tdC.textContent = `${c.count}\u00d7`;
            tr.append(tdL, tdC);
            tbl.appendChild(tr);
          }
          col3.appendChild(tbl);
        }
        appendJumpFooter(col3, 'overview.all_errors', 'errors');
        grid.appendChild(col3);
      }
    }
    container.appendChild(grid);
    if (presentTracks.length >= 2) {
      const otherTracks = presentTracks.filter((tr) => tr !== effectiveTrack);
      if (otherTracks.length) {
        const bar = document.createElement('div');
        bar.className = 'box ov-cross-bar';
        const lbl = document.createElement('span');
        lbl.className = 'sub';
        lbl.textContent = `${t('overview.other_tracks')}：`;
        bar.appendChild(lbl);
        for (const tr of otherTracks) {
          const trSessions = allSessions.filter((s) => (s.track || 'en') === tr);
          let spdSum = 0;
          let spdN = 0;
          for (const s of trSessions) {
            const sm = summaries.get(s.id);
            if (!sm) continue;
            const val = tr === 'en' ? sm.wpm : sm.speed;
            if (Number.isFinite(val)) {
              spdSum += val;
              spdN++;
            }
          }
          const avgSpd = spdN ? (spdSum / spdN).toFixed(1) : '\u2014';
          const unitLbl = tr === 'en' ? 'WPM' : tr === 'code' ? t('metric.cpm_chars') : t('metric.cpm');
          const btn = document.createElement('button');
          btn.type = 'button';
          btn.className = 'ov-cross-btn';
          btn.dataset.switchTrack = tr;
          btn.textContent = `${t(`track.${tr}`)} ${t('overview.track_sessions_short', { n: trSessions.length })} \u00b7 ${avgSpd} ${unitLbl} \u2192`;
          btn.addEventListener('click', () => {
            this.scopeTrack = tr;
            this._userPinnedTrack = true;
            this._userPinnedScheme = false;
            this.scopeScheme = null;
            this.scopeLayout = 'all';
            this.weaknessSubTab = null;
            this.render();
          });
          bar.appendChild(btn);
        }
        container.appendChild(bar);
      }
    }
  }

  _renderScopeChooser(container, filteredTracks) {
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
        this._userPinnedTrack = true;
        this._userPinnedScheme = false;
        this.scopeScheme = null;
        this.scopeLayout = 'all';
        this.weaknessSubTab = null;
        this.render();
      });
      row.appendChild(btn);
    }
    box.appendChild(row);
    container.appendChild(box);
  }

  _renderWeakness(container, sessions, agg, imp, detailSnapshot, effectiveTrack, filteredTracks, scopedAll = sessions) {
    if (effectiveTrack === 'multi' && filteredTracks.length >= 1) {
      this._renderScopeChooser(container, filteredTracks);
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
      this.activeFocusBtnKind = 'en';
      this.activeV3FocusBar = null;
      const isLetter = this.weaknessSubTab === 'letters';
      const mode = isLetter ? 'letter' : 'bigram';
      const enScope = detailSnapshot.scope;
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
    const scope = detailSnapshot.scope;
    const v3Eng = this.getV3Engine ? this.getV3Engine(scope, sessions) : null;
    const fullV3Eng = this.getV3Engine ? this.getV3Engine(scope, scopedAll) : v3Eng;
    const v3Impact = v3Eng ? v3Eng.metrics.impact() : { units: {} };
    const fullV3Impact = fullV3Eng ? fullV3Eng.metrics.impact() : v3Impact;
    const fullV3States = fullV3Eng ? fullV3Eng.states : (v3Eng ? v3Eng.states : {});
    const subTab = this.weaknessSubTab;
    const subIdx = subTabs.indexOf(subTab);
    const v3SnapBase = { ...detailSnapshot, sessions, track, scope, v3Engine: v3Eng };

    if (track === 'code' && subTab === 'shift') {
      this.activeScatterMode = null;
      this.activeScatterCtrl = null;
      this.activeV3FocusBar = null;
      const base = computeTrackBaseStats(sessions);
      const known = (base.leftShift || 0) + (base.rightShift || 0);
      const splitBox = document.createElement('div');
      splitBox.className = 'box';
      const grid = document.createElement('div');
      grid.className = 'shift-bars-grid';
      const makeSplitCard = (titleText, leftLabel, leftCnt, rightLabel, rightCnt, leftColor, rightColor) => {
        const card = document.createElement('div');
        const h = document.createElement('h4');
        h.style.marginBottom = '6px';
        h.textContent = titleText;
        card.appendChild(h);
        const total = leftCnt + rightCnt;
        if (!total) {
          const empty = document.createElement('div');
          empty.className = 'sub';
          empty.textContent = t('weakness.shift_no_side');
          card.appendChild(empty);
          return card;
        }
        const lPct = (leftCnt / total) * 100;
        const rPct = 100 - lPct;
        const bar = document.createElement('div');
        bar.className = 'shift-split-bar';
        const lSeg = document.createElement('div');
        lSeg.className = 'shift-split-seg';
        lSeg.style.width = `${lPct.toFixed(1)}%`;
        lSeg.style.background = leftColor;
        const rSeg = document.createElement('div');
        rSeg.className = 'shift-split-seg';
        rSeg.style.width = `${rPct.toFixed(1)}%`;
        rSeg.style.background = rightColor;
        bar.append(lSeg, rSeg);
        card.appendChild(bar);
        const leg = document.createElement('div');
        leg.className = 'shift-split-legend';
        const lTxt = document.createElement('span');
        lTxt.textContent = `${leftLabel} ${lPct.toFixed(0)}% (${leftCnt})`;
        const rTxt = document.createElement('span');
        rTxt.textContent = `${rightLabel} ${rPct.toFixed(0)}% (${rightCnt})`;
        leg.append(lTxt, rTxt);
        card.appendChild(leg);
        const note = document.createElement('div');
        note.className = 'sub';
        note.style.marginTop = '4px';
        note.textContent = t('weakness.shift_known_note', { n: known });
        card.appendChild(note);
        return card;
      };
      const sameCnt = base.sameHandShift || 0;
      const oppCnt = Math.max(0, known - sameCnt);
      grid.appendChild(makeSplitCard(
        t('weakness.shift_lr_title'),
        formatV3UnitLabel('shift:L', 'code'),
        base.leftShift || 0,
        formatV3UnitLabel('shift:R', 'code'),
        base.rightShift || 0,
        'var(--accent)',
        'color-mix(in srgb, var(--accent) 45%, var(--muted))'
      ));
      grid.appendChild(makeSplitCard(
        t('weakness.shift_hand_title'),
        t('weakness.shift_same_hand'),
        sameCnt,
        t('weakness.shift_opp_hand'),
        oppCnt,
        'var(--err)',
        'var(--ok)'
      ));
      splitBox.appendChild(grid);
      container.appendChild(splitBox);

      const topSymsBox = document.createElement('div');
      topSymsBox.className = 'box';
      const th = document.createElement('h4');
      th.textContent = t('weakness.shift_top_syms');
      topSymsBox.appendChild(th);
      const topSyms = Object.entries(base.sameHandBySymbol || {})
        .filter(([, cnt]) => cnt > 0)
        .sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0]))
        .slice(0, 5);
      if (!topSyms.length) {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('detail.no_data');
        topSymsBox.appendChild(empty);
      } else {
        const hint = document.createElement('div');
        hint.className = 'sub';
        hint.style.marginBottom = '8px';
        hint.textContent = t('weakness.shift_top_syms_hint');
        topSymsBox.appendChild(hint);
        const chipRow = document.createElement('div');
        chipRow.className = 'row2';
        for (const [sym, cnt] of topSyms) {
          const uid = `sym:${sym}`;
          const chip = document.createElement('button');
          chip.type = 'button';
          chip.className = 'focus-chip';
          chip.dataset.sameHandSym = sym;
          chip.textContent = `${sym} \u00b7 ${cnt}\u00d7`;
          chip.addEventListener('click', () => this.onOpenDetail(true, uid, {
            ...v3SnapBase,
            v3Unit: v3Impact.units?.[uid] || null,
            v3State: fullV3States[uid] || null,
          }));
          chipRow.appendChild(chip);
        }
        topSymsBox.appendChild(chipRow);
      }
      container.appendChild(topSymsBox);

      const shiftIds = ['shift:L', 'shift:R', 'shift:same_hand'];
      const shiftRows = shiftIds
        .map((id) => ({ id, u: v3Impact.units?.[id] || null }))
        .filter((x) => x.u && x.u.hasSamples);
      const tblBox = document.createElement('div');
      tblBox.className = 'box';
      if (!shiftRows.length) {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('detail.no_data');
        tblBox.appendChild(empty);
      } else {
        const tblWrap = document.createElement('div');
        tblWrap.className = 'tblwrap';
        const tbl = document.createElement('table');
        tbl.className = 'tbl';
        const thead = document.createElement('thead');
        const htr = document.createElement('tr');
        for (const lbl of [
          t('weakness.col_dim'),
          t('metric.samples'),
          t('metric.avg_lat'),
          t('weakness.col_vs_base'),
          t('metric.err_rate'),
          t('metric.saved_per_1k_code'),
        ]) {
          const cth = document.createElement('th');
          cth.textContent = lbl;
          htr.appendChild(cth);
        }
        thead.appendChild(htr);
        tbl.appendChild(thead);
        const tbody = document.createElement('tbody');
        for (const r of shiftRows) {
          const tr = document.createElement('tr');
          tr.dataset.shiftId = r.id;
          const tdName = document.createElement('td');
          tdName.className = 'mono';
          tdName.textContent = formatV3UnitLabel(r.id, 'code');
          const tdN = document.createElement('td');
          tdN.className = 'tnum';
          tdN.textContent = String(r.u.rawAttempts);
          const tdLat = document.createElement('td');
          tdLat.className = 'tnum';
          tdLat.textContent = Number.isFinite(r.u.predicted) ? `${Math.round(r.u.predicted)} ms` : '\u2014';
          const tdEx = document.createElement('td');
          tdEx.className = 'tnum';
          const ex = Math.round(r.u.latencyDeltaMs || 0);
          tdEx.textContent = `${ex >= 0 ? '+' : ''}${ex} ms`;
          const tdErr = document.createElement('td');
          tdErr.className = 'tnum';
          if (r.id === 'shift:same_hand') {
            tdErr.textContent = '\u2014';
          } else {
            const er = r.u.attempts > 0 ? (r.u.errors / r.u.attempts) * 100 : 0;
            tdErr.textContent = `${er.toFixed(1)}%`;
          }
          const tdImp = document.createElement('td');
          tdImp.className = 'tnum';
          tdImp.textContent = formatSavedSec(r.u.savedSecPerK);
          tr.append(tdName, tdN, tdLat, tdEx, tdErr, tdImp);
          tbody.appendChild(tr);
        }
        tbl.appendChild(tbody);
        tblWrap.appendChild(tbl);
        tblBox.appendChild(tblWrap);
      }
      const noPinNote = document.createElement('div');
      noPinNote.className = 'sub';
      noPinNote.style.marginTop = '8px';
      noPinNote.textContent = t('weakness.shift_no_pin_note');
      tblBox.appendChild(noPinNote);
      container.appendChild(tblBox);
      return;
    }

    const focusMode = (subTab === 'syllables' || subTab === 'sp_pairs' || subTab === 'cross_char' || subTab === 'operators') ? 'bigram' : 'letter';
    this.activeScatterScope = scope;
    this.activeScatterMode = focusMode;
    this.activeFocusBtnKind = 'v3';
    const manualList = this._manualListFor(focusMode, scope);
    const autoFocusAll = fullV3Eng ? selectFocusV3Filtered(fullV3Impact, fullV3States, focusMode) : [];
    const activeFocusList = this.getActiveFocus(focusMode, scope) || [];

    const focusBar = document.createElement('div');
    focusBar.className = 'box weak-focus-bar';
    let sharedPoolSuffix = '';
    let otherSubTabLabel = '';
    if (track === 'zh-quanpin' && (subTab === 'keys' || subTab === 'initials_finals')) {
      sharedPoolSuffix = t('weakness.shared_qp');
      otherSubTabLabel = subTab === 'keys' ? t('stats.sub_initials_finals') : t('stats.sub_keys');
    } else if (track === 'zh-shuangpin' && (subTab === 'sp_pairs' || subTab === 'cross_char')) {
      sharedPoolSuffix = t('weakness.shared_sp');
      otherSubTabLabel = subTab === 'sp_pairs' ? t('stats.sub_cross_char') : t('stats.sub_sp_pairs');
    }
    const renderFocusBar = (curManual) => {
      focusBar.replaceChildren();
      const autoGrp = document.createElement('div');
      autoGrp.className = 'weak-focus-grp';
      const autoLbl = document.createElement('span');
      autoLbl.className = 'sub';
      autoLbl.textContent = `${t('weakness.auto_label')}${sharedPoolSuffix}：`;
      autoGrp.appendChild(autoLbl);
      if (!autoFocusAll.length) {
        const none = document.createElement('span');
        none.className = 'sub';
        none.textContent = t('weakness.auto_none');
        autoGrp.appendChild(none);
      } else {
        for (const uid of autoFocusAll) {
          const chip = document.createElement('button');
          chip.type = 'button';
          chip.className = 'focus-chip';
          chip.textContent = formatV3UnitLabel(uid, track);
          chip.addEventListener('click', () => this.onOpenDetail(true, uid, {
            ...v3SnapBase,
            v3Unit: v3Impact.units?.[uid] || fullV3Impact.units?.[uid] || null,
            v3State: fullV3States[uid] || null,
          }));
          autoGrp.appendChild(chip);
        }
        if (!curManual.length && otherSubTabLabel && !autoFocusAll.some((uid) => matchesWeaknessSubTab(track, subIdx, uid))) {
          const note = document.createElement('span');
          note.className = 'sub';
          note.textContent = t('weakness.all_in_other_tab', { tab: otherSubTabLabel });
          autoGrp.appendChild(note);
        }
      }
      focusBar.appendChild(autoGrp);
      if (curManual.length) {
        const manGrp = document.createElement('div');
        manGrp.className = 'weak-focus-grp';
        const manLbl = document.createElement('span');
        manLbl.className = 'sub';
        manLbl.textContent = `${t('weakness.manual_label')}${sharedPoolSuffix}：`;
        manGrp.appendChild(manLbl);
        for (const uid of curManual) {
          const chip = document.createElement('button');
          chip.type = 'button';
          chip.className = 'focus-chip on';
          chip.textContent = `${formatV3UnitLabel(uid, track)} \u00d7`;
          chip.addEventListener('click', () => this.onTogglePin(focusMode, uid, scope));
          manGrp.appendChild(chip);
        }
        if (otherSubTabLabel && !curManual.some((uid) => matchesWeaknessSubTab(track, subIdx, uid))) {
          const note = document.createElement('span');
          note.className = 'sub';
          note.textContent = t('weakness.all_in_other_tab', { tab: otherSubTabLabel });
          manGrp.appendChild(note);
        }
        const backBtn = document.createElement('button');
        backBtn.type = 'button';
        backBtn.className = 'btn btn-sm';
        backBtn.textContent = t('focus.back_to_auto');
        backBtn.addEventListener('click', () => this.onClearPins(focusMode, scope));
        manGrp.appendChild(backBtn);
        focusBar.appendChild(manGrp);
      }
      const summary = document.createElement('span');
      summary.className = 'sub tnum weak-focus-summary';
      summary.textContent = curManual.length
        ? t('weakness.summary_manual', { n: curManual.length, max: MAX_MANUAL_FOCUS })
        : t('weakness.summary_auto', { n: autoFocusAll.length });
      focusBar.appendChild(summary);
    };
    renderFocusBar(manualList);
    this.activeV3FocusBar = renderFocusBar;
    container.appendChild(focusBar);

    const allRows = Object.entries(v3Impact.units || {})
      .filter(([id, u]) => u && u.hasSamples && matchesWeaknessSubTab(track, subIdx, id))
      .map(([id, u]) => {
        const st = fullV3States[id] || null;
        const norm = st ? normalizeFocusState(st) : null;
        return {
          key: id,
          id,
          label: formatV3UnitLabel(id, track),
          shortLabel: formatShortV3Label(id, track),
          n: u.rawAttempts,
          lat: Number.isFinite(u.predicted) ? u.predicted : null,
          x: Number.isFinite(u.latencyDeltaMs) ? u.latencyDeltaMs : 0,
          y: u.attempts > 0 ? (u.errors / u.attempts) * 100 : 0,
          impact: Number.isFinite(u.savedSecPerK) ? u.savedSecPerK : 0,
          u,
          st,
          norm,
          spLvl: track === 'zh-shuangpin' ? spMasteryLevelFor(id, fullV3Impact) : null,
        };
    });

    const subKey = `${track}:${subTab}`;
    const isDense = subTab === 'syllables' || subTab === 'sp_pairs' || subTab === 'cross_char' || subTab === 'operators';
    const scatterShowAll = Boolean(this.v3ScatterAll[subKey]);
    let headerExtraEl = null;
    if (isDense && allRows.length > BIGRAM_SCATTER_TOP) {
      const toggleBtn = document.createElement('button');
      toggleBtn.type = 'button';
      toggleBtn.className = 'btn btn-sm';
      toggleBtn.textContent = scatterShowAll
        ? t('stats.scatter_top40')
        : t('stats.scatter_all', { n: allRows.length });
      toggleBtn.addEventListener('click', () => {
        this.v3ScatterAll[subKey] = !scatterShowAll;
        this.render();
      });
      headerExtraEl = toggleBtn;
    }
    const scatterRows = [...allRows].sort((a, b) => compareImpact(a.u, a.id, b.u, b.id));
    this.activeScatterCtrl = renderScatterSection(container, {
      title: t(`stats.sub_${subTab}`),
      items: scatterRows,
      maxVisible: isDense && !scatterShowAll ? BIGRAM_SCATTER_TOP : Infinity,
      manualList,
      activeFocusList,
      maxPins: MAX_MANUAL_FOCUS,
      headerExtraEl,
      unitSuffix: track === 'code' ? t('metric.saved_per_1k_code') : t('metric.saved_per_1k_chars'),
      impactIsSeconds: true,
      canPin: (k) => validFocus(track, focusMode, k),
      hideHeadRight: true,
      formatLabel: (k) => formatV3UnitLabel(k, track),
      onTogglePin: (key) => this.onTogglePin(focusMode, key, scope),
      onClearPins: () => this.onClearPins(focusMode, scope),
      onOpenDetail: (key) => this.onOpenDetail(true, key, {
        ...v3SnapBase,
        v3Unit: v3Impact.units?.[key] || null,
        v3State: fullV3States[key] || null,
      }),
      showTip: this.showTip,
      hideTip: this.hideTip,
    });
    if (this.activeScatterCtrl && this.activeScatterCtrl.destroy) {
      this.activeDisposers.push(this.activeScatterCtrl.destroy);
    }

    const tblBox = document.createElement('div');
    tblBox.className = 'box';
    if (!allRows.length) {
      const empty = document.createElement('div');
      empty.className = 'sub';
      empty.textContent = t('detail.no_data');
      tblBox.appendChild(empty);
      container.appendChild(tblBox);
      return;
    }
    const hasLowSamples = allRows.some((r) => r.n < 5);
    if (hasLowSamples) {
      const ctlRow = document.createElement('div');
      ctlRow.className = 'row2';
      ctlRow.style.justifyContent = 'flex-end';
      ctlRow.style.marginBottom = '8px';
      const lbl = document.createElement('label');
      lbl.className = 'sub';
      lbl.style.display = 'inline-flex';
      lbl.style.alignItems = 'center';
      lbl.style.gap = '6px';
      lbl.style.cursor = 'pointer';
      const chk = document.createElement('input');
      chk.type = 'checkbox';
      chk.checked = this.hideLowSamples;
      chk.addEventListener('change', () => {
        this.hideLowSamples = chk.checked;
        this.render();
      });
      const txt = document.createElement('span');
      txt.textContent = t('stats.hide_low_sample');
      lbl.append(chk, txt);
      ctlRow.appendChild(lbl);
      tblBox.appendChild(ctlRow);
    }
    const filteredRows = this.hideLowSamples ? allRows.filter((r) => r.n >= 5) : allRows;
    if (!this.v3TableSort[subKey]) {
      this.v3TableSort[subKey] = { col: 'impact', dir: -1 };
    }
    const sortState = this.v3TableSort[subKey];
    const STATE_RANK = { active: 4, rest: 3, done: 2, past: 1 };
    const sortedRows = [...filteredRows].sort((a, b) => {
      const dir = sortState.dir;
      const col = sortState.col;
      if (col === 'label') return a.label.localeCompare(b.label) * dir;
      if (col === 'status') {
        const ra = a.norm ? (STATE_RANK[a.norm.state] || 0) : 0;
        const rb = b.norm ? (STATE_RANK[b.norm.state] || 0) : 0;
        if (ra !== rb) return (ra - rb) * dir;
        return compareImpact(a.u, a.id, b.u, b.id);
      }
      const va = a[col] == null ? -Infinity : a[col];
      const vb = b[col] == null ? -Infinity : b[col];
      if (va === vb) return compareImpact(a.u, a.id, b.u, b.id);
      return (va - vb) * dir;
    });
    const maxPosX = Math.max(1, ...filteredRows.map((r) => Math.max(0, r.x || 0)));
    const maxErr = Math.max(1, ...filteredRows.map((r) => r.y || 0));
    const maxImp = Math.max(0.01, ...filteredRows.map((r) => r.impact || 0));
    const tblWrap = document.createElement('div');
    tblWrap.className = 'tblwrap';
    const tbl = document.createElement('table');
    tbl.className = 'tbl';
    const columns = [
      { id: 'label', label: t('weakness.col_dim'), sortable: true },
      { id: 'n', label: t('metric.samples'), sortable: true },
      { id: 'lat', label: t('metric.avg_lat'), sortable: true },
      { id: 'x', label: t('weakness.col_vs_base'), sortable: true },
      { id: 'y', label: t('metric.err_rate'), sortable: true },
      { id: 'impact', label: t(track === 'code' ? 'metric.saved_per_1k_code' : 'col.sec_per_1k_chars'), sortable: true },
      { id: 'status', label: t('col.status'), sortable: true },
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
          if (sortState.col === col.id) sortState.dir = -sortState.dir;
          else {
            sortState.col = col.id;
            sortState.dir = col.id === 'label' ? 1 : -1;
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
    const expanded = Boolean(this.v3ShowAll[subKey]);
    const visibleRows = expanded ? sortedRows : sortedRows.slice(0, V3_TABLE_COLLAPSE_LIMIT);
    const manualSet = new Set(manualList);
    const tbody = document.createElement('tbody');
    for (const r of visibleRows) {
      const tr = document.createElement('tr');
      tr.className = `click${r.n < 5 ? ' low-sample' : ''}`;
      tr.addEventListener('click', () => this.onOpenDetail(true, r.id, {
        ...v3SnapBase,
        v3Unit: r.u,
        v3State: r.st,
      }));
      const tdName = document.createElement('td');
      const chip = document.createElement('span');
      const isOn = manualSet.has(r.id);
      chip.className = `focus-chip${isOn ? ' on' : ''}`;
      chip.textContent = r.label;
      this.activeFocusChips.set(r.id, chip);
      tdName.appendChild(chip);
      if (r.st?.flags?.limitedCoverage) {
        const lim = document.createElement('span');
        lim.className = 'ov-status-pill rest';
        lim.textContent = t('stats.limited_coverage');
        tdName.appendChild(lim);
      }
      const tdN = document.createElement('td');
      tdN.className = 'tnum';
      tdN.textContent = String(r.n);
      const tdLat = document.createElement('td');
      tdLat.className = 'tnum';
      tdLat.textContent = r.lat != null ? `${Math.round(r.lat)} ms` : '\u2014';
      const tdEx = document.createElement('td');
      const exRounded = Math.round(r.x);
      tdEx.appendChild(makeInlineBarCell(`${exRounded >= 0 ? '+' : ''}${exRounded} ms`, Math.max(0, r.x) / maxPosX));
      const tdErr = document.createElement('td');
      tdErr.appendChild(makeInlineBarCell(`${r.y.toFixed(1)}%`, r.y / maxErr));
      const tdImp = document.createElement('td');
      tdImp.appendChild(makeInlineBarCell(formatSavedSec(r.impact), r.impact / maxImp));
      const tdSt = document.createElement('td');
      if (r.norm || r.spLvl != null) {
        if (r.norm) {
          const pill = document.createElement('span');
          pill.className = `ov-status-pill ${r.norm.state}`;
          pill.textContent = r.norm.label;
          tdSt.appendChild(pill);
        }
        if (r.spLvl != null) {
          const lvlTag = document.createElement('span');
          lvlTag.className = 'sp-lvl-tag';
          lvlTag.textContent = `L${r.spLvl}`;
          tdSt.appendChild(lvlTag);
        }
      } else {
        tdSt.className = 'sub';
        tdSt.textContent = '\u2014';
      }
      const tdFocus = document.createElement('td');
      if (validFocus(track, focusMode, r.id)) {
        const pinBtn = document.createElement('button');
        pinBtn.type = 'button';
        pinBtn.className = `weak-pin-btn${isOn ? ' on' : ''}`;
        pinBtn.textContent = t(isOn ? 'weakness.pin_on' : 'weakness.pin_add');
        pinBtn.setAttribute('aria-pressed', String(isOn));
        pinBtn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          this.onTogglePin(focusMode, r.id, scope);
        });
        this.activeFocusButtons.set(r.id, pinBtn);
        tdFocus.appendChild(pinBtn);
      } else {
        tdFocus.className = 'sub';
        tdFocus.textContent = '\u2014';
      }
      tr.append(tdName, tdN, tdLat, tdEx, tdErr, tdImp, tdSt, tdFocus);
      tbody.appendChild(tr);
    }
    tbl.appendChild(tbody);
    tblWrap.appendChild(tbl);
    tblBox.appendChild(tblWrap);
    if (sortedRows.length > V3_TABLE_COLLAPSE_LIMIT) {
      const moreBar = document.createElement('div');
      moreBar.className = 'table-more-bar';
      const moreBtn = document.createElement('button');
      moreBtn.type = 'button';
      moreBtn.className = 'btn btn-sm';
      moreBtn.textContent = expanded
        ? t('stats.show_less_30')
        : t('stats.show_all', { n: sortedRows.length });
      moreBtn.addEventListener('click', () => {
        this.v3ShowAll[subKey] = !expanded;
        this.render();
      });
      moreBar.appendChild(moreBtn);
      tblBox.appendChild(moreBar);
    }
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
    const activeFocusList = this.getActiveFocus(mode,this.activeScatterScope) || [];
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

  _renderErrors(container, agg, detailSnapshot, sessions = [], effectiveTrack = 'en', scopedAll = sessions) {
    const kinds = agg.errorKinds || {};
    const totalErrs = Object.values(kinds).reduce((a, b) => a + b, 0);
    const isZh = capabilities(effectiveTrack).isChinese;
    const isCode = capabilities(effectiveTrack).isCode;
    let nonEnBase = null;
    const zhSessions = (sessions || []).filter((s) => capabilities(s.track).isChinese);
    if (zhSessions.length > 0 && isZh) {
      nonEnBase = computeTrackBaseStats(zhSessions);
      const phonCounts = nonEnBase.phonetic.counts;
      const groups = phonCounts.yu_v > 0 ? [...PHONETIC_GROUPS, 'yu_v'] : PHONETIC_GROUPS;
      const activeGroups = groups.filter((g) => (phonCounts[g] || 0) > 0);
      const pBox = document.createElement('div');
      pBox.className = 'box phonetic-card';
      const ph = document.createElement('h4');
      ph.textContent = t('errors.phonetic_title');
      pBox.appendChild(ph);
      if (!activeGroups.length) {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('errors.no_phonetic');
        pBox.appendChild(empty);
      } else {
        const maxPh = Math.max(1, ...activeGroups.map((g) => phonCounts[g] || 0));
        for (const g of activeGroups) {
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
          fill.style.width = `${Math.max(6, (cnt / maxPh) * 100).toFixed(1)}%`;
          trackEl.appendChild(fill);
          const val = document.createElement('span');
          val.className = 'tnum sub';
          val.textContent = `${cnt}\u00d7`;
          row.append(lbl, trackEl, val);
          pBox.appendChild(row);
        }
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
      const topErrWords = [...zhErrorCounts(zhSessions).entries()]
        .sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0]))
        .slice(0, 10);
      if (topErrWords.length) {
        const wBox = document.createElement('div');
        wBox.className = 'box zh-error-words-card';
        const wh = document.createElement('h4');
        wh.textContent = t('errors.zh_top_words');
        wBox.appendChild(wh);
        const tbl = document.createElement('table');
        tbl.className = 'tbl';
        const tbody = document.createElement('tbody');
        const maxW = Math.max(1, ...topErrWords.map(([, c]) => c));
        for (const [word, cnt] of topErrWords) {
          const tr = document.createElement('tr');
          const tdW = document.createElement('td');
          tdW.textContent = word;
          const tdC = document.createElement('td');
          tdC.appendChild(makeInlineBarCell(`${cnt}\u00d7`, cnt / maxW));
          tr.append(tdW, tdC);
          tbody.appendChild(tr);
        }
        tbl.appendChild(tbody);
        wBox.appendChild(tbl);
        container.appendChild(wBox);
      }
    }
    const codeSessions = (sessions || []).filter((s) => capabilities(s.track).isCode);
    if (codeSessions.length > 0 && isCode) {
      nonEnBase = computeTrackBaseStats(codeSessions);
      const codeCounts = {
        shift_missed: nonEnBase.shiftMissed,
        shift_extra: nonEnBase.shiftExtra,
        bracket_mismatch: nonEnBase.bracketMismatch,
        other: nonEnBase.other,
      };
      const maxCodeErr = Math.max(1, ...CODE_ERROR_KEYS.map((k) => codeCounts[k] || 0));
      const cBox = document.createElement('div');
      cBox.className = 'box code-error-card';
      const ch = document.createElement('h4');
      ch.textContent = t('errors.code_first_try');
      cBox.appendChild(ch);
      for (const k of CODE_ERROR_KEYS) {
        const cnt = codeCounts[k] || 0;
        const row = document.createElement('div');
        row.className = 'phonetic-row';
        row.dataset.codeErr = k;
        const lbl = document.createElement('span');
        lbl.textContent = k === 'other' ? t('err.other') : t(`errors.${k}`);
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
      container.appendChild(cBox);
      const known = (nonEnBase.leftShift || 0) + (nonEnBase.rightShift || 0);
      const pBox = document.createElement('div');
      pBox.className = 'box code-posture-card';
      const ph = document.createElement('h4');
      ph.textContent = t('errors.code_posture');
      pBox.appendChild(ph);
      if (known > 0) {
        const postureRows = [
          [formatV3UnitLabel('shift:L', 'code'), nonEnBase.leftShift || 0, 'left_shift'],
          [formatV3UnitLabel('shift:R', 'code'), nonEnBase.rightShift || 0, 'right_shift'],
          [t('errors.same_hand_shift'), nonEnBase.sameHandShift || 0, 'same_hand_shift'],
        ];
        const maxP = Math.max(1, ...postureRows.map(([, c]) => c));
        for (const [lblTxt, cnt, key] of postureRows) {
          const row = document.createElement('div');
          row.className = 'phonetic-row';
          row.dataset.codeErr = key;
          const lbl = document.createElement('span');
          lbl.textContent = lblTxt;
          const trackEl = document.createElement('div');
          trackEl.className = 'bar-track phonetic-sym';
          const fill = document.createElement('span');
          fill.className = 'bar';
          fill.style.width = `${cnt > 0 ? Math.max(6, (cnt / maxP) * 100).toFixed(1) : '0'}%`;
          trackEl.appendChild(fill);
          const val = document.createElement('span');
          val.className = 'tnum sub';
          val.textContent = key === 'same_hand_shift' ? `${cnt}/${known}` : `${cnt}\u00d7`;
          row.append(lbl, trackEl, val);
          pBox.appendChild(row);
        }
      } else {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('weakness.shift_no_side');
        pBox.appendChild(empty);
      }
      if ((nonEnBase.sameHandShift || 0) > 0 && this.getSettings().codeSameHandWarn !== false) {
        const warnTip = document.createElement('div');
        warnTip.className = 'sub';
        warnTip.style.marginTop = '8px';
        warnTip.dataset.sameHandWarn = '1';
        warnTip.textContent = t('errors.same_hand_warn_tip', { n: nonEnBase.sameHandShift });
        pBox.appendChild(warnTip);
      }
      container.appendChild(pBox);
    }
    if (!isZh && !isCode) {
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
    }
    const allConfs = (isZh || isCode)
      ? flattenBaseConfusions(nonEnBase?.confusions)
      : Object.entries(agg.confusions || {})
      .map(([pair, count]) => {
        const sepIdx = pair.indexOf('>');
        const expected = sepIdx >= 0 ? pair.slice(0, sepIdx) : pair;
        const typed = sepIdx >= 0 ? pair.slice(sepIdx + 1) : '';
        return { pair, expected, typed, count };
    })
      .filter((x) => x.count > 0)
      .sort((a, b) => b.count - a.count);
    const v3ErrEng = (isZh || isCode) && this.getV3Engine ? this.getV3Engine(detailSnapshot.scope, sessions) : null;
    const v3ErrFullEng = (isZh || isCode) && this.getV3Engine ? this.getV3Engine(detailSnapshot.scope, scopedAll) : null;
    const v3ErrImp = v3ErrEng ? v3ErrEng.metrics.impact() : null;
    const canOpenConf = (ch) => {
      if (!ch || ch.length !== 1) return false;
      if (isCode) return validFocus('code', 'letter', `sym:${ch}`);
      if (isZh) return /^[a-z;]$/.test(ch);
      return /^[a-z]$/.test(ch);
    };
    const openConfDetail = (ch) => {
      if (!canOpenConf(ch)) return;
      if (isCode) {
        const uid = `sym:${ch}`;
        this.onOpenDetail(true, uid, {
          ...detailSnapshot,
          sessions,
          track: effectiveTrack,
          v3Engine: v3ErrEng,
          v3Unit: v3ErrImp?.units?.[uid] || null,
          v3State: v3ErrFullEng?.states?.[uid] ?? v3ErrEng?.states?.[uid] ?? null,
        });
      } else if (isZh) {
        this.onOpenDetail(true, ch, {
          ...detailSnapshot,
          sessions,
          track: effectiveTrack,
          v3Engine: v3ErrEng,
          v3Unit: v3ErrImp?.units?.[ch] || null,
          v3State: v3ErrFullEng?.states?.[ch] ?? v3ErrEng?.states?.[ch] ?? null,
        });
      } else {
        this.onOpenDetail(true, ch, detailSnapshot);
      }
    };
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
        corner.className = 'cm-corner';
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
          if (canOpenConf(rk)) {
            const btn = document.createElement('button');
            btn.type = 'button';
            btn.className = 'lnk';
            btn.textContent = visibleChar(rk, lang);
            btn.addEventListener('click', () => openConfDetail(rk));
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
      const layoutId = detailSnapshot?.scope?.layout || this.getSettings().layout || 'qwerty';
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
        if (canOpenConf(c.expected)) {
          tr.className = 'click';
          tr.addEventListener('click', () => openConfDetail(c.expected));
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
        const focusText = Array.isArray(s.focus) && s.focus.length ? s.focus.map(k=>formatV3UnitLabel(k,trTrack)).join(' · ') : '\u2014';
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
        else if (trTrack === 'zh-shuangpin') {
          tagParts.push(t('track.zh-shuangpin'));
          tagParts.push(schemeLabel(s.schemeId || defaultSchemeForTrack(trTrack)));
        } else if (trTrack === 'code') {
          tagParts.push(t('track.code'));
          tagParts.push(schemeLabel(s.schemeId || defaultSchemeForTrack(trTrack)));
        } else tagParts.push('EN');
        if (s.source === 'sandbox') tagParts.push(t('badge.sandbox'));
        tagParts.push(s.tag || (s.layout ? s.layout.toUpperCase() : 'QWERTY'));
        const tagText = tagParts.join(' · ');
        const values = [
          modeLabelForTrack(s.mode, trTrack),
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
      mode: modeLabelForTrack(record.mode, record.track || 'en'),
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
