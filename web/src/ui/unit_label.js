import { getLang, t } from '../i18n/index.js';

const ZH_INITIALS = ['b','p','m','f','d','t','n','l','g','k','h','j','q','x','zh','ch','sh','r','z','c','s','y','w'];
const ZH_FINALS = ['a','o','e','i','u','v','ai','ei','ui','ao','ou','iu','ie','ve','er','an','en','in','un','vn','ang','eng','ing','ong','ia','iao','ian','iang','iong','ua','uo','uai','uan','uang'];

export function formatV3UnitLabel(id) {
  if (!id || typeof id !== 'string') return '';
  if (id.startsWith('dim:')) {
    const idx = Number(id.slice(4));
    if (idx >= 0 && idx < ZH_INITIALS.length) return `${t('zh.diag.initial')} ${ZH_INITIALS[idx]}`;
    if (idx === ZH_INITIALS.length) return t('zh.diag.zero_initial');
    const fi = idx - ZH_INITIALS.length - 1;
    if (fi >= 0 && fi < ZH_FINALS.length) return `${t('zh.diag.final')} ${ZH_FINALS[fi]}`;
    return id;
  }
  if (id.startsWith('syl:')) return id.slice(4);
  if (id.startsWith('sym:')) return id.slice(4);
  if (id.startsWith('cpair:')) return id.slice(6);
  if (id.startsWith('shift:')) {
    const side = id.slice(6);
    const zh = getLang() === 'zh';
    if (side === 'L') return zh ? '左 Shift' : 'L-Shift';
    if (side === 'R') return zh ? '右 Shift' : 'R-Shift';
    if (side === 'same_hand') return zh ? '同手 Shift' : 'Same-hand Shift';
    return side;
  }
  if (id.startsWith('final:')) {
    const parts = id.split(':');
    return `${(parts[1] || '').toUpperCase()} · ${parts[2] || ''}`;
  }
  if (id.startsWith('in_syllable:')) {
    const pair = id.slice(12);
    return pair.length === 2 ? `${pair[0]}→${pair[1]}` : pair;
  }
  if (id.startsWith('cross_syllable:')) {
    const pair = id.slice(15);
    return pair.length === 2 ? `${pair[0]} → ${pair[1]}` : pair;
  }
  return id;
}
