import { EN } from './en.js';
import { ZH } from './zh.js';

const DICTS = { en: EN, zh: ZH };
let currentPref = 'system';
let activeLang = 'en';

export function detectSystemLang() {
  if (typeof navigator !== 'undefined' && navigator.language) {
    return navigator.language.toLowerCase().startsWith('zh') ? 'zh' : 'en';
  }
  return 'en';
}

export function resolveLang(pref = 'system') {
  if (pref === 'en' || pref === 'zh') return pref;
  return detectSystemLang();
}

export function setLanguage(pref = 'system') {
  currentPref = pref;
  activeLang = resolveLang(pref);
  if (typeof document !== 'undefined' && document.documentElement) {
    document.documentElement.lang = activeLang === 'zh' ? 'zh-CN' : 'en';
  }
  return activeLang;
}

export function getLang() {
  return activeLang;
}

export function getLangPref() {
  return currentPref;
}

export function t(key, vars = null) {
  const dict = DICTS[activeLang] || EN;
  let str = dict[key] ?? EN[key] ?? key;
  if (vars) {
    for (const [k, v] of Object.entries(vars)) {
      str = str.replaceAll(`{${k}}`, String(v));
    }
  }
  return str;
}
