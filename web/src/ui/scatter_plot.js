import { t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';
const HOLD_DEADZONE_MS = 160;
const HOLD_TRIGGER_MS = 450;
const DRAG_CANCEL_PX = 10;
const DOT_RADIUS = 12;
const DOT_RADIUS_HOVER = 14;

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
}

/**
 * Neutral grey -> warm coral-red heat ramp based on normalized frequency-weighted impact.
 */
function impactHeatFill(ratio) {
  const p = Math.max(0, Math.min(1, Number.isFinite(ratio) ? ratio : 0));
  const r = Math.round(168 + (230 - 168) * p);
  const g = Math.round(168 + (107 - 168) * p);
  const b = Math.round(174 + (82 - 174) * p);
  return `rgb(${r}, ${g}, ${b})`;
}

export function renderScatterSection(
  container,
  {
    title = '',
    items, // [{ key, x (exLatSigned ms), y (errRatePct), impact, n }]
    manualList = [],
    activeFocusList = [],
    headerExtraEl = null,
    onTogglePin,
    onClearPins,
    onOpenDetail,
    showTip,
    hideTip,
  }
) {
  const box = document.createElement('div');
  box.className = 'box';

  // Header row: title + compact pinned chips (only when non-empty) + optional right-side control
  const head = document.createElement('div');
  head.className = 'box-head';

  const headLeft = document.createElement('div');
  headLeft.className = 'row2';
  if (title) {
    const h3 = document.createElement('h3');
    h3.textContent = title;
    headLeft.appendChild(h3);
  }
  if (manualList.length > 0) {
    const pinnedInline = document.createElement('div');
    pinnedInline.className = 'scatter-pinned-inline';
    const lbl = document.createElement('span');
    lbl.className = 'sub';
    lbl.textContent = t('scatter.pinned', { n: manualList.length });
    pinnedInline.appendChild(lbl);
    for (const key of manualList) {
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'focus-chip';
      chip.textContent = `${key} ×`;
      chip.addEventListener('click', () => onTogglePin(key));
      pinnedInline.appendChild(chip);
    }
    const clearBtn = document.createElement('button');
    clearBtn.type = 'button';
    clearBtn.className = 'btn btn-sm';
    clearBtn.textContent = t('scatter.clear');
    clearBtn.addEventListener('click', onClearPins);
    pinnedInline.appendChild(clearBtn);
    headLeft.appendChild(pinnedInline);
  }
  head.appendChild(headLeft);

  if (headerExtraEl) {
    head.appendChild(headerExtraEl);
  }
  box.appendChild(head);

  // Single-line legend: position vs frequency-weighted impact + active/manual states
  const legend = document.createElement('div');
  legend.className = 'scatter-legend';
  const legendItems = [
    ['', t('scatter.legend_pos')],
    ['heat', t('scatter.legend_heat')],
    ['active', t('scatter.legend_active')],
    ['manual', t('scatter.legend_manual')],
  ];
  for (const [swatchCls, text] of legendItems) {
    const sp = document.createElement('span');
    sp.className = 'scatter-legend-item';
    if (swatchCls) {
      const sw = document.createElement('i');
      sw.className = `scatter-swatch ${swatchCls}`;
      sp.appendChild(sw);
    }
    const txt = document.createElement('span');
    txt.textContent = text;
    sp.appendChild(txt);
    legend.appendChild(sp);
  }
  const hintSpan = document.createElement('span');
  hintSpan.textContent = `· ${t('scatter.hint')}`;
  legend.appendChild(hintSpan);
  box.appendChild(legend);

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

  const minX = Math.min(-20, q(xs, 0.05) * 1.1);
  const maxX = Math.max(40, q(xs, 0.95) * 1.15);
  const minY = 0;
  const qY95 = q(ys, 0.95);
  const maxY = qY95 > 0 ? Math.max(6, qY95 * 1.15) : 6;
  const midY = (minY + maxY) / 2;

  const manualSet = new Set(manualList);
  const activeSet = new Set(activeFocusList);
  const maxImp = Math.max(1, ...cleanItems.map((d) => d.impact));

  const chartHost = document.createElement('div');
  chartHost.className = 'chart';
  box.appendChild(chartHost);
  container.appendChild(box);

  let lastRenderedW = 0;

  const drawAtWidth = (rawW) => {
    const W = Math.max(360, Math.round(rawW || 760));
    if (Math.abs(W - lastRenderedW) < 4) return;
    lastRenderedW = W;

    const H = Math.max(260, Math.min(320, Math.round(W * 0.35)));
    const padL = 50;
    const padR = 24;
    const padT = 26;
    const padB = 34;
    const innerW = W - padL - padR;
    const innerH = H - padT - padB;
    const dotPadX = 16;
    const dotPadY = 18;
    const plotW = Math.max(40, innerW - dotPadX * 2);
    const plotH = Math.max(40, innerH - dotPadY * 2);

    const finiteOr = (v, fallback) => (Number.isFinite(v) ? v : fallback);
    const clampX = (v) => Math.max(minX, Math.min(maxX, finiteOr(v, 0)));
    const clampY = (v) => Math.max(minY, Math.min(maxY, finiteOr(v, 0)));
    const xOf = (v) =>
      finiteOr(padL + dotPadX + ((clampX(v) - minX) / Math.max(1e-6, maxX - minX)) * plotW, padL + dotPadX);
    const yOf = (v) =>
      finiteOr(padT + dotPadY + plotH - ((clampY(v) - minY) / Math.max(1e-6, maxY - minY)) * plotH, padT + dotPadY + plotH);

    const svg = svgEl('svg', { width: W, height: H, viewBox: `0 0 ${W} ${H}` });

    // Horizontal grid
    for (let i = 0; i <= 4; i++) {
      const v = maxY - ((maxY - minY) * i) / 4;
      const y = yOf(v);
      svg.appendChild(
        svgEl('line', { x1: padL, x2: W - padR, y1: y, y2: y, stroke: 'var(--grid)' })
      );
      const lbl = svgEl('text', {
        class: 'axis-text',
        x: padL - 6,
        y: y + 4,
        'text-anchor': 'end',
      });
      lbl.textContent = `${v.toFixed(0)}%`;
      svg.appendChild(lbl);
    }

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

    // Mid-Y subtle quadrant divider
    const my = yOf(midY);
    svg.appendChild(
      svgEl('line', {
        x1: padL,
        x2: W - padR,
        y1: my,
        y2: my,
        stroke: 'var(--axis)',
        'stroke-dasharray': '2 4',
        opacity: '0.55',
      })
    );

    // 4-quadrant symmetric corner labels (skip if a dot sits directly on top of a corner label)
    const dotCoords = cleanItems.map((d) => ({ x: xOf(d.x), y: yOf(d.y) }));
    const quadCorners = [
      [padL + 6, padT + 11, 'start', t('scatter.q_fast_err')],
      [W - padR - 6, padT + 11, 'end', t('scatter.q_slow_err')],
      [padL + 6, H - padB - 4, 'start', t('scatter.q_fast_ok')],
      [W - padR - 6, H - padB - 4, 'end', t('scatter.q_slow_ok')],
    ];
    for (const [qx, qy, anchor, qText] of quadCorners) {
      const estW = Math.min(130, qText.length * 7.2);
      const rx1 = anchor === 'start' ? qx : qx - estW;
      const rx2 = anchor === 'start' ? qx + estW : qx;
      const ry1 = qy - 11;
      const ry2 = qy + 3;
      const blocked = dotCoords.some(
        (pt) => pt.x + DOT_RADIUS + 2 > rx1 && pt.x - DOT_RADIUS - 2 < rx2 && pt.y + DOT_RADIUS + 2 > ry1 && pt.y - DOT_RADIUS - 2 < ry2
      );
      if (blocked) continue;
      const ql = svgEl('text', {
        class: 'quad-label',
        x: qx,
        y: qy,
        'text-anchor': anchor,
      });
      ql.textContent = qText;
      svg.appendChild(ql);
    }

    // X axis labels
    for (let i = 0; i <= 4; i++) {
      const v = minX + ((maxX - minX) * i) / 4;
      const x = xOf(v);
      const lbl = svgEl('text', {
        class: 'axis-text',
        x,
        y: H - 8,
        'text-anchor': 'middle',
      });
      lbl.textContent = `${v >= 0 ? '+' : ''}${Math.round(v)}ms`;
      svg.appendChild(lbl);
    }

    // Draw lower-impact dots first so high-impact & active/pinned dots sit on top
    const ordered = [...cleanItems].sort((a, b) => {
      const pa = (manualSet.has(a.key) ? 2 : 0) + (activeSet.has(a.key) ? 1 : 0);
      const pb = (manualSet.has(b.key) ? 2 : 0) + (activeSet.has(b.key) ? 1 : 0);
      if (pa !== pb) return pa - pb;
      return a.impact - b.impact;
    });

    for (const item of ordered) {
      const cx = xOf(item.x);
      const cy = yOf(item.y);
      const isOutlier = item.x < minX || item.x > maxX || item.y > maxY;
      const isPinned = manualSet.has(item.key);
      const isActive = activeSet.has(item.key);
      const impRatio = item.impact / maxImp;
      const r = DOT_RADIUS;

      const fill = isActive ? 'var(--accent)' : impactHeatFill(impRatio);
      const stroke = isPinned ? 'var(--text)' : isActive ? 'var(--accent)' : 'rgba(0,0,0,0.14)';
      const strokeWidth = isPinned ? 2 : 1;
      const ink = isActive ? 'var(--accent-ink)' : '#1d1d1f';

      const g = svgEl('g', {
        class: 'pt scatter-dot',
        tabindex: '0',
        role: 'button',
        'aria-label': `${item.key}: ${item.x >= 0 ? '+' : ''}${Math.round(item.x)}ms, ${item.y.toFixed(1)}%`,
      });

      // Keyboard-only focus-visible neutral-grey dashed ring
      const focusRing = svgEl('circle', {
        class: 'focus-ring',
        cx,
        cy,
        r: r + 5,
        fill: 'none',
        stroke: 'var(--muted)',
        'stroke-width': 1.5,
        'stroke-dasharray': '3 2',
      });
      g.appendChild(focusRing);

      let shapeEl;
      if (isOutlier) {
        const diamondPts = (rad) =>
          `${cx},${cy - rad} ${cx + rad},${cy} ${cx},${cy + rad} ${cx - rad},${cy}`;
        shapeEl = svgEl('polygon', {
          points: diamondPts(r),
          fill,
          stroke,
          'stroke-width': strokeWidth,
        });
        g.addEventListener('mouseenter', () => shapeEl.setAttribute('points', diamondPts(DOT_RADIUS_HOVER)));
        g.addEventListener('mouseleave', () => shapeEl.setAttribute('points', diamondPts(r)));
      } else {
        shapeEl = svgEl('circle', {
          cx,
          cy,
          r,
          fill,
          stroke,
          'stroke-width': strokeWidth,
        });
        g.addEventListener('mouseenter', () => shapeEl.setAttribute('r', String(DOT_RADIUS_HOVER)));
        g.addEventListener('mouseleave', () => shapeEl.setAttribute('r', String(r)));
      }
      g.appendChild(shapeEl);

      // Radial hold progress ring (160ms deadzone -> 450ms trigger)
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
        opacity: '0',
      });
      g.appendChild(ring);

      const txt = svgEl('text', {
        class: 'dot-label',
        x: cx,
        y: cy + 3.8,
        'text-anchor': 'middle',
        fill: ink,
        'font-family': 'SF Mono, ui-monospace, monospace',
      });
      txt.textContent = item.key;
      g.appendChild(txt);

      // Pointer gesture state: 160ms deadzone -> 450ms hold, 10px drag cancel, pointerId match
      let activePointerId = null;
      let startX = 0;
      let startY = 0;
      let holdTimer = null;
      let rafId = null;
      let held = false;
      let dragged = false;
      let lastDetailOpenedAt = 0;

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
        ring.setAttribute('opacity', '0');
      };

      const releasePointer = (pid) => {
        if (pid != null && g.hasPointerCapture && g.hasPointerCapture(pid)) {
          try {
            g.releasePointerCapture(pid);
          } catch (_) {
            // ignore
          }
        }
        activePointerId = null;
      };

      g.addEventListener('pointerdown', (ev) => {
        if (ev.button !== 0) return;
        activePointerId = ev.pointerId;
        startX = ev.clientX;
        startY = ev.clientY;
        held = false;
        dragged = false;
        if (g.setPointerCapture) {
          try {
            g.setPointerCapture(ev.pointerId);
          } catch (_) {
            // ignore
          }
        }
        const t0 = performance.now();
        const step = () => {
          const elapsed = performance.now() - t0;
          if (elapsed >= HOLD_DEADZONE_MS) {
            const p = Math.min(
              1,
              (elapsed - HOLD_DEADZONE_MS) / (HOLD_TRIGGER_MS - HOLD_DEADZONE_MS)
            );
            ring.setAttribute('opacity', '1');
            ring.setAttribute('stroke-dashoffset', (circ * (1 - p)).toFixed(1));
          }
          if (elapsed < HOLD_TRIGGER_MS && activePointerId !== null) {
            rafId = requestAnimationFrame(step);
          }
        };
        rafId = requestAnimationFrame(step);
        holdTimer = setTimeout(() => {
          held = true;
          lastDetailOpenedAt = performance.now();
          cancelHold();
          releasePointer(activePointerId);
          hideTip();
          onOpenDetail(item.key);
        }, HOLD_TRIGGER_MS);
      });

      g.addEventListener('pointermove', (ev) => {
        if (activePointerId === null || ev.pointerId !== activePointerId) return;
        const dist = Math.hypot(ev.clientX - startX, ev.clientY - startY);
        if (dist > DRAG_CANCEL_PX) {
          dragged = true;
          cancelHold();
        }
      });

      g.addEventListener('pointerup', (ev) => {
        if (ev.button !== 0) return;
        if (activePointerId === null || ev.pointerId !== activePointerId) return;
        const wasHeld = held;
        const wasDragged = dragged;
        cancelHold();
        releasePointer(ev.pointerId);
        if (!wasHeld && !wasDragged) {
          onTogglePin(item.key);
        }
      });

      g.addEventListener('pointercancel', (ev) => {
        if (activePointerId !== null && ev.pointerId !== activePointerId) return;
        cancelHold();
        releasePointer(ev.pointerId);
      });

      g.addEventListener('lostpointercapture', () => {
        cancelHold();
        activePointerId = null;
      });

      g.addEventListener('pointerleave', () => {
        hideTip();
      });

      g.addEventListener('contextmenu', (ev) => {
        ev.preventDefault();
        cancelHold();
        releasePointer(activePointerId);
        hideTip();
        if (performance.now() - lastDetailOpenedAt < 400) return;
        lastDetailOpenedAt = performance.now();
        onOpenDetail(item.key);
      });

      g.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter' || ev.key === ' ') {
          ev.preventDefault();
          if (ev.shiftKey) {
            onOpenDetail(item.key);
          } else {
            onTogglePin(item.key);
          }
        }
      });

      g.addEventListener('mouseenter', (ev) => {
        showTip(
          ev,
          `${item.key} · ${item.x >= 0 ? '+' : ''}${Math.round(item.x)} ms · ${item.y.toFixed(1)}% · ${(item.impact / 1000).toFixed(2)} ${t('metric.saved_per_1k')}`
        );
      });

      svg.appendChild(g);
    }

    chartHost.replaceChildren(svg);
  };

  // Render immediately using container width or fallback, then observe resizes
  drawAtWidth(chartHost.clientWidth || box.clientWidth || 760);

  if (typeof ResizeObserver !== 'undefined') {
    const ro = new ResizeObserver((entries) => {
      for (const entry of entries) {
        if (entry.contentRect && entry.contentRect.width > 0) {
          drawAtWidth(entry.contentRect.width);
        }
      }
    });
    ro.observe(chartHost);
    // Clean up observer if host is detached
    chartHost._resizeObserver = ro;
  }
}
