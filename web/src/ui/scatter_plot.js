import { t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';
const HOLD_DEADZONE_MS = 160;
const HOLD_TRIGGER_MS = 450;
const DRAG_CANCEL_PX = 10;
const DOT_RADIUS = 12;
const DOT_RADIUS_HOVER = 14;
const MAX_HEAT_MIX = 0.36;

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
}

function parseCssColor(str, fallback) {
  if (!str) return fallback;
  const s = str.trim();
  if (s.startsWith('#')) {
    const hex = s.slice(1);
    if (hex.length === 3) {
      return [
        parseInt(hex[0] + hex[0], 16),
        parseInt(hex[1] + hex[1], 16),
        parseInt(hex[2] + hex[2], 16),
      ];
    }
    if (hex.length >= 6) {
      return [
        parseInt(hex.slice(0, 2), 16),
        parseInt(hex.slice(2, 4), 16),
        parseInt(hex.slice(4, 6), 16),
      ];
    }
  }
  const m = s.match(/rgba?\(\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)/i);
  if (m) {
    return [Number(m[1]), Number(m[2]), Number(m[3])];
  }
  return fallback;
}

function readThemeRampColors() {
  if (typeof window === 'undefined' || !window.getComputedStyle) {
    return { base: [232, 232, 237], heat: [224, 90, 71] };
  }
  const cs = window.getComputedStyle(document.documentElement);
  const base = parseCssColor(cs.getPropertyValue('--dot'), [232, 232, 237]);
  const heat = parseCssColor(cs.getPropertyValue('--heat'), [224, 90, 71]);
  return { base, heat };
}

/**
 * Theme-aware gentle mix of --dot toward --heat (capped at 0.36 intensity)
 * so high-impact dots warm up subtly without clashing with accent focus dots.
 */
function impactHeatFill(ratio, ramp) {
  const p = Math.max(0, Math.min(1, Number.isFinite(ratio) ? ratio : 0)) * MAX_HEAT_MIX;
  const r = Math.round(ramp.base[0] + (ramp.heat[0] - ramp.base[0]) * p);
  const g = Math.round(ramp.base[1] + (ramp.heat[1] - ramp.base[1]) * p);
  const b = Math.round(ramp.base[2] + (ramp.heat[2] - ramp.base[2]) * p);
  return `rgb(${r}, ${g}, ${b})`;
}

export function renderScatterSection(
  container,
  {
    title = '',
    items, // [{ key, label?, shortLabel?, x (exLatSigned ms), y (errRatePct), impact, n }]
    maxVisible = Infinity,
    manualList = [],
    activeFocusList = [],
    maxPins = 4,
    headerExtraEl = null,
    formatLabel = null,
    unitSuffix = '',
    impactIsSeconds = false,
    canPin = null,
    hideHeadRight = false,
    onTogglePin,
    onClearPins,
    onOpenDetail,
    showTip,
    hideTip,
  }
) {
  let disposed = false;
  let ro = null;
  const activeHoldCancels = new Set();
  const labelMap = new Map();
  for (const d of items || []) {
    if (d && d.key != null && d.label) labelMap.set(d.key, d.label);
  }
  const labelOf = (key) => labelMap.get(key) || (formatLabel ? formatLabel(key) : key);
  const canPinKey = (key) => (typeof canPin === 'function' ? Boolean(canPin(key)) : true);
  const savedUnit = unitSuffix || t('metric.saved_per_1k');

  const cancelAllHolds = () => {
    for (const fn of activeHoldCancels) {
      try {
        fn();
      } catch (_) {
        // ignore
      }
    }
    activeHoldCancels.clear();
  };

  const box = document.createElement('div');
  box.className = 'box';

  // Fixed-height 32px zero-jump header row
  const head = document.createElement('div');
  head.className = 'box-head scatter-head';

  const headLeft = document.createElement('div');
  headLeft.className = 'scatter-head-left';
  if (title) {
    const h3 = document.createElement('h3');
    h3.textContent = title;
    headLeft.appendChild(h3);
  }
  if (headerExtraEl) {
    headLeft.appendChild(headerExtraEl);
  }
  head.appendChild(headLeft);

  // Always-mounted right-side focus status / pinned chips slot
  const headRight = document.createElement('div');
  headRight.className = 'scatter-head-right';
  head.appendChild(headRight);
  box.appendChild(head);

  let currentManual = [...manualList];
  let currentActive = [...activeFocusList];

  const renderHeadRight = () => {
    headRight.replaceChildren();
    if (hideHeadRight) return;
    if (currentManual.length > 0) {
      const wrap = document.createElement('div');
      wrap.className = 'scatter-pinned-inline';
      const lbl = document.createElement('span');
      lbl.className = 'sub tnum';
      lbl.textContent = t('scatter.pinned_count', { n: currentManual.length, max: maxPins });
      wrap.appendChild(lbl);
      for (const key of currentManual) {
        const chip = document.createElement('button');
        chip.type = 'button';
        chip.className = 'focus-chip on';
        chip.textContent = `${labelOf(key)} \u00d7`;
        chip.addEventListener('click', () => onTogglePin(key));
        wrap.appendChild(chip);
      }
      const clearBtn = document.createElement('button');
      clearBtn.type = 'button';
      clearBtn.className = 'btn btn-sm';
      clearBtn.textContent = t('scatter.clear');
      clearBtn.addEventListener('click', onClearPins);
      wrap.appendChild(clearBtn);
      headRight.appendChild(wrap);
    } else {
      const span = document.createElement('span');
      span.className = 'sub';
      span.textContent = currentActive.length
        ? t('scatter.auto_focus', { items: currentActive.map(labelOf).join(' ') })
        : t('scatter.auto_hint');
      headRight.appendChild(span);
    }
  };
  renderHeadRight();

  // Single-line right-aligned legend matching Desktop
  const legend = document.createElement('div');
  legend.className = 'scatter-legend';
  const swatch = document.createElement('i');
  swatch.className = 'scatter-swatch active';
  const legendTxt = document.createElement('span');
  legendTxt.textContent = `${t('scatter.legend_line')} \u00b7 ${t('scatter.hint')}`;
  legend.appendChild(swatch);
  legend.appendChild(legendTxt);
  box.appendChild(legend);

  if (!items.length) {
    const empty = document.createElement('div');
    empty.className = 'sub';
    empty.textContent = t('detail.no_data');
    box.appendChild(empty);
    container.appendChild(box);
    return {
      updateFocus(nextManual, nextActive) {
        if (disposed) return;
        currentManual = [...(nextManual || [])];
        currentActive = [...(nextActive || [])];
        renderHeadRight();
      },
      destroy() {
        disposed = true;
        cancelAllHolds();
        hideTip();
      },
    };
  }

  const allCleanItems = items.map((d) => ({
    ...d,
    x: Number.isFinite(d.x) ? d.x : 0,
    y: Number.isFinite(d.y) ? d.y : 0,
    impact: Number.isFinite(d.impact) ? Math.max(0, d.impact) : 0,
  }));

  const getVisibleItems = () => {
    if (!Number.isFinite(maxVisible) || allCleanItems.length <= maxVisible) {
      return allCleanItems;
    }
    const manualSet = new Set(currentManual);
    const activeSet = new Set(currentActive);
    const topSet = new Set(allCleanItems.slice(0, maxVisible).map((d) => d.key));
    return allCleanItems.filter((d) => topSet.has(d.key) || manualSet.has(d.key) || activeSet.has(d.key));
  };

  const q = (arr, p) => {
    if (!arr.length) return 0;
    const v = arr[Math.min(arr.length - 1, Math.floor(arr.length * p))];
    return Number.isFinite(v) ? v : 0;
  };

  const chartHost = document.createElement('div');
  chartHost.className = 'chart';
  box.appendChild(chartHost);
  container.appendChild(box);

  let lastRenderedW = 0;
  let lastVisibleSig = '';
  let currentMaxImp = 1;
  let currentSvg = null;
  const dotHandles = new Map();

  const applyDotStyles = () => {
    const manualSet = new Set(currentManual);
    const activeSet = new Set(currentActive);
    const ramp = readThemeRampColors();

    const sortedKeys = [...dotHandles.keys()].sort((ka, kb) => {
      const ha = dotHandles.get(ka);
      const hb = dotHandles.get(kb);
      const pa = (manualSet.has(ka) ? 2 : 0) + (activeSet.has(ka) ? 1 : 0);
      const pb = (manualSet.has(kb) ? 2 : 0) + (activeSet.has(kb) ? 1 : 0);
      if (pa !== pb) return pa - pb;
      return ha.item.impact - hb.item.impact;
    });

    for (const key of sortedKeys) {
      const h = dotHandles.get(key);
      const isPinned = manualSet.has(key);
      const isActive = activeSet.has(key);
      const isFocused = isPinned || isActive;
      const impRatio = h.item.impact / currentMaxImp;

      const fill = isFocused ? 'var(--accent)' : impactHeatFill(impRatio, ramp);
      const ink = isFocused ? 'var(--accent-ink)' : 'var(--text)';

      h.shapeEl.setAttribute('fill', fill);
      h.shapeEl.setAttribute('stroke', 'var(--card)');
      h.shapeEl.setAttribute('stroke-width', '1.5');
      h.txtEl.setAttribute('fill', ink);
      h.txtEl.setAttribute('font-weight', isFocused ? '600' : '500');
      h.pinRingEl.setAttribute('opacity', isPinned ? '0.75' : '0');

      if (currentSvg && h.g.parentNode === currentSvg) {
        currentSvg.appendChild(h.g);
      }
    }
  };

  const drawAtWidth = (rawW) => {
    if (disposed) return;
    const W = Math.max(360, Math.round(rawW || 760));
    const cleanItems = getVisibleItems();
    const visibleSig = cleanItems.map((d) => d.key).join('\0');
    if (Math.abs(W - lastRenderedW) < 4 && visibleSig === lastVisibleSig) return;
    lastRenderedW = W;
    lastVisibleSig = visibleSig;

    cancelAllHolds();

    // Compute robust axis bounds (p5-p95 with 0ms always visible)
    const xs = cleanItems.map((d) => d.x).sort((a, b) => a - b);
    const ys = cleanItems.map((d) => d.y).sort((a, b) => a - b);
    const minX = Math.min(-20, q(xs, 0.05) * 1.1);
    const maxX = Math.max(40, q(xs, 0.95) * 1.15);
    const minY = 0;
    const qY95 = q(ys, 0.95);
    const maxY = qY95 > 0 ? Math.max(6, qY95 * 1.15) : 6;
    const medY = q(ys, 0.5);
    const maxImp = Math.max(1, ...cleanItems.map((d) => d.impact));
    currentMaxImp = maxImp;

    const H = Math.max(260, Math.min(320, Math.round(W * 0.35)));
    const padL = 50;
    const padR = 26;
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
    currentSvg = svg;
    dotHandles.clear();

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

    // Zero-excess vertical dashed reference line + "0 ms" label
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
      const zLbl = svgEl('text', {
        class: 'axis-text',
        x: zx + 4,
        y: padT + 10,
        'text-anchor': 'start',
      });
      zLbl.textContent = '0 ms';
      svg.appendChild(zLbl);
    }

    // Median error-rate solid horizontal divider line
    const my = yOf(medY);
    svg.appendChild(
      svgEl('line', {
        x1: padL,
        x2: W - padR,
        y1: my,
        y2: my,
        stroke: 'var(--axis)',
        'stroke-width': 1,
        opacity: '0.65',
      })
    );

    // 4-quadrant subtle corner labels with collision avoidance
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

    // Precompute overlap clusters (+N badges when dots sit within 14px)
    const manualSet = new Set(currentManual);
    const activeSet = new Set(currentActive);
    const priorityOrdered = [...cleanItems].sort((a, b) => {
      const pa = (manualSet.has(a.key) ? 2 : 0) + (activeSet.has(a.key) ? 1 : 0);
      const pb = (manualSet.has(b.key) ? 2 : 0) + (activeSet.has(b.key) ? 1 : 0);
      if (pa !== pb) return pb - pa;
      return b.impact - a.impact;
    });
    const clusterCounts = new Map();
    const placedLeaders = [];
    for (const item of priorityOrdered) {
      const cx = xOf(item.x);
      const cy = yOf(item.y);
      const leader = placedLeaders.find((p) => Math.hypot(p.cx - cx, p.cy - cy) < 14);
      if (leader) {
        clusterCounts.set(leader.key, (clusterCounts.get(leader.key) || 0) + 1);
      } else {
        placedLeaders.push({ key: item.key, cx, cy });
      }
    }

    const ramp = readThemeRampColors();
    const drawOrder = [...priorityOrdered].reverse();

    for (const item of drawOrder) {
      const cx = xOf(item.x);
      const cy = yOf(item.y);
      const outTop = item.y > maxY;
      const outRight = item.x > maxX;
      const outLeft = item.x < minX;
      const isOutlier = outTop || outRight || outLeft;
      const isPinned = manualSet.has(item.key);
      const isActive = activeSet.has(item.key);
      const isFocused = isPinned || isActive;
      const impRatio = item.impact / maxImp;
      const r = DOT_RADIUS;

      const fill = isFocused ? 'var(--accent)' : impactHeatFill(impRatio, ramp);
      const ink = isFocused ? 'var(--accent-ink)' : 'var(--text)';

      const displayLabel = item.label || labelOf(item.key);
      const dotLabel = item.shortLabel || displayLabel;

      const g = svgEl('g', {
        class: 'pt scatter-dot',
        tabindex: '0',
        role: 'button',
        'aria-label': `${displayLabel}: ${item.x >= 0 ? '+' : ''}${Math.round(item.x)}ms, ${item.y.toFixed(1)}%`,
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

      // Subtle outer ring for manual-pinned dots (no harsh black border)
      const pinRingEl = svgEl('circle', {
        cx,
        cy,
        r: r + 2.5,
        fill: 'none',
        stroke: 'var(--accent)',
        'stroke-width': 1.5,
        opacity: isPinned ? '0.75' : '0',
      });
      g.appendChild(pinRingEl);

      let shapeEl;
      if (isOutlier) {
        const diamondPts = (rad) =>
          `${cx},${cy - rad} ${cx + rad},${cy} ${cx},${cy + rad} ${cx - rad},${cy}`;
        shapeEl = svgEl('polygon', {
          points: diamondPts(r),
          fill,
          stroke: 'var(--card)',
          'stroke-width': 1.5,
        });
        g.addEventListener('mouseenter', () => shapeEl.setAttribute('points', diamondPts(DOT_RADIUS_HOVER)));
        g.addEventListener('mouseleave', () => shapeEl.setAttribute('points', diamondPts(r)));
      } else {
        shapeEl = svgEl('circle', {
          cx,
          cy,
          r,
          fill,
          stroke: 'var(--card)',
          'stroke-width': 1.5,
        });
        g.addEventListener('mouseenter', () => shapeEl.setAttribute('r', String(DOT_RADIUS_HOVER)));
        g.addEventListener('mouseleave', () => shapeEl.setAttribute('r', String(r)));
      }
      g.appendChild(shapeEl);

      // Radial hold progress ring (160ms deadzone -> 450ms trigger)
      const ringR = r + 4.5;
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
        'font-weight': isFocused ? '600' : '500',
        'font-family': 'SF Mono, ui-monospace, monospace',
      });
      txt.textContent = dotLabel;
      if (dotLabel.length >= 4) txt.setAttribute('font-size', '9');
      g.appendChild(txt);

      // Edge-clamped outlier direction indicator
      if (isOutlier) {
        const outTxt = outTop
          ? `\u2191 ${Math.round(item.y)}%`
          : outRight
            ? `\u2192 +${Math.round(item.x)}ms`
            : `\u2190 ${Math.round(item.x)}ms`;
        const ol = svgEl('text', {
          class: 'axis-text',
          x: outRight ? cx - r - 4 : outLeft ? cx + r + 4 : cx,
          y: outTop ? cy - r - 4 : cy + 3.5,
          'text-anchor': outRight ? 'end' : outLeft ? 'start' : 'middle',
          'font-size': '9.5',
        });
        ol.textContent = outTxt;
        g.appendChild(ol);
      }

      // Overlap cluster +N badge
      const hiddenCount = clusterCounts.get(item.key) || 0;
      if (hiddenCount > 0) {
        const bx = cx + r - 1;
        const by = cy - r + 2;
        const pill = svgEl('rect', {
          x: bx - 7,
          y: by - 6.5,
          width: hiddenCount >= 10 ? 20 : 16,
          height: 12,
          rx: 6,
          fill: 'var(--card)',
          stroke: 'var(--border)',
          'stroke-width': 1,
        });
        const btxt = svgEl('text', {
          x: bx + (hiddenCount >= 10 ? 3 : 1),
          y: by + 2.5,
          'text-anchor': 'middle',
          fill: 'var(--muted)',
          'font-size': '8.5',
          'font-weight': '600',
          'pointer-events': 'none',
        });
        btxt.textContent = `+${hiddenCount}`;
        g.appendChild(pill);
        g.appendChild(btxt);
      }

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
        activeHoldCancels.delete(cancelHold);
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
        if (disposed || ev.button !== 0) return;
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
        activeHoldCancels.add(cancelHold);
        const t0 = performance.now();
        const step = () => {
          if (disposed) {
            cancelHold();
            return;
          }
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
          if (disposed) {
            cancelHold();
            return;
          }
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
          if (canPinKey(item.key)) onTogglePin(item.key);
          else onOpenDetail(item.key);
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
          if (ev.shiftKey || !canPinKey(item.key)) {
            onOpenDetail(item.key);
          } else {
            onTogglePin(item.key);
          }
        }
      });

      g.addEventListener('mouseenter', (ev) => {
        const impText = impactIsSeconds
          ? (item.impact <= 0.005 ? '—' : item.impact < 0.1 ? `<0.1 ${savedUnit}` : `${item.impact.toFixed(1)} ${savedUnit}`)
          : `${(item.impact / 1000).toFixed(2)} ${savedUnit}`;
        showTip(
          ev,
          `${displayLabel} \u00b7 ${item.x >= 0 ? '+' : ''}${Math.round(item.x)} ms \u00b7 ${item.y.toFixed(1)}% \u00b7 ${impText}`
        );
      });

      dotHandles.set(item.key, { g, shapeEl, txtEl: txt, pinRingEl, item });
      svg.appendChild(g);
    }

    chartHost.replaceChildren(svg);
  };

  drawAtWidth(chartHost.clientWidth || box.clientWidth || 760);

  if (typeof ResizeObserver !== 'undefined') {
    ro = new ResizeObserver((entries) => {
      if (disposed) return;
      for (const entry of entries) {
        if (entry.contentRect && entry.contentRect.width > 0) {
          drawAtWidth(entry.contentRect.width);
        }
      }
    });
    ro.observe(chartHost);
  }

  return {
    updateFocus(nextManual, nextActive) {
      if (disposed) return;
      currentManual = [...(nextManual || [])];
      currentActive = [...(nextActive || [])];
      renderHeadRight();
      const nextSig = getVisibleItems().map((d) => d.key).join('\0');
      if (nextSig !== lastVisibleSig) {
        lastRenderedW = 0;
        drawAtWidth(chartHost.clientWidth || box.clientWidth || 760);
      } else {
        applyDotStyles();
      }
    },
    destroy() {
      disposed = true;
      if (ro) {
        ro.disconnect();
        ro = null;
      }
      cancelAllHolds();
      hideTip();
    },
  };
}
