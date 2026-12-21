import { isShuangpinSchemeId } from './canonical_v3.js';
import { classifyError } from './keyboard_layout.js';
import {
  KEY_ROLE,
  SHUANGPIN_SCHEMES,
  ZERO_INITIAL_ID,
  encodeShuangpin,
  lookupSyllable,
  schemeFinalKey,
  schemeInitialKey,
} from './pinyin_tables.js';

export const PHONETIC_ERROR_KIND = Object.freeze({
  NONE: 0,
  FLAT_RETROFLEX: 1,
  FRONT_BACK_NASAL: 2,
  INITIAL_NL: 3,
  INITIAL_FH: 4,
  YU_V: 5,
  CROSS_SCHEME: 6,
  SCHEME_VARIANT: 7,
});

export const PHONETIC_ERROR_NAMES = Object.freeze([
  'none',
  'flat_retroflex',
  'front_back_nasal',
  'initial_nl',
  'initial_fh',
  'yu_v',
  'cross_scheme',
  'scheme_variant',
]);

const K = PHONETIC_ERROR_KIND;
const _NAME_TO_KIND = Object.freeze(
  Object.fromEntries(PHONETIC_ERROR_NAMES.map((n, i) => [n, i]))
);
const _FR_PAIR = Object.freeze({ z: 'zh', zh: 'z', c: 'ch', ch: 'c', s: 'sh', sh: 's' });
const _RETROFLEX = new Set(['zh', 'ch', 'sh']);
const _FLAT = new Set(['z', 'c', 's']);
const _FRONT_NASAL = new Set(['an', 'en', 'in', 'ian', 'uan']);
const _BACK_NASAL = new Set(['ang', 'eng', 'ing', 'iang', 'uang']);
const _NASAL_PAIR = Object.freeze({
  an: 'ang', ang: 'an', en: 'eng', eng: 'en', in: 'ing', ing: 'in',
  ian: 'iang', iang: 'ian', uan: 'uang', uang: 'uan',
});
const _YUV_INI = new Set(['j', 'q', 'x', 'y', 'l', 'n']);

export function phoneticErrorKindToString(kind) {
  return typeof kind === 'number' && kind >= 0 && kind < PHONETIC_ERROR_NAMES.length
    ? PHONETIC_ERROR_NAMES[kind]
    : 'none';
}

export function parsePhoneticErrorKind(raw) {
  return typeof raw === 'string' && Object.prototype.hasOwnProperty.call(_NAME_TO_KIND, raw)
    ? _NAME_TO_KIND[raw]
    : null;
}

export function shuangpinSchemeBit(schemeId) {
  const idx = SHUANGPIN_SCHEMES.indexOf(schemeId);
  return idx >= 0 ? 1 << idx : 0;
}

export function shouldCountAsSwap(diag, validOutgoing) {
  return Boolean(diag && !diag.suppressSwap && diag.physical === 'ahead' && validOutgoing);
}

function isValidTypedKey(ch) {
  if (typeof ch !== 'string' || ch.length !== 1) return false;
  const c = ch.charCodeAt(0);
  return (c >= 97 && c <= 122) || c === 59 || c === 32;
}

function done(physical, phoneticId, interferingSchemeMask = 0) {
  const suppressSwap =
    (phoneticId === K.FLAT_RETROFLEX || phoneticId === K.FRONT_BACK_NASAL) &&
    physical === 'ahead';
  return {
    physical,
    phonetic: PHONETIC_ERROR_NAMES[phoneticId],
    phoneticId,
    suppressSwap,
    interferingSchemeMask,
  };
}

function prevSyllableIsFrontNasal(text, pos, prevSyllable) {
  if (pos <= 0 || pos > text.length || text[pos - 1] !== 'n') return false;
  if (prevSyllable) {
    const prev = lookupSyllable(prevSyllable);
    return Boolean(prev && _FRONT_NASAL.has(prev.final));
  }
  let tokStart = pos;
  while (tokStart > 0 && text[tokStart - 1] !== ' ') tokStart--;
  const tok = text.slice(tokStart, pos);
  const exact = lookupSyllable(tok);
  if (exact) return _FRONT_NASAL.has(exact.final);
  for (let len = Math.min(5, tok.length); len >= 2; len--) {
    const cand = lookupSyllable(tok.slice(tok.length - len));
    if (cand) return _FRONT_NASAL.has(cand.final);
  }
  return false;
}

function classifyQuanpin(text, pos, typed, ctx, physical) {
  const syllable = typeof ctx.syllable === 'string' ? ctx.syllable : '';
  const prevSyllable = typeof ctx.prevSyllable === 'string' ? ctx.prevSyllable : '';
  const rawStart = Number.isInteger(ctx.unitStart) ? ctx.unitStart : -1;
  const rawLen = Number.isInteger(ctx.unitLength) ? ctx.unitLength : -1;
  const target = text[pos];

  let uStart = -1;
  let uLen = 0;
  if (rawStart >= 0) {
    uStart = rawStart;
    uLen = rawLen > 0 ? rawLen : syllable.length;
  } else if (target === ' ') {
    uStart = pos;
  } else {
    let s = pos;
    while (s > 0 && text[s - 1] !== ' ') s--;
    let e = pos;
    while (e < text.length && text[e] !== ' ') e++;
    uStart = s;
    uLen = e - s;
  }

  const hasUnit = uStart >= 0 && uLen > 0 && uStart <= pos && uStart + uLen <= text.length && pos < uStart + uLen;
  const offset = hasUnit ? pos - uStart : -1;
  const syl = syllable ? lookupSyllable(syllable) : hasUnit ? lookupSyllable(text.slice(uStart, uStart + uLen)) : null;

  // P1: FlatRetroflex (omitted 'h' or extra 'h')
  if (hasUnit && syl && offset === 1) {
    if (_RETROFLEX.has(syl.initial) && uLen >= 3 && target === 'h' && typed === text[uStart + 2]) {
      return done(physical, K.FLAT_RETROFLEX);
    }
    if (_FLAT.has(syl.initial) && target !== 'h' && typed === 'h') {
      return done(physical, K.FLAT_RETROFLEX);
    }
  }

  // P2: FrontBackNasal (omitted 'g' or extra 'g')
  if (hasUnit && syl && offset === uLen - 1 && target === 'g' && _BACK_NASAL.has(syl.final)) {
    const omittedG = (pos + 1 < text.length && typed === text[pos + 1]) || (pos + 1 === text.length && typed === ' ');
    if (omittedG) return done(physical, K.FRONT_BACK_NASAL);
  }
  if (
    typed === 'g' &&
    target !== 'g' &&
    (target === ' ' || (hasUnit && offset === 0)) &&
    prevSyllableIsFrontNasal(text, pos, prevSyllable)
  ) {
    return done(physical, K.FRONT_BACK_NASAL);
  }

  if (!hasUnit || !syl) return done(physical, K.NONE);

  // P3: InitialNL
  if (offset === 0 && ((syl.initial === 'n' && typed === 'l') || (syl.initial === 'l' && typed === 'n'))) {
    return done(physical, K.INITIAL_NL);
  }
  // P4: InitialFH
  if (offset === 0 && ((syl.initial === 'f' && typed === 'h') || (syl.initial === 'h' && typed === 'f'))) {
    return done(physical, K.INITIAL_FH);
  }
  // P5: YuV
  if (offset === 1) {
    if (target === 'v' && typed === 'u') return done(physical, K.YU_V);
    if (target === 'u' && typed === 'v' && _YUV_INI.has(syl.initial)) return done(physical, K.YU_V);
  }
  return done(physical, K.NONE);
}

function classifyShuangpin(text, pos, typed, scheme, ctx, physical) {
  if (typed === ' ') return done(physical, K.NONE);
  const syllable = typeof ctx.syllable === 'string' ? ctx.syllable : '';
  const rawStart = Number.isInteger(ctx.unitStart) ? ctx.unitStart : -1;
  const rawLen = Number.isInteger(ctx.unitLength) ? ctx.unitLength : -1;
  const target = text[pos];

  let uStart = -1;
  let uLen = 0;
  if (rawStart >= 0) {
    uStart = rawStart;
    uLen = rawLen > 0 ? rawLen : 2;
  } else if (target !== ' ') {
    let s = pos;
    while (s > 0 && text[s - 1] !== ' ') s--;
    let e = pos;
    while (e < text.length && text[e] !== ' ') e++;
    if (e - s === 2) {
      uStart = s;
      uLen = 2;
    }
  }

  if (uStart < 0 || uLen !== 2 || uStart > pos || uStart + 2 > text.length || pos >= uStart + 2) {
    return done(physical, K.NONE);
  }

  const syl = lookupSyllable(syllable);
  const enc = syl ? encodeShuangpin(scheme, syllable) : null;
  if (!syl || !enc) return done(physical, K.NONE);

  const offset = pos - uStart;
  if (target !== (offset === 0 ? enc.key0 : enc.key1)) return done(physical, K.NONE);

  // P1: FlatRetroflex
  if (offset === 0 && enc.role0 === KEY_ROLE.INITIAL) {
    const cIni = _FR_PAIR[syl.initial];
    if (cIni && typed === schemeInitialKey(scheme, cIni)) return done(physical, K.FLAT_RETROFLEX);
  }

  // P2: FrontBackNasal (incl. Microsoft/Sogou n <-> ;)
  if (offset === 1) {
    const cFin = _NASAL_PAIR[syl.final];
    if (cFin) {
      if (syl.initialId === ZERO_INITIAL_ID) {
        const cEnc = encodeShuangpin(scheme, cFin);
        const fKey = schemeFinalKey(scheme, cFin);
        if ((cEnc && typed === cEnc.key1) || (fKey && typed === fKey)) {
          return done(physical, K.FRONT_BACK_NASAL);
        }
      } else if (typed === schemeFinalKey(scheme, cFin)) {
        return done(physical, K.FRONT_BACK_NASAL);
      }
    }
  }

  // P3: InitialNL
  if (offset === 0 && enc.role0 === KEY_ROLE.INITIAL &&
      ((syl.initial === 'n' && typed === 'l') || (syl.initial === 'l' && typed === 'n'))) {
    return done(physical, K.INITIAL_NL);
  }

  // P4: InitialFH
  if (offset === 0 && enc.role0 === KEY_ROLE.INITIAL &&
      ((syl.initial === 'f' && typed === 'h') || (syl.initial === 'h' && typed === 'f'))) {
    return done(physical, K.INITIAL_FH);
  }

  // P5: YuV
  if (offset === 1 && enc.role1 === KEY_ROLE.FINAL) {
    if (syl.final === 'v' && typed === schemeFinalKey(scheme, 'u')) return done(physical, K.YU_V);
    if (syl.final === 'u' && _YUV_INI.has(syl.initial) &&
        (typed === schemeFinalKey(scheme, 'v') || typed === 'v')) {
      return done(physical, K.YU_V);
    }
  }

  // P6: SchemeVariant (e.g. Microsoft lve/nve -> t)
  for (let i = 0; i < enc.alternates.length; i++) {
    const alt = enc.alternates[i];
    if (offset === 0 && typed === alt[0] && alt[1] === enc.key1) return done(physical, K.SCHEME_VARIANT);
    if (offset === 1 && typed === alt[1] && alt[0] === enc.key0) return done(physical, K.SCHEME_VARIANT);
  }

  // P7: CrossScheme (Shuangpin only; exclude SameFinger/Adjacent/Ahead/Repeat/Other)
  if (physical === 'samehand' || physical === 'crosshand') {
    let mask = 0;
    for (let i = 0; i < SHUANGPIN_SCHEMES.length; i++) {
      const other = SHUANGPIN_SCHEMES[i];
      if (other === scheme) continue;
      const oEnc = encodeShuangpin(other, syllable);
      if (oEnc && typed === (offset === 0 ? oEnc.key0 : oEnc.key1)) mask |= 1 << i;
    }
    if (mask !== 0) return done(physical, K.CROSS_SCHEME, mask);
  }

  return done(physical, K.NONE);
}

export function classifyZhError(ctx) {
  const text = ctx && typeof ctx.text === 'string' ? ctx.text : '';
  const pos = ctx && Number.isInteger(ctx.pos) ? ctx.pos : -1;
  const typed = ctx && typeof ctx.typed === 'string' ? ctx.typed : '';
  const layout = (ctx && ctx.layout) || 'qwerty';
  const scheme = (ctx && ctx.scheme) || 'none';

  const physical = classifyError(text, pos, typed, layout);
  if (pos < 0 || pos >= text.length || scheme === 'none' || typed === text[pos] || !isValidTypedKey(typed)) {
    return done(physical, K.NONE);
  }
  if (scheme === 'quanpin') return classifyQuanpin(text, pos, typed, ctx, physical);
  if (isShuangpinSchemeId(scheme)) return classifyShuangpin(text, pos, typed, scheme, ctx, physical);
  return done(physical, K.NONE);
}
