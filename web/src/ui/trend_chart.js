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
  const box = document.createElement('div');
  box.className = 'box';

  const trendState = state || {
    activeMetric: 'wpm',
    zoomStart: null,
    zoomEnd: null,
    pinnedIdx: null,
  };

  const headerRow = document.createElement('div');
  headerRow.className = 'row2';
  headerRow.style.justifyContent = 'space-between';
  headerRow.style.marginBottom = '10px';

  const metricBtns = document.createElement('div');
  metricBtns.className = 'btns';
  const metrics = [
    ['wpm', t('metric.wpm')],
    ['acc', t('metric.acc')],
    ['rhythm', t('metric.rhythm_iqr')],
    ['start', t('metric.word_initial')],
  ];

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

  headerRow.appendChild(metricBtns);
  headerRow.appendChild(basisBtns);
  box.appendChild(headerRow);

  const hint = document.createElement('p');
  hint.className = 'desc';
  hint.textContent = t('trend.zoom_hint');
  box.appendChild(hint);

  const chartHost = document.createElement('div');
  chartHost.className = 'chart';
  box.appendChild(chartHost);

  const pinNote = document.createElement('div');
  pinNote.className = 'sub';
  pinNote.style.marginTop = '6px';
  box.appendChild(pinNote);

  let dragging = false;
  let activePointerId = null;
  let dragStartX = 0;
  let dragStartSpan = [0, 0];
  let currentPts = [];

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
        val = sum.rhythmIqr > 0 ? sum.rhythmIqr : null;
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
    if (trendState.activeMetric === 'rhythm') return `${Math.round(v)} ms`;
    return `${v >= 0 ? '+' : ''}${Math.round(v)} ms`;
  };

  const W = 820;
  const H = 240;
  const padL = 52;
  const padR = 16;
  const padT = 16;
  const padB = 28;
  const innerW = W - padL - padR;
  const innerH = H - padT - padB;

  // Persistent SVG so drag / wheel zoom updates in-place without breaking pointer capture
  const svg = svgEl('svg', { viewBox: `0 0 ${W} ${H}`, role: 'img' });
  const emptyMsg = document.createElement('div');
  emptyMsg.className = 'sub';
  emptyMsg.textContent = t('detail.no_data');
  emptyMsg.hidden = true;
  chartHost.appendChild(emptyMsg);
  chartHost.appendChild(svg);

  const updatePinNote = (allPts) => {
    if (trendState.pinnedIdx == null) {
      pinNote.textContent = '';
      return;
    }
    const found = allPts[trendState.pinnedIdx];
    if (!found) {
      pinNote.textContent = '';
      return;
    }
    pinNote.textContent = `#${trendState.pinnedIdx + 1} · ${formatDateShort(found.session.startedAt)} · ${formatMetricVal(found.val)} · ${found.summary.wpm.toFixed(1)} WPM · ${(found.summary.acc * 100).toFixed(1)}%`;
  };

  const drawChart = () => {
    const allPts = extractSeries();
    currentPts = allPts;
    svg.replaceChildren();

    if (!allPts.length) {
      svg.style.display = 'none';
      emptyMsg.hidden = false;
      pinNote.textContent = '';
      return;
    }
    svg.style.display = 'block';
    emptyMsg.hidden = true;

    const total = Math.max(1, allPts.length - 1);
    if (trendState.zoomStart == null || trendState.zoomEnd == null || trendState.zoomEnd > total) {
      trendState.zoomStart = 0;
      trendState.zoomEnd = total;
    }
    trendState.zoomStart = Math.max(0, Math.min(trendState.zoomStart, total));
    trendState.zoomEnd = Math.max(trendState.zoomStart, Math.min(trendState.zoomEnd, total));
    if (trendState.zoomEnd - trendState.zoomStart < 1 && allPts.length > 1) {
      trendState.zoomStart = 0;
      trendState.zoomEnd = total;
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
        trendState.activeMetric === 'acc'
          ? `${val.toFixed(0)}%`
          : trendState.activeMetric === 'start'
            ? `${val >= 0 ? '+' : ''}${Math.round(val)}`
            : String(Math.round(val));
      svg.appendChild(lbl);
    }

    // Spline path
    const coords = [];
    for (let i = 0; i < allPts.length; i++) {
      if (i < Math.floor(trendState.zoomStart) || i > Math.ceil(trendState.zoomEnd)) continue;
      coords.push({ x: xOf(i), y: yOf(allPts[i].val), pt: allPts[i], globalI: i });
    }

    // X-axis date / session tick labels
    if (coords.length) {
      const tickCount = Math.min(6, coords.length);
      const tickIndices = new Set();
      if (tickCount === 1) {
        tickIndices.add(0);
      } else {
        for (let k = 0; k < tickCount; k++) {
          tickIndices.add(Math.round((k * (coords.length - 1)) / (tickCount - 1)));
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
        const c = coords[sortedTicks[ti]];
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

    const pathD = buildMonotoneSplinePath(coords);
    if (pathD) {
      svg.appendChild(
        svgEl('path', {
          d: pathD,
          fill: 'none',
          stroke: 'var(--series)',
          'stroke-width': 2.2,
          'stroke-linecap': 'round',
        })
      );
    }

    // Points
    for (const c of coords) {
      const isPinned = trendState.pinnedIdx === c.globalI;
      const g = svgEl('g', { class: 'pt' });
      const circle = svgEl('circle', {
        cx: c.x,
        cy: c.y,
        r: isPinned ? 5.5 : 3.8,
        fill: isPinned ? 'var(--accent)' : 'var(--card)',
        stroke: 'var(--series)',
        'stroke-width': isPinned ? 2.5 : 2,
      });
      g.appendChild(circle);

      g.addEventListener('mouseenter', (ev) => {
        showTip(
          ev,
          `${formatDateShort(c.pt.session.startedAt)} · ${formatMetricVal(c.pt.val)} · #${c.globalI + 1}`
        );
      });
      g.addEventListener('mouseleave', hideTip);
      g.addEventListener('click', (ev) => {
        ev.stopPropagation();
        trendState.pinnedIdx = trendState.pinnedIdx === c.globalI ? null : c.globalI;
        updatePinNote(allPts);
        drawChart();
      });
      svg.appendChild(g);
    }

    updatePinNote(allPts);
  };

  // Attach interaction listeners once on the persistent SVG
  svg.addEventListener(
    'wheel',
    (ev) => {
      if (currentPts.length <= 2) return;
      ev.preventDefault();
      const span = trendState.zoomEnd - trendState.zoomStart;
      const factor = ev.deltaY > 0 ? 1.2 : 0.82;
      const nextSpan = Math.max(2, Math.min(currentPts.length - 1, span * factor));
      const center = (trendState.zoomStart + trendState.zoomEnd) / 2;
      trendState.zoomStart = Math.max(0, center - nextSpan / 2);
      trendState.zoomEnd = Math.min(currentPts.length - 1, trendState.zoomStart + nextSpan);
      drawChart();
    },
    { passive: false }
  );

  svg.addEventListener('pointerdown', (ev) => {
    if (ev.button !== 0 || currentPts.length <= 2) return;
    dragging = true;
    activePointerId = ev.pointerId;
    dragStartX = ev.clientX;
    dragStartSpan = [trendState.zoomStart, trendState.zoomEnd];
    if (svg.setPointerCapture) {
      try {
        svg.setPointerCapture(ev.pointerId);
      } catch (_) {
        // ignore
      }
    }
  });

  svg.addEventListener('pointermove', (ev) => {
    if (!dragging || (activePointerId !== null && ev.pointerId !== activePointerId)) return;
    const rect = svg.getBoundingClientRect();
    const dxPx = ev.clientX - dragStartX;
    const span = dragStartSpan[1] - dragStartSpan[0];
    const deltaIdx = -(dxPx / Math.max(1, rect.width)) * span;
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
    drawChart();
  });

  const endDrag = (ev) => {
    if (!dragging) return;
    if (ev && activePointerId !== null && svg.hasPointerCapture && svg.hasPointerCapture(activePointerId)) {
      try {
        svg.releasePointerCapture(activePointerId);
      } catch (_) {
        // ignore
      }
    }
    dragging = false;
    activePointerId = null;
  };
  svg.addEventListener('pointerup', endDrag);
  svg.addEventListener('pointercancel', endDrag);
  svg.addEventListener('lostpointercapture', endDrag);

  svg.addEventListener('dblclick', () => {
    trendState.zoomStart = 0;
    trendState.zoomEnd = Math.max(1, currentPts.length - 1);
    trendState.pinnedIdx = null;
    pinNote.textContent = '';
    drawChart();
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
      drawChart();
    });
    metricBtns.appendChild(btn);
  }

  drawChart();
  container.appendChild(box);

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
    t('trend.date'),
    t('trend.count'),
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
  const days = Array.from(byDay.values()).reverse();
  for (const d of days) {
    const tr = document.createElement('tr');
    const dayAcc = d.keysSum > 0 ? (d.okSum / d.keysSum) * 100 : 100;
    const cells = [
      d.day,
      String(d.count),
      (d.wpmSum / d.count).toFixed(1),
      `${dayAcc.toFixed(1)}%`,
      (d.hesSum / d.count).toFixed(1),
    ];
    for (const c of cells) {
      const td = document.createElement('td');
      td.textContent = c;
      tr.appendChild(td);
    }
    tbody.appendChild(tr);
  }
  tbl.appendChild(tbody);
  wrap.appendChild(tbl);
  dailyBox.appendChild(wrap);
  container.appendChild(dailyBox);
}
