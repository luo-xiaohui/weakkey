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

export function renderTrendView(container, { sessions, summaries, basis, onBasisChange, showTip, hideTip }) {
  const box = document.createElement('div');
  box.className = 'box';

  const headerRow = document.createElement('div');
  headerRow.className = 'row2';
  headerRow.style.justifyContent = 'space-between';
  headerRow.style.marginBottom = '10px';

  let activeMetric = 'wpm'; // 'wpm' | 'acc' | 'rhythm' | 'start'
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

  let zoomStart = 0;
  let zoomEnd = Math.max(1, sessions.length - 1);
  let pinnedIdx = null;
  let dragging = false;
  let dragStartX = 0;
  let dragStartSpan = [0, 0];

  const extractSeries = () => {
    const pts = [];
    for (let i = 0; i < sessions.length; i++) {
      const s = sessions[i];
      const sum = summaries.get(s.id);
      if (!sum) continue;
      let val = null;
      if (activeMetric === 'wpm') {
        val = basis === 'probe' && sum.probeWpm != null ? sum.probeWpm : sum.wpm;
      } else if (activeMetric === 'acc') {
        const a = basis === 'probe' && sum.probeAcc != null ? sum.probeAcc : sum.acc;
        val = a * 100;
      } else if (activeMetric === 'rhythm') {
        val = sum.rhythmIqr > 0 ? sum.rhythmIqr : null;
      } else if (activeMetric === 'start') {
        val = sum.startLat != null ? sum.startLat : null;
      }
      if (val != null && Number.isFinite(val)) {
        pts.push({ idx: i, val, session: s, summary: sum });
      }
    }
    return pts;
  };

  const formatMetricVal = (v) => {
    if (activeMetric === 'wpm') return `${v.toFixed(1)} WPM`;
    if (activeMetric === 'acc') return `${v.toFixed(1)}%`;
    if (activeMetric === 'rhythm') return v.toFixed(2);
    return `${Math.round(v)} ms`;
  };

  const drawChart = () => {
    const allPts = extractSeries();
    chartHost.replaceChildren();
    if (!allPts.length) {
      const empty = document.createElement('div');
      empty.className = 'sub';
      empty.textContent = t('detail.no_data');
      chartHost.appendChild(empty);
      return;
    }

    const total = Math.max(1, allPts.length - 1);
    zoomStart = Math.max(0, Math.min(zoomStart, total));
    zoomEnd = Math.max(zoomStart, Math.min(zoomEnd, total));
    if (zoomEnd - zoomStart < 1 && allPts.length > 1) {
      zoomStart = 0;
      zoomEnd = total;
    }

    const visible = allPts.filter((_, i) => i >= Math.floor(zoomStart) && i <= Math.ceil(zoomEnd));
    const W = 820;
    const H = 240;
    const padL = 48;
    const padR = 16;
    const padT = 16;
    const padB = 28;
    const innerW = W - padL - padR;
    const innerH = H - padT - padB;

    let minY = Infinity;
    let maxY = -Infinity;
    for (const p of visible) {
      if (p.val < minY) minY = p.val;
      if (p.val > maxY) maxY = p.val;
    }
    if (minY === maxY) {
      minY = Math.max(0, minY - 5);
      maxY = maxY + 5;
    } else {
      const margin = (maxY - minY) * 0.12;
      minY = Math.max(0, minY - margin);
      maxY = maxY + margin;
    }

    const xOf = (i) => {
      const span = Math.max(1, zoomEnd - zoomStart);
      return padL + ((i - zoomStart) / span) * innerW;
    };
    const yOf = (v) => padT + innerH - ((v - minY) / Math.max(1e-6, maxY - minY)) * innerH;

    const svg = svgEl('svg', { viewBox: `0 0 ${W} ${H}`, role: 'img' });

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
      const lbl = svgEl('text', { x: padL - 6, y: y + 4, 'text-anchor': 'end' });
      lbl.textContent =
        activeMetric === 'acc'
          ? `${val.toFixed(0)}%`
          : activeMetric === 'rhythm'
            ? val.toFixed(2)
            : String(Math.round(val));
      svg.appendChild(lbl);
    }

    // Spline path
    const coords = [];
    for (let i = 0; i < allPts.length; i++) {
      if (i < Math.floor(zoomStart) || i > Math.ceil(zoomEnd)) continue;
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
        const tickLine = svgEl('line', {
          x1: c.x,
          x2: c.x,
          y1: H - padB,
          y2: H - padB + 4,
          stroke: 'var(--axis)',
          'stroke-width': 1,
        });
        svg.appendChild(tickLine);
        const tickLbl = svgEl('text', { x: c.x, y: H - 6, 'text-anchor': anchor });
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
      const isPinned = pinnedIdx === c.globalI;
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
        pinnedIdx = pinnedIdx === c.globalI ? null : c.globalI;
        pinNote.textContent =
          pinnedIdx !== null
            ? `#${c.globalI + 1} · ${formatDateShort(c.pt.session.startedAt)} · ${formatMetricVal(c.pt.val)} · ${c.pt.summary.wpm.toFixed(1)} WPM · ${(c.pt.summary.acc * 100).toFixed(1)}%`
            : '';
        drawChart();
      });
      svg.appendChild(g);
    }

    // Wheel zoom & drag pan & double-click reset
    svg.addEventListener(
      'wheel',
      (ev) => {
        if (allPts.length <= 2) return;
        ev.preventDefault();
        const span = zoomEnd - zoomStart;
        const factor = ev.deltaY > 0 ? 1.2 : 0.82;
        const nextSpan = Math.max(2, Math.min(allPts.length - 1, span * factor));
        const center = (zoomStart + zoomEnd) / 2;
        zoomStart = Math.max(0, center - nextSpan / 2);
        zoomEnd = Math.min(allPts.length - 1, zoomStart + nextSpan);
        drawChart();
      },
      { passive: false }
    );

    svg.addEventListener('pointerdown', (ev) => {
      if (ev.button !== 0 || allPts.length <= 2) return;
      dragging = true;
      dragStartX = ev.clientX;
      dragStartSpan = [zoomStart, zoomEnd];
    });
    svg.addEventListener('pointermove', (ev) => {
      if (!dragging) return;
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
      if (ne > allPts.length - 1) {
        ns -= ne - (allPts.length - 1);
        ne = allPts.length - 1;
      }
      zoomStart = Math.max(0, ns);
      zoomEnd = Math.min(allPts.length - 1, ne);
      drawChart();
    });
    svg.addEventListener('pointerup', () => {
      dragging = false;
    });
    svg.addEventListener('dblclick', () => {
      zoomStart = 0;
      zoomEnd = Math.max(1, allPts.length - 1);
      pinnedIdx = null;
      pinNote.textContent = '';
      drawChart();
    });

    chartHost.appendChild(svg);
  };

  for (const [mKey, mLabel] of metrics) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `btn${activeMetric === mKey ? ' on' : ''}`;
    btn.textContent = mLabel;
    btn.addEventListener('click', () => {
      activeMetric = mKey;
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
      rec = { day, count: 0, wpmSum: 0, accSum: 0, hesSum: 0 };
      byDay.set(day, rec);
    }
    rec.count++;
    rec.wpmSum += sum.wpm;
    rec.accSum += sum.acc;
    rec.hesSum += sum.hesitations;
  }

  const wrap = document.createElement('div');
  wrap.className = 'tblwrap';
  const tbl = document.createElement('table');
  tbl.className = 'tbl';
  const thead = document.createElement('thead');
  const htr = document.createElement('tr');
  for (const col of [t('trend.date'), t('trend.count'), t('metric.wpm'), t('metric.acc'), t('metric.hesitations')]) {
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
    const cells = [
      d.day,
      String(d.count),
      (d.wpmSum / d.count).toFixed(1),
      `${((d.accSum / d.count) * 100).toFixed(1)}%`,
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
