import { t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';
const HOLD_MS = 380;

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
}

export function renderScatterSection(
  container,
  {
    items, // [{ key, x (excessLatMs), y (errRatePct), impact, n }]
    manualList,
    onTogglePin,
    onClearPins,
    onOpenDetail,
    showTip,
    hideTip,
  }
) {
  // Top selection bar (selBar)
  const selBar = document.createElement('div');
  selBar.className = 'selbar';
  const label = document.createElement('span');
  label.textContent = t('scatter.pinned', { n: manualList.length });
  selBar.appendChild(label);

  for (const key of manualList) {
    const chip = document.createElement('button');
    chip.type = 'button';
    chip.className = 'focus-chip';
    chip.textContent = `${key} ×`;
    chip.addEventListener('click', () => onTogglePin(key));
    selBar.appendChild(chip);
  }

  if (manualList.length) {
    const clearBtn = document.createElement('button');
    clearBtn.type = 'button';
    clearBtn.className = 'btn btn-sm';
    clearBtn.textContent = t('scatter.clear');
    clearBtn.addEventListener('click', onClearPins);
    selBar.appendChild(clearBtn);
  }
  container.appendChild(selBar);

  const box = document.createElement('div');
  box.className = 'box';
  const desc = document.createElement('p');
  desc.className = 'desc';
  desc.textContent = t('scatter.hint');
  box.appendChild(desc);

  if (!items.length) {
    const empty = document.createElement('div');
    empty.className = 'sub';
    empty.textContent = t('detail.no_data');
    box.appendChild(empty);
    container.appendChild(box);
    return;
  }

  const cleanItems = items.map((d) => ({
    ...d,
    x: Number.isFinite(d.x) ? d.x : 0,
    y: Number.isFinite(d.y) ? d.y : 0,
    impact: Number.isFinite(d.impact) ? Math.max(0, d.impact) : 0,
  }));

  // Compute robust axis bounds (p95 outlier boundary pinning)
  const xs = cleanItems.map((d) => d.x).sort((a, b) => a - b);
  const ys = cleanItems.map((d) => d.y).sort((a, b) => a - b);
  const q = (arr, p) => {
    if (!arr.length) return 0;
    const v = arr[Math.min(arr.length - 1, Math.floor(arr.length * p))];
    return Number.isFinite(v) ? v : 0;
  };

  const minX = Math.min(-20, q(xs, 0.05));
  const maxX = Math.max(40, q(xs, 0.95) * 1.15);
  const minY = 0;
  const qY95 = q(ys, 0.95);
  const maxY = qY95 > 0 ? Math.max(6, qY95 * 1.15) : 6;

  const W = 820;
  const H = 260;
  const padL = 46;
  const padR = 24;
  const padT = 18;
  const padB = 30;
  const innerW = W - padL - padR;
  const innerH = H - padT - padB;

  const finiteOr = (v, fallback) => (Number.isFinite(v) ? v : fallback);
  const clampX = (v) => Math.max(minX, Math.min(maxX, finiteOr(v, 0)));
  const clampY = (v) => Math.max(minY, Math.min(maxY, finiteOr(v, 0)));
  const xOf = (v) => finiteOr(padL + ((clampX(v) - minX) / Math.max(1e-6, maxX - minX)) * innerW, padL);
  const yOf = (v) => finiteOr(padT + innerH - ((clampY(v) - minY) / Math.max(1e-6, maxY - minY)) * innerH, padT + innerH);

  const chartHost = document.createElement('div');
  chartHost.className = 'chart';
  const svg = svgEl('svg', { viewBox: `0 0 ${W} ${H}` });

  // Zero-excess vertical reference line
  if (minX < 0 && maxX > 0) {
    const zx = xOf(0);
    svg.appendChild(
      svgEl('line', {
        x1: zx,
        x2: zx,
        y1: padT,
        y2: H - padB,
        stroke: 'var(--axis)',
        'stroke-dasharray': '4 3',
      })
    );
  }

  // Horizontal grid
  for (let i = 0; i <= 4; i++) {
    const y = padT + (innerH * i) / 4;
    const v = maxY - ((maxY - minY) * i) / 4;
    svg.appendChild(
      svgEl('line', { x1: padL, x2: W - padR, y1: y, y2: y, stroke: 'var(--grid)' })
    );
    const lbl = svgEl('text', { x: padL - 6, y: y + 4, 'text-anchor': 'end' });
    lbl.textContent = `${v.toFixed(0)}%`;
    svg.appendChild(lbl);
  }

  // X axis labels
  for (let i = 0; i <= 4; i++) {
    const x = padL + (innerW * i) / 4;
    const v = minX + ((maxX - minX) * i) / 4;
    const lbl = svgEl('text', { x, y: H - 8, 'text-anchor': 'middle' });
    lbl.textContent = `${v >= 0 ? '+' : ''}${Math.round(v)}ms`;
    svg.appendChild(lbl);
  }

  const manualSet = new Set(manualList);
  const maxImp = Math.max(1, ...cleanItems.map((d) => d.impact));

  for (const item of cleanItems) {
    const cx = xOf(item.x);
    const cy = yOf(item.y);
    const isOutlier = item.x < minX || item.x > maxX || item.y > maxY;
    const isPinned = manualSet.has(item.key);
    const r = finiteOr(6 + Math.min(8, (item.impact / maxImp) * 8), 6);

    const g = svgEl('g', { class: 'pt', tabindex: '0', role: 'button' });

    if (isOutlier) {
      // Boundary-pinned diamond marker for outliers
      const pts = `${cx},${cy - r} ${cx + r},${cy} ${cx},${cy + r} ${cx - r},${cy}`;
      g.appendChild(
        svgEl('polygon', {
          points: pts,
          fill: isPinned ? 'var(--accent)' : 'var(--focus-soft)',
          stroke: 'var(--accent)',
          'stroke-width': 2,
        })
      );
    } else {
      g.appendChild(
        svgEl('circle', {
          cx,
          cy,
          r,
          fill: isPinned ? 'var(--accent)' : 'var(--focus-soft)',
          stroke: isPinned ? 'var(--text)' : 'var(--series)',
          'stroke-width': isPinned ? 2 : 1.5,
        })
      );
    }

    // Radial hold progress ring (380ms)
    const ringR = r + 4;
    const circ = 2 * Math.PI * ringR;
    const ring = svgEl('circle', {
      cx,
      cy,
      r: ringR,
      fill: 'none',
      stroke: 'var(--accent)',
      'stroke-width': 2.5,
      'stroke-dasharray': circ.toFixed(1),
      'stroke-dashoffset': circ.toFixed(1),
      transform: `rotate(-90 ${cx} ${cy})`,
    });
    g.appendChild(ring);

    const txt = svgEl('text', {
      x: cx,
      y: cy + 3.5,
      'text-anchor': 'middle',
      fill: isPinned ? 'var(--accent-ink)' : 'var(--text)',
      'font-weight': '600',
      'font-family': 'SF Mono, ui-monospace, monospace',
    });
    txt.textContent = item.key;
    g.appendChild(txt);

    // Interactions: click -> toggle pin, 380ms long-press or right-click -> detail
    let holdTimer = null;
    let rafId = null;
    let held = false;

    const cancelHold = () => {
      if (holdTimer) {
        clearTimeout(holdTimer);
        holdTimer = null;
      }
      if (rafId) {
        cancelAnimationFrame(rafId);
        rafId = null;
      }
      ring.setAttribute('stroke-dashoffset', circ.toFixed(1));
    };

    g.addEventListener('pointerdown', (ev) => {
      if (ev.button !== 0) return;
      held = false;
      const t0 = performance.now();
      const step = () => {
        const p = Math.min(1, (performance.now() - t0) / HOLD_MS);
        ring.setAttribute('stroke-dashoffset', (circ * (1 - p)).toFixed(1));
        if (p < 1) rafId = requestAnimationFrame(step);
      };
      rafId = requestAnimationFrame(step);
      holdTimer = setTimeout(() => {
        held = true;
        cancelHold();
        hideTip();
        onOpenDetail(item.key);
      }, HOLD_MS);
    });

    g.addEventListener('pointerup', (ev) => {
      if (ev.button !== 0) return;
      const wasHeld = held;
      cancelHold();
      if (!wasHeld) onTogglePin(item.key);
    });
    g.addEventListener('pointerleave', () => {
      cancelHold();
      hideTip();
    });
    g.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      cancelHold();
      hideTip();
      onOpenDetail(item.key);
    });
    g.addEventListener('mouseenter', (ev) => {
      showTip(
        ev,
        `${item.key} · ${item.x >= 0 ? '+' : ''}${Math.round(item.x)} ms · ${item.y.toFixed(1)}% · ${(item.impact / 1000).toFixed(2)} ${t('metric.saved_per_1k')}`
      );
    });

    svg.appendChild(g);
  }

  chartHost.appendChild(svg);
  box.appendChild(chartHost);
  container.appendChild(box);
}
