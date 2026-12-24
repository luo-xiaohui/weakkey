import { isAdaptiveSession } from '../core/constants.js';
import { bigramCategory } from '../core/keyboard_layout.js';

export const ERROR_KINDS = ['ahead', 'repeat', 'samefinger', 'adjacent', 'samehand', 'crosshand', 'other'];
export const PHONETIC_GROUPS = ['flat_retroflex', 'front_back_nasal', 'initial_nl', 'initial_fh'];

export function flattenBaseConfusions(confObj) {
  const out = [];
  for (const [expected, inner] of Object.entries(confObj || {})) {
    for (const [typed, count] of Object.entries(inner || {})) {
      if (count > 0) out.push({ pair: `${expected}>${typed}`, expected, typed, count });
    }
  }
  return out.sort((a, b) => b.count - a.count);
}

export function makeInlineBarCell(text, ratio) {
  const wrap = document.createElement('span');
  wrap.className = 'tbl-bar-cell';
  const val = document.createElement('span');
  val.className = 'tnum';
  val.textContent = text;
  const track = document.createElement('span');
  track.className = 'bar-track';
  const bar = document.createElement('span');
  bar.className = 'bar';
  const pct = Math.max(0, Math.min(100, (Number.isFinite(ratio) ? ratio : 0) * 100));
  bar.style.width = `${pct.toFixed(1)}%`;
  track.appendChild(bar);
  wrap.appendChild(track);
  wrap.appendChild(val);
  return wrap;
}

export function probeProgress(sessions, summaries) {
  const probes = sessions.filter(s => isAdaptiveSession(s) && !s.drill)
    .map(s => summaries.get(s.id))
    .filter(m => (m?.hasProbe ?? (m?.probeChars>=20)) && Number.isFinite(m.probeSpeed ?? m.probeWpm) && Number.isFinite(m.probeAcc));
  if (probes.length < 4) return null;
  const k = Math.min(5, Math.floor(probes.length / 2));
  const mean = (items, key) => items.reduce((sum, m) => sum + (key==='probeSpeed' ? m.probeSpeed??m.probeWpm : m[key]), 0) / k;
  const first = probes.slice(0, k), last = probes.slice(-k);
  // Shown to one decimal place, so round first: the change then matches the two figures.
  const tenths = (items, key, scale) => Math.round(mean(items, key) * scale * 10);
  const change = (key, scale) => {
    const from = tenths(first, key, scale), to = tenths(last, key, scale);
    return { from: from / 10, to: to / 10, delta: (to - from) / 10 };
  };
  return { k, speed: change('probeSpeed', 1), acc: change('probeAcc', 100) };
}

export function tableRows(isLetter, agg, imp, minN, trends, layout) {
  const raw = isLetter ? agg.letters : agg.bigrams;
  const model = isLetter ? imp.letters : imp.bigrams;
  const rows = [];
  for (const [key, stat] of Object.entries(raw)) {
    if (stat.n < minN || (isLetter ? !/^[a-z]$/.test(key) : key.length !== 2)) continue;
    const item = model[key];
    const trend = trends.get(key);
    rows.push({
      key, n: stat.n,
      lat: stat.latN ? stat.latSum / stat.latN : null,
      wordStart: stat.sLatN >= 3 ? stat.sLatSum / stat.sLatN : null,
      y: 100 * stat.err / stat.n,
      x: item?.latN > 0 && Number.isFinite(item.exLatSigned) ? item.exLatSigned : null,
      impact: item?.impact ?? 0,
      cat: isLetter ? null : item?.cat ?? bigramCategory(key[0], key[1], layout),
      trend: trend?.change ?? null,
      deltaMs: trend?.deltaMs,
    });
  }
  return rows;
}
