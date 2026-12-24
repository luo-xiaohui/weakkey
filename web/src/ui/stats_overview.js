import { targetFor } from '../storage/settings.js';
import {
  compareImpact,
  computeTrackBaseStats,
  unitExcess,
  zhErrorCounts,
  computeImpact,
} from '../core/metrics_engine.js';
import { capabilities } from '../core/canonical_v3.js';
import { isAccOk } from '../core/constants.js';
import { computeFocusStatus, rankImpact, validFocus } from '../core/adaptive_engine.js';
import { visibleChar } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';
import { formatV3UnitLabel, formatSavedSec, normalizeFocusState, savedValue } from './unit_label.js';
import { flattenBaseConfusions, probeProgress, ERROR_KINDS, PHONETIC_GROUPS } from './stats_shared.js';

// Overview page: key figures, focus progress and the three action cards.
// Mixed into StatsView, so `this` is the view.
export const overviewPage = {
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
    const targetAcc = targetFor(this.getSettings(), effectiveTrack === 'multi' ? this.getSettings().track : effectiveTrack);
    const accOk = isAccOk(avgAcc / 100, targetAcc);
    const totalMin = Math.max(1, Math.round(totalDurMs / 60000));
    const avgHes = n ? (totalHes / n).toFixed(1) : '0.0';
    // An isolated English deck has a model of its own, like the other tracks.
    const isOwnEn = effectiveTrack === 'en' && Boolean(detailSnapshot.scope.partitionId);
    const baseStats = effectiveTrack === 'en' && !isOwnEn ? null : computeTrackBaseStats(sessions);
    const plain = effectiveTrack === 'en' || effectiveTrack === 'keys';
    const keyMean = plain ? agg.meanLat : (baseStats?.meanKeyLatMs || 0);
    const meanLatText = keyMean > 0 ? `${Math.round(keyMean)} ms` : '\u2014';
    const startDeltaText = plain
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
      const { k, speed, acc, wpmDelta, accDelta } = progress;
      const progBox = document.createElement('div');
      progBox.className = 'box';
      const h = document.createElement('h4');
      h.textContent = t('overview.progress');
      const row = document.createElement('div');
      row.className = 'ov-progress';
      const addChange = (from, to, unit, delta, deltaUnit) => {
        const cell = document.createElement('div');
        const figures = document.createElement('strong');
        figures.className = 'tnum';
        figures.textContent = `${from} \u2192 ${to}`;
        const change = document.createElement('span');
        const rounded = Number(delta.toFixed(1));
        change.className = `tnum ${rounded > 0 ? 'good' : rounded < 0 ? 'bad' : 'sub'}`;
        change.textContent = `${rounded > 0 ? '+' : rounded < 0 ? '\u2212' : ''}${Math.abs(rounded).toFixed(1)}${deltaUnit}`;
        cell.append(figures, document.createTextNode(unit ? ` ${unit} ` : ' '), change);
        row.appendChild(cell);
      };
      const speedUnitLbl = isZh ? t('metric.cpm') : isCode ? t('metric.cpm_chars') : t('metric.wpm');
      addChange(speed[0].toFixed(0), speed[1].toFixed(0), speedUnitLbl, wpmDelta, '');
      addChange(`${acc[0].toFixed(1)}%`, `${acc[1].toFixed(1)}%`, '', accDelta, t('overview.points'));
      const note = document.createElement('div');
      note.className = 'sub';
      note.textContent = t('overview.probe_window', { k });
      progBox.append(h, row, note);
      container.appendChild(progBox);
    }
    const isKeys = effectiveTrack === 'keys';
    const isV3Track = isZh || isCode || isKeys || isOwnEn;
    const fullScope = detailSnapshot.scope;
    const focusBox = document.createElement('div');
    focusBox.className = 'box';
    const fh = document.createElement('h4');
    // Results may span layouts, but weak keys belong to one, so say which.
    const several = effectiveTrack === 'en' && new Set(sessions.map((s) => s.layout || 'qwerty')).size > 1;
    const layoutName = several ? ` · ${t(`layout.${fullScope.layout.replace('-', '_')}`)}` : '';
    fh.textContent = t('overview.focus_status') + layoutName;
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
      const focusCache = this._englishCache(scopedAll, allSessions);
      const focusImpact = computeImpact(scopedAll, focusCache);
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
          isLetter ? t('stats.map_letters') : t('stats.map_bigrams'),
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
        const progress = fullV3Eng.progress(uid);
        const entry = {
          key: uid,
          label: formatV3UnitLabel(uid, effectiveTrack),
          state: norm.state,
          startExcess: progress?.from ?? null,
          excess: progress?.to ?? (u?.hasSamples ? unitExcess(u) : 0),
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
        : isKeys ? t('mode.keys_letter') : isOwnEn ? t('stats.map_letters') : t('overview.focus_code_left');
      const rightTitle = effectiveTrack === 'zh-quanpin'
        ? t('overview.focus_qp_right')
        : effectiveTrack === 'zh-shuangpin'
        ? t('overview.focus_sp_right')
        : isOwnEn ? t('stats.map_bigrams') : t('overview.focus_code_right');
      const openV3Focus = (item) => this.onOpenDetail(true, item.key, {
        ...fullSnapshotBase,
        v3Unit: item.u || null,
        v3State: item.st || null,
      });
      appendBreakthroughColumn(leftTitle, leftEntries, openV3Focus);
      if (!isKeys) appendBreakthroughColumn(rightTitle, rightEntries, openV3Focus);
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
    if (!isV3Track) {
      const buildTopBox = (titleKey, isLetter, map, rawMap, focusMap, jumpKey, targetTab, subTab = null) => {
        const box = document.createElement('div');
        box.className = 'box';
        const h = document.createElement('h4');
        h.textContent = t(titleKey) + layoutName;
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
      grid.appendChild(buildTopBox('overview.weakest_letters', true, imp.letters, agg.letters, enFocusMaps.letter, 'overview.all_letters', 'weakness', 'letters'));
      grid.appendChild(buildTopBox('overview.weakest_bigrams', false, imp.bigrams, agg.bigrams, enFocusMaps.bigram, 'overview.all_bigrams', 'weakness', 'bigrams'));
      grid.appendChild(buildTopErrorsBox());
    } else {
      const lang = getLang();
      const v3SnapBase = { ...detailSnapshot, sessions, track: effectiveTrack, scope: fullScope, v3Engine: v3Eng };
      const buildConfusionsBox = (unitOf) => {
        const col3 = document.createElement('div');
        col3.className = 'box';
        const h3 = document.createElement('h4');
        h3.textContent = t(isKeys || isOwnEn ? 'result.col_wrong' : 'overview.code_confusions');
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
              const uid = unitOf(c.expected);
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
        return col3;
      };
      const unitRx = isCode ? /^(sym:|cpair:)/ : /^(syl:|dim:|final:|in_syllable:|cross_syllable:)/;
      const seenLbl = new Set();
      const topUnits = [];
      for (const [id, u] of Object.entries(v3Impact.units || {})
          .filter(([id, u]) => u && u.hasSamples && u.savedSecPerK > 0 && (unitRx.test(id) || (!isCode && id.length === 1) || (isOwnEn && validFocus('en', 'bigram', id))))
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
          // One number is enough for letter groups: the cost of a press already includes the delay.
          tdLat.textContent = effectiveTrack === 'keys' ? '' : `${ex >= 0 ? '+' : ''}${ex} ms`;
          const tdSav = document.createElement('td');
          tdSav.className = 'tnum sub';
          tdSav.style.textAlign = 'right';
          const saved = formatSavedSec(savedValue(item.u, effectiveTrack), effectiveTrack);
          tdSav.textContent = effectiveTrack === 'keys' && saved !== '—' ? `+${saved}` : saved;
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
      } else if (isKeys || isOwnEn) {
        grid.append(buildConfusionsBox((ch) => ch), buildTopErrorsBox());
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
        grid.appendChild(buildConfusionsBox((ch) => `sym:${ch}`));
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
            const val = sm.speed;
            if (Number.isFinite(val)) {
              spdSum += val;
              spdN++;
            }
          }
          const avgSpd = spdN ? (spdSum / spdN).toFixed(1) : '\u2014';
          const unitLbl = { Wpm: 'WPM', CpmChars: t('metric.cpm_chars') }[capabilities(tr).speedUnit] || t('metric.cpm');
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
  },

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
  },
};
