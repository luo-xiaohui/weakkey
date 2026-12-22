import { getLang, t } from '../i18n/index.js';

import { INITIALS_23, FINALS_34, ZERO_INITIAL_ID } from '../core/pinyin_tables.js';

export function secondsPerThousand(val,unit='Wpm') {
  const name=unit==='CpmChars'?'metric.saved_per_1k_code':unit==='CpmHanzi'?'metric.saved_per_1k_chars':'metric.saved_per_1k';
  return val.toFixed(1)+' '+t(name);
}

export function formatV3UnitLabel(id,track='en') {
  if(id?.length===1 && (track==='zh-quanpin'||track==='zh-shuangpin'))
    return (getLang()==='zh'?'按键 ':'Key ')+id;
  if (!id || typeof id !== 'string') return '';
  if (id.startsWith('dim:')) {
    const idx = Number(id.slice(4));
    if (idx >= 0 && idx < INITIALS_23.length) return `${t('zh.diag.initial')} ${INITIALS_23[idx]}`;
    if (idx === ZERO_INITIAL_ID) return t('zh.diag.zero_initial');
    const fi = idx - ZERO_INITIAL_ID - 1;
    if (fi >= 0 && fi < FINALS_34.length) return `${t('zh.diag.final')} ${FINALS_34[fi]}`;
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
