import {zhErrorCounts,channelsAt} from '../core/metrics_engine.js';
import {capabilities,defaultSchemeForTrack} from '../core/canonical_v3.js';
import { buildItemDetail, EngineV3 } from '../core/metrics_engine.js';
import { computeFocusStatus } from '../core/adaptive_engine.js';
import { fingerInfoOf, visibleChar } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';
import { formatV3UnitLabel } from './unit_label.js';

const SVG_NS = 'http://www.w3.org/2000/svg';

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
}

function buildSparklineSvg(values, { color, baseline = null, minFloor = 0, formatVal }) {
  const W = 220;
  const H = 68;
  const padL = 6;
  const padR = 6;
  const padT = 8;
  const padB = 10;
  const innerW = W - padL - padR;
  const innerH = H - padT - padB;

  const svg = svgEl('svg', {
    class: 'detail-spark-svg',
    viewBox: `0 0 ${W} ${H}`,
    preserveAspectRatio: 'none',
    role: 'img',
  });

  if (values.length < 2) return null;

  let lo = Math.min(...values);
  let hi = Math.max(...values);
  if (baseline != null && Number.isFinite(baseline)) {
    lo = Math.min(lo, baseline);
    hi = Math.max(hi, baseline);
  }
  const span = Math.max(hi - lo, 1);
  lo = Math.max(minFloor, lo - span * 0.14);
  hi = hi + span * 0.14;
  const ySpan = Math.max(1e-6, hi - lo);

  const xOf = (i) => padL + (i / (values.length - 1)) * innerW;
  const yOf = (v) => padT + innerH - ((v - lo) / ySpan) * innerH;

  if (baseline != null && Number.isFinite(baseline)) {
    const by = yOf(baseline);
    svg.appendChild(
      svgEl('line', {
        class: 'detail-spark-baseline',
        x1: padL,
        x2: W - padR,
        y1: by.toFixed(1),
        y2: by.toFixed(1),
        stroke: 'var(--ok)',
        'stroke-width': 1.2,
        'stroke-dasharray': '4 3',
        opacity: 0.85,
      })
    );
  }

  const pts = values.map((v, i) => `${xOf(i).toFixed(1)},${yOf(v).toFixed(1)}`).join(' ');
  svg.appendChild(
    svgEl('polyline', {
      points: pts,
      fill: 'none',
      stroke: color,
      'stroke-width': 1.8,
      'stroke-linecap': 'round',
      'stroke-linejoin': 'round',
    })
  );

  const lastIdx = values.length - 1;
  const lastDot = svgEl('circle', {
    cx: xOf(lastIdx).toFixed(1),
    cy: yOf(values[lastIdx]).toFixed(1),
    r: 2.8,
    fill: color,
  });
  if (formatVal) {
    const titleEl = svgEl('title');
    titleEl.textContent = formatVal(values[lastIdx]);
    lastDot.appendChild(titleEl);
  }
  svg.appendChild(lastDot);
  return svg;
}

const PHASE_TO_STATE = {
  Active: 'active',
  PendingVerify: 'pending_verify',
  Done: 'done',
  ReviewDue: 'review_due',
  Relapsed: 'relapsed',
};

function matchV3Unit(key,u,text,track) {
  for(let p=u.start;p<(u.start+u.length||u.end);p++)
    if(channelsAt(track,text,p,u).includes(key)) return true;
  return false;
}
function filterScopeSessions(sessions, scope) {
  if (!Array.isArray(sessions) || !scope) return sessions || [];
  const track = scope.track || 'en';
  const schemeId = scope.schemeId || defaultSchemeForTrack(track);
  const layout = scope.layout || 'qwerty';
  const partitionId = scope.partitionId || '';
  return sessions.filter((s) => {
    if (!s) return false;
    const st = s.track || 'en';
    const sc = s.schemeId || defaultSchemeForTrack(st);
    const sl = s.layout || 'qwerty';
    const sp = s.partitionId || (s.source === 'sandbox' ? s.bankHash || '' : '');
    return st === track && sc === schemeId && sl === layout && sp === partitionId;
  });
}

function zhTopErrorWords(sessions, key, scope) {
  const filtered = typeof scope === 'string'
    ? (sessions || []).filter((s) => (s?.track || 'en') === scope)
    : filterScopeSessions(sessions, scope);
  const counts = zhErrorCounts(filtered, key);
  return [...counts].sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1)).slice(0, 5);
}

function buildV3ItemDetail(sessions, key, scopeOrTrack) {
  const history = [];
  const confMap = new Map();
  const wordStats = new Map();
  const track = typeof scopeOrTrack === 'string' ? scopeOrTrack : scopeOrTrack?.track;
  const scopedList = typeof scopeOrTrack === 'object' && scopeOrTrack
    ? filterScopeSessions(sessions, scopeOrTrack)
    : (sessions || []);

  for (const s of scopedList) {
    if (!s || !Array.isArray(s.events) || !s.events.length) continue;
    const sTrack = s.track || 'en';
    if (track && sTrack !== track) continue;
    const eng = new EngineV3({
      track: sTrack,
      schemeId: s.schemeId || defaultSchemeForTrack(sTrack),
      layout: s.layout || 'qwerty',
      partitionId: s.partitionId || (s.source === 'sandbox' ? s.bankHash || '' : ''),
    });
    eng.append(s);
    const uStat = eng.impact().units?.[key];
    if (uStat && uStat.attempts > 0) {
      history.push({
        startedAt: s.startedAt || 0,
        n: uStat.attempts,
        meanLat: Number.isFinite(uStat.predicted) ? uStat.predicted : null,
        errRate: uStat.attempts > 0 ? uStat.errors / uStat.attempts : 0,
      });
    }

    if (Array.isArray(s.units) && s.units.length) {
      const words = (s.displayText || s.text || '').split(' ');
      const evByPos = new Map();
      for (const ev of s.events) {
        if (!ev || !ev.ft) continue;
        evByPos.set(ev.p, ev);
      }
      for (const u of s.units) {
        if (!matchV3Unit(key, u, s.text || '', sTrack)) continue;
        const w = words[u.word] || (s.text || '').slice(u.start, u.end);
        let latSum = 0;
        let latN = 0;
        let errs = 0;
        for (let p = u.start; p < u.end; p++) {
          const ev = evByPos.get(p);
          if (!ev) continue;
          if (!ev.ok) {
            errs++;
            const ck = `${ev.t || ''}->${ev.k || ''}`;
            const cur = confMap.get(ck) || { target: ev.t || '', typed: ev.k || '', count: 0, kind: 'substitution' };
            cur.count++;
            confMap.set(ck, cur);
          } else if (ev.lat > 0) {
            latSum += ev.lat;
            latN++;
          }
        }
        if (w && (latN > 0 || errs > 0)) {
          const ws = wordStats.get(w) || { word: w, latSum: 0, latN: 0, err: 0 };
          ws.latSum += latSum;
          ws.latN += latN;
          ws.err += errs;
          wordStats.set(w, ws);
        }
      }
    }
  }

  const confusions = [...confMap.values()].sort((a, b) => b.count - a.count).slice(0, 6);
  const topSlowWords = [...wordStats.values()]
    .map((w) => ({ word: w.word, meanLat: w.latN > 0 ? w.latSum / w.latN : 0, err: w.err }))
    .sort((a, b) => b.err - a.err || b.meanLat - a.meanLat)
    .slice(0, 6);

  return { history, confusions, topSlowBigrams: [], topSlowWords };
}

export class DetailDialog {
  constructor(
    dialogEl,
    {
      historyCache,
      getSessions,
      getImpact,
      getLayout,
      getTrack,
      getSchemeId,
      getV3Engine,
      getShuangpinMasteryLevel,
      getManualList,
      onTogglePin,
      onResetShuangpinMastery,
    }
  ) {
    this.el = dialogEl;
    this.historyCache = historyCache;
    this.getSessions = getSessions;
    this.getImpact = getImpact;
    this.getLayout = getLayout || (() => 'qwerty');
    this.getTrack = getTrack || (() => 'en');
    this.getSchemeId = getSchemeId || (() => 'none');
    this.getV3Engine = getV3Engine || null;
    this.getShuangpinMasteryLevel = getShuangpinMasteryLevel || null;
    this.getManualList = getManualList;
    this.onTogglePin = onTogglePin;
    this.onResetShuangpinMastery = onResetShuangpinMastery || null;
    this.stack = [];
    this.snapshot = null;

    this.el.addEventListener('keydown', (ev) => {
      if ((ev.key === 'Backspace' || (ev.altKey && ev.key === 'ArrowLeft')) && this.stack.length > 1) {
        ev.preventDefault();
        this.pop();
      }
    });
    this.el.addEventListener('close', () => {
      this.stack = [];
      this.snapshot = null;
    });
  }

  open(isLetter, key, snapshot = null) {
    this.snapshot = snapshot;
    this.stack = [{ isLetter, key }];
    this._render();
    if (!this.el.open) this.el.showModal();
  }

  push(isLetter, key) {
    this.stack.push({ isLetter, key });
    this._render();
  }

  pop() {
    if (this.stack.length > 1) {
      this.stack.pop();
      this._render();
    } else {
      this.el.close();
    }
  }

  _render() {
    const current = this.stack[this.stack.length - 1];
    if (!current) return;
    const {key}=current;
    const scope = this.snapshot?.v3Engine?.metrics?.scope || null;
    const isLetter = scope ? !/^(syl|in_syllable|cross_syllable|cpair):/.test(key) : current.isLetter;
    const rawSessions = (this.snapshot && this.snapshot.sessions) || this.getSessions();
    const impact = (this.snapshot && this.snapshot.impact) || this.getImpact();
    const track = scope?.track || (this.snapshot && this.snapshot.track) || this.getTrack();
    const isZhTrack = capabilities(track).isChinese;
    const isV3Prefixed = /^(sym:|cpair:|shift:|syl:|dim:|final:|in_syllable:|cross_syllable:)/.test(key);
    const v3Scope = (isV3Prefixed || isZhTrack)
      ? (scope || {
          track,
          schemeId: (this.getTrack() === track && this.getSchemeId()) || defaultSchemeForTrack(track),
          layout: this.getLayout() || 'qwerty',
          partitionId: '',
        })
      : null;
    const sessions = v3Scope ? filterScopeSessions(rawSessions, v3Scope) : rawSessions;
    const detail = (isV3Prefixed || isZhTrack)
      ? buildV3ItemDetail(sessions, key, v3Scope)
      : buildItemDetail(sessions, isLetter, key, impact);
    const impItem = isLetter ? impact.letters[key] : impact.bigrams[key];
    const manualList = this.getManualList(isLetter ? 'letter' : 'bigram',scope);
    const isPinned = manualList.includes(key);

    this.el.replaceChildren();

    // Header
    const head = document.createElement('div');
    head.className = 'row2';
    head.style.justifyContent = 'space-between';
    head.style.marginBottom = '10px';

    const left = document.createElement('div');
    left.className = 'row2';
    if (this.stack.length > 1) {
      const backBtn = document.createElement('button');
      backBtn.type = 'button';
      backBtn.className = 'btn btn-sm';
      backBtn.textContent = `← ${t('detail.back')}`;
      backBtn.addEventListener('click', () => this.pop());
      left.appendChild(backBtn);
    }

    const keyBadge = document.createElement('span');
    keyBadge.className = 'focus-chip';
    keyBadge.style.fontSize = '18px';
    keyBadge.style.padding = '2px 10px';
    keyBadge.textContent = formatV3UnitLabel(key);
    left.appendChild(keyBadge);

    const badges = document.createElement('div');
    badges.className = 'detail-badges';
    if (isLetter) {
      const fInfo = fingerInfoOf(key, this.getLayout());
      if (fInfo) {
        const fBadge = document.createElement('span');
        fBadge.className = 'detail-badge';
        fBadge.textContent = t(`finger.${fInfo.finger}`);
        badges.appendChild(fBadge);
      }
    } else if (impItem) {
      const catSpan = document.createElement('span');
      catSpan.className = 'detail-badge';
      catSpan.textContent = t(`cat.${impItem.cat}`);
      badges.appendChild(catSpan);
    }
    const allSessions = this.getSessions();
    const allImpact = this.getImpact();
    const v3Eng = this.snapshot?.v3Engine || (isZhTrack && this.getV3Engine ? this.getV3Engine({ track }) : null);
    const v3State = this.snapshot?.v3State || (v3Eng && v3Eng.states && v3Eng.states[key]) || null;
    const v3Impact = v3Eng ? v3Eng.metrics.impact() : null;
    const v3Unit = this.snapshot?.v3Unit || (v3Impact && v3Impact.units && v3Impact.units[key]) || null;

    let badgeStatus = null;
    if (v3State) {
      badgeStatus = v3State.flags?.resting ? 'rest' : PHASE_TO_STATE[v3State.phase] || 'active';
    } else if (!isZhTrack && !isV3Prefixed) {
      const focusMap = computeFocusStatus(isLetter ? 'letter' : 'bigram', allSessions, allImpact, this.historyCache);
      const focusSt = focusMap && focusMap[key];
      if (focusSt && focusSt.status) badgeStatus = focusSt.status;
    }
    if (badgeStatus) {
      const stBadge = document.createElement('span');
      stBadge.className = `detail-badge ${badgeStatus}`;
      stBadge.textContent = t(`focus.${badgeStatus}`);
      badges.appendChild(stBadge);
    }
    if (v3State?.flags?.limitedCoverage) {
      const lim = document.createElement('span');
      lim.className = 'detail-badge rest';
      lim.textContent = t('stats.limited_coverage');
      badges.appendChild(lim);
    }

    // Shuangpin L0-L3 mastery level badge & reset button
    const spKey = key.startsWith('final:') ? key.split(':')[1] : (key.length === 1 ? key : '');
    let spLevel = null;
    if (track === 'zh-shuangpin' && spKey) {
      if (this.getShuangpinMasteryLevel) {
        spLevel = this.getShuangpinMasteryLevel(key, spKey, v3Impact);
      } else if (v3Impact?.mastery?.levels) {
        for (const [uid, lvl] of Object.entries(v3Impact.mastery.levels)) {
          if (uid === key || uid.startsWith(`final:${spKey}:`)) {
            spLevel = spLevel == null ? lvl : Math.min(spLevel, lvl);
          }
        }
      }
      if (spLevel != null) {
        const lvlBadge = document.createElement('span');
        lvlBadge.className = 'detail-badge';
        lvlBadge.dataset.spMasteryLevel = String(spLevel);
        lvlBadge.textContent = t('detail.sp_mastery', { lvl: spLevel });
        badges.appendChild(lvlBadge);
      }
    }
    if (badges.children.length) left.appendChild(badges);

    const right = document.createElement('div');
    right.className = 'row2';
    if (track === 'zh-shuangpin' && spKey && this.onResetShuangpinMastery) {
      const resetSpBtn = document.createElement('button');
      resetSpBtn.type = 'button';
      resetSpBtn.className = 'btn btn-sm';
      resetSpBtn.dataset.spReset = spKey;
      resetSpBtn.textContent = t('detail.sp_reset_plain');
      resetSpBtn.disabled = spLevel === 0;
      resetSpBtn.addEventListener('click', () => {
        if (resetSpBtn.disabled) return;
        this.onResetShuangpinMastery(spKey,scope);
        this._render();
      });
      right.appendChild(resetSpBtn);
    }
    const pinBtn = document.createElement('button');
    pinBtn.type = 'button';
    pinBtn.className = `btn btn-sm${isPinned ? ' primary' : ''}`;
    pinBtn.textContent = isPinned
      ? t('detail.unpin', { n: manualList.length })
      : t('detail.pin', { n: manualList.length });
    pinBtn.addEventListener('click', () => {
      this.onTogglePin(isLetter ? 'letter' : 'bigram', key,scope);
      this._render();
    });
    if(!key.startsWith('shift:')) right.appendChild(pinBtn);

    const closeBtn = document.createElement('button');
    closeBtn.type = 'button';
    closeBtn.className = 'btn btn-sm';
    closeBtn.textContent = '×';
    closeBtn.addEventListener('click', () => this.el.close());
    right.appendChild(closeBtn);

    head.appendChild(left);
    head.appendChild(right);
    this.el.appendChild(head);

    // Metric cards including category expected baseline
    const grid = document.createElement('div');
    grid.className = 'dmetrics';
    const unitSavedKey = isZhTrack || capabilities(track).isCode ? 'metric.saved_per_1k_chars' : 'metric.saved_per_1k';
    const latVal = v3Unit ? v3Unit.predicted : impItem?.lat;
    const baseVal = v3Unit ? v3Unit.baseline : impItem?.exp;
    const exVal = v3Unit ? v3Unit.latencyDeltaMs : impItem?.exLatSigned;
    const impVal = v3Unit ? v3Unit.savedSecPerK : impItem ? impItem.impact / 1000 : null;
    const cards = [
      [
        t('metric.avg_lat'),
        latVal != null && Number.isFinite(latVal) ? `${Math.round(latVal)} ms` : '—',
      ],
      [
        t('detail.baseline'),
        baseVal != null && Number.isFinite(baseVal) ? `${Math.round(baseVal)} ms` : '—',
      ],
      [
        t('metric.excess_lat'),
        exVal != null && Number.isFinite(exVal)
          ? `${exVal >= 0 ? '+' : ''}${Math.round(exVal)} ms`
          : '—',
      ],
      [
        t('metric.impact'),
        Number.isFinite(impVal) && v3Unit?.hasSamples!==false
          ? `${impVal.toFixed(1)} ${t(unitSavedKey)}`
          : '—',
      ],
    ];
    for (const [lbl, val] of cards) {
      const dm = document.createElement('div');
      dm.className = 'dm';
      const vEl = document.createElement('div');
      vEl.className = 'v';
      vEl.textContent = val;
      const lEl = document.createElement('div');
      lEl.className = 'l';
      lEl.textContent = lbl;
      dm.appendChild(vEl);
      dm.appendChild(lEl);
      grid.appendChild(dm);
    }
    this.el.appendChild(grid);

    if (v3Unit || impItem) {
      const latPart = Math.round(v3Unit ? v3Unit.latencyDeltaMs : impItem?.exLatSigned || 0);
      const errPart = Math.round(v3Unit ? v3Unit.errorCostMs : (impItem?.exErr || 0) * (impact?.errCost || 350));
      const cause = document.createElement('div');
      cause.className = 'sub';
      cause.style.marginBottom = '10px';
      cause.textContent = `${t('detail.cause')}: ${latPart >= 0 ? '+' : ''}${latPart} ms (${t('metric.excess_lat')}) · +${Math.max(0, errPart)} ms (${t('metric.errors')})`;
      this.el.appendChild(cause);
    }

    // Dual side-by-side pure-SVG Sparklines (historical in-word latency + error rate)
    const sparksWrap = document.createElement('div');
    sparksWrap.className = 'detail-sparks';

    const latVals = detail.history
      .map((h) => h.meanLat)
      .filter((v) => v != null && Number.isFinite(v));
    const latBaseline = baseVal != null && Number.isFinite(baseVal) ? baseVal : null;
    const latCard = document.createElement('div');
    latCard.className = 'detail-spark-card';
    const latHead = document.createElement('div');
    latHead.className = 'detail-spark-head';
    const latTitle = document.createElement('span');
    latTitle.textContent = t('detail.spark_lat');
    latHead.appendChild(latTitle);
    if (latBaseline != null) {
      const baseLbl = document.createElement('span');
      baseLbl.className = 'sub tnum';
      baseLbl.textContent = t('detail.spark_baseline', { ms: Math.round(latBaseline) });
      latHead.appendChild(baseLbl);
    }
    latCard.appendChild(latHead);
    const latSvg = buildSparklineSvg(latVals, {
      color: 'var(--series)',
      baseline: latBaseline,
      minFloor: 0,
      formatVal: (v) => `${Math.round(v)} ms`,
    });
    if (latSvg) {
      latCard.appendChild(latSvg);
    } else {
      const ph = document.createElement('div');
      ph.className = 'sub';
      ph.textContent = t('detail.spark_need_more');
      latCard.appendChild(ph);
    }
    sparksWrap.appendChild(latCard);

    const errVals = detail.history.map((h) => (Number.isFinite(h.errRate) ? h.errRate * 100 : 0));
    const errCard = document.createElement('div');
    errCard.className = 'detail-spark-card';
    const errHead = document.createElement('div');
    errHead.className = 'detail-spark-head';
    const errTitle = document.createElement('span');
    errTitle.textContent = t('detail.spark_err');
    errHead.appendChild(errTitle);
    if (errVals.length) {
      const latestErr = document.createElement('span');
      latestErr.className = 'sub tnum';
      latestErr.textContent = `${errVals[errVals.length - 1].toFixed(1)}%`;
      errHead.appendChild(latestErr);
    }
    errCard.appendChild(errHead);
    const errSvg = buildSparklineSvg(errVals, {
      color: 'var(--err)',
      baseline: null,
      minFloor: 0,
      formatVal: (v) => `${v.toFixed(1)}%`,
    });
    if (errSvg) {
      errCard.appendChild(errSvg);
    } else {
      const ph = document.createElement('div');
      ph.className = 'sub';
      ph.textContent = t('detail.spark_need_more');
      errCard.appendChild(ph);
    }
    sparksWrap.appendChild(errCard);
    this.el.appendChild(sparksWrap);

    // Letter-only: slowest incoming bigrams (clickable to drill down on stack)
    if (isLetter && detail.topSlowBigrams.length) {
      const h4 = document.createElement('h4');
      h4.textContent = t('detail.slow_bigrams');
      this.el.appendChild(h4);

      const row = document.createElement('div');
      row.className = 'row2';
      for (const [bg, imp] of detail.topSlowBigrams) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'focus-chip';
        btn.textContent = `${bg} (${(imp / 1000).toFixed(1)}s)`;
        btn.addEventListener('click', () => this.push(false, bg));
        row.appendChild(btn);
      }
      this.el.appendChild(row);
    }

    // Common Confusions
    const hConf = document.createElement('h4');
    hConf.textContent = t('detail.common_errors');
    this.el.appendChild(hConf);
    if (detail.confusions.length) {
      const row = document.createElement('div');
      row.className = 'row2';
      for (const c of detail.confusions) {
        const pill = document.createElement('span');
        pill.className = 'pill mid mono';
        pill.textContent = `${visibleChar(c.target, getLang())} → ${visibleChar(c.typed, getLang())} ×${c.count} (${t(`err.${c.kind}`)})`;
        row.appendChild(pill);
      }
      this.el.appendChild(row);
    } else {
      const p = document.createElement('p');
      p.textContent = t('detail.no_data');
      this.el.appendChild(p);
    }

    // Chinese Top 5 Error Words
    if (isZhTrack) {
      const zhWords = zhTopErrorWords(sessions, key, v3Scope);
      if (zhWords.length) {
        const hZh = document.createElement('h4');
        hZh.textContent = t('detail.zh_top_words');
        this.el.appendChild(hZh);
        const row = document.createElement('div');
        row.className = 'row2';
        for (const [w, cnt] of zhWords) {
          const pill = document.createElement('span');
          pill.className = 'pill mid';
          pill.textContent = `${w} ×${cnt}`;
          row.appendChild(pill);
        }
        this.el.appendChild(row);
      }
    }

    // Related Slow / Missed Words
    const hWords = document.createElement('h4');
    hWords.textContent = t('detail.slow_words');
    this.el.appendChild(hWords);
    if (detail.topSlowWords.length) {
      const row = document.createElement('div');
      row.className = 'row2';
      for (const w of detail.topSlowWords) {
        const pill = document.createElement('span');
        pill.className = 'pill mid mono';
        pill.textContent = `${w.word} · ${Math.round(w.meanLat)}ms${w.err ? ` · ${w.err} err` : ''}`;
        row.appendChild(pill);
      }
      this.el.appendChild(row);
    } else {
      const p = document.createElement('p');
      p.textContent = t('detail.no_data');
      this.el.appendChild(p);
    }

    // History table
    if (detail.history.length) {
      const hHist = document.createElement('h4');
      hHist.textContent = t('detail.history');
      this.el.appendChild(hHist);
      const tbl = document.createElement('table');
      tbl.className = 'tbl';
      const tbody = document.createElement('tbody');
      for (const h of detail.history.slice(-8).reverse()) {
        const tr = document.createElement('tr');
        const d = new Date(h.startedAt);
        const cells = [
          d.toLocaleDateString(),
          `${h.n}`,
          h.meanLat != null ? `${Math.round(h.meanLat)} ms` : '—',
          `${(h.errRate * 100).toFixed(1)}%`,
        ];
        for (const c of cells) {
          const td = document.createElement('td');
          td.textContent = c;
          tr.appendChild(td);
        }
        tbody.appendChild(tr);
      }
      tbl.appendChild(tbody);
      this.el.appendChild(tbl);
    }
  }
}
