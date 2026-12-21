import { schemeUsesSemicolon } from './pinyin_tables.js';

export const ASCII_26_SIZE = 26;
export const SHUANGPIN_27_SIZE = 27;
export const SEMICOLON_INDEX = 26;
export const INVALID_KEY_INDEX = -1;

export const STABLE_PAIR_SHIFT = 12;
export const STABLE_PAIR_MASK = 0xfff;
export const UNIT_KIND_SHIFT = 24;
export const UNIT_VALUE_MASK = 0xffffff;

export const UNIT_KIND = Object.freeze({
  KEY: 0,
  BIGRAM: 1,
  INITIAL: 2,
  FINAL: 3,
  SYLLABLE: 4,
  KEY_SLOT: 5,
  SP_PAIR: 6,
  CROSS_CHAR: 7,
});

const _CODE_A = 97;
const _CODE_Z = 122;
const _CODE_SEMICOLON = 59;
const _CHARS_27 = Object.freeze(
  Array.from({ length: 26 }, (_, i) => String.fromCharCode(_CODE_A + i)).concat([';'])
);

function _toScalarCode(key) {
  if (typeof key === 'string') {
    if (key.length !== 1) return -1;
    return key.charCodeAt(0);
  }
  if (typeof key === 'number' && Number.isInteger(key) && key >= 0 && key <= 0x10ffff) {
    return key;
  }
  return -1;
}

export function codeKeyId(key) {
  const c=_toScalarCode(key);
  return c===10 || (c>=32 && c<=126) ? c : null;
}

export function packStablePairId(keyA, keyB) {
  const a = typeof keyA === 'string' && keyA.length > 0 ? keyA.codePointAt(0) : keyA;
  const b = typeof keyB === 'string' && keyB.length > 0 ? keyB.codePointAt(0) : keyB;
  return (((a & STABLE_PAIR_MASK) << STABLE_PAIR_SHIFT) | (b & STABLE_PAIR_MASK)) >>> 0;
}

export function unpackStablePairId(stablePairId) {
  return [(stablePairId >>> STABLE_PAIR_SHIFT) & STABLE_PAIR_MASK, stablePairId & STABLE_PAIR_MASK];
}

export function packUnitId(kind, value) {
  return (((kind & 0xff) << UNIT_KIND_SHIFT) | (value & UNIT_VALUE_MASK)) >>> 0;
}

export function unpackUnitKind(unitId) {
  return (unitId >>> UNIT_KIND_SHIFT) & 0xff;
}

export function unpackUnitValue(unitId) {
  return (unitId & UNIT_VALUE_MASK) >>> 0;
}

export class KeyDomain {
  constructor(includesSemicolon,code=false) {
    this.includesSemicolon = Boolean(includesSemicolon);
    this.size = code ? 96 : this.includesSemicolon ? SHUANGPIN_27_SIZE : ASCII_26_SIZE;
    this.pairCount = this.size * this.size;
    Object.freeze(this);
  }

  static ascii26() {
    return _ASCII_26;
  }

  static shuangpin27() {
    return _SHUANGPIN_27;
  }

  static codeAscii95() { return codeDomain; }
  static forScope(track, schemeId) {
    if (track === 'code') return codeDomain;
    if (track === 'zh-shuangpin' && schemeUsesSemicolon(schemeId)) {
      return _SHUANGPIN_27;
    }
    return _ASCII_26;
  }

  indexOf(key) {
    const code = _toScalarCode(key);
    if(this.size===96) return code===10?95:code>=32&&code<=126?code-32:-1;
    if (code >= _CODE_A && code <= _CODE_Z) {
      return code - _CODE_A;
    }
    if (this.includesSemicolon && code === _CODE_SEMICOLON) {
      return SEMICOLON_INDEX;
    }
    return INVALID_KEY_INDEX;
  }

  contains(key) {
    return this.indexOf(key) >= 0;
  }

  isTrackableKey(key) {
    return this.contains(key);
  }

  scalarAt(index) {
    if (!Number.isInteger(index) || index < 0 || index >= this.size) {
      return null;
    }
    if(this.size===96) return String.fromCharCode(this.codePointAt(index));
    return _CHARS_27[index];
  }

  codePointAt(index) {
    if (!Number.isInteger(index) || index < 0 || index >= this.size) {
      return INVALID_KEY_INDEX;
    }
    if(this.size===96) return index===95?10:index+32;
    return index === SEMICOLON_INDEX ? _CODE_SEMICOLON : (_CODE_A + index);
  }

  pairIndexFromIndices(firstIdx, secondIdx) {
    if (
      !Number.isInteger(firstIdx) ||
      !Number.isInteger(secondIdx) ||
      firstIdx < 0 ||
      firstIdx >= this.size ||
      secondIdx < 0 ||
      secondIdx >= this.size
    ) {
      return INVALID_KEY_INDEX;
    }
    return firstIdx * this.size + secondIdx;
  }

  pairIndex(first, second) {
    const i = this.indexOf(first);
    const j = this.indexOf(second);
    if (i < 0 || j < 0) return INVALID_KEY_INDEX;
    return i * this.size + j;
  }

  decodePairIndices(pairIdx) {
    if (!Number.isInteger(pairIdx) || pairIdx < 0 || pairIdx >= this.pairCount) {
      return null;
    }
    const first = Math.floor(pairIdx / this.size);
    const second = pairIdx - first * this.size;
    return [first, second];
  }

  decodePair(pairIdx) {
    const indices = this.decodePairIndices(pairIdx);
    if (!indices) return null;
    return [this.scalarAt(indices[0]), this.scalarAt(indices[1])];
  }
}

const codeDomain=new KeyDomain(true,true);
const _ASCII_26 = new KeyDomain(false);
const _SHUANGPIN_27 = new KeyDomain(true);

export function ascii26() {
  return _ASCII_26;
}

export function shuangpin27() {
  return _SHUANGPIN_27;
}

export function forScope(track, schemeId) {
  return KeyDomain.forScope(track, schemeId);
}

export function isTrackableKey(domainOrTrack, keyOrSchemeId, maybeKey) {
  if (domainOrTrack instanceof KeyDomain) {
    return domainOrTrack.contains(keyOrSchemeId);
  }
  return KeyDomain.forScope(domainOrTrack, keyOrSchemeId).contains(maybeKey);
}
