import { LATENCY_CAP_MS } from '../core/constants.js';

function approach(current, target, k, dt, reduced) {
  const d = target - current;
  if (reduced || Math.abs(d) < 0.25) return target;
  return current + d * (1 - Math.pow(1 - k, dt / 16));
}

function move(el, x, y) {
  const transform = `translate3d(${x}px, ${y}px, 0)`;
  if (el.style.transform !== transform) el.style.transform = transform;
}

function showCaret(el, widthPx, x, y) {
  if (el.hidden) el.hidden = false;
  const width = Math.max(1, widthPx - 2) + 'px';
  if (el.style.width !== width) el.style.width = width;
  move(el, x, y);
}

// Geometry is relative to the moving content, so a scroll never invalidates it.
export class TypingMotion {
  constructor(viewport) {
    this.viewport = viewport;
    this.content = document.createElement('div');
    this.content.className = 'typing-content';
    this.main = document.createElement('i');
    this.main.className = 'caret-main';
    this.pace = document.createElement('i');
    this.pace.className = 'caret-pace';
    for (const el of [this.main, this.pace]) {
      el.hidden = true;
      el.setAttribute('aria-hidden', 'true');
    }
    this.frame = null;
    this.pos = -1;
    this.rubyMode = false;
    this.rubyLayout = 'pinyin_top';
    this.visibleLines = 4;
    this.reduce = window.matchMedia?.('(prefers-reduced-motion: reduce)');
    this.reduce?.addEventListener('change', () => this.schedule());
    if (typeof ResizeObserver !== 'undefined') {
      this.observer = new ResizeObserver(() => this.invalidate());
      this.observer.observe(viewport);
    }
    document.fonts?.ready.then(() => this.invalidate());
    document.fonts?.addEventListener('loadingdone', () => this.invalidate());
    window.addEventListener('resize', () => this.invalidate());
  }

  setRubyMode({ enabled = false, layout = 'pinyin_top', visibleLines = null } = {}) {
    const nextEnabled = Boolean(enabled);
    const nextLayout = layout === 'hanzi_top' ? 'hanzi_top' : 'pinyin_top';
    const nextLines = visibleLines ?? (nextEnabled ? 3 : 4);
    const changed =
      this.rubyMode !== nextEnabled ||
      this.rubyLayout !== nextLayout ||
      this.visibleLines !== nextLines;
    this.rubyMode = nextEnabled;
    this.rubyLayout = nextLayout;
    this.visibleLines = nextLines;
    if (this.viewport.classList?.toggle) {
      this.viewport.classList.toggle('ruby', nextEnabled);
    }
    if (this.viewport.dataset) {
      if (nextEnabled) this.viewport.dataset.rubyLayout = nextLayout;
      else delete this.viewport.dataset.rubyLayout;
    }
    if (changed) this.invalidate();
  }

  _isRubyActive() {
    return this.rubyMode || Boolean(this.viewport.classList?.contains?.('ruby'));
  }

  _resolveAnchor(cell) {
    if (!cell.ruby) return cell;
    const layout = this.viewport.dataset?.rubyLayout || this.rubyLayout || 'pinyin_top';
    if (layout === 'pinyin_top') {
      const pyVis = cell.rbChar?.dataset?.pyVis || this.viewport.dataset?.pyVis || 'show';
      if (pyVis === 'hide' && cell.hzWidth > 0) {
        return { x: cell.hzX, y: cell.hzY, width: cell.hzWidth };
      }
    }
    return cell;
  }

  mount(fragment, chars) {
    this.hide();
    this.chars = chars;
    this.content.replaceChildren(fragment, this.main, this.pace);
    this.viewport.replaceChildren(this.content);
    this.invalidate();
  }

  invalidate() {
    this.stopShake();
    this.cells = null;
    this.schedule();
  }

  hide() {
    this.stopShake();
    this.pos = -1;
    this.pacer = null;
    this.main.hidden = this.pace.hidden = true;
    this.main.classList.remove('wrong');
    if (this.frame !== null) cancelAnimationFrame(this.frame);
    this.frame = null;
    this.lastTime = null;
  }

  stopShake() {
    if (this.shaking) this.chars[this.pos].style.transform = '';
    this.shaking = false;
  }

  target(pos, wrong, pacer, shake) {
    if (pos < 0 || pos >= this.chars.length) {
      this.hide();
      return;
    }
    if (!wrong || pos !== this.pos) this.stopShake();
    this.pos = pos;
    this.pacer = pacer;
    this.main.classList.toggle('wrong', wrong);
    if (shake && !this.reduce?.matches) {
      this.shaking = true;
      this.shakeStart = performance.now();
    }
    this.schedule();
  }

  schedule() {
    if (this.frame !== null || this.pos < 0 || this.viewport.hidden) return;
    this.frame = requestAnimationFrame(now => this.draw(now));
  }

  measure() {
    const base = this.content.getBoundingClientRect();
    if (!base.width) return false; // Hidden tab. ResizeObserver will reschedule.
    const isRuby = this._isRubyActive();
    const style = getComputedStyle(this.content);
    const parsedLh = parseFloat(style.lineHeight);
    const lineHeight = Number.isFinite(parsedLh) && parsedLh > 0 ? parsedLh : (isRuby ? 72 : 48);
    const offset = isRuby ? 1 : parseFloat(style.fontSize) * 0.18 - 3;
    const rbCache = isRuby ? new Map() : null;
    let firstTop, previous;

    this.cells = this.chars.map(el => {
      const r = el.getBoundingClientRect();
      if (!isRuby) {
        firstTop ??= r.top;
        return {
          x: r.left - base.left + 1,
          y: r.bottom - base.top + offset,
          width: r.width,
          line: Math.round((r.top - firstTop) / lineHeight),
        };
      }
      const rbChar = el.closest?.('.rb-char') || null;
      let rbInfo = rbChar ? rbCache.get(rbChar) : null;
      if (rbChar && !rbInfo) {
        const cr = rbChar.getBoundingClientRect();
        const hzEl = rbChar.querySelector?.('.rb-hz') || null;
        const hr = hzEl ? hzEl.getBoundingClientRect() : null;
        rbInfo = {
          top: cr.top,
          hzX: hr ? hr.left - base.left + 1 : r.left - base.left + 1,
          hzY: hr ? hr.bottom - base.top + 1 : r.bottom - base.top + 1,
          hzWidth: hr ? hr.width : r.width,
        };
        rbCache.set(rbChar, rbInfo);
      }
      if (!rbChar && previous) {
        // The space after a word spans both rows. Keep the caret on the row being typed.
        const width = Math.max(r.width, 9);
        return { ...previous, rbChar: previous.rbChar, x: r.left - base.left + 1, width,
          hzX: r.left - base.left + 1, hzWidth: width };
      }
      const rowTop = rbInfo ? rbInfo.top : r.top;
      firstTop ??= rowTop;
      return previous = {
        ruby: true,
        rbChar,
        x: r.left - base.left + 1,
        y: r.bottom - base.top + offset,
        width: r.width,
        hzX: rbInfo ? rbInfo.hzX : r.left - base.left + 1,
        hzY: rbInfo ? rbInfo.hzY : r.bottom - base.top + offset,
        hzWidth: rbInfo ? rbInfo.hzWidth : r.width,
        line: Math.round((rowTop - firstTop) / lineHeight),
      };
    });

    if (!this.cells.length) return false;
    const visibleLines = isRuby ? Math.min(this.visibleLines || 3, 3) : 4;
    this.lineHeight = lineHeight;
    this.maxTop = Math.max(0, this.cells.at(-1).line + 1 - visibleLines);
    const cell = this.cells[this.pos];
    const anchor = this._resolveAnchor(cell);
    this.line = cell.line;
    this.x = anchor.x;
    this.y = anchor.y;
    this.scroll = this.scrollTarget(cell);
    this.lastTime = null;
    return true;
  }

  scrollTarget(cell) {
    return Math.min(this.maxTop, Math.max(0, cell.line - 1)) * this.lineHeight;
  }

  draw(now) {
    this.frame = null;
    if (this.pos < 0 || (!this.cells && !this.measure())) return;
    const dt = this.lastTime == null ? 16 : Math.min(64, Math.max(0, now - this.lastTime));
    const reduced = this.reduce?.matches;
    const cell = this.cells[this.pos];
    const anchor = this._resolveAnchor(cell);
    const top = this.scrollTarget(cell);
    this.scroll = approach(this.scroll, top, 0.20, dt, reduced);
    const sameLine = cell.line === this.line;
    this.x = sameLine ? approach(this.x, anchor.x, 0.42, dt, reduced) : anchor.x;
    this.y = sameLine ? approach(this.y ?? anchor.y, anchor.y, 0.42, dt, reduced) : anchor.y;
    this.line = cell.line;
    move(this.content, 0, -this.scroll);
    this.viewport.classList.toggle('fade-top', this.scroll > 0.5);
    this.viewport.classList.toggle('fade-bottom', this.scroll < this.maxTop * this.lineHeight - 0.5);

    let shake = 0;
    if (this.shaking) {
      const t = Math.max(0, now - this.shakeStart);
      if (reduced || t >= 180) {
        this.stopShake();
      } else {
        shake = 2.5 * Math.sin(t * 0.12) * (1 - t / 180);
        move(this.chars[this.pos], shake, 0);
      }
    }
    showCaret(this.main, anchor.width, this.x + shake, this.y);

    const position = this.pacer?.paceVisualPosition(now) ?? -1;
    const index = Math.floor(position);
    const ghost = this.cells[index];
    if (ghost && index !== this.pos) {
      const ga = this._resolveAnchor(ghost);
      // Finish this cell horizontally even when the next one starts a new line.
      showCaret(this.pace, ga.width, ga.x + (position - index) * ga.width, ga.y + 0.5);
    } else if (!this.pace.hidden) {
      this.pace.hidden = true;
    }
    const advancing = ghost && now - this.pacer.lastEventTime < LATENCY_CAP_MS;
    if (this.shaking || advancing || this.x !== anchor.x || this.y !== anchor.y || this.scroll !== top) {
      this.lastTime = now;
      this.schedule();
    } else {
      this.lastTime = null;
    }
  }
}
