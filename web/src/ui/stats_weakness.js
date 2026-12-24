import {
  compareImpact,
  matchesWeaknessSubTab,
  computeImpact,
  computeTrackBaseStats,
} from '../core/metrics_engine.js';
import { weaknessSubTabsForTrack } from '../core/canonical_v3.js';
import { COLD_SESSIONS, MAX_MANUAL_FOCUS } from '../core/constants.js';
import { computeFocusStatus, selectAutoFocus, selectFocusV3Filtered, validFocus } from '../core/adaptive_engine.js';
import { t } from '../i18n/index.js';
import { renderScatterSection } from './scatter_plot.js';
import { FOCUS_STATES, formatV3UnitLabel, formatShortV3Label, formatSavedSec, normalizeFocusState, savedSuffix, savedValue, costKey } from './unit_label.js';
import { makeInlineBarCell, tableRows } from './stats_shared.js';

const LETTER_MIN_N = 10;
const V3_TABLE_COLLAPSE_LIMIT = 30;
const BIGRAM_SCATTER_TOP = 40;
// Tabs about pairs. They have many dots, and their focus is a pair.
const PAIR_TABS = new Set(['bigrams', 'syllables', 'sp_pairs', 'cross_char', 'operators']);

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

// Weakness page: scatter plot, focus bar and the sortable table.
// Mixed into StatsView, so `this` is the view.
export const weaknessPage = {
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
    if (subTabs.length > 1) container.appendChild(subBar);
    const scope = detailSnapshot.scope;
    const subTab = this.weaknessSubTab;
    const subIdx = subTabs.indexOf(subTab);
    // The built-in English deck has an older model. An isolated deck uses the same one as the other tracks.
    if (track === 'en' && !scope.partitionId) {
      this._renderWorkbench(container, { track, subTab, subIdx, scope, ...this._englishRows(subTab, agg, imp, detailSnapshot, scopedAll) });
      return;
    }
    const v3Eng = this.getV3Engine ? this.getV3Engine(scope, sessions) : null;
    const fullV3Eng = this.getV3Engine ? this.getV3Engine(scope, scopedAll) : v3Eng;
    const v3Impact = v3Eng ? v3Eng.metrics.impact() : { units: {} };
    const fullV3Impact = fullV3Eng ? fullV3Eng.metrics.impact() : v3Impact;
    const fullV3States = fullV3Eng ? fullV3Eng.states : (v3Eng ? v3Eng.states : {});
    const v3SnapBase = { ...detailSnapshot, sessions, track, scope, v3Engine: v3Eng };

    if (track === 'code' && subTab === 'shift') {
      this.activeScatterMode = null;
      this.activeScatterCtrl = null;
      this.activeFocusBar = null;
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
          t('stats.sub_shift'),
          t('metric.samples'),
          t('metric.avg_lat'),
          t('col.vs_similar'),
          t('metric.err_rate'),
          t(costKey(track)),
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
          tdEx.textContent = `${ex < 0 ? '\u2212' : '+'}${Math.abs(ex)} ms`;
          const tdErr = document.createElement('td');
          tdErr.className = 'tnum';
          const er = r.u.attempts > 0 ? (r.u.errors / r.u.attempts) * 100 : 0;
          tdErr.textContent = `${er.toFixed(1)}%`;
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

    const mode = PAIR_TABS.has(subTab) ? 'bigram' : 'letter';
    const rows = Object.entries(v3Impact.units || {})
      .filter(([id, u]) => u && u.hasSamples && matchesWeaknessSubTab(track, subIdx, id))
      .map(([id, u]) => ({
        key: id,
        id,
        label: formatV3UnitLabel(id, track),
        shortLabel: formatShortV3Label(id, track),
        n: u.rawAttempts,
        lat: Number.isFinite(u.predicted) ? u.predicted : null,
        x: Number.isFinite(u.latencyDeltaMs) ? u.latencyDeltaMs : 0,
        y: u.attempts > 0 ? (u.errors / u.attempts) * 100 : 0,
        impact: Number.isFinite(u.savedSecPerK) ? savedValue(u, track) : 0,
        u,
        norm: normalizeFocusState(fullV3States[id]),
        limited: Boolean(fullV3States[id]?.flags?.limitedCoverage),
        spLvl: track === 'zh-shuangpin' ? spMasteryLevelFor(id, fullV3Impact) : null,
      }));
    this._renderWorkbench(container, {
      track, subTab, subIdx, scope, mode, rows,
      states: Object.fromEntries(Object.entries(fullV3States).filter(([id]) => matchesWeaknessSubTab(track, subIdx, id))),
      // Until calibration ends the next round has no focus, so nothing is recommended yet.
      auto: fullV3Eng && fullV3Impact.health.regularSeq >= COLD_SESSIONS
        ? selectFocusV3Filtered(fullV3Impact, fullV3States, mode) : [],
      compare: (a, b) => compareImpact(a.u, a.id, b.u, b.id),
      open: (id) => this.onOpenDetail(true, id, {
        ...v3SnapBase,
        v3Unit: v3Impact.units?.[id] || fullV3Impact.units?.[id] || null,
        v3State: fullV3States[id] || null,
      }),
    });
  },

  _englishRows(subTab, agg, imp, detailSnapshot, scopedAll) {
    const mode = PAIR_TABS.has(subTab) ? 'bigram' : 'letter';
    const isLetter = mode === 'letter';
    const minN = isLetter ? LETTER_MIN_N : this.getSettings().minBigramN || 10;
    const cache = this._englishCache(scopedAll, this.getSessions(), detailSnapshot.scope.layout);
    const fullImpact = computeImpact(scopedAll, cache);
    const states = computeFocusStatus(mode, scopedAll, fullImpact, cache);
    const calibrated = scopedAll.filter((s) => cache.covers(s) && !s.drill).length >= COLD_SESSIONS;
    return {
      mode,
      states,
      rows: tableRows(isLetter, agg, imp, minN).map((r) => ({ ...r, id: r.key, label: r.key, shortLabel: r.key, norm: normalizeFocusState(states[r.key]?.status) })),
      auto: calibrated ? selectAutoFocus(mode, scopedAll, fullImpact, cache) : [],
      compare: (a, b) => b.impact - a.impact,
      open: (id) => this.onOpenDetail(isLetter, id, detailSnapshot),
      minSamples: isLetter ? null : minN,
    };
  },

  _minSamplesControl(minN) {
    const wrap = document.createElement('label');
    wrap.className = 'scatter-min-ctl';
    const lbl = document.createElement('span');
    lbl.textContent = t('stats.min_samples');
    const input = document.createElement('input');
    input.type = 'number';
    input.min = '1';
    input.max = '200';
    input.value = String(minN);
    const commit = () => {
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
    input.addEventListener('change', commit);
    input.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        commit();
      }
    });
    wrap.append(lbl, input);
    return wrap;
  },

  // Focus bar, chart and table look the same on every track.
  _renderWorkbench(container, { track, subTab, subIdx, scope, mode, rows, states, auto, compare, open, minSamples = null }) {
    this.activeScatterScope = scope;
    this.activeScatterMode = mode;
    const manualList = this._manualListFor(mode, scope);
    const activeFocusList = this.getActiveFocus(mode, scope) || [];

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
    // The focus summary, like the overview, covers the full history.
    const progress = Object.entries(states).map(([id, st]) => [id, normalizeFocusState(st)?.state]);
    const active = progress.filter(([, state]) => state === 'active').map(([id]) => formatV3UnitLabel(id, track));
    const renderFocusBar = (curManual) => {
      focusBar.replaceChildren();
      const autoGrp = document.createElement('div');
      autoGrp.className = 'weak-focus-grp';
      const autoLbl = document.createElement('span');
      autoLbl.className = 'sub';
      autoLbl.textContent = `${t('weakness.auto_label')}${sharedPoolSuffix}：`;
      autoGrp.appendChild(autoLbl);
      if (!auto.length) {
        const none = document.createElement('span');
        none.className = 'sub';
        none.textContent = t('weakness.auto_none');
        autoGrp.appendChild(none);
      } else {
        for (const uid of auto) {
          const chip = document.createElement('button');
          chip.type = 'button';
          chip.className = 'focus-chip';
          chip.textContent = formatV3UnitLabel(uid, track);
          chip.addEventListener('click', () => open(uid));
          autoGrp.appendChild(chip);
        }
        if (!curManual.length && otherSubTabLabel && !auto.some((uid) => matchesWeaknessSubTab(track, subIdx, uid))) {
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
          chip.addEventListener('click', () => this.onTogglePin(mode, uid, scope));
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
        backBtn.addEventListener('click', () => this.onClearPins(mode, scope));
        manGrp.appendChild(backBtn);
        focusBar.appendChild(manGrp);
      }
      const waiting = ['rest', 'pending_verify', 'review_due']
        .map((state) => [state, progress.filter(([, s]) => s === state).length])
        .filter(([, n]) => n)
        .map(([state, n]) => t('weakness.waiting', { n, state: normalizeFocusState(state).label }));
      const summary = document.createElement('span');
      summary.className = 'sub tnum weak-focus-summary';
      summary.textContent = [curManual.length ? `${curManual.length}/${MAX_MANUAL_FOCUS}` : '',
        active.length ? t('weakness.practicing', { keys: active.join(t('weakness.separator')) }) : '', ...waiting].filter(Boolean).join(' \u00b7 ');
      focusBar.appendChild(summary);
    };
    renderFocusBar(manualList);
    this.activeFocusBar = renderFocusBar;
    container.appendChild(focusBar);


    const subKey = `${track}:${subTab}`;
    const isDense = PAIR_TABS.has(subTab);
    const plotted = rows.filter((r) => r.x != null).sort(compare);
    const scatterShowAll = Boolean(this.v3ScatterAll[subKey]);
    const extra = document.createElement('div');
    extra.className = 'row2';
    if (minSamples != null) extra.appendChild(this._minSamplesControl(minSamples));
    if (isDense && plotted.length > BIGRAM_SCATTER_TOP) {
      const toggleBtn = document.createElement('button');
      toggleBtn.type = 'button';
      toggleBtn.className = 'btn btn-sm';
      toggleBtn.textContent = scatterShowAll
        ? t('stats.scatter_top40')
        : t('stats.scatter_all', { n: plotted.length });
      toggleBtn.addEventListener('click', () => {
        this.v3ScatterAll[subKey] = !scatterShowAll;
        this.render();
      });
      extra.appendChild(toggleBtn);
    }
    this.activeScatterCtrl = renderScatterSection(container, {
      title: t(`stats.sub_${subTab}`),
      items: plotted,
      maxVisible: isDense && !scatterShowAll ? BIGRAM_SCATTER_TOP : Infinity,
      manualList,
      activeFocusList,
      headerExtraEl: extra.children.length ? extra : null,
      unitSuffix: savedSuffix(track),
      canPin: (k) => validFocus(track, mode, k),
      formatLabel: (k) => formatV3UnitLabel(k, track),
      onTogglePin: (key) => this.onTogglePin(mode, key, scope),
      onOpenDetail: open,
      showTip: this.showTip,
      hideTip: this.hideTip,
    });
    if (this.activeScatterCtrl && this.activeScatterCtrl.destroy) {
      this.activeDisposers.push(this.activeScatterCtrl.destroy);
    }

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
    const hasLowSamples = (track !== 'en' || !!scope.partitionId) && rows.some((r) => r.n < 5);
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
    const filteredRows = hasLowSamples && this.hideLowSamples ? rows.filter((r) => r.n >= 5) : rows;
    if (!this.v3TableSort[subKey]) {
      this.v3TableSort[subKey] = { col: 'impact', dir: -1 };
    }
    const sortState = this.v3TableSort[subKey];
    const sortedRows = [...filteredRows].sort((a, b) => {
      const dir = sortState.dir;
      const col = sortState.col;
      if (col === 'label') return a.label.localeCompare(b.label) * dir;
      if (col === 'status') {
        const ra = a.norm ? FOCUS_STATES.length - FOCUS_STATES.indexOf(a.norm.state) : 0;
        const rb = b.norm ? FOCUS_STATES.length - FOCUS_STATES.indexOf(b.norm.state) : 0;
        if (ra !== rb) return (ra - rb) * dir;
        return compare(a, b);
      }
      const va = a[col] == null ? -Infinity : a[col];
      const vb = b[col] == null ? -Infinity : b[col];
      if (va === vb) return compare(a, b);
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
      { id: 'label', label: t(`stats.sub_${subTab}`), sortable: true },
      { id: 'n', num: true, label: t('metric.samples'), sortable: true },
      { id: 'lat', num: true, label: t('metric.avg_lat'), sortable: true },
      { id: 'x', num: true, label: t('col.vs_similar'), sortable: true },
      { id: 'y', num: true, label: t('metric.err_rate'), sortable: true },
      { id: 'impact', num: true, label: t(costKey(track)), sortable: true },
      { id: 'status', label: t('col.status'), sortable: true },
      { id: 'focus', label: t('col.focus_btn'), sortable: false },
    ];
    const thead = document.createElement('thead');
    const htr = document.createElement('tr');
    for (const col of columns) {
      const th = document.createElement('th');
      if (col.num) th.className = 'num';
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
      tr.addEventListener('click', () => open(r.id));
      const tdName = document.createElement('td');
      const chip = document.createElement('span');
      const isOn = manualSet.has(r.id);
      chip.className = `focus-chip${isOn ? ' on' : ''}`;
      chip.textContent = r.label;
      this.activeFocusChips.set(r.id, chip);
      tdName.appendChild(chip);
      if (r.limited) {
        const lim = document.createElement('span');
        lim.className = 'ov-status-pill rest';
        lim.textContent = t('stats.limited_coverage');
        tdName.appendChild(lim);
      }
      const tdN = document.createElement('td');
      tdN.className = 'tnum num';
      tdN.textContent = String(r.n);
      const tdLat = document.createElement('td');
      tdLat.className = 'tnum num';
      tdLat.textContent = r.lat != null ? `${Math.round(r.lat)} ms` : '\u2014';
      const tdEx = document.createElement('td');
      if (r.x == null) {
        tdEx.className = 'sub num';
        tdEx.textContent = '\u2014';
      } else {
        const ex = Math.round(r.x);
        tdEx.appendChild(makeInlineBarCell(`${ex < 0 ? '\u2212' : '+'}${Math.abs(ex)} ms`, Math.max(0, r.x) / maxPosX));
      }
      const tdErr = document.createElement('td');
      tdErr.appendChild(makeInlineBarCell(`${r.y.toFixed(1)}%`, r.y / maxErr));
      const tdImp = document.createElement('td');
      tdImp.appendChild(makeInlineBarCell(formatSavedSec(r.impact, track), r.impact / maxImp));
      const tdSt = document.createElement('td');
      if (r.norm || r.spLvl != null) {
        if (r.norm) {
          const pill = document.createElement('span');
          pill.className = `ov-status-pill ${r.norm.state}`;
          pill.textContent = r.norm.full;
          pill.title = r.norm.tip;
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
      if (validFocus(track, mode, r.id)) {
        const pinBtn = document.createElement('button');
        pinBtn.type = 'button';
        pinBtn.className = `weak-pin-btn${isOn ? ' on' : ''}`;
        pinBtn.textContent = t(isOn ? 'weakness.pin_on' : 'weakness.pin_add');
        pinBtn.setAttribute('aria-pressed', String(isOn));
        pinBtn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          this.onTogglePin(mode, r.id, scope);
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
  },
};
