import {
  compareImpact,
  matchesWeaknessSubTab,
  computeTrackBaseStats,
  aggregate,
} from '../core/metrics_engine.js';
import { weaknessSubTabsForTrack } from '../core/canonical_v3.js';
import { COLD_SESSIONS, isAdaptiveSession, MAX_MANUAL_FOCUS } from '../core/constants.js';
import { selectFocusV3Filtered, validFocus } from '../core/adaptive_engine.js';
import { t } from '../i18n/index.js';
import { renderScatterSection } from './scatter_plot.js';
import { FOCUS_STATES, formatV3UnitLabel, formatShortV3Label, formatSavedSec, normalizeFocusState, savedSuffix, savedUnitKey, savedValue } from './unit_label.js';
import { makeInlineBarCell, tableRows } from './stats_shared.js';

const LETTER_MIN_N = 10;
const TABLE_COLLAPSE_LIMIT = 60;
const V3_TABLE_COLLAPSE_LIMIT = 30;
const BIGRAM_SCATTER_TOP = 40;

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
    const settings = this.getSettings();
    // An isolated deck has a model of its own, like the other tracks.
    if (track === 'en' && !detailSnapshot.scope.partitionId) {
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

    const focusMode = (subTab === 'bigrams' || subTab === 'syllables' || subTab === 'sp_pairs' || subTab === 'cross_char' || subTab === 'operators') ? 'bigram' : 'letter';
    this.activeScatterScope = scope;
    this.activeScatterMode = focusMode;
    this.activeFocusBtnKind = 'v3';
    const manualList = this._manualListFor(focusMode, scope);
    // Until calibration ends the next round has no focus, so nothing is recommended yet.
    const autoFocusAll = fullV3Eng && fullV3Impact.health.regularSeq >= COLD_SESSIONS
      ? selectFocusV3Filtered(fullV3Impact, fullV3States, focusMode) : [];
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
          impact: Number.isFinite(u.savedSecPerK) ? savedValue(u, track) : 0,
          u,
          st,
          norm,
          spLvl: track === 'zh-shuangpin' ? spMasteryLevelFor(id, fullV3Impact) : null,
        };
    });

    const subKey = `${track}:${subTab}`;
    const isDense = subTab === 'bigrams' || subTab === 'syllables' || subTab === 'sp_pairs' || subTab === 'cross_char' || subTab === 'operators';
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
      unitSuffix: savedSuffix(track),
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
    const sortedRows = [...filteredRows].sort((a, b) => {
      const dir = sortState.dir;
      const col = sortState.col;
      if (col === 'label') return a.label.localeCompare(b.label) * dir;
      if (col === 'status') {
        const ra = a.norm ? FOCUS_STATES.length - FOCUS_STATES.indexOf(a.norm.state) : 0;
        const rb = b.norm ? FOCUS_STATES.length - FOCUS_STATES.indexOf(b.norm.state) : 0;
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
      { id: 'impact', label: t(savedUnitKey(track)), sortable: true },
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
      tdImp.appendChild(makeInlineBarCell(formatSavedSec(r.impact, track), r.impact / maxImp));
      const tdSt = document.createElement('td');
      if (r.norm || r.spLvl != null) {
        if (r.norm) {
          const pill = document.createElement('span');
          pill.className = `ov-status-pill ${r.norm.state}`;
          pill.textContent = r.norm.label;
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
  },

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
  },

  _renderScatterAndTable(container, isLetter, sessions, agg, imp, manualList, minN, detailSnapshot, scope = null) {
    const mode = isLetter ? 'letter' : 'bigram';
    this.activeScatterScope = scope;
    const activeFocusList = this.getActiveFocus(mode,this.activeScatterScope) || [];
    const trendMap = this._computeTrendMap(sessions, isLetter);
    const allItems = tableRows(isLetter, agg, imp, minN, trendMap, scope?.layout || this.getSettings().layout);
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
  },
};
