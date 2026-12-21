import { SHUANGPIN_SCHEME_IDS, TRACKS, VALID_TRACK_SCHEMES, capabilities } from '../core/canonical_v3.js';
import { schemeUsesSemicolon } from '../core/pinyin_tables.js';
import { t } from '../i18n/index.js';

const el = (tag, cls, txt) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (txt !== undefined) n.textContent = txt;
  return n;
};
const btn = (cls, txt, fn) => {
  const b = el('button', cls, txt);
  b.type = 'button';
  if (fn) b.addEventListener('click', fn);
  return b;
};
const layoutLbl = (id) => (id === 'colemak' ? t('layout.colemak') : id === 'colemak-dh' ? t('layout.colemak_dh') : id === 'dvorak' ? t('layout.dvorak') : t('layout.qwerty'));
const trackShort = (tr) => (tr==='code'?t('track.code'):tr === 'zh-quanpin' ? t('deck.short.zh-quanpin') : tr === 'zh-shuangpin' ? t('deck.short.zh-shuangpin') : t('deck.short.en'));
const trackFull = (tr) => (tr==='code'?t('track.code'):tr === 'zh-quanpin' ? t('track.zh-quanpin') : tr === 'zh-shuangpin' ? t('track.zh-shuangpin') : t('track.en'));
const schemeLbl = (s) => (s === 'ziranma' ? t('scheme.ziranma') : s === 'microsoft' ? t('scheme.microsoft') : s === 'sogou' ? t('scheme.sogou') : s === 'abc' ? t('scheme.abc') : t('scheme.xiaohe'));

export function formatDeckTriggerLabel(state) {
  const tr = state?.track || 'en';
  if(tr==='code') return {trackBadge:t('track.code'),deckName:(state.schemeId||'code_symbols').slice(5),isSandbox:false};
  const lang = capabilities(tr).isChinese?'zh':'en';
  const id = state?.activeBankId || '';
  const deck = id && Array.isArray(state?.customDecks) ? state.customDecks.find((d) => d.id === id) : null;
  const deckName = deck ? deck.name : (lang === 'zh' ? t('deck.builtin_zh_name') : t('deck.builtin_en_name'));
  return { trackBadge: trackShort(tr), deckName, isSandbox: Boolean(state?.sandboxActive || deck?.sandbox) };
}

export class DeckPicker {
  constructor(opts = {}) {
    this.btnEl = opts.btnEl;
    this.menuEl = opts.menuEl;
    this.onSelectTrack = opts.onSelectTrack || (() => {});
    this.onSelectScheme = opts.onSelectScheme || (() => {});
    this.onSelectDeck = opts.onSelectDeck || (() => {});
    this.onOpenLexicon = opts.onOpenLexicon || (() => {});
    this.state = { track: 'en', schemeId: 'none', activeBankId: '', layout: 'qwerty', customDecks: [], sandboxActive: false };

    this._onBtn = (e) => { e?.stopPropagation?.(); this.toggle(); };
    this._onDoc = (e) => {
      if (this.menuEl.hidden) return;
      if (e?.target && (this.menuEl.contains?.(e.target) || this.btnEl.contains?.(e.target))) return;
      this.close();
    };
    this._onKey = (e) => {
      if (e.key === 'Escape' && !this.menuEl.hidden) { e.preventDefault?.(); this.close(); this.btnEl.focus?.(); }
    };
    this.btnEl?.addEventListener('click', this._onBtn);
    if (typeof document !== 'undefined' && typeof document.addEventListener === 'function') {
      document.addEventListener('click', this._onDoc);
      document.addEventListener('keydown', this._onKey);
    }
    this._renderTrigger();
  }

  destroy() {
    this.btnEl?.removeEventListener('click', this._onBtn);
    if (typeof document !== 'undefined' && typeof document.removeEventListener === 'function') {
      document.removeEventListener('click', this._onDoc);
      document.removeEventListener('keydown', this._onKey);
    }
  }

  updateState(next) {
    this.state = { ...this.state, ...(next || {}) };
    this._renderTrigger();
    if (!this.menuEl.hidden) this._renderPopover();
  }

  isOpen() { return !this.menuEl.hidden; }
  toggle() { if (this.isOpen()) this.close(); else this.open(); }

  open() {
    this._renderPopover();
    this.menuEl.hidden = false;
    this.btnEl?.setAttribute('aria-expanded', 'true');
    const r = this.btnEl?.getBoundingClientRect?.();
    if (r) {
      const top = Math.round(r.bottom + 6);
      const vw = typeof window !== 'undefined' && window.innerWidth ? window.innerWidth : 1200;
      this.menuEl.style.top = `${top}px`;
      this.menuEl.style.left = `${Math.max(8, Math.min(Math.round(r.left), Math.max(8, vw - 348)))}px`;
      this.menuEl.style.maxHeight = `calc(100dvh - ${top}px - 8px)`;
    }
  }

  close() {
    if (this.menuEl.hidden) return;
    this.menuEl.hidden = true;
    this.btnEl?.setAttribute('aria-expanded', 'false');
  }

  _renderTrigger() {
    if (!this.btnEl) return;
    const { trackBadge, deckName, isSandbox } = formatDeckTriggerLabel(this.state);
    const f = document.createDocumentFragment();
    f.append(el('span', 'deck-track-badge', trackBadge), el('span', 'deck-name', deckName));
    if (isSandbox) f.appendChild(el('span', 'deck-sandbox-dot', t('deck.sandbox_tag')));
    f.appendChild(el('span', 'caret', '▾'));
    this.btnEl.replaceChildren(f);
    this.btnEl.title = `${trackFull(this.state.track)} · ${deckName}`;
  }

  _renderPopover() {
    const { track, schemeId, activeBankId, layout, customDecks } = this.state;
    const lang = capabilities(track).isChinese?'zh':track;
    const f = document.createDocumentFragment();

    const gT = el('div', 'mgrp');
    const bar = el('div', 'btns');
    for (const tr of TRACKS) bar.appendChild(btn(`btn btn-sm${track === tr ? ' on' : ''}`, trackFull(tr), () => { if (tr !== track) this.onSelectTrack(tr); }));
    gT.append(el('div', 'mlbl', t('deck.track_label')), bar);
    f.appendChild(gT);

    if(track==='code') {
      for(const id of VALID_TRACK_SCHEMES.code) f.appendChild(btn('btn btn-sm',id.slice(5),()=>this.onSelectScheme(id)));
      this.menuEl.replaceChildren(f);
      return;
    }
    if (track === 'zh-shuangpin') {
      const gS = el('div', 'mgrp');
      const chips = el('div', 'deck-schemes');
      for (const sid of SHUANGPIN_SCHEME_IDS) chips.appendChild(btn(`btn${schemeId === sid ? ' on' : ''}`, schemeLbl(sid), () => { if (sid !== schemeId) this.onSelectScheme(sid); }));
      gS.append(el('div', 'mlbl', t('deck.scheme_label')), chips);
      if (layout && layout !== 'qwerty' && schemeUsesSemicolon(schemeId)) {
        gS.appendChild(el('div', 'deck-warn', t('deck.non_qwerty_semicolon_warn', { layout: layoutLbl(layout) })));
      }
      f.appendChild(gS);
    }

    const gB = el('div', 'mgrp');
    const bRow = btn(`deck-row${!activeBankId ? ' on' : ''}`, undefined, () => { this.onSelectDeck(''); this.close(); });
    const bM = el('span', 'deck-row-main');
    bM.appendChild(el('span', 'deck-row-title', lang === 'zh' ? t('deck.builtin_zh_name') : t('deck.builtin_en_name')));
    bRow.append(bM, el('span', 'deck-row-meta', lang === 'zh' ? t('deck.builtin_zh_meta') : t('deck.builtin_en_meta')));
    gB.append(el('div', 'mlbl', t('deck.builtin_label')), bRow);
    f.appendChild(gB);

    const gC = el('div', 'mgrp');
    gC.appendChild(el('div', 'mlbl', t('deck.my_decks_label')));
    const list = (Array.isArray(customDecks) ? customDecks : []).filter((d) => d.lang === lang);
    if (!list.length) gC.appendChild(el('div', 'deck-empty', t('deck.empty_custom')));
    else {
      const ul = el('div', 'deck-list');
      for (const d of list) {
        const row = btn(`deck-row${activeBankId === d.id ? ' on' : ''}`, undefined, () => { this.onSelectDeck(d.id); this.close(); });
        const main = el('span', 'deck-row-main');
        main.appendChild(el('span', 'deck-row-title', d.name));
        if (d.sandbox) main.appendChild(el('span', 'deck-sandbox-pill', t('deck.sandbox_tag')));
        const n = Array.isArray(d.entries) ? d.entries.length : (d.entryCount || 0);
        row.append(main, el('span', 'deck-row-meta', t('deck.entries_count', { n })));
        ul.appendChild(row);
      }
      gC.appendChild(ul);
    }
    f.appendChild(gC);

    const ft = el('div', 'deck-foot');
    ft.appendChild(btn('btn btn-sm', t('deck.manage_btn'), () => { this.close(); this.onOpenLexicon(); }));
    f.appendChild(ft);
    this.menuEl.replaceChildren(f);
  }
}
