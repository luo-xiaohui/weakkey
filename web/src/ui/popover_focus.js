// Popovers rebuild their whole DOM after every change. These helpers keep keyboard focus on the
// same control across a rebuild instead of dropping it back to <body>.

function focusables(root) {
  return [...(root?.querySelectorAll?.('button:not([disabled]), select:not([disabled]), input:not([disabled])') || [])];
}

export function focusFirst(root) {
  focusables(root)[0]?.focus({ preventScroll: true });
}

export function rebuildKeepingFocus(root, rebuild) {
  const at = focusables(root).indexOf(document.activeElement);
  rebuild();
  if (at < 0) return;
  const items = focusables(root);
  items[Math.min(at, items.length - 1)]?.focus({ preventScroll: true });
}
