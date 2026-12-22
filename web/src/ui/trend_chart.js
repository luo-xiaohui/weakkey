import { formatV3UnitLabel, modeLabelForTrack } from './unit_label.js';
import {capabilities} from '../core/canonical_v3.js';
import { t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
}

function niceStep(range, count) {
  if (!(range > 0) || !Number.isFinite(range) || count <= 0) return 1;
  const raw = range / count;
  const mag = Math.pow(10, Math.floor(Math.log10(raw)));
  const norm = raw / mag;
  let nice = 10.0;
  if (norm <= 1.0) nice = 1.0;
  else if (norm <= 2.0) nice = 2.0;
  else if (norm <= 2.5) nice = 2.5;
  else if (norm <= 5.0) nice = 5.0;
  return nice * mag;
}

/**
 * Fritsch-Carlson monotone cubic spline path builder.
 */
export function buildMonotoneSplinePath(points) {
  const n = points.length;
  if (n === 0) return '';
  if (n === 1) return `M ${points[0].x.toFixed(1)} ${points[0].y.toFixed(1)}`;
  if (n === 2) {
    return `M ${points[0].x.toFixed(1)} ${points[0].y.toFixed(1)} L ${points[1].x.toFixed(1)} ${points[1].y.toFixed(1)}`;
  }

  const dx = new Array(n - 1);
  const dy = new Array(n - 1);
  const m = new Array(n - 1);
  for (let i = 0; i < n - 1; i++) {
    dx[i] = points[i + 1].x - points[i].x;
    dy[i] = points[i + 1].y - points[i].y;
    m[i] = dx[i] !== 0 ? dy[i] / dx[i] : 0;
  }

  const tangents = new Array(n);
  tangents[0] = m[0];
  tangents[n - 1] = m[n - 2];
  for (let i = 1; i < n - 1; i++) {
    if (m[i - 1] * m[i] <= 0) {
      tangents[i] = 0;
    } else {
      const w1 = 2 * dx[i] + dx[i - 1];
      const w2 = dx[i] + 2 * dx[i - 1];
      tangents[i] = (w1 + w2) / (w1 / m[i - 1] + w2 / m[i]);
    }
  }

  for (let i = 0; i < n - 1; i++) {
    if (m[i] === 0) {
      tangents[i] = 0;
      tangents[i + 1] = 0;
    } else {
      const a = tangents[i] / m[i];
      const b = tangents[i + 1] / m[i];
      const h = Math.hypot(a, b);
      if (h > 3) {
        const scale = 3 / h;
        tangents[i] = scale * a * m[i];
        tangents[i + 1] = scale * b * m[i];
      }
    }
  }

  let d = `M ${points[0].x.toFixed(1)} ${points[0].y.toFixed(1)}`;
  for (let i = 0; i < n - 1; i++) {
    const p0 = points[i];
    const p1 = points[i + 1];
    const step = dx[i] / 3;
    const cp1x = p0.x + step;
    const cp1y = p0.y + tangents[i] * step;
    const cp2x = p1.x - step;
    const cp2y = p1.y - tangents[i + 1] * step;
    d += ` C ${cp1x.toFixed(1)} ${cp1y.toFixed(1)}, ${cp2x.toFixed(1)} ${cp2y.toFixed(1)}, ${p1.x.toFixed(1)} ${p1.y.toFixed(1)}`;
  }
  return d;
}

function formatDateShort(ms) {
  const d = new Date(ms);
  const m = String(d.getMonth() + 1).padStart(2, '0');
  const day = String(d.getDate()).padStart(2, '0');
  return `${d.getFullYear()}-${m}-${day}`;
}

export function renderTrendView(
  container,
  { sessions, summaries, basis, targetAcc = 96, track = 'en', state, onBasisChange, showTip, hideTip }
) {
  let disposed = false;
  let ro = null;
  let rafId = null;
  const caps = capabilities(track);
  const speedUnit = caps.speedUnit || 'Wpm';
  const isNonWpm = speedUnit !== 'Wpm';
  const speedLabel = speedUnit === 'CpmHanzi'
    ? t('metric.cpm')
    : speedUnit === 'CpmChars'
      ? t('metric.cpm_chars')
      : t('metric.wpm');
  const speedTip = speedUnit === 'CpmHanzi'
    ? t('trend.tip.cpm')
    : speedUnit === 'CpmChars'
      ? t('trend.tip.cpm_chars')
      : t('trend.tip.wpm');
  const speedUnitSuffix = speedUnit === 'CpmHanzi'
    ? t('metric.cpm')
    : speedUnit === 'CpmChars'
      ? t('metric.cpm_chars')
      : 'WPM';

  const box = document.createElement('div');
  box.className = 'box';

  const trendState = state || {
    activeMetric: 'wpm',
    zoomStart: null,
    zoomEnd: null,
    pinnedIdx: null,
    isFullRange: true,
    lastTotal: null,
  };
  if (trendState.isFullRange === undefined) trendState.isFullRange = true;
  if (trendState.lastTotal === undefined) trendState.lastTotal = null;

  const headerRow = document.createElement('div');
  headerRow.className = 'trend-ctrl-bar';

  const metricBtns = document.createElement('div');
  metricBtns.className = 'btns trend-ctrl-left';
  const metrics = [
    ['wpm', speedLabel, speedTip],
    ['acc', t('metric.acc'), t('trend.tip.acc')],
    ['rhythm', t('metric.rhythm_iqr'), t('trend.tip.rhythm')],
    ['start', t('metric.word_initial'), t('trend.tip.start')],
  ];

  const rightControls = document.createElement('div');
  rightControls.className = 'trend-ctrl-right';

  const zoomInfo = document.createElement('span');
  zoomInfo.className = 'sub tnum';
  zoomInfo.hidden = true;

  const resetZoomBtn = document.createElement('button');
  resetZoomBtn.type = 'button';
  resetZoomBtn.className = 'btn btn-sm';
  resetZoomBtn.textContent = t('trend.reset_zoom');
  resetZoomBtn.hidden = true;

  const basisBtns = document.createElement('div');
  basisBtns.className = 'btns';
  for (const [bKey, bLabel] of [
    ['all', t('metric.full_session')],
    ['probe', t('metric.probe')],
  ]) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `btn${basis === bKey ? ' on' : ''}`;
    btn.textContent = bLabel;
    btn.addEventListener('click', () => onBasisChange(bKey));
    basisBtns.appendChild(btn);
  }

  rightControls.appendChild(zoomInfo);
  rightControls.appendChild(resetZoomBtn);
  rightControls.appendChild(basisBtns);
  headerRow.appendChild(metricBtns);
  headerRow.appendChild(rightControls);
  box.appendChild(headerRow);

  const legendEl = document.createElement('div');
  legendEl.className = 'trend-legend';
  legendEl.hidden = true;
  box.appendChild(legendEl);

  const hint = document.createElement('p');
  hint.className = 'desc';
  hint.textContent = `${t('trend.zoom_hint')} · ${t('trend.kbd_hint')}`;
  box.appendChild(hint);

  // Full viewport height responsive container with floating structured card & keyboard nav
  const chartWrap = document.createElement('div');
  chartWrap.className = 'chart trend-chart-wrap';
  chartWrap.tabIndex = 0;
  box.appendChild(chartWrap);

  const emptyMsg = document.createElement('div');
  emptyMsg.className = 'sub';
  emptyMsg.textContent = t('detail.no_data');
  emptyMsg.hidden = true;
  chartWrap.appendChild(emptyMsg);

  const svg = svgEl('svg', { role: 'img' });
  chartWrap.appendChild(svg);

  const pinCard = document.createElement('div');
  pinCard.className = 'trend-pin-card';
  pinCard.hidden = true;
  chartWrap.appendChild(pinCard);

  let chartW = 820;
  let chartH = 340;
  const padL = 52;
  const padR = 18;
  const padT = 18;
  const padB = 30;

  let pointerDown = false;
  let dragging = false;
  let activePointerId = null;
  let dragStartX = 0;
  let dragStartSpan = [0, 0];
  let currentPts = [];
  let rafScheduled = false;
  let activeGestureSource = null; // 'safari' | 'wheel' | null
  let lastGestureAt = 0;
  let gestureBaseSpan = null;
  let gestureAnchorRatio = 0.5;
  const clipId = `trend-clip-${Math.random().toString(36).slice(2, 9)}`;

  const sessionCpm = (s,sum) => basis==='probe'?(sum?.hasProbe?sum.probeSpeed:null):sum?.speed;

  const extractSeries = () => {
    const pts = [];
    for (let i = 0; i < sessions.length; i++) {
      const s = sessions[i];
      const sum = summaries.get(s.id);
      if (!sum) continue;
      if(basis==='probe' && ['wpm','acc'].includes(trendState.activeMetric) && !sum.hasProbe)continue;
      let val = null;
      if (trendState.activeMetric === 'wpm') {
        val = basis==='probe'?sum.probeSpeed:sum.speed??sum.wpm;
      } else if (trendState.activeMetric === 'acc') {
        const a = basis === 'probe' ? sum.probeAcc : sum.acc;
        val = a != null ? a * 100 : null;
      } else if (trendState.activeMetric === 'rhythm') {
        val = sum.rhythmIqr > 0 ? sum.rhythmIqr * 100 : null;
      } else if (trendState.activeMetric === 'start') {
        val = sum.startLat != null && sum.inLat != null ? sum.startLat - sum.inLat : null;
      }
      if (val != null && Number.isFinite(val)) {
        pts.push({ idx: i, val, session: s, summary: sum });
      }
    }
    return pts;
  };

  const formatMetricVal = (v) => {
    if (trendState.activeMetric === 'wpm') return `${v.toFixed(1)} ${speedUnitSuffix}`;
    if (trendState.activeMetric === 'acc') return `${v.toFixed(1)}%`;
    if (trendState.activeMetric === 'rhythm') return `${Math.round(v)}%`;
    return `${v >= 0 ? '+' : ''}${Math.round(v)} ms`;
  };

  const formatAxisPillVal = (v) => {
    if (trendState.activeMetric === 'wpm') return v.toFixed(1);
    if (trendState.activeMetric === 'acc') return `${v.toFixed(1)}%`;
    if (trendState.activeMetric === 'rhythm') return `${Math.round(v)}%`;
    return `${v >= 0 ? '+' : ''}${Math.round(v)} ms`;
  };

  const activeMetricLabel = () => {
    const found = metrics.find(([k]) => k === trendState.activeMetric);
    return found ? found[1] : trendState.activeMetric.toUpperCase();
  };

  const sessionModeLabel = (session) => {
    if (!session) return '';
    if (session.drill) return t('trend.legend_drill');
    return modeLabelForTrack(session.mode || 'letter', session.track || track || 'en');
  };

  const renderInfoCard = (pt, coord, isPinned) => {
    if (!pt) {
      pinCard.hidden = true;
      return;
    }
    pinCard.replaceChildren();
    pinCard.classList.toggle('hover-only', !isPinned);

    const head = document.createElement('div');
    head.className = 'trend-card-head';
    const meta = document.createElement('span');
    meta.textContent = `#${pt.idx + 1} · ${formatDateShort(pt.session.startedAt)} · ${sessionModeLabel(pt.session)}`;
    head.appendChild(meta);
    if (isPinned) {
      const closeBtn = document.createElement('button');
      closeBtn.type = 'button';
      closeBtn.className = 'trend-pin-close';
      closeBtn.textContent = '\u00d7';
      closeBtn.setAttribute('aria-label', t('replay.close'));
      closeBtn.addEventListener('click', () => {
        trendState.pinnedIdx = null;
        pinCard.hidden = true;
        scheduleDraw();
      });
      head.appendChild(closeBtn);
    }
    pinCard.appendChild(head);

    const mainMetric = document.createElement('div');
    mainMetric.className = 'trend-card-metric';
    mainMetric.textContent = `${activeMetricLabel()}: ${formatMetricVal(pt.val)}`;
    pinCard.appendChild(mainMetric);

    const subLine = document.createElement('div');
    subLine.className = 'trend-card-sub';
    if (speedUnit === 'CpmChars') {
      const cpm = sessionCpm(pt.session, pt.summary) ?? 0;
      subLine.textContent = `${cpm.toFixed(1)} ${speedUnitSuffix} · ${(pt.summary.acc * 100).toFixed(1)}%`;
    } else if (isNonWpm) {
      const cpm = sessionCpm(pt.session, pt.summary) ?? 0;
      subLine.textContent = t('trend.card_cpm_acc', {
        cpm: cpm.toFixed(1),
        acc: (pt.summary.acc * 100).toFixed(1),
      });
    } else {
      subLine.textContent = t('trend.card_wpm_acc', {
        wpm: pt.summary.wpm.toFixed(1),
        acc: (pt.summary.acc * 100).toFixed(1),
      });
    }
    pinCard.appendChild(subLine);

    if (Array.isArray(pt.session.focus) && pt.session.focus.length) {
      const focusLine = document.createElement('div');
      focusLine.className = 'trend-card-focus';
      focusLine.textContent = t('trend.card_focus', { items: pt.session.focus.map(k=>formatV3UnitLabel(k,track)).join(' ') });
      pinCard.appendChild(focusLine);
    }

    pinCard.hidden = false;

    // Container edge overflow protection using real container pixels + SVG-to-container scaling
    const svgW = Math.max(240, Math.round(chartW));
    const svgH = Math.max(240, Math.round(chartH));
    const wrapW = (chartWrap.clientWidth && chartWrap.clientWidth > 0) ? chartWrap.clientWidth : svgW;
    const wrapH = (chartWrap.clientHeight && chartWrap.clientHeight > 0) ? chartWrap.clientHeight : svgH;
    const margin = 8;
    const cardW = Math.min(pinCard.offsetWidth || 200, Math.max(120, wrapW - margin * 2));
    const cardH = Math.min(pinCard.offsetHeight || 88, Math.max(60, wrapH - margin * 2));
    if (coord && Number.isFinite(coord.x) && Number.isFinite(coord.y)) {
      const svgRect = typeof svg.getBoundingClientRect === 'function' ? svg.getBoundingClientRect() : null;
      const wrapRect = typeof chartWrap.getBoundingClientRect === 'function' ? chartWrap.getBoundingClientRect() : null;
      const scaleX = svgRect && svgRect.width > 0 ? svgRect.width / svgW : wrapW / svgW;
      const scaleY = svgRect && svgRect.height > 0 ? svgRect.height / svgH : wrapH / svgH;
      const offsetX =
        svgRect && wrapRect && Number.isFinite(svgRect.left) && Number.isFinite(wrapRect.left)
          ? svgRect.left - wrapRect.left
          : 0;
      const offsetY =
        svgRect && wrapRect && Number.isFinite(svgRect.top) && Number.isFinite(wrapRect.top)
          ? svgRect.top - wrapRect.top
          : 0;
      const px = offsetX + coord.x * scaleX;
      const py = offsetY + coord.y * scaleY;
      let left = px + 14;
      if (left + cardW > wrapW - margin) {
        left = px - cardW - 14;
      }
      left = Math.max(margin, Math.min(left, Math.max(margin, wrapW - cardW - margin)));
      let top = py - cardH / 2;
      top = Math.max(margin, Math.min(top, Math.max(margin, wrapH - cardH - margin)));
      pinCard.style.left = `${Math.round(left)}px`;
      pinCard.style.top = `${Math.round(top)}px`;
      pinCard.style.right = 'auto';
    } else {
      pinCard.style.left = 'auto';
      pinCard.style.right = `${margin}px`;
      pinCard.style.top = `${margin}px`;
    }
  };

  const updateZoomBadge = (allPts, visibleCount) => {
    const total = Math.max(1, sessions.length - 1);
    const span = (trendState.zoomEnd ?? total) - (trendState.zoomStart ?? 0);
    const isZoomed = sessions.length > 2 && span < total - 0.05;
    if (isZoomed) {
      zoomInfo.textContent = t('trend.zoom_badge', { n: visibleCount, total: allPts.length });
      zoomInfo.hidden = false;
      resetZoomBtn.hidden = false;
    } else {
      zoomInfo.hidden = true;
      resetZoomBtn.hidden = true;
    }
  };

  const updateLegend = (visibleCoords, showTargetLine) => {
    const hasDrill = visibleCoords.some((c) => Boolean(c.pt.session && c.pt.session.drill));
    legendEl.replaceChildren();
    if (!hasDrill && !showTargetLine) {
      legendEl.hidden = true;
      return;
    }
    if (hasDrill) {
      const item = document.createElement('span');
      item.className = 'trend-leg-item';
      const sw = document.createElement('span');
      sw.className = 'trend-leg-diamond';
      const lbl = document.createElement('span');
      lbl.textContent = t('trend.legend_drill');
      item.appendChild(sw);
      item.appendChild(lbl);
      legendEl.appendChild(item);
    }
    if (showTargetLine) {
      const item = document.createElement('span');
      item.className = 'trend-leg-item';
      const sw = document.createElement('span');
      sw.className = 'trend-leg-dash';
      const lbl = document.createElement('span');
      lbl.textContent = t('trend.legend_target', { pct: targetAcc });
      item.appendChild(sw);
      item.appendChild(lbl);
      legendEl.appendChild(item);
    }
    legendEl.hidden = false;
  };

  const drawChart = () => {
    rafScheduled = false;
    if (disposed) return;
    const allPts = extractSeries();
    currentPts = allPts;
    svg.replaceChildren();

    const W = Math.max(240, Math.round(chartW));
    const H = Math.max(240, Math.round(chartH));
    const innerW = Math.max(60, W - padL - padR);
    const innerH = Math.max(60, H - padT - padB);
    svg.setAttribute('width', String(W));
    svg.setAttribute('height', String(H));
    svg.setAttribute('viewBox', `0 0 ${W} ${H}`);

    if (!allPts.length) {
      svg.style.display = 'none';
      emptyMsg.hidden = false;
      pinCard.hidden = true;
      legendEl.hidden = true;
      zoomInfo.hidden = true;
      resetZoomBtn.hidden = true;
      return;
    }
    svg.style.display = 'block';
    emptyMsg.hidden = true;

    const total = Math.max(1, sessions.length - 1);
    if (
      trendState.zoomStart == null ||
      trendState.zoomEnd == null ||
      trendState.zoomEnd > total ||
      (trendState.isFullRange && trendState.lastTotal !== total)
    ) {
      trendState.zoomStart = 0;
      trendState.zoomEnd = total;
      trendState.isFullRange = true;
    }
    trendState.lastTotal = total;
    trendState.zoomStart = Math.max(0, Math.min(trendState.zoomStart, total));
    trendState.zoomEnd = Math.max(trendState.zoomStart, Math.min(trendState.zoomEnd, total));
    if (trendState.zoomEnd - trendState.zoomStart < 1 && sessions.length > 1) {
      trendState.zoomStart = 0;
      trendState.zoomEnd = total;
      trendState.isFullRange = true;
    }

    const visible = allPts.filter(
      (p) => p.idx >= Math.floor(trendState.zoomStart) && p.idx <= Math.ceil(trendState.zoomEnd)
    );
    const rangePts = visible.length ? visible : allPts;

    const showTargetLine = trendState.activeMetric === 'acc' && Number.isFinite(Number(targetAcc));
    const targetVal = Number(targetAcc);

    let lo = Infinity;
    let hi = -Infinity;
    for (const p of rangePts) {
      if (p.val < lo) lo = p.val;
      if (p.val > hi) hi = p.val;
    }
    if (showTargetLine) {
      if (targetVal < lo) lo = targetVal;
      if (targetVal > hi) hi = targetVal;
    }
    const minPad = trendState.activeMetric === 'acc' ? 1.0 : trendState.activeMetric === 'wpm' ? 3.0 : 2.0;
    const pad = Math.max((hi - lo) * 0.12, minPad);
    lo -= pad;
    hi += pad;
    if (trendState.activeMetric !== 'start') lo = Math.max(lo, 0.0);
    if (trendState.activeMetric === 'acc') {
      hi = Math.min(hi, 100.0);
      if (hi - lo < 2.0) {
        lo = Math.max(0.0, hi - 2.0);
      }
    }
    const targetTicks = Math.max(4, Math.min(8, Math.round(innerH / 72)));
    const step = niceStep(hi - lo, targetTicks);
    lo = Math.floor(lo / step) * step;
    hi = Math.ceil(hi / step) * step;
    if (hi <= lo) hi = lo + step;
    if (trendState.activeMetric !== 'start' && lo < 0) lo = 0;
    if (trendState.activeMetric === 'acc' && hi > 100) hi = 100;
    const minY = lo;
    const maxY = hi;

    const xOf = (slotIdx) => {
      if (sessions.length <= 1) return padL + innerW / 2;
      const span = Math.max(1, trendState.zoomEnd - trendState.zoomStart);
      return padL + ((slotIdx - trendState.zoomStart) / span) * innerW;
    };
    const yOf = (v) => padT + innerH - ((v - minY) / Math.max(1e-6, maxY - minY)) * innerH;

    // Gridlines & nice Y-axis ticks (1:1 with Desktop)
    const isIntStep = Math.abs(step - Math.round(step)) < 1e-9;
    for (let tVal = minY; tVal <= maxY + step * 1e-6; tVal += step) {
      const y = yOf(tVal);
      svg.appendChild(
        svgEl('line', {
          class: 'trend-grid-line',
          x1: padL,
          x2: W - padR,
          y1: y,
          y2: y,
          'stroke-width': 1,
        })
      );
      const lbl = svgEl('text', {
        class: 'axis-text trend-y-tick',
        x: padL - 8,
        y: y + 4,
        'text-anchor': 'end',
      });
      lbl.dataset.y = String(y);
      const baseNum = isIntStep ? String(Math.round(tVal)) : tVal.toFixed(1);
      lbl.textContent =
        trendState.activeMetric === 'acc' || trendState.activeMetric === 'rhythm'
          ? `${baseNum}%`
          : trendState.activeMetric === 'start'
            ? `${tVal > 0 ? '+' : ''}${baseNum}`
            : baseNum;
      svg.appendChild(lbl);
    }
    svg.appendChild(
      svgEl('line', {
        x1: padL,
        x2: W - padR,
        y1: H - padB,
        y2: H - padB,
        stroke: 'var(--axis)',
        'stroke-width': 1,
      })
    );

    // Target accuracy green dashed line + stroked label
    if (showTargetLine) {
      const ty = yOf(targetVal);
      svg.appendChild(
        svgEl('line', {
          class: 'trend-target-line',
          x1: padL,
          x2: W - padR,
          y1: ty,
          y2: ty,
          stroke: 'var(--ok)',
          'stroke-width': 1.5,
          'stroke-dasharray': '5 4',
          opacity: 0.9,
        })
      );
      const targetLbl = svgEl('text', {
        class: 'trend-target-label',
        x: W - padR - 4,
        y: Math.max(padT + 11, ty - 5),
        'text-anchor': 'end',
        fill: 'var(--ok)',
        stroke: 'var(--card)',
        'stroke-width': 3,
        'paint-order': 'stroke',
        'font-size': 11,
        'font-weight': 600,
      });
      targetLbl.textContent = t('trend.target_line', { pct: targetVal });
      svg.appendChild(targetLbl);
    }

    // Preserve original session index positioning (sessions lacking metric keep their X slot)
    const splineCoords = [];
    const visibleCoords = [];
    let firstVisArr = -1;
    let lastVisArr = -1;
    for (let i = 0; i < allPts.length; i++) {
      const slot = allPts[i].idx;
      if (slot >= trendState.zoomStart - 1e-6 && slot <= trendState.zoomEnd + 1e-6) {
        if (firstVisArr === -1) firstVisArr = i;
        lastVisArr = i;
      }
    }
    const loArr = firstVisArr === -1 ? 0 : Math.max(0, firstVisArr - 1);
    const hiArr = lastVisArr === -1 ? allPts.length - 1 : Math.min(allPts.length - 1, lastVisArr + 1);
    for (let i = loArr; i <= hiArr; i++) {
      const pt = allPts[i];
      const c = { x: xOf(pt.idx), y: yOf(pt.val), pt, globalI: pt.idx };
      splineCoords.push(c);
      if (pt.idx >= trendState.zoomStart - 1e-6 && pt.idx <= trendState.zoomEnd + 1e-6) {
        visibleCoords.push(c);
      }
    }

    updateLegend(visibleCoords, showTargetLine);

    // X-axis date / session tick labels (pixel-clearance filtered to prevent overlap on sparse indices)
    if (visibleCoords.length) {
      const formatTick = (c) => {
        const ts = c.pt && c.pt.session ? c.pt.session.startedAt : 0;
        if (ts > 0) {
          const d = new Date(ts);
          if (!Number.isNaN(d.getTime())) {
            const mm = String(d.getMonth() + 1).padStart(2, '0');
            const dd = String(d.getDate()).padStart(2, '0');
            return `#${c.pt.idx + 1} ${mm}-${dd}`;
          }
        }
        return `#${c.pt.idx + 1}`;
      };
      const estLabelWidth = (txt) => txt.length * 6.5 + 8;
      const MIN_GAP = 8;

      const selected = [];
      if (visibleCoords.length === 1) {
        selected.push({ idx: 0, anchor: 'start', label: formatTick(visibleCoords[0]) });
      } else {
        const firstIdx = 0;
        const lastIdx = visibleCoords.length - 1;
        const firstC = visibleCoords[firstIdx];
        const lastC = visibleCoords[lastIdx];
        const firstLabel = formatTick(firstC);
        const lastLabel = formatTick(lastC);
        const firstRight = firstC.x + estLabelWidth(firstLabel);
        const lastLeft = lastC.x - estLabelWidth(lastLabel);

        selected.push({ idx: firstIdx, anchor: 'start', label: firstLabel });

        const tickCount = Math.min(6, visibleCoords.length);
        const candidateSet = new Set();
        for (let k = 1; k < tickCount - 1; k++) {
          const ci = Math.round((k * (visibleCoords.length - 1)) / (tickCount - 1));
          if (ci > firstIdx && ci < lastIdx) candidateSet.add(ci);
        }
        const candidates = Array.from(candidateSet).sort((a, b) => a - b);
        let prevRight = firstRight;
        for (const ci of candidates) {
          const c = visibleCoords[ci];
          const lbl = formatTick(c);
          const halfW = estLabelWidth(lbl) / 2;
          const leftEdge = c.x - halfW;
          const rightEdge = c.x + halfW;
          if (leftEdge >= prevRight + MIN_GAP && rightEdge <= lastLeft - MIN_GAP) {
            selected.push({ idx: ci, anchor: 'middle', label: lbl });
            prevRight = rightEdge;
          }
        }

        if (lastLeft >= prevRight + MIN_GAP || selected.length === 1) {
          selected.push({ idx: lastIdx, anchor: 'end', label: lastLabel });
        }
      }

      for (const item of selected) {
        const c = visibleCoords[item.idx];
        svg.appendChild(
          svgEl('line', {
            x1: c.x,
            x2: c.x,
            y1: H - padB,
            y2: H - padB + 4,
            stroke: 'var(--axis)',
            'stroke-width': 1,
          })
        );
        const tickLbl = svgEl('text', {
          class: 'axis-text',
          x: c.x,
          y: H - 6,
          'text-anchor': item.anchor,
        });
        tickLbl.textContent = item.label;
        svg.appendChild(tickLbl);
      }
    }

    // Clip spline path strictly to inner plot rectangle
    const defs = svgEl('defs');
    const clipPath = svgEl('clipPath', { id: clipId });
    clipPath.appendChild(
      svgEl('rect', { x: padL, y: padT, width: innerW, height: innerH })
    );
    defs.appendChild(clipPath);
    svg.appendChild(defs);

    const pathD = buildMonotoneSplinePath(splineCoords);
    if (pathD) {
      const plotGroup = svgEl('g', { 'clip-path': `url(#${clipId})` });
      plotGroup.appendChild(
        svgEl('path', {
          d: pathD,
          fill: 'none',
          stroke: 'var(--series)',
          'stroke-width': 2.2,
          'stroke-linecap': 'round',
        })
      );
      svg.appendChild(plotGroup);
    }

    // Crosshair overlay (vertical line, horizontal dashed guide, Y-axis value pill)
    const crosshairGroup = svgEl('g', {
      class: 'trend-crosshair',
      'pointer-events': 'none',
    });
    svg.appendChild(crosshairGroup);

    const renderCrosshair = (coord) => {
      crosshairGroup.replaceChildren();
      const yTicks = svg.querySelectorAll('.trend-y-tick');
      if (!coord || !Number.isFinite(coord.y)) {
        for (const el of yTicks) el.removeAttribute('opacity');
        return;
      }
      const pillH = 18;
      const clampedY = Math.max(padT + pillH / 2, Math.min(padT + innerH - pillH / 2, coord.y));
      for (const el of yTicks) {
        const ty = parseFloat(el.dataset.y || '0');
        if (Math.abs(ty - clampedY) < 14) el.setAttribute('opacity', '0');
        else el.removeAttribute('opacity');
      }
      crosshairGroup.appendChild(
        svgEl('line', {
          x1: coord.x,
          x2: coord.x,
          y1: padT,
          y2: padT + innerH,
          stroke: 'var(--muted)',
          'stroke-width': 1,
          opacity: 0.7,
        })
      );
      crosshairGroup.appendChild(
        svgEl('line', {
          x1: padL,
          x2: coord.x,
          y1: coord.y,
          y2: coord.y,
          stroke: 'var(--muted)',
          'stroke-width': 1,
          'stroke-dasharray': '3 3',
          opacity: 0.55,
        })
      );
      const valLbl = formatAxisPillVal(coord.pt.val);
      const estW = Math.max(30, Math.round(valLbl.length * 6.8 + 10));
      const rightEdge = padL - 4;
      const pillW = Math.min(estW, rightEdge - 2);
      const pillX = rightEdge - pillW;
      crosshairGroup.appendChild(
        svgEl('rect', {
          x: pillX,
          y: clampedY - pillH / 2,
          width: pillW,
          height: pillH,
          rx: 4,
          fill: 'var(--accent)',
        })
      );
      const pillText = svgEl('text', {
        x: pillX + pillW / 2,
        y: clampedY,
        fill: 'var(--accent-ink)',
        'font-size': 11,
        'font-weight': 600,
        'text-anchor': 'middle',
        'dominant-baseline': 'central',
      });
      pillText.textContent = valLbl;
      crosshairGroup.appendChild(pillText);
    };

    const pinnedCoord =
      trendState.pinnedIdx != null
        ? visibleCoords.find((c) => c.globalI === trendState.pinnedIdx) || null
        : null;
    const pinnedPt =
      trendState.pinnedIdx != null
        ? allPts.find((p) => p.idx === trendState.pinnedIdx) || null
        : null;

    // Points (strictly within visible zoom window; drill sessions rendered as diamonds)
    for (const c of visibleCoords) {
      const isPinned = trendState.pinnedIdx === c.globalI;
      const isDrill = Boolean(c.pt.session && c.pt.session.drill);
      const g = svgEl('g', { class: 'pt' });
      if (isDrill) {
        const r = isPinned ? 6.5 : 4.8;
        const ptsAttr = `${c.x.toFixed(1)},${(c.y - r).toFixed(1)} ${(c.x + r).toFixed(1)},${c.y.toFixed(1)} ${c.x.toFixed(1)},${(c.y + r).toFixed(1)} ${(c.x - r).toFixed(1)},${c.y.toFixed(1)}`;
        const diamond = svgEl('polygon', {
          class: 'pt-drill',
          points: ptsAttr,
          fill: isPinned ? 'var(--accent)' : 'var(--card)',
          stroke: 'var(--accent)',
          'stroke-width': isPinned ? 2.4 : 2,
        });
        g.appendChild(diamond);
      } else {
        const circle = svgEl('circle', {
          cx: c.x,
          cy: c.y,
          r: isPinned ? 5.5 : 3.8,
          fill: isPinned ? 'var(--accent)' : 'var(--card)',
          stroke: isPinned ? 'var(--accent)' : 'var(--series)',
          'stroke-width': isPinned ? 2.5 : 2,
        });
        g.appendChild(circle);
      }

      g.addEventListener('mouseenter', () => {
        hideTip?.();
        renderCrosshair(c);
        renderInfoCard(c.pt, c, isPinned);
      });
      g.addEventListener('mouseleave', () => {
        renderCrosshair(pinnedCoord);
        if (pinnedPt) renderInfoCard(pinnedPt, pinnedCoord, true);
        else pinCard.hidden = true;
      });
      g.addEventListener('click', (ev) => {
        ev.stopPropagation();
        trendState.pinnedIdx = trendState.pinnedIdx === c.globalI ? null : c.globalI;
        if (trendState.pinnedIdx != null) {
          renderInfoCard(c.pt, c, true);
        } else {
          pinCard.hidden = true;
        }
        scheduleDraw();
      });
      svg.appendChild(g);
    }

    if (pinnedCoord) {
      renderCrosshair(pinnedCoord);
    }
    if (pinnedPt) {
      renderInfoCard(pinnedPt, pinnedCoord, true);
    } else {
      pinCard.hidden = true;
    }

    updateZoomBadge(allPts, visibleCoords.length);
  };

  const scheduleDraw = () => {
    if (disposed || rafScheduled) return;
    rafScheduled = true;
    rafId = requestAnimationFrame(() => {
      rafId = null;
      if (disposed) return;
      drawChart();
    });
  };

  const applyZoomAroundRatio = (factor, ratio) => {
    const total = sessions.length - 1;
    if (total <= 1) return;
    const minSpan = Math.min(total, sessions.length >= 5 ? 4 : 2);
    const curStart = trendState.zoomStart ?? 0;
    const curEnd = trendState.zoomEnd ?? total;
    const curSpan = curEnd - curStart;
    const nextSpan = Math.max(minSpan, Math.min(total, curSpan * factor));
    const clampedRatio = Math.max(0, Math.min(1, ratio));
    const anchorIdx = curStart + curSpan * clampedRatio;
    let ns = anchorIdx - nextSpan * clampedRatio;
    let ne = ns + nextSpan;
    if (ns < 0) {
      ne -= ns;
      ns = 0;
    }
    if (ne > total) {
      ns -= ne - total;
      ne = total;
    }
    trendState.zoomStart = Math.max(0, ns);
    trendState.zoomEnd = Math.min(total, ne);
    trendState.isFullRange = trendState.zoomEnd - trendState.zoomStart >= total - 0.05;
    scheduleDraw();
  };

  const applyPanByPixels = (dxPx) => {
    const total = sessions.length - 1;
    if (total <= 1) return;
    const span = trendState.zoomEnd - trendState.zoomStart;
    if (span >= total - 0.01) return;
    const innerW = Math.max(60, chartW - padL - padR);
    const deltaIdx = (dxPx / innerW) * span;
    let ns = trendState.zoomStart + deltaIdx;
    let ne = trendState.zoomEnd + deltaIdx;
    if (ns < 0) {
      ne -= ns;
      ns = 0;
    }
    if (ne > total) {
      ns -= ne - total;
      ne = total;
    }
    trendState.zoomStart = Math.max(0, ns);
    trendState.zoomEnd = Math.min(total, ne);
    scheduleDraw();
  };

  const resetZoom = () => {
    trendState.zoomStart = 0;
    trendState.zoomEnd = Math.max(1, sessions.length - 1);
    trendState.isFullRange = true;
    scheduleDraw();
  };

  resetZoomBtn.addEventListener('click', resetZoom);

  // Keyboard navigation: ArrowLeft/ArrowRight select point, +/- zoom, Home reset
  chartWrap.addEventListener('keydown', (ev) => {
    if (ev.defaultPrevented || ev.isComposing || ev.metaKey || ev.ctrlKey || ev.altKey) return;
    if (disposed || !currentPts.length) return;
    if (ev.key === 'ArrowLeft' || ev.key === 'ArrowRight') {
      ev.preventDefault();
      const dir = ev.key === 'ArrowRight' ? 1 : -1;
      let curArrIdx =
        trendState.pinnedIdx != null
          ? currentPts.findIndex((p) => p.idx === trendState.pinnedIdx)
          : -1;
      if (curArrIdx === -1) {
        curArrIdx = dir > 0 ? 0 : currentPts.length - 1;
      } else {
        curArrIdx = Math.max(0, Math.min(currentPts.length - 1, curArrIdx + dir));
      }
      const nextSlot = currentPts[curArrIdx].idx;
      trendState.pinnedIdx = nextSlot;
      const total = Math.max(1, sessions.length - 1);
      const span = (trendState.zoomEnd ?? total) - (trendState.zoomStart ?? 0);
      if (nextSlot < trendState.zoomStart) {
        trendState.zoomStart = nextSlot;
        trendState.zoomEnd = Math.min(total, nextSlot + span);
      } else if (nextSlot > trendState.zoomEnd) {
        trendState.zoomEnd = nextSlot;
        trendState.zoomStart = Math.max(0, nextSlot - span);
      }
      drawChart();
    } else if (ev.key === '+' || ev.key === '=') {
      ev.preventDefault();
      applyZoomAroundRatio(0.75, 0.5);
    } else if (ev.key === '-' || ev.key === '_') {
      ev.preventDefault();
      applyZoomAroundRatio(1.33, 0.5);
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      trendState.pinnedIdx = null;
      pinCard.hidden = true;
      resetZoom();
    }
  });

  // Continuous wheel / trackpad pinch zoom + horizontal pan
  svg.addEventListener(
    'wheel',
    (ev) => {
      if (disposed || sessions.length <= 2) return;
      ev.preventDefault();
      const total = sessions.length - 1;
      const span = trendState.zoomEnd - trendState.zoomStart;
      const isZoomed = span < total - 0.05;

      // Two-finger horizontal pan or Shift+wheel when zoomed
      if (isZoomed && !ev.ctrlKey && (Math.abs(ev.deltaX) > Math.abs(ev.deltaY) || ev.shiftKey)) {
        const delta = Math.abs(ev.deltaX) > Math.abs(ev.deltaY) ? ev.deltaX : ev.deltaY;
        applyPanByPixels(delta);
        return;
      }

      if (ev.ctrlKey) {
        const now = performance.now();
        if (activeGestureSource === 'safari' && (gestureBaseSpan || now - lastGestureAt < 250)) return;
        activeGestureSource = 'wheel';
        lastGestureAt = now;
      }
      const rect = svg.getBoundingClientRect();
      const innerW = Math.max(60, rect.width - padL - padR);
      const ratio = (ev.clientX - rect.left - padL) / innerW;
      const sensitivity = ev.ctrlKey ? 0.008 : 0.0022;
      const factor = Math.exp(ev.deltaY * sensitivity);
      applyZoomAroundRatio(factor, ratio);
    },
    { passive: false }
  );

  // Safari trackpad pinch gesture fallback (source-locked against ctrlKey wheel)
  svg.addEventListener('gesturestart', (ev) => {
    if (disposed || sessions.length <= 2) return;
    ev.preventDefault();
    const now = performance.now();
    if (activeGestureSource === 'wheel' && now - lastGestureAt < 120) return;
    activeGestureSource = 'safari';
    lastGestureAt = now;
    const rect = svg.getBoundingClientRect();
    const innerW = Math.max(60, rect.width - padL - padR);
    gestureAnchorRatio = Math.max(0, Math.min(1, ((ev.clientX || rect.left + rect.width / 2) - rect.left - padL) / innerW));
    gestureBaseSpan = [trendState.zoomStart, trendState.zoomEnd];
  });
  svg.addEventListener('gesturechange', (ev) => {
    if (disposed || activeGestureSource !== 'safari' || !gestureBaseSpan || sessions.length <= 2) return;
    ev.preventDefault();
    lastGestureAt = performance.now();
    const total = sessions.length - 1;
    const minSpan = Math.min(total, sessions.length >= 5 ? 4 : 2);
    const baseSpan = gestureBaseSpan[1] - gestureBaseSpan[0];
    const nextSpan = Math.max(minSpan, Math.min(total, baseSpan / Math.max(0.2, ev.scale || 1)));
    const anchorIdx = gestureBaseSpan[0] + baseSpan * gestureAnchorRatio;
    let ns = anchorIdx - nextSpan * gestureAnchorRatio;
    let ne = ns + nextSpan;
    if (ns < 0) {
      ne -= ns;
      ns = 0;
    }
    if (ne > total) {
      ns -= ne - total;
      ne = total;
    }
    trendState.zoomStart = Math.max(0, ns);
    trendState.zoomEnd = Math.min(total, ne);
    trendState.isFullRange = trendState.zoomEnd - trendState.zoomStart >= total - 0.05;
    scheduleDraw();
  });
  svg.addEventListener('gestureend', () => {
    gestureBaseSpan = null;
    if (activeGestureSource === 'safari') lastGestureAt = performance.now();
  });

  // Pointer drag pan (capture deferred until >4px movement so dot clicks still fire)
  svg.addEventListener('pointerdown', (ev) => {
    if (disposed || ev.button !== 0 || sessions.length <= 2) return;
    pointerDown = true;
    dragging = false;
    activePointerId = ev.pointerId;
    dragStartX = ev.clientX;
    dragStartSpan = [trendState.zoomStart, trendState.zoomEnd];
  });

  svg.addEventListener('pointermove', (ev) => {
    if (disposed || !pointerDown || (activePointerId !== null && ev.pointerId !== activePointerId)) return;
    const dxPx = ev.clientX - dragStartX;
    if (!dragging) {
      if (Math.abs(dxPx) <= 4) return;
      dragging = true;
      if (svg.setPointerCapture) {
        try {
          svg.setPointerCapture(ev.pointerId);
        } catch (_) {
          // ignore
        }
      }
    }
    const rect = svg.getBoundingClientRect();
    const total = sessions.length - 1;
    const span = dragStartSpan[1] - dragStartSpan[0];
    const deltaIdx = -(dxPx / Math.max(1, rect.width - padL - padR)) * span;
    let ns = dragStartSpan[0] + deltaIdx;
    let ne = dragStartSpan[1] + deltaIdx;
    if (ns < 0) {
      ne -= ns;
      ns = 0;
    }
    if (ne > total) {
      ns -= ne - total;
      ne = total;
    }
    trendState.zoomStart = Math.max(0, ns);
    trendState.zoomEnd = Math.min(total, ne);
    scheduleDraw();
  });

  const endDrag = (ev) => {
    if (!pointerDown && !dragging) return;
    if (dragging && ev && activePointerId !== null && svg.hasPointerCapture && svg.hasPointerCapture(activePointerId)) {
      try {
        svg.releasePointerCapture(activePointerId);
      } catch (_) {
        // ignore
      }
    }
    pointerDown = false;
    dragging = false;
    activePointerId = null;
  };
  svg.addEventListener('pointerup', endDrag);
  svg.addEventListener('pointercancel', endDrag);
  svg.addEventListener('lostpointercapture', endDrag);

  svg.addEventListener('dblclick', () => {
    trendState.pinnedIdx = null;
    pinCard.hidden = true;
    resetZoom();
  });

  for (const [mKey, mLabel, mTip] of metrics) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `btn${trendState.activeMetric === mKey ? ' on' : ''}`;
    btn.textContent = mLabel;
    btn.title = mTip;
    btn.addEventListener('click', () => {
      trendState.activeMetric = mKey;
      trendState.pinnedIdx = null;
      for (const b of metricBtns.children) b.classList.remove('on');
      btn.classList.add('on');
      scheduleDraw();
    });
    metricBtns.appendChild(btn);
  }

  container.appendChild(box);

  // Measure real container size and observe resizes
  if (chartWrap.clientWidth > 0) chartW = chartWrap.clientWidth;
  if (chartWrap.clientHeight > 0) chartH = chartWrap.clientHeight;
  drawChart();

  if (typeof ResizeObserver !== 'undefined') {
    ro = new ResizeObserver((entries) => {
      if (disposed) return;
      for (const entry of entries) {
        const w = entry.contentRect ? entry.contentRect.width : 0;
        const h = entry.contentRect ? entry.contentRect.height : 0;
        if (w > 0 && h > 0 && (Math.abs(w - chartW) >= 4 || Math.abs(h - chartH) >= 4)) {
          chartW = w;
          chartH = h;
          scheduleDraw();
        }
      }
    });
    ro.observe(chartWrap);
  }

  // Daily Summary Table
  const dailyBox = document.createElement('div');
  dailyBox.className = 'box';
  const h3 = document.createElement('h3');
  h3.textContent = t('trend.daily_table');
  dailyBox.appendChild(h3);

  const byDay = new Map();
  for (const s of sessions) {
    const sum = summaries.get(s.id);
    if (!sum) continue;
    const day = formatDateShort(s.startedAt);
    let rec = byDay.get(day);
    if (!rec) {
      rec = { day, count: 0, wpmSum: 0, okSum: 0, keysSum: 0, hesSum: 0 };
      byDay.set(day, rec);
    }
    rec.count++;
    rec.wpmSum += sum.speed ?? sum.wpm;
    rec.okSum += sum.ok || 0;
    rec.keysSum += sum.keys || 0;
    rec.hesSum += sum.hesitations;
  }

  const wrap = document.createElement('div');
  wrap.className = 'tblwrap';
  const tbl = document.createElement('table');
  tbl.className = 'tbl';
  const thead = document.createElement('thead');
  const htr = document.createElement('tr');
  for (const col of [
    t('col.date'),
    t('overview.sessions'),
    speedLabel,
    t('metric.acc'),
    t('metric.hesitations'),
  ]) {
    const th = document.createElement('th');
    th.textContent = col;
    htr.appendChild(th);
  }
  thead.appendChild(htr);
  tbl.appendChild(thead);

  const tbody = document.createElement('tbody');
  const days = Array.from(byDay.values()).sort((a, b) => (a.day < b.day ? 1 : -1));
  for (const d of days) {
    const tr = document.createElement('tr');
    const avgWpm = d.count ? d.wpmSum / d.count : 0;
    const avgAcc = d.keysSum > 0 ? (d.okSum / d.keysSum) * 100 : 0;
    const avgHes = d.count ? d.hesSum / d.count : 0;
    for (const txt of [
      d.day,
      String(d.count),
      avgWpm.toFixed(1),
      `${avgAcc.toFixed(1)}%`,
      avgHes.toFixed(1),
    ]) {
      const td = document.createElement('td');
      td.className = 'tnum';
      td.textContent = txt;
      tr.appendChild(td);
    }
    tbody.appendChild(tr);
  }
  tbl.appendChild(tbody);
  wrap.appendChild(tbl);
  dailyBox.appendChild(wrap);
  container.appendChild(dailyBox);

  return {
    destroy() {
      disposed = true;
      if (ro) {
        ro.disconnect();
        ro = null;
      }
      if (rafId != null) {
        cancelAnimationFrame(rafId);
        rafId = null;
      }
      rafScheduled = false;
      hideTip();
    },
  };
}
