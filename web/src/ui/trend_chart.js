import { t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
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
  { sessions, summaries, basis, state, onBasisChange, showTip, hideTip }
) {
  let disposed = false;
  let ro = null;
  let rafId = null;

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
  headerRow.className = 'row2';
  headerRow.style.justifyContent = 'space-between';
  headerRow.style.marginBottom = '8px';

  const metricBtns = document.createElement('div');
  metricBtns.className = 'btns';
  const metrics = [
    ['wpm', t('metric.wpm')],
    ['acc', t('metric.acc')],
    ['rhythm', t('metric.rhythm_iqr')],
    ['start', t('metric.word_initial')],
  ];

  const rightControls = document.createElement('div');
  rightControls.className = 'row2';
  rightControls.style.gap = '8px';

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

  const hint = document.createElement('p');
  hint.className = 'desc';
  hint.textContent = t('trend.zoom_hint');
  box.appendChild(hint);

  // Full viewport height responsive container with floating pin card
  const chartWrap = document.createElement('div');
  chartWrap.className = 'chart trend-chart-wrap';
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
  const pinText = document.createElement('span');
  const pinClose = document.createElement('button');
  pinClose.type = 'button';
  pinClose.className = 'trend-pin-close';
  pinClose.textContent = '\u00d7';
  pinClose.setAttribute('aria-label', t('replay.close'));
  pinCard.appendChild(pinText);
  pinCard.appendChild(pinClose);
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

  const extractSeries = () => {
    const pts = [];
    for (let i = 0; i < sessions.length; i++) {
      const s = sessions[i];
      const sum = summaries.get(s.id);
      if (!sum) continue;
      let val = null;
      if (trendState.activeMetric === 'wpm') {
        val = basis === 'probe' ? sum.probeWpm : sum.wpm;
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
    if (trendState.activeMetric === 'wpm') return `${v.toFixed(1)} WPM`;
    if (trendState.activeMetric === 'acc') return `${v.toFixed(1)}%`;
    if (trendState.activeMetric === 'rhythm') return `${Math.round(v)}%`;
    return `${v >= 0 ? '+' : ''}${Math.round(v)} ms`;
  };

  const updatePinCard = (allPts) => {
    if (trendState.pinnedIdx == null) {
      pinCard.hidden = true;
      return;
    }
    const found = allPts[trendState.pinnedIdx];
    if (!found) {
      pinCard.hidden = true;
      return;
    }
    pinText.textContent = `#${trendState.pinnedIdx + 1} \u00b7 ${formatDateShort(found.session.startedAt)} \u00b7 ${formatMetricVal(found.val)} \u00b7 ${found.summary.wpm.toFixed(1)} WPM \u00b7 ${(found.summary.acc * 100).toFixed(1)}%`;
    pinCard.hidden = false;
  };

  const updateZoomBadge = (allPts, visibleCount) => {
    const total = Math.max(1, allPts.length - 1);
    const span = (trendState.zoomEnd ?? total) - (trendState.zoomStart ?? 0);
    const isZoomed = allPts.length > 2 && span < total - 0.05;
    if (isZoomed) {
      zoomInfo.textContent = t('trend.zoom_badge', { n: visibleCount, total: allPts.length });
      zoomInfo.hidden = false;
      resetZoomBtn.hidden = false;
    } else {
      zoomInfo.hidden = true;
      resetZoomBtn.hidden = true;
    }
  };

  const drawChart = () => {
    rafScheduled = false;
    if (disposed) return;
    const allPts = extractSeries();
    currentPts = allPts;
    svg.replaceChildren();

    const W = Math.max(360, Math.round(chartW));
    const H = Math.max(260, Math.round(chartH));
    const innerW = Math.max(60, W - padL - padR);
    const innerH = Math.max(60, H - padT - padB);
    svg.setAttribute('width', String(W));
    svg.setAttribute('height', String(H));
    svg.setAttribute('viewBox', `0 0 ${W} ${H}`);

    if (!allPts.length) {
      svg.style.display = 'none';
      emptyMsg.hidden = false;
      pinCard.hidden = true;
      zoomInfo.hidden = true;
      resetZoomBtn.hidden = true;
      return;
    }
    svg.style.display = 'block';
    emptyMsg.hidden = true;

    const total = Math.max(1, allPts.length - 1);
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
    if (trendState.zoomEnd - trendState.zoomStart < 1 && allPts.length > 1) {
      trendState.zoomStart = 0;
      trendState.zoomEnd = total;
      trendState.isFullRange = true;
    }

    const visible = allPts.filter(
      (_, i) => i >= Math.floor(trendState.zoomStart) && i <= Math.ceil(trendState.zoomEnd)
    );

    let minY = Infinity;
    let maxY = -Infinity;
    for (const p of visible) {
      if (p.val < minY) minY = p.val;
      if (p.val > maxY) maxY = p.val;
    }
    if (minY === maxY) {
      minY = trendState.activeMetric === 'start' ? minY - 10 : Math.max(0, minY - 5);
      maxY = maxY + (trendState.activeMetric === 'start' ? 10 : 5);
    } else {
      const margin = (maxY - minY) * 0.12;
      minY = trendState.activeMetric === 'start' ? minY - margin : Math.max(0, minY - margin);
      maxY = maxY + margin;
    }

    const xOf = (i) => {
      const span = Math.max(1, trendState.zoomEnd - trendState.zoomStart);
      return padL + ((i - trendState.zoomStart) / span) * innerW;
    };
    const yOf = (v) => padT + innerH - ((v - minY) / Math.max(1e-6, maxY - minY)) * innerH;

    // Gridlines
    for (let g = 0; g <= 4; g++) {
      const y = padT + (innerH * g) / 4;
      const val = maxY - ((maxY - minY) * g) / 4;
      svg.appendChild(
        svgEl('line', {
          x1: padL,
          x2: W - padR,
          y1: y,
          y2: y,
          stroke: 'var(--grid)',
          'stroke-width': 1,
        })
      );
      const lbl = svgEl('text', {
        class: 'axis-text',
        x: padL - 6,
        y: y + 4,
        'text-anchor': 'end',
      });
      lbl.textContent =
        trendState.activeMetric === 'acc' || trendState.activeMetric === 'rhythm'
          ? `${Math.round(val)}%`
          : trendState.activeMetric === 'start'
            ? `${val >= 0 ? '+' : ''}${Math.round(val)}`
            : String(Math.round(val));
      svg.appendChild(lbl);
    }

    // Spline coords include 1 neighbor on each side (clipped to plot rect);
    // visible dots & X-axis ticks strictly fall inside [zoomStart, zoomEnd]
    const splineCoords = [];
    const visibleCoords = [];
    const loIdx = Math.max(0, Math.floor(trendState.zoomStart));
    const hiIdx = Math.min(allPts.length - 1, Math.ceil(trendState.zoomEnd));
    for (let i = loIdx; i <= hiIdx; i++) {
      const c = { x: xOf(i), y: yOf(allPts[i].val), pt: allPts[i], globalI: i };
      splineCoords.push(c);
      if (i >= trendState.zoomStart - 1e-6 && i <= trendState.zoomEnd + 1e-6) {
        visibleCoords.push(c);
      }
    }

    // X-axis date / session tick labels
    if (visibleCoords.length) {
      const tickCount = Math.min(6, visibleCoords.length);
      const tickIndices = new Set();
      if (tickCount === 1) {
        tickIndices.add(0);
      } else {
        for (let k = 0; k < tickCount; k++) {
          tickIndices.add(Math.round((k * (visibleCoords.length - 1)) / (tickCount - 1)));
        }
      }
      const formatTick = (c) => {
        const ts = c.pt && c.pt.session ? c.pt.session.startedAt : 0;
        if (ts > 0) {
          const d = new Date(ts);
          if (!Number.isNaN(d.getTime())) {
            const mm = String(d.getMonth() + 1).padStart(2, '0');
            const dd = String(d.getDate()).padStart(2, '0');
            return `#${c.globalI + 1} ${mm}-${dd}`;
          }
        }
        return `#${c.globalI + 1}`;
      };
      const sortedTicks = Array.from(tickIndices).sort((a, b) => a - b);
      for (let ti = 0; ti < sortedTicks.length; ti++) {
        const c = visibleCoords[sortedTicks[ti]];
        const anchor =
          sortedTicks.length > 1 && ti === 0
            ? 'start'
            : sortedTicks.length > 1 && ti === sortedTicks.length - 1
              ? 'end'
              : 'middle';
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
          'text-anchor': anchor,
        });
        tickLbl.textContent = formatTick(c);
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

    // Points (strictly within visible zoom window)
    for (const c of visibleCoords) {
      const isPinned = trendState.pinnedIdx === c.globalI;
      const g = svgEl('g', { class: 'pt' });
      const circle = svgEl('circle', {
        cx: c.x,
        cy: c.y,
        r: isPinned ? 5.5 : 3.8,
        fill: isPinned ? 'var(--accent)' : 'var(--card)',
        stroke: isPinned ? 'var(--accent)' : 'var(--series)',
        'stroke-width': isPinned ? 2.5 : 2,
      });
      g.appendChild(circle);

      g.addEventListener('mouseenter', (ev) => {
        showTip(
          ev,
          `${formatDateShort(c.pt.session.startedAt)} \u00b7 ${formatMetricVal(c.pt.val)} \u00b7 #${c.globalI + 1}`
        );
      });
      g.addEventListener('mouseleave', hideTip);
      g.addEventListener('click', (ev) => {
        ev.stopPropagation();
        trendState.pinnedIdx = trendState.pinnedIdx === c.globalI ? null : c.globalI;
        updatePinCard(allPts);
        scheduleDraw();
      });
      svg.appendChild(g);
    }

    updatePinCard(allPts);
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
    const total = currentPts.length - 1;
    if (total <= 1) return;
    const minSpan = Math.min(total, currentPts.length >= 5 ? 4 : 2);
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
    const total = currentPts.length - 1;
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
    trendState.zoomEnd = Math.max(1, currentPts.length - 1);
    trendState.isFullRange = true;
    scheduleDraw();
  };

  resetZoomBtn.addEventListener('click', resetZoom);
  pinClose.addEventListener('click', () => {
    trendState.pinnedIdx = null;
    pinCard.hidden = true;
    scheduleDraw();
  });

  // Continuous wheel / trackpad pinch zoom + horizontal pan
  svg.addEventListener(
    'wheel',
    (ev) => {
      if (disposed || currentPts.length <= 2) return;
      ev.preventDefault();
      const total = currentPts.length - 1;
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
    if (disposed || currentPts.length <= 2) return;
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
    if (disposed || activeGestureSource !== 'safari' || !gestureBaseSpan || currentPts.length <= 2) return;
    ev.preventDefault();
    lastGestureAt = performance.now();
    const total = currentPts.length - 1;
    const minSpan = Math.min(total, currentPts.length >= 5 ? 4 : 2);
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
    if (disposed || ev.button !== 0 || currentPts.length <= 2) return;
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
    const span = dragStartSpan[1] - dragStartSpan[0];
    const deltaIdx = -(dxPx / Math.max(1, rect.width - padL - padR)) * span;
    let ns = dragStartSpan[0] + deltaIdx;
    let ne = dragStartSpan[1] + deltaIdx;
    if (ns < 0) {
      ne -= ns;
      ns = 0;
    }
    if (ne > currentPts.length - 1) {
      ns -= ne - (currentPts.length - 1);
      ne = currentPts.length - 1;
    }
    trendState.zoomStart = Math.max(0, ns);
    trendState.zoomEnd = Math.min(currentPts.length - 1, ne);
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

  for (const [mKey, mLabel] of metrics) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `btn${trendState.activeMetric === mKey ? ' on' : ''}`;
    btn.textContent = mLabel;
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
    rec.wpmSum += sum.wpm;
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
    t('metric.wpm'),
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
