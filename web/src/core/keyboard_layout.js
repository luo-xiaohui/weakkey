import { normalizeLayout } from './constants.js';

const FINGER_IDS = [
  'l_pinky',
  'l_ring',
  'l_middle',
  'l_index',
  'r_index',
  'r_middle',
  'r_ring',
  'r_pinky',
  'thumb',
];

const FINGER_HAND = {
  l_pinky: 'left',
  l_ring: 'left',
  l_middle: 'left',
  l_index: 'left',
  r_index: 'right',
  r_middle: 'right',
  r_ring: 'right',
  r_pinky: 'right',
  thumb: 'thumb',
};

const LAYOUT_SPECS = {
  qwerty: {
    id: 'qwerty',
    name: 'QWERTY',
    homeKeys: 'asdfjkl;',
    bumpKeys: 'fj',
    visualRows: [
      '`1234567890-=',
      'qwertyuiop[]\\',
      "asdfghjkl;'",
      'zxcvbnm,./',
    ],
    fingers: {
      l_pinky: '`1qaz',
      l_ring: '2wsx',
      l_middle: '3edc',
      l_index: '45rtfgvb',
      r_index: '67yuhjnm',
      r_middle: '8ik,',
      r_ring: '9ol.',
      r_pinky: "0-=p[]\\;'/",
      thumb: ' ',
    },
  },
  colemak: {
    id: 'colemak',
    name: 'Colemak',
    homeKeys: 'arstneio',
    bumpKeys: 'tn',
    visualRows: [
      '`1234567890-=',
      'qwfpgjluy;[]\\',
      "arstdhneio'",
      'zxcvbkm,./',
    ],
    fingers: {
      l_pinky: '`1qaz',
      l_ring: '2wrx',
      l_middle: '3fsc',
      l_index: '45pgtdvb',
      r_index: '67jlhnkm',
      r_middle: '8ue,',
      r_ring: '9yi.',
      r_pinky: "0-=;[]\\o'/",
      thumb: ' ',
    },
  },
  'colemak-dh': {
    id: 'colemak-dh',
    name: 'Colemak-DH',
    homeKeys: 'arstneio',
    bumpKeys: 'tn',
    visualRows: [
      '`1234567890-=',
      'qwfpbjluy;[]\\',
      "arstgmneio'",
      'xcdvzkh,./',
    ],
    fingers: {
      l_pinky: '`1qa',
      l_ring: '2wrx',
      l_middle: '3fsc',
      l_index: '45pbtgdvz',
      r_index: '67jlmnhk',
      r_middle: '8ue,',
      r_ring: '9yi.',
      r_pinky: "0-=;[]\\o'/",
      thumb: ' ',
    },
  },
  dvorak: {
    id: 'dvorak',
    name: 'Dvorak',
    homeKeys: 'aoeuhtns',
    bumpKeys: 'uh',
    visualRows: [
      '`1234567890[]',
      "',.pyfgcrl/=\\",
      'aoeuidhtns-',
      ';qjkxbmwvz',
    ],
    fingers: {
      l_pinky: "`1'a;",
      l_ring: '2,oq',
      l_middle: '3.ej',
      l_index: '45pyuikx',
      r_index: '67fgdhbm',
      r_middle: '8ctw',
      r_ring: '9rnv',
      r_pinky: '0[]l/=\\s-z',
      thumb: ' ',
    },
  },
};

const COMPILED = {};

for (const [id, spec] of Object.entries(LAYOUT_SPECS)) {
  const keyToFinger = new Map();
  for (const fingerId of FINGER_IDS) {
    const keys = spec.fingers[fingerId] || '';
    for (const ch of keys) {
      keyToFinger.set(ch, {
        finger: fingerId,
        hand: FINGER_HAND[fingerId],
      });
    }
  }
  const keyToCoord = new Map();
  spec.visualRows.forEach((row, r) => {
    for (let c = 0; c < row.length; c++) {
      keyToCoord.set(row[c], [r, c]);
    }
  });
  keyToCoord.set(' ', [4, 0]);
  COMPILED[id] = {
    ...spec,
    keyToFinger,
    keyToCoord,
  };
}

export function getLayoutSpec(layoutId = 'qwerty') {
  return COMPILED[normalizeLayout(layoutId)];
}

export function fingerInfoOf(ch, layoutId = 'qwerty') {
  if (!ch || ch.length !== 1) return null;
  const spec = getLayoutSpec(layoutId);
  return spec.keyToFinger.get(unshift(ch)) || null;
}

const OFFSETS = [0, 6, 7, 9];
const SHIFTED = '~!@#$%^&*()_+{}|:"<>?';
const PLAIN = "`1234567890-=[]\\;',./";

export function unshift(ch) {
  if (!ch || ch.length !== 1 || ch.charCodeAt(0) > 127) return '';
  if (ch >= 'A' && ch <= 'Z') return ch.toLowerCase();
  const i = SHIFTED.indexOf(ch);
  return i < 0 ? ch : PLAIN[i];
}

export function areAdjacent(a, b, layoutId = 'qwerty') {
  const { keyToCoord } = getLayoutSpec(layoutId);
  const ca = keyToCoord.get(unshift(a));
  const cb = keyToCoord.get(unshift(b));
  if (!ca || !cb || ca[0] === 4 || cb[0] === 4 || Math.abs(ca[0] - cb[0]) > 1) return false;
  const dx = Math.abs(4 * (ca[1] - cb[1]) + OFFSETS[ca[0]] - OFFSETS[cb[0]]);
  return ca[0] === cb[0] ? dx === 4 : dx <= 4;
}

export function relation(a, b, layoutId = 'qwerty') {
  if (a === ' ' || b === ' ') return 'space';
  const first = fingerInfoOf(a, layoutId);
  const second = fingerInfoOf(b, layoutId);
  if (!first || !second) return 'unknown';
  if (unshift(a) === unshift(b)) return 'samekey';
  if (first.finger === second.finger) return 'samefinger';
  if (areAdjacent(a, b, layoutId)) return 'adjacent';
  return first.hand === second.hand ? 'samehand' : 'crosshand';
}

export function bigramCategory(a, b, layoutId = 'qwerty') {
  if (a === b && a) return 'same';
  if (a === ' ' || b === ' ') return 'alt';
  const first = fingerInfoOf(a, layoutId);
  const second = fingerInfoOf(b, layoutId);
  if (!first || !second) return 'alt';
  if (unshift(a) === unshift(b)) return 'same';
  if (first.finger === second.finger) return 'finger';
  return first.hand === second.hand ? 'hand' : 'alt';
}

export function classifyError(text, pos, typed, layoutId = 'qwerty') {
  if (pos < 0 || pos >= text.length) return 'other';
  if (pos + 1 < text.length && typed === text[pos + 1]) return 'ahead';
  if (pos > 0 && typed === text[pos - 1]) return 'repeat';
  const kind = relation(text[pos], typed, layoutId);
  return ['unknown', 'samekey', 'space'].includes(kind) ? 'other' : kind;
}

const RELATION_TIE_ORDER = ['samefinger', 'adjacent', 'samehand', 'crosshand', 'samekey', 'space', 'unknown'];

export function relationKind(target, typed, meta, layoutId = 'qwerty') {
  let primary = relation(target, typed, layoutId);
  if (meta?.relations && typeof meta.relations === 'object') {
    let bestCount = -1;
    for (const relKey of RELATION_TIE_ORDER) {
      const cnt = meta.relations[relKey];
      if (typeof cnt === 'number' && cnt > bestCount) {
        bestCount = cnt;
        primary = relKey;
      }
    }
    for (const [relKey, cnt] of Object.entries(meta.relations)) {
      if (typeof cnt === 'number' && cnt > bestCount) {
        bestCount = cnt;
        primary = relKey;
      }
    }
  }
  const aheadHeavy = Boolean(meta && meta.n > 0 && meta.ahead / meta.n >= 0.5);
  return { primary, aheadHeavy };
}

export function encodeChar(ch) {
  if (ch === ' ') return 'space';
  if (ch === '\b') return 'backspace';
  return ch || '';
}

export function visibleChar(ch, lang = 'zh') {
  if (ch === ' ') return lang === 'en' ? 'Space' : '空格';
  if (ch === '\n') return lang === 'en' ? 'Enter' : '回车';
  if (ch === '\b') return lang === 'en' ? 'Backspace' : '回删';
  return ch || '';
}

export function wordAt(text, pos) {
  if (pos < 0 || pos > text.length) return '空格';
  let first = pos;
  let last = pos;
  while (first > 0 && text[first - 1] !== ' ') first--;
  while (last < text.length && text[last] !== ' ') last++;
  return last > first ? text.slice(first, last) : '空格';
}

export function buildAnsiRows(layoutId = 'qwerty', platform = 'mac') {
  const spec = getLayoutSpec(layoutId);
  const isWin = platform === 'windows';
  const mkKey = (ch) => ({
    label: ch,
    key: ch,
    w: 1,
    home: spec.bumpKeys.includes(ch),
    homeRow: spec.homeKeys.includes(ch),
    special: false,
  });

  const row0 = [...spec.visualRows[0]].map(mkKey);
  row0.push({ label: isWin ? 'Backspace' : 'delete', key: '\b', w: 1.5, special: true });

  const row1 = [{ label: isWin ? 'Tab' : 'tab', key: null, w: 1.5, special: true }];
  row1.push(...[...spec.visualRows[1]].map(mkKey));

  const row2 = [{ label: isWin ? 'Caps' : 'caps lock', key: null, w: 1.8, special: true }];
  row2.push(...[...spec.visualRows[2]].map(mkKey));
  row2.push({ label: isWin ? 'Enter' : 'return', key: null, w: 1.8, special: true });

  const row3 = [{ label: isWin ? 'Shift' : 'shift', key: null, w: 2.3, special: true }];
  row3.push(...[...spec.visualRows[3]].map(mkKey));
  row3.push({ label: isWin ? 'Shift' : 'shift', key: null, w: 2.3, special: true });

  const row4 = isWin
    ? [
        { label: 'Ctrl', key: null, w: 1.5, special: true },
        { label: 'Win', key: null, w: 1.25, special: true },
        { label: 'Alt', key: null, w: 1.25, special: true },
        { label: 'Space', key: ' ', w: 6.5, special: false },
        { label: 'Alt', key: null, w: 1.25, special: true },
        { label: 'Fn', key: null, w: 1.25, special: true },
        { label: 'Ctrl', key: null, w: 1.5, special: true },
      ]
    : [
        { label: 'fn', key: null, w: 1, special: true },
        { label: '⌃', key: null, w: 1, special: true },
        { label: '⌥', key: null, w: 1, special: true },
        { label: '⌘', key: null, w: 1.25, special: true },
        { label: ' ', key: ' ', w: 5.2, special: false },
        { label: '⌘', key: null, w: 1.25, special: true },
        { label: '⌥', key: null, w: 1, special: true },
        { label: '←', key: null, w: 1, special: true },
        { label: '↑↓', key: null, w: 1, special: true },
        { label: '→', key: null, w: 1, special: true },
      ];

  return [row0, row1, row2, row3, row4];
}

export function physicalLeaf(a, b, layout = 'qwerty') {
  const x = fingerInfoOf(a, layout), y = fingerInfoOf(b, layout);
  if (!x || !y || x.hand === 'thumb' || y.hand === 'thumb') return -1;
  if (a === b) return 0;
  const rows = getLayoutSpec(layout).visualRows;
  const d = Math.min(2, Math.abs(rows.findIndex(r => r.includes(a)) - rows.findIndex(r => r.includes(b))));
  if (x.hand !== y.hand) return 10 + d;
  if (x.finger === y.finger) return 1 + d;
  return 4 + 2*d + Number((FINGER_IDS.indexOf(x.finger) < FINGER_IDS.indexOf(y.finger)) !== (x.hand === 'left'));
}
export const leafCategory = leaf => leaf === 0 ? 0 : leaf < 4 ? 1 : leaf < 10 ? 2 : 3;
