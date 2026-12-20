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
    replaceChildren(...children) { this.children = children; },
    appendChild(child) { this.children.push(child); return child; },
    addEventListener(name, callback) { this['on' + name] = callback; },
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
