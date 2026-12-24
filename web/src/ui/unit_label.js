import { getLang, t } from '../i18n/index.js';

import { capabilities } from '../core/canonical_v3.js';
import { INITIALS_23, FINALS_34, ZERO_INITIAL_ID } from '../core/pinyin_tables.js';

export function secondsPerThousand(val, unit = 'Wpm') {
  const name = unit === 'CpmChars' ? 'metric.saved_per_1k_code' : unit === 'CpmHanzi' ? 'metric.saved_per_1k_chars' : 'metric.saved_per_1k';
  return val.toFixed(1) + ' ' + t(name);
}

export const drillLabelKey = (track) =>
  (track === 'code' ? 'result.drill_lines' : track === 'keys' ? 'result.drill_groups' : 'result.drill_btn');

// Time saved is counted per thousand words or characters. In letter groups every key counts the same, so
// the extra time of one press says it all.
const KEY_SHARE = 4.5 / 26;
export const savedValue = (unit, track) => (track === 'keys' ? unit.savedSecPerK / KEY_SHARE : unit.savedSecPerK);
export const savedSuffix = (track) => (track === 'keys' ? 'ms' : t(savedUnitKey(track)));
export function savedUnitKey(track = 'en') {
  const cap = capabilities(track);
  return track === 'keys' ? 'metric.extra_per_key' : cap.isCode ? 'metric.saved_per_1k_code'
    : cap.isChinese ? 'metric.saved_per_1k_chars' : 'metric.saved_per_1k';
}

export const costKey = (track) =>
  `col.cost_${track === 'keys' ? 'key' : track === 'code' ? 'char' : capabilities(track).isChinese ? 'hanzi' : 'word'}`;

export function formatSavedSec(val, track) {
  if (track === 'keys') return val >= 0.5 ? `${Math.round(val)} ms` : '—';
  if (!Number.isFinite(val) || val <= 0.005) return '—';
  if (val < 0.1) return '<0.1 s';
  return `${val.toFixed(1)} s`;
}

export function modeLabelForTrack(mode, track = 'en') {
  if (!mode || mode === 'all') return t('mode.all');
  if (mode === 'drill') return t('mode.drill');
  if (mode === 'test') return t('mode.test');
  if (mode === 'custom') return t(track === 'code' ? 'mode.code_custom' : 'mode.custom');
  if (track === 'zh-quanpin') return t(mode === 'bigram' ? 'mode.qp_bigram' : 'mode.qp_letter');
  if (track === 'zh-shuangpin') return t(mode === 'bigram' ? 'mode.sp_bigram' : 'mode.sp_letter');
  if (track === 'code') return t(mode === 'bigram' ? 'mode.code_bigram' : 'mode.code_letter');
  if (mode === 'affix') return t('mode.affix');
  if (track === 'keys') return t('mode.keys_letter');
  return t(`mode.${mode}`);
}

// The pacer counts keys. Chinese speed counts characters, so it is converted with the keys this very text needs.
export function paceText(wpm, record) {
  if (!capabilities(record?.track).isChinese) return `${Math.round(wpm)} WPM`;
  return record.units?.length ? t('pacer.about_cpm', { n: Math.round(wpm * 5 * record.units.length / record.text.length) }) : '';
}

// One name for each state on every page. The built-in English deck has no checks, so it uses only four.
// What "no clear weak ..." is about in this kind of practice.
export function weakUnitName(track, mode) {
  const pair = mode === 'bigram';
  return t(`focus.weak_${track === 'code' && !pair ? 'symbol' : track === 'zh-quanpin' && pair ? 'syllable' : pair ? 'pair'
    : (track || 'en') === 'en' ? 'letter' : 'key'}`);
}

export const FOCUS_STATES = ['active', 'rest', 'pending_verify', 'review_due', 'done', 'past'];
const PHASE_STATE = { Active: 'active', Relapsed: 'active', PendingVerify: 'pending_verify', ReviewDue: 'review_due', Done: 'done' };

export function normalizeFocusState(st) {
  if (!st) return null;
  const state = typeof st === 'string' ? st
    : st.flags?.stale ? 'past' : st.flags?.resting ? 'rest' : PHASE_STATE[st.phase] ?? st.status ?? 'active';
  const label = t(`focus.state_${state}`), n = st.checks?.length ?? 0;
  // `full` is for one unit, `label` also names a group of them.
  return { state, label, full: state === 'pending_verify' && typeof st !== 'string' ? `${label} ${n}/6` : label, tip: t(`focus.tip_${state}`, { n }) };
}

export function formatV3UnitLabel(id, track = 'en') {
  if (id?.length === 1 && (track === 'zh-quanpin' || track === 'zh-shuangpin')) {
    return (getLang() === 'zh' ? '按键 ' : 'Key ') + id;
  }
  if (!id || typeof id !== 'string') return '';
  if (id.startsWith('prefix:')) return `${id.slice(7)}-`;
  if (id.startsWith('suffix:')) return `-${id.slice(7)}`;
  if (id.startsWith('root:')) return id.slice(5);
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
    return `${t('zh.diag.final')} ${parts[2] || ''} (${(parts[1] || '').toUpperCase()})`;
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

export function formatShortV3Label(id, track = 'en') {
  if (!id || typeof id !== 'string') return '';
  if (id.length === 1) return track === 'zh-shuangpin' ? id.toUpperCase() : id;
  if (id.startsWith('dim:')) {
    const idx = Number(id.slice(4));
    if (idx >= 0 && idx < INITIALS_23.length) return INITIALS_23[idx];
    if (idx === ZERO_INITIAL_ID) return '∅';
    const fi = idx - ZERO_INITIAL_ID - 1;
    if (fi >= 0 && fi < FINALS_34.length) return FINALS_34[fi];
    return id;
  }
  if (id.startsWith('final:')) {
    const parts = id.split(':');
    return parts[2] || (parts[1] || '').toUpperCase();
  }
  if (id.startsWith('in_syllable:')) return id.slice(12);
  if (id.startsWith('cross_syllable:')) return id.slice(15);
  return formatV3UnitLabel(id, track);
}
