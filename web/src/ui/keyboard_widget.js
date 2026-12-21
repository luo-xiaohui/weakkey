import { buildAnsiRows, fingerInfoOf, unshift, visibleChar } from '../core/keyboard_layout.js';
import { isShuangpinSchemeId } from '../core/canonical_v3.js';
import { keyToFinals, keyToInitials, schemeUsesSemicolon } from '../core/pinyin_tables.js';
import { getLang, t } from '../i18n/index.js';

const HEAT_INVERT_THRESHOLD = 0.52;
const SP_DELAY_MS = Object.freeze([0, 400, 800, Infinity]);

function detectPlatform() {
  if (typeof navigator !== 'undefined' && /Win/i.test(navigator.platform || navigator.userAgent || '')) {
    return 'windows';
  }
  return 'mac';
}

export function isShuangpinKey(key, usesSemicolon = false) {
  if (!key || key.length !== 1) return false;
  if (key >= 'a' && key <= 'z') return true;
  return Boolean(usesSemicolon) && key === ';';
}

function resolveKeyHintLevel(map, key, def) {
  if (!map) return def;
  const r = map instanceof Map ? map.get(key) : map[key];
  if (r == null) return def;
  if (typeof r === 'object') {
    if (Number.isInteger(r.level)) return Math.max(0, Math.min(3, r.level));
    if (typeof r.mastery === 'number') return r.mastery >= 0.85 ? 3 : r.mastery >= 0.65 ? 2 : r.mastery >= 0.35 ? 1 : 0;
  }
  if (typeof r === 'number') {
    if (r >= 0 && r <= 1 && !Number.isInteger(r)) return r >= 0.85 ? 3 : r >= 0.65 ? 2 : r >= 0.35 ? 1 : 0;
    return Math.max(0, Math.min(3, Math.trunc(r)));
  }
  return def;
}

function formatShuangpinFinals(schemeId, key) {
  const raw = keyToFinals(schemeId, key);
  if (!raw.length) return [];
  const f = raw.length > 1 ? raw.filter((x) => x !== key) : raw;
  const list = f.length ? f : raw;
  if (list.length <= 2) return [list.join('/')];
  const m = Math.ceil(list.length / 2);
  return [list.slice(0, m).join('/'), list.slice(m).join('/')];
}

export class KeyboardWidget {
  constructor({ wrapEl, gridEl, fingerHintEl, legendEl, legendLabelEl, legendHighEl, showTip, hideTip }) {
    this.wrapEl = wrapEl;
    this.gridEl = gridEl;
    this.fingerHintEl = fingerHintEl;
    this.legendEl = legendEl;
    this.legendLabelEl = legendLabelEl;
    this.legendHighEl = legendHighEl;
    this.showTip = showTip || null;
    this.hideTip = hideTip || null;
    this.keyEls = new Map();
    this.keySpecs = new Map();
    this.layoutId = 'qwerty';
    this.platform = detectPlatform();
    this.flashTimers = new Map();
    this.lastAggregate = null;
    this.shuangpinScheme = null;
    this.masteryMap = null;
    this.defaultHintLevel = 0;
    this.revealTimer = null;
    this.revealedNextKey = null;
    this.codeShiftGuide = true;
    this.shiftL = null;
    this.shiftR = null;
    this.enterEl = null;
    this.lastShiftEl = null;
    this.lastShiftedKeyEl = null;

    this._onKeyDown = (ev) => {
      if (ev.key === 'Alt' && this.shuangpinScheme) {
        this.gridEl.classList?.add('sp-peek');
      }
    };
    this._onKeyUp = (ev) => {
      if (ev.key === 'Alt') this.gridEl.classList?.remove('sp-peek');
    };
    this._onBlur = () => {
      this.gridEl.classList?.remove('sp-peek');
    };
    if (typeof window !== 'undefined' && typeof window.addEventListener === 'function') {
      window.addEventListener('keydown', this._onKeyDown);
      window.addEventListener('keyup', this._onKeyUp);
      window.addEventListener('blur', this._onBlur);
    }
  }

  destroy() {
    this._clearRevealTimer();
    for (const timer of this.flashTimers.values()) clearTimeout(timer);
    this.flashTimers.clear();
    if (typeof window !== 'undefined' && typeof window.removeEventListener === 'function') {
      window.removeEventListener('keydown', this._onKeyDown);
      window.removeEventListener('keyup', this._onKeyUp);
      window.removeEventListener('blur', this._onBlur);
    }
  }

  _clearRevealTimer() {
    if (this.revealTimer !== null) {
      clearTimeout(this.revealTimer);
      this.revealTimer = null;
    }
    if (this.revealedNextKey) {
      const prevEl = this.keyEls.get(this.revealedNextKey);
      if (prevEl && this.shuangpinScheme) {
        const lvl = resolveKeyHintLevel(this.masteryMap, this.revealedNextKey, this.defaultHintLevel);
        prevEl.classList.toggle('sp-hint-hidden', lvl > 0);
      }
      this.revealedNextKey = null;
    }
  }

  formatKeyTooltip(ch) {
    if (!ch || ch.length !== 1) return '';
    const lower = ch.toLowerCase();
    const info = fingerInfoOf(lower, this.layoutId);
    const finger = info ? t(`finger.${info.finger}`) : '—';
    const keyLabel = ch === ' ' ? visibleChar(ch, getLang()) : ch.toUpperCase();
    const stat = this.lastAggregate?.letters?.[lower];
    let base = !stat || !stat.n
      ? t('kbd.tip_no_data', { key: keyLabel, finger })
      : t('kbd.tip_stats', {
          key: keyLabel,
          finger,
          n: stat.n,
          lat: stat.latN > 0 ? `${Math.round(stat.latSum / stat.latN)} ms` : '—',
          err: ((stat.err / stat.n) * 100).toFixed(1),
        });

    if (this.shuangpinScheme && isShuangpinKey(lower, schemeUsesSemicolon(this.shuangpinScheme))) {
      const inis = keyToInitials(this.shuangpinScheme, lower).filter((s) => s.length === 2);
      const fins = keyToFinals(this.shuangpinScheme, lower);
      const parts = [];
      if (inis.length) parts.push(inis.join('/'));
      if (fins.length) parts.push(fins.join('/'));
      if (parts.length) {
        base += ` · ${t('kbd.sp_map', { map: parts.join(' · ') })}`;
      }
    }
    return base;
  }

  hideHoverTip() {
    this.hideTip?.();
  }

  renderLayout(layoutId = 'qwerty') {
    this.layoutId = layoutId;
    this.keyEls.clear();
    this.keySpecs.clear();
    this._clearRevealTimer();
    for (const timer of this.flashTimers.values()) clearTimeout(timer);
    this.flashTimers.clear();
    this.lastNextEl = null;
    this.lastHint = null;
    this.shiftL = null;
    this.shiftR = null;
    this.enterEl = null;
    this.lastShiftEl = null;
    this.lastShiftedKeyEl = null;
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
        const spLbl = String(spec.label || '').toLowerCase();
        if (spec.special && spLbl === 'shift') {
          if (!this.shiftL) { this.shiftL = keyEl; keyEl.dataset.shiftSide = 'L'; }
          else { this.shiftR = keyEl; keyEl.dataset.shiftSide = 'R'; }
        } else if (spec.special && (spLbl === 'return' || spLbl === 'enter')) {
          this.enterEl = keyEl;
        }
        if (spec.key) {
          keyEl.dataset.key = spec.key;
          this.keyEls.set(spec.key, keyEl);
          this.keySpecs.set(spec.key, spec);
          if (!spec.special && spec.key.length === 1 && spec.key !== '\b') {
            const onHover = (ev) => {
              const tip = this.formatKeyTooltip(spec.key);
              if (tip) this.showTip?.(ev, tip);
            };
            keyEl.addEventListener('mouseenter', onHover);
            keyEl.addEventListener('mousemove', onHover);
            keyEl.addEventListener('mouseleave', () => this.hideTip?.());
          }
        }
        rowEl.appendChild(keyEl);
      }
      frag.appendChild(rowEl);
    }
    this.gridEl.replaceChildren(frag);
    if (this.shuangpinScheme) {
      this._applyShuangpinKeycaps();
    }
  }

  setShuangpinHintLevel(level = 0) {
    this.defaultHintLevel = Math.max(0, Math.min(3, Math.trunc(Number(level) || 0)));
    if (this.shuangpinScheme) this._applyShuangpinVisibility();
  }

  setShuangpinScheme(schemeId, masteryMap = null, defaultHintLevel = null) {
    this._clearRevealTimer();
    this.masteryMap = masteryMap || null;
    if (defaultHintLevel != null) this.defaultHintLevel = Math.max(0, Math.min(3, Math.trunc(Number(defaultHintLevel) || 0)));
    if (!isShuangpinSchemeId(schemeId)) {
      this.shuangpinScheme = null;
      this.gridEl.classList?.remove('sp-mode', 'sp-peek');
      for (const [k, el] of this.keyEls.entries()) {
        el.classList.remove('sp-key', 'sp-hint-hidden');
        const s = this.keySpecs.get(k);
        el.replaceChildren();
        el.textContent = !s || s.label === ' ' ? '' : s.label;
      }
      return;
    }
    this.shuangpinScheme = schemeId;
    this.gridEl.classList?.add('sp-mode');
    this._applyShuangpinKeycaps();
  }

  _applyShuangpinKeycaps() {
    const sid = this.shuangpinScheme;
    if (!sid) return;
    const semi = schemeUsesSemicolon(sid);
    for (const [k, el] of this.keyEls.entries()) {
      const s = this.keySpecs.get(k);
      if (!isShuangpinKey(k, semi)) {
        el.classList.remove('sp-key', 'sp-hint-hidden');
        el.replaceChildren();
        el.textContent = !s || s.label === ' ' ? '' : s.label;
        continue;
      }
      el.classList.add('sp-key');
      const f = document.createDocumentFragment();
      const tl = document.createElement('span');
      tl.className = 'key-tl';
      tl.textContent = k === ';' ? ';' : k.toUpperCase();
      f.appendChild(tl);
      const ini = keyToInitials(sid, k).find((x) => x.length === 2);
      if (ini) {
        const tr = document.createElement('span');
        tr.className = 'key-tr';
        tr.textContent = ini;
        f.appendChild(tr);
      }
      const fins = formatShuangpinFinals(sid, k);
      if (fins.length) {
        const fw = document.createElement('span');
        fw.className = fins.length > 1 ? 'key-fin two-line' : 'key-fin';
        for (const line of fins) {
          const sp = document.createElement('span');
          sp.textContent = line;
          fw.appendChild(sp);
        }
        f.appendChild(fw);
      }
      el.replaceChildren(f);
    }
    this._applyShuangpinVisibility();
  }

  _applyShuangpinVisibility() {
    if (!this.shuangpinScheme) return;
    const semi = schemeUsesSemicolon(this.shuangpinScheme);
    for (const [k, el] of this.keyEls.entries()) {
      if (!isShuangpinKey(k, semi)) continue;
      el.classList.toggle('sp-hint-hidden', resolveKeyHintLevel(this.masteryMap, k, this.defaultHintLevel) > 0);
    }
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

  updateHeatmap(heatMode, aggregateStats, focusSet = new Set(), session = false) {
    this.lastAggregate = aggregateStats || null;
    for (const [k, el] of this.keyEls.entries()) {
      el.style.background = '';
      el.classList.remove('heat-invert');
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
    let minVal = heatMode === 'err' ? 0 : Infinity;
    let maxVal = -Infinity;

    for (const [ch, stat] of Object.entries(aggregateStats.letters || {})) {
      if (ch.length !== 1 || (session ? stat.n < 2 && !stat.err : stat.n < 5)) continue;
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
      if (span <= 0 || val <= minVal) continue;
      const norm = (val - minVal) / span;
      const pct = Math.round(norm * 65);
      el.style.background = `color-mix(in srgb, var(--heat) ${pct}%, var(--key))`;
      if (norm >= HEAT_INVERT_THRESHOLD) {
        el.classList.add('heat-invert');
      }
    }
  }

  setCodeShiftGuide(enabled) {
    this.codeShiftGuide = enabled !== false;
    this.lastHint = null;
  }

  _restoreShiftedKey() {
    if (this.lastShiftEl) {
      this.lastShiftEl.classList.remove('shift-guide');
      this.lastShiftEl = null;
    }
    if (this.lastShiftedKeyEl) {
      const el = this.lastShiftedKeyEl;
      const k = el.dataset.key;
      const spec = this.keySpecs.get(k);
      el.classList.remove('shifted-next');
      if (!this.shuangpinScheme) {
        el.replaceChildren();
        el.textContent = !spec || spec.label === ' ' ? '' : spec.label;
      }
      this.lastShiftedKeyEl = null;
    }
  }

  highlightNext(ch) {
    const hint = `${getLang()}:${ch}:${this.shuangpinScheme || ''}:${this.codeShiftGuide ? 1 : 0}`;
    if (this.lastHint === hint) return;
    this.lastHint = hint;
    this._clearRevealTimer();
    this._restoreShiftedKey();

    const isEnter = ch === '\n';
    const phys = isEnter ? '\n' : (ch ? unshift(ch) : '');
    const needsShift = Boolean(ch && !isEnter && phys !== ch);
    const el = isEnter ? this.enterEl : this.keyEls.get(phys);
    if (el !== this.lastNextEl) {
      this.lastNextEl?.classList.remove('next');
      el?.classList.add('next');
      this.lastNextEl = el;
    }

    if (el && this.shuangpinScheme && isShuangpinKey(phys, schemeUsesSemicolon(this.shuangpinScheme))) {
      const lvl = resolveKeyHintLevel(this.masteryMap, phys, this.defaultHintLevel);
      const delay = SP_DELAY_MS[lvl];
      if (delay > 0 && Number.isFinite(delay)) {
        this.revealedNextKey = phys;
        this.revealTimer = setTimeout(() => {
          this.revealTimer = null;
          el.classList.remove('sp-hint-hidden');
        }, delay);
      }
    }

    if (!ch) {
      this.fingerHintEl.textContent = '';
      return;
    }

    const info = isEnter ? { hand: 'right', finger: 'rp' } : fingerInfoOf(phys, this.layoutId);
    if (needsShift && this.codeShiftGuide && el && !this.shuangpinScheme) {
      el.classList.add('shifted-next');
      const main = document.createElement('span');
      main.className = 'key-sh-main';
      main.textContent = ch;
      const base = document.createElement('span');
      base.className = 'key-sh-base';
      base.textContent = phys.toUpperCase();
      el.replaceChildren(main, base);
      this.lastShiftedKeyEl = el;
      const oppShift = info?.hand === 'left' ? this.shiftR : this.shiftL;
      if (oppShift) {
        oppShift.classList.add('shift-guide');
        this.lastShiftEl = oppShift;
      }
    }

    const keyLabel = isEnter ? '↵' : visibleChar(ch, getLang());
    if (info && needsShift && this.codeShiftGuide) {
      const oppLeft = info.hand !== 'left';
      this.fingerHintEl.textContent = t(oppLeft ? 'kbd.next_shift_l' : 'kbd.next_shift_r', {
        ch: keyLabel,
        finger: t(`finger.${info.finger}`),
      });
    } else if (info) {
      this.fingerHintEl.textContent = t('kbd.next_key', {
        key: keyLabel,
        finger: t(`finger.${info.finger}`),
      });
    } else {
      this.fingerHintEl.textContent = keyLabel;
    }
  }

  flashKey(ch, ok) {
    this.hideTip?.();
    if (!ch) return;
    const key = ch === '\b' ? '\b' : (ch === '\n' ? '\n' : unshift(ch));
    const el = key === '\n' ? this.enterEl : this.keyEls.get(key);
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
