// Small DOM/clock adapter to drive the real UI without a browser dependency.
import { WeakKeyApp } from '../src/ui/app.js';

function element(tag = 'div') {
  const classes = new Set();
  return {
    tagName: tag.toUpperCase(), style: {}, dataset: {}, children: [], hidden: false, open: false,
    get className() { return [...classes].join(' '); },
    set className(value) {
      classes.clear();
      for (const k of value.split(/\s+/)) if (k) classes.add(k);
    },
    classList: {
      add(...keys) { for (const k of keys) classes.add(k); },
      remove(...keys) { for (const k of keys) classes.delete(k); },
      toggle(k, on) { if (on) classes.add(k); else classes.delete(k); },
      contains(k) { return classes.has(k); },
    },
    removeAttribute(key) { delete this[key]; },
    setAttribute(key, value) { this[key] = value; },
    getAttribute(key) { return this[key] ?? null; },
    replaceChildren(...children) { this.children = children; },
    appendChild(child) { child.parentNode = this; this.children.push(child); return child; },
    append(...nodes) { for (const n of nodes) this.appendChild(n); },
    remove() {
      if (this.parentNode) {
        const i = this.parentNode.children.indexOf(this);
        if (i >= 0) this.parentNode.children.splice(i, 1);
        this.parentNode = null;
      }
    },
    contains(target) { return Boolean(target && this.find((n) => n === target)); },
    closest(sel) {
      const cls = sel.startsWith('.') ? sel.slice(1) : null;
      let cur = this;
      while (cur) {
        if (cls ? cur.classList?.contains(cls) : cur.tagName === sel.toUpperCase()) return cur;
        cur = cur.parentNode || null;
      }
      return null;
    },
    addEventListener(name, callback) { this['on' + name] = callback; },
    removeEventListener(name) { delete this['on' + name]; },
    querySelector(sel) {
      const cls = sel.startsWith('.') ? sel.slice(1) : null;
      return this.find((n) => n !== this && (cls ? n.classList?.contains(cls) : n.tagName === sel.toUpperCase())) || null;
    },
    querySelectorAll() { return []; },
    find(fn) {
      if (fn(this)) return this;
      for (const child of this.children) {
        const found = child.find(fn);
        if (found) return found;
      }
    },
    blur() {},
    focus() {},
    showModal() { this.open = true; },
    close() { this.open = false; },
    scrollIntoView() { throw new Error('unexpected scrollIntoView'); },
    getBoundingClientRect() { return { left: 0, top: 0, bottom: 30, width: 800 }; },
  };
}

export async function withApp(run) {
  const frames = new Map();
  let next = 0;
  let tick;
  const globals = {
    document: {
      ...element(), documentElement: element(), getElementById: () => element(),
      createElementNS: (_, tag) => element(tag), createElement: element, createDocumentFragment: element,
      createTextNode: text => ({ ...element(), textContent: text }),
    },
    window: element(),
    getComputedStyle: () => ({ getPropertyValue: () => '37px', lineHeight: '48px', fontSize: '26px' }),
    requestAnimationFrame(fn) { frames.set(++next, fn); return next; },
    cancelAnimationFrame(id) { frames.delete(id); },
    setInterval(fn) { tick = fn; return 1; },
    setTimeout() { return 1; },
  };
  const saved = new Map(Object.keys(globals).map(k => [k, Object.getOwnPropertyDescriptor(globalThis, k)]));
  Object.assign(globalThis, globals);
  try {
    const app = new WeakKeyApp();
    app.dom.dispMenu.hidden = true;
    app.dom.deckMenu.hidden = true;
    app.keyboard.renderLayout();
    app._bindEvents();
    app._startTickLoop();
    const key = (key, props = {}) => {
      let prevented = false;
      window.onkeydown({ key, target: app.dom.textCanvas, preventDefault() { prevented = true; }, ...props });
      return prevented;
    };
    const frame = now => {
      const callbacks = [...frames.values()];
      frames.clear();
      for (const fn of callbacks) fn(now);
    };
    await run({ app, key, tick, frame, frames, view: app.practiceView });
  } finally {
    for (const [k, descriptor] of saved) {
      if (descriptor) Object.defineProperty(globalThis, k, descriptor);
      else delete globalThis[k];
    }
  }
}
