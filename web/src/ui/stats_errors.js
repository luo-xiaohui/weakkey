import { computeTrackBaseStats, zhErrorCounts } from '../core/metrics_engine.js';
import { capabilities } from '../core/canonical_v3.js';
import { validFocus } from '../core/adaptive_engine.js';
import { visibleChar, relationKind } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';
import { formatV3UnitLabel } from './unit_label.js';
import { flattenBaseConfusions, makeInlineBarCell, ERROR_KINDS, PHONETIC_GROUPS } from './stats_shared.js';

const CODE_ERROR_KEYS = ['shift_missed', 'shift_extra', 'bracket_mismatch', 'other'];

// Errors page: error kinds, confusion matrix and common slips.
// Mixed into StatsView, so `this` is the view.
export const errorsPage = {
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
    const ownScope = isZh || isCode || effectiveTrack === 'keys';
    const v3ErrEng = ownScope && this.getV3Engine ? this.getV3Engine(detailSnapshot.scope, sessions) : null;
    const v3ErrFullEng = ownScope && this.getV3Engine ? this.getV3Engine(detailSnapshot.scope, scopedAll) : null;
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
      } else if (ownScope) {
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
  },
};
