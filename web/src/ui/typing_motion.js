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

function showCaret(el, cell, x, y) {
  if (el.hidden) el.hidden = false;
  const width = Math.max(1, cell.width - 2) + 'px';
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
    const style = getComputedStyle(this.content);
    const lineHeight = parseFloat(style.lineHeight);
    const offset = parseFloat(style.fontSize) * 0.18 - 3;
    let firstTop;
    this.cells = this.chars.map(el => {
      const r = el.getBoundingClientRect();
      firstTop ??= r.top;
      return {
        x: r.left - base.left + 1, y: r.bottom - base.top + offset,
        width: r.width, line: Math.round((r.top - firstTop) / lineHeight),
      };
    });
    this.lineHeight = lineHeight;
    this.maxTop = Math.max(0, this.cells.at(-1).line + 1 - 4);
    const cell = this.cells[this.pos];
    this.line = cell.line;
    this.x = cell.x;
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
    const top = this.scrollTarget(cell);
    this.scroll = approach(this.scroll, top, 0.20, dt, reduced);
    this.x = cell.line === this.line ? approach(this.x, cell.x, 0.42, dt, reduced) : cell.x;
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
    showCaret(this.main, cell, this.x + shake, cell.y);

    const position = this.pacer?.paceVisualPosition(now) ?? -1;
    const index = Math.floor(position);
    const ghost = this.cells[index];
    if (ghost && index !== this.pos) {
      // Finish this cell horizontally even when the next one starts a new line.
      showCaret(this.pace, ghost, ghost.x + (position - index) * ghost.width, ghost.y + 0.5);
    } else if (!this.pace.hidden) {
      this.pace.hidden = true;
    }
    const advancing = ghost && now - this.pacer.lastEventTime < LATENCY_CAP_MS;
    if (this.shaking || advancing || this.x !== cell.x || this.scroll !== top) {
      this.lastTime = now;
      this.schedule();
    } else {
      this.lastTime = null;
    }
  }
}
