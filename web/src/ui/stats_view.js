import { bankKey, targetFor } from '../storage/settings.js';
import { HistoryCache, matchesWeaknessSubTab, recordScope, aggregate, asPlainRound, computeImpact, filterSessions } from '../core/metrics_engine.js';
import { TRACKS, VALID_TRACK_SCHEMES, defaultSchemeForTrack, weaknessSubTabsForTrack } from '../core/canonical_v3.js';
import { STATS_RANGES, modesForTrack } from '../core/constants.js';
import { t } from '../i18n/index.js';
import { renderTrendView } from './trend_chart.js';
import { schemeLabel } from './deck_picker.js';
import { modeLabelForTrack } from './unit_label.js';
import { overviewPage } from './stats_overview.js';
import { weaknessPage } from './stats_weakness.js';
import { errorsPage } from './stats_errors.js';
import { recordsPage } from './stats_records.js';

const TABS = ['overview', 'trend', 'weakness', 'errors', 'records'];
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
    this.calibrationTarget = null;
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
    this.v3ShowAll = {};
    this.v3ScatterAll = {};
    this.hideLowSamples = false;
    this.v3TableSort = {};
    this.activeScatterMode = null;
    this.activeScatterCtrl = null;
    this.activeScatterScope = null;
    this.activeFocusBar = null;
    this.activeFocusButtons = new Map();
    this.activeFocusChips = new Map();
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
    this.activeFocusBar = null;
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
    if (this.activeFocusBar) this.activeFocusBar(manualList);
    for (const [key, btn] of this.activeFocusButtons.entries()) {
      const on = manualSet.has(key);
      btn.classList.toggle('on', on);
      btn.textContent = t(on ? 'weakness.pin_on' : 'weakness.pin_add');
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
    this.activeFocusBar = null;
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
    const presentTracks = TRACKS.filter((tr) => trackSet.has(tr));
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
    if (this.calibrationTarget && activeTab === 'weakness') {
      const {record, key} = this.calibrationTarget;
      this.calibrationTarget = null;
      const scope = recordScope(record);
      this.scopeTrack = scope.track;
      this.scopePending = this._userPinnedTrack = this._userPinnedScheme = false;
      this.scopeScheme = scope.schemeId;
      this.scopeLayout = scope.layout;
      this.pickedLayout = false;
      const base = bankKey({id:record.bankId, hash:record.bankHash});
      this.scopeDeck = scope.partitionId ? [...deckMap.values()].find(d =>
        d.base === base && d.partitionId === scope.partitionId)?.id : 'standard';
      this.weaknessSubTab = weaknessSubTabsForTrack(scope.track).find((_, i) => matchesWeaknessSubTab(scope.track, i, key));
    }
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
    const isSchemeTrack = VALID_TRACK_SCHEMES[resolvedTrack]?.length > 1;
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
    // Weak keys belong to a layout. English results and trends may span several.
    const englishOnly = resolvedTrack === 'en' ||
      (resolvedTrack === 'all' && schemePool.every(s => (s.track || 'en') === 'en'));
    const oneLayout = isNonEnSingle ||
      (englishOnly && (activeTab === 'weakness' || Boolean(selectedDeckMeta?.partitionId)) && scopeLayouts.length > 1);
    const lockNonEnLayout = oneLayout && scopeLayouts.length >= 1;
    const defaultLayout = lockNonEnLayout
      ? (scopeLayouts.length === 1
          ? scopeLayouts[0]
          : (scopeLayouts.includes(settings.layout) ? settings.layout : (schemePool.at(-1)?.layout || scopeLayouts[0])))
      : 'all';
    // The weakness page picks a layout for as long as it is open.
    if (this.pickedLayout && !(resolvedTrack === 'en' && lockNonEnLayout)) this.scopeLayout = 'all';
    this.pickedLayout = resolvedTrack === 'en' && lockNonEnLayout && (this.pickedLayout || this.scopeLayout === 'all');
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
      ? filterSessions(scoped, 'all', modesForTrack(effectiveTrack === 'multi' ? 'en' : effectiveTrack).includes(settings.statsMode) ? settings.statsMode : 'all')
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
        this.pickedLayout = false;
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
    if (resolvedTrack !== 'keys' || this.scopeDeck !== 'standard') filterBar.appendChild(deckSel);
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
      for (const m of ['all', ...modesForTrack(modeTrack)]) {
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
    const cache = effectiveTrack === 'en' ? this._englishCache(scoped, allSessions) : null;
    const imp = computeImpact(scoped, cache);
    const plain = effectiveTrack === 'keys' || (effectiveTrack === 'en' && selectedDeckMeta?.partitionId);
    const agg = plain ? aggregate(scoped.map(asPlainRound))
      : cache && cache === this.historyCache ? cache.aggregate() : aggregate(scoped);
    const sampleRec = localFiltered.at(-1) || scopedAll.at(-1);
    const scope = {
      track: effectiveTrack === 'multi' ? 'en' : effectiveTrack,
      schemeId: effectiveTrack === 'multi' || effectiveTrack === 'en'
        ? 'none'
        : (this.scopeScheme || sampleRec?.schemeId || defaultSchemeForTrack(effectiveTrack)),
      layout: effectiveTrack === 'en' ? this._modelLayout(scoped)
        : this.scopeLayout !== 'all' ? this.scopeLayout : (sampleRec?.layout || settings.layout || 'qwerty'),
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
          targetAcc: targetFor(settings, effectiveTrack),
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
}

// Weak keys belong to one layout: the chosen one, else the one being practised, else the latest in view.
StatsView.prototype._modelLayout = function (sessions) {
  if (this.scopeLayout !== 'all') return this.scopeLayout;
  const used = sessions.map((s) => s.layout || 'qwerty');
  const own = this.getSettings().layout || 'qwerty';
  return !used.length || used.includes(own) ? own : used.at(-1);
};

// The shared cache knows the full history on the layout being practised. Any other view gets its own.
StatsView.prototype._englishCache = function (sessions, allSessions, layout = this._modelLayout(sessions)) {
  return this.historyCache && sessions.length === allSessions.length && this.historyCache.layout === layout
    ? this.historyCache : new HistoryCache(layout);
};

Object.assign(StatsView.prototype, overviewPage, weaknessPage, errorsPage, recordsPage);
