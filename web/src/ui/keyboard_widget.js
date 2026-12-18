import { buildAnsiRows, fingerInfoOf, visibleChar } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';

function detectPlatform() {
  if (typeof navigator !== 'undefined' && /Win/i.test(navigator.platform || navigator.userAgent || '')) {
    return 'windows';
  }
  return 'mac';
}

export class KeyboardWidget {
  constructor({ wrapEl, gridEl, fingerHintEl, legendEl, legendLabelEl, legendHighEl }) {
    this.wrapEl = wrapEl;
    this.gridEl = gridEl;
    this.fingerHintEl = fingerHintEl;
    this.legendEl = legendEl;
    this.legendLabelEl = legendLabelEl;
    this.legendHighEl = legendHighEl;
    this.keyEls = new Map();
    this.layoutId = 'qwerty';
    this.platform = detectPlatform();
    this.flashTimers = new Map();
  }

  renderLayout(layoutId = 'qwerty') {
    this.layoutId = layoutId;
    this.keyEls.clear();
    const rows = buildAnsiRows(layoutId, this.platform);
    const frag = document.createDocumentFragment();

    for (const row of rows) {
      const rowEl = document.createElement('div');
      rowEl.className = 'krow';
      for (const spec of row) {
        const keyEl = document.createElement('div');
        keyEl.className = 'key';
        if (spec.special) keyEl.classList.add('sp');
        if (spec.home) keyEl.classList.add('home');
        keyEl.style.flexGrow = String(spec.w || 1);
        keyEl.textContent = spec.label === ' ' ? '' : spec.label;
        if (spec.key) {
          keyEl.dataset.key = spec.key;
          this.keyEls.set(spec.key, keyEl);
        }
        rowEl.appendChild(keyEl);
      }
      frag.appendChild(rowEl);
    }
    this.gridEl.replaceChildren(frag);
  }

  setDisplayMode(kbMode) {
    if (kbMode === 'hide') {
      this.wrapEl.hidden = true;
      this.wrapEl.classList.remove('dim');
    } else if (kbMode === 'dim') {
      this.wrapEl.hidden = false;
      this.wrapEl.classList.add('dim');
    } else {
      this.wrapEl.hidden = false;
      this.wrapEl.classList.remove('dim');
    }
  }

  updateHeatmap(heatMode, aggregateStats, focusSet = new Set()) {
    for (const [k, el] of this.keyEls.entries()) {
      el.style.background = '';
      el.classList.toggle('focus-key', focusSet.has(k));
    }

    if (heatMode === 'off' || !aggregateStats) {
      this.legendEl.hidden = true;
      return;
    }

    this.legendEl.hidden = false;
    this.legendLabelEl.textContent =
      heatMode === 'lat' ? t('kbd.legend_lat') : t('kbd.legend_err');
    this.legendHighEl.textContent = t('kbd.high');

    const values = new Map();
    let minVal = Infinity;
    let maxVal = -Infinity;

    for (const [ch, stat] of Object.entries(aggregateStats.letters || {})) {
      if (ch.length !== 1 || stat.n < 3) continue;
      let val = null;
      if (heatMode === 'lat' && stat.latN >= 3) {
        val = stat.latSum / stat.latN;
      } else if (heatMode === 'err') {
        val = stat.err / stat.n;
      }
      if (val !== null && Number.isFinite(val)) {
        values.set(ch, val);
        if (val < minVal) minVal = val;
        if (val > maxVal) maxVal = val;
      }
    }

    const span = maxVal - minVal;
    for (const [ch, val] of values.entries()) {
      const el = this.keyEls.get(ch);
      if (!el) continue;
      const ratio = span > 1e-6 ? Math.max(0, Math.min(1, (val - minVal) / span)) : 0.4;
      const pct = Math.round(ratio * 78);
      el.style.background = `color-mix(in srgb, var(--heat) ${pct}%, var(--key))`;
    }
  }

  highlightNext(ch) {
    for (const el of this.keyEls.values()) el.classList.remove('next');
    if (!ch) {
      this.fingerHintEl.textContent = '';
      return;
    }
    const lower = ch.toLowerCase();
    const el = this.keyEls.get(lower);
    if (el) el.classList.add('next');

    const info = fingerInfoOf(lower, this.layoutId);
    const keyLabel = visibleChar(ch, getLang());
    if (info) {
      this.fingerHintEl.textContent = t('kbd.next_key', {
        key: keyLabel,
        finger: t(`finger.${info.finger}`),
      });
    } else {
      this.fingerHintEl.textContent = keyLabel;
    }
  }

  flashKey(ch, ok) {
    if (!ch) return;
    const key = ch === '\b' ? '\b' : ch.toLowerCase();
    const el = this.keyEls.get(key);
    if (!el) return;
    const cls = ok ? 'flash-ok' : 'flash-err';
    el.classList.remove('flash-ok', 'flash-err');
    el.classList.add(cls);

    const prev = this.flashTimers.get(key);
    if (prev) clearTimeout(prev);
    this.flashTimers.set(
      key,
      setTimeout(() => {
        el.classList.remove('flash-ok', 'flash-err');
        this.flashTimers.delete(key);
      }, 180)
    );
  }
}
