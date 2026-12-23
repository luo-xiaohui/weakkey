import { bankKey } from '../storage/settings.js';
import { CODE_PACKS } from '../core/code_packs.js';
import { WORDS } from '../core/word_bank.js';
import { ZH_WORDS } from '../core/zh_word_bank.js';
import { capabilities } from '../core/canonical_v3.js';
import { t } from '../i18n/index.js';
import { focusFirst, rebuildKeepingFocus } from './popover_focus.js';

const SVG_NS = 'http://www.w3.org/2000/svg';
const SCHEME_ORDER = ['xiaohe', 'ziranma', 'microsoft', 'sogou', 'abc'];
const CODE_SCHEMES = [
  ['code_symbols', 'deck.code_symbols'],
  ['code_cpp', 'deck.code_cpp'],
  ['code_python', 'deck.code_python'],
  ['code_jsts', 'deck.code_jsts'],
  ['code_java', 'deck.code_java'],
];

const KEY_SCHEMES = [['keys_random', 'scheme.keys_random'], ['keys_smooth', 'scheme.keys_smooth']];

function svgIcon(w, h, d, strokeWidth = 1.6) {
  const svg = document.createElementNS(SVG_NS, 'svg');
  svg.setAttribute('width', String(w));
  svg.setAttribute('height', String(h));
  svg.setAttribute('viewBox', `0 0 ${w} ${h}`);
  svg.setAttribute('fill', 'none');
  svg.setAttribute('aria-hidden', 'true');
  const p = document.createElementNS(SVG_NS, 'path');
  p.setAttribute('d', d);
  p.setAttribute('stroke', 'currentColor');
  p.setAttribute('stroke-width', String(strokeWidth));
  p.setAttribute('stroke-linecap', 'round');
  p.setAttribute('stroke-linejoin', 'round');
  svg.appendChild(p);
  return svg;
}

export function schemeLabel(schemeId) {
  if (schemeId === 'quanpin') return t('scheme.quanpin');
  const codePair = [...CODE_SCHEMES, ...KEY_SCHEMES].find(([id]) => id === schemeId);
  if (codePair) return t(codePair[1]);
  if (SCHEME_ORDER.includes(schemeId)) return t(`scheme.${schemeId}`);
  return schemeId || '';
}

export class DeckPicker {
  constructor(opts, callbacks = null) {
    const cfg = callbacks ? { ...callbacks, btnEl: opts.bDeck || opts.btnEl, menuEl: opts.deckMenu || opts.menuEl } : opts;
    this.btn = cfg.btnEl || cfg.bDeck;
    this.menu = cfg.menuEl || cfg.deckMenu;
    this.onSelectTrack = cfg.onSelectTrack || (() => {});
    this.onSelectScheme = cfg.onSelectScheme || (() => {});
    this.onSelectDeck = cfg.onSelectDeck || (() => {});
    this.onOpenLexicon = cfg.onOpenLexicon || (() => {});
    this._state = {
      track: 'en', schemeId: 'none', activeBankId: '', customDecks: [], demoMode: false,
    };
    this.getState = cfg.getState || (() => this._state);
    this._cat = null; // 'en' | 'zh' | 'code' | 'keys'
    this._outsideBound = false;
    this._onDocClick = (e) => {
      if (!this.isOpen()) return;
      if (this.menu.contains(e.target) || this.btn.contains(e.target)) return;
      this.close();
    };
    this._onKey = (e) => {
      if (e.key === 'Escape' && this.isOpen()) {
        e.preventDefault();
        e.stopPropagation();
        if (typeof e.stopImmediatePropagation === 'function') e.stopImmediatePropagation();
        this.close(true);
      }
    };
    this._onResize = () => { if (this.isOpen()) this._position(); };
    if (this.btn) {
      this.btn.addEventListener('click', (e) => {
        e.stopPropagation();
        if (this.isOpen()) this.close();
        else this.open();
      });
    }
  }

  updateState(next) {
    if (next && typeof next === 'object') {
      this._state = { ...this._state, ...next };
    }
    this.renderTrigger();
    if (this.isOpen()) this.renderMenu();
  }

  isOpen() { return Boolean(this.menu && !this.menu.hidden); }

  _catOf(track) {
    if (track === 'code' || track === 'keys') return track;
    return capabilities(track).isChinese ? 'zh' : 'en';
  }

  _position() {
    if (!this.menu || !this.btn) return;
    const rect = this.btn.getBoundingClientRect();
    const menuW = Math.min(340, (window.innerWidth || 1200) - 16);
    const left = Math.max(8, Math.min(rect.left, (window.innerWidth || 1200) - menuW - 8));
    const top = Math.round(rect.bottom + 6);
    this.menu.style.left = `${left}px`;
    this.menu.style.top = `${top}px`;
    this.menu.style.maxHeight = `calc(100vh - ${top}px - 8px)`;
  }

  open() {
    if (!this.menu || !this.btn) return;
    this._cat = this._catOf(this.getState().track || 'en');
    this.renderMenu();
    this.menu.hidden = false;
    this.btn.setAttribute('aria-expanded', 'true');
    this._position();
    focusFirst(this.menu);
    if (!this._outsideBound) {
      this._outsideBound = true;
      document.addEventListener('click', this._onDocClick);
      document.addEventListener('keydown', this._onKey, true);
      window.addEventListener('resize', this._onResize);
    }
  }

  close(restoreFocus = false) {
    if (!this.menu || !this.btn) return;
    this.menu.hidden = true;
    this.btn.setAttribute('aria-expanded', 'false');
    if (restoreFocus) this.btn.focus({ preventScroll: true });
    if (this._outsideBound) {
      this._outsideBound = false;
      document.removeEventListener('click', this._onDocClick);
      document.removeEventListener('keydown', this._onKey, true);
      window.removeEventListener('resize', this._onResize);
    }
  }

  toggle() { if (this.isOpen()) this.close(); else this.open(); }

  renderTrigger() {
    if (!this.btn) return;
    const { track, schemeId, activeBankId, customDecks } = this.getState();
    const deck = activeBankId ? (customDecks || []).find((d) => bankKey(d) === activeBankId) : null;
    let label = t('deck.builtin_en');
    if (track === 'code') {
      label = `${t('track.code')} · ${schemeLabel(schemeId || 'code_symbols')}`;
    } else if (track === 'keys') {
      label = `${t('track.keys')} · ${schemeLabel(schemeId || 'keys_random')}`;
    } else if (track === 'zh-quanpin') {
      label = deck ? `${t('track.zh-quanpin')} · ${deck.name}` : t('track.zh-quanpin');
    } else if (track === 'zh-shuangpin') {
      const sc = schemeLabel(schemeId || 'xiaohe');
      label = deck ? `${t('track.zh-shuangpin')} · ${sc} · ${deck.name}` : `${t('track.zh-shuangpin')} · ${sc}`;
    } else if (deck) {
      label = `${t('deck.cat_en')} · ${deck.name}`;
    }
    this.btn.replaceChildren();
    const text = document.createElement('span');
    text.className = 'deck-btn-label';
    text.textContent = label;
    const chev = svgIcon(10, 10, 'M2 3.5 L5 6.5 L8 3.5', 1.4);
    chev.classList.add('deck-btn-chev');
    this.btn.append(text, chev);
    this.btn.title = label;
  }

  renderMenu() {
    if (!this.menu) return;
    rebuildKeepingFocus(this.menu, () => this._buildMenu());
  }

  _buildMenu() {
    const { track, schemeId, activeBankId, customDecks, demoMode } = this.getState();
    const cat = this._cat || this._catOf(track || 'en');
    const frag = document.createDocumentFragment();

    // 1. Equal-width switcher: English | Chinese | Code | Letter groups
    const seg = document.createElement('div');
    seg.className = 'btns deck-seg';
    for (const [id, key] of [['en', 'deck.cat_en'], ['zh', 'deck.cat_zh'], ['code', 'deck.cat_code'], ['keys', 'deck.cat_keys']]) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = `btn${cat === id ? ' on' : ''}`;
      b.dataset.trackCat = id;
      b.textContent = t(key);
      b.addEventListener('click', (e) => {
        e.stopPropagation();
        this._cat = id;
        if (id === 'en' && track !== 'en') this.onSelectTrack('en');
        else if (id === 'zh' && !capabilities(track).isChinese) this.onSelectTrack('zh-quanpin');
        else if ((id === 'code' || id === 'keys') && track !== id) this.onSelectTrack(id);
        this.renderMenu();
      });
      seg.appendChild(b);
    }
    frag.appendChild(seg);

    // 2. Scheme / Language chips
    if (cat === 'zh') {
      const grid = document.createElement('div');
      grid.className = 'deck-chips deck-chips-zh';
      const items = [['quanpin', t('scheme.quanpin')], ...SCHEME_ORDER.map((id) => [id, schemeLabel(id)])];
      for (const [id, lbl] of items) {
        const active = (id === 'quanpin' && track === 'zh-quanpin') || (id !== 'quanpin' && track === 'zh-shuangpin' && schemeId === id);
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn deck-chip${active ? ' on' : ''}`;
        b.dataset.scheme = id;
        b.textContent = lbl;
        b.addEventListener('click', (e) => {
          e.stopPropagation();
          if (id === 'quanpin') {
            this.onSelectTrack('zh-quanpin');
          } else {
            if (track !== 'zh-shuangpin') this.onSelectTrack('zh-shuangpin');
            this.onSelectScheme(id);
          }
          this.renderMenu();
        });
        grid.appendChild(b);
      }
      frag.appendChild(grid);
    } else if (cat === 'code' || cat === 'keys') {
      const grid = document.createElement('div');
      grid.className = `deck-chips deck-chips-${cat}`;
      for (const [id, key] of cat === 'code' ? CODE_SCHEMES : KEY_SCHEMES) {
        const active = track === cat && schemeId === id;
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn deck-chip${active ? ' on' : ''}`;
        b.dataset.scheme = id;
        b.textContent = t(key);
        b.addEventListener('click', (e) => {
          e.stopPropagation();
          if (track !== cat) this.onSelectTrack(cat);
          this.onSelectScheme(id);
          this.close();
        });
        grid.appendChild(b);
      }
      frag.appendChild(grid);
    }

    // Letter groups are generated, so there is no deck to list, import or manage.
    if (cat === 'keys') {
      const note = document.createElement('p');
      note.className = 'sub deck-note';
      note.textContent = t(schemeId === 'keys_smooth' ? 'deck.keys_smooth_desc' : 'deck.keys_random_desc');
      frag.appendChild(note);
      this.menu.replaceChildren(frag);
      return;
    }

    // 3. Deck rows
    const list = document.createElement('div');
    list.className = 'deck-list';
    const makeRow = ({ title, count, active, sandbox, onClick }) => {
      const row = document.createElement('button');
      row.type = 'button';
      row.className = `deck-row${active ? ' on' : ''}`;
      const name = document.createElement('span');
      name.className = 'deck-row-name';
      name.textContent = title;
      row.append(name);
      if (sandbox) {
        const iso = document.createElement('span');
        iso.className = 'deck-iso-tag';
        iso.textContent = t('deck.isolated_tag');
        row.appendChild(iso);
      }
      if (count != null) {
        const cnt = document.createElement('span');
        cnt.className = 'deck-row-cnt tnum';
        cnt.textContent = String(count);
        row.appendChild(cnt);
      }
      if (active) {
        const chk = document.createElement('span');
        chk.className = 'deck-row-chk';
        chk.appendChild(svgIcon(12, 12, 'M2 6.5 L4.8 9.3 L10 3.2', 1.7));
        row.appendChild(chk);
      }
      row.addEventListener('click', (e) => { e.stopPropagation(); onClick(); this.close(); });
      return row;
    };

    const builtinCount = cat === 'code'
      ? (CODE_PACKS[schemeId]?.length ?? CODE_PACKS.code_symbols.length)
      : cat === 'zh' ? ZH_WORDS.length : WORDS.length;
    const builtinTitle = cat === 'code'
      ? `${t('deck.builtin_code')} · ${schemeLabel(schemeId || 'code_symbols')}`
      : cat === 'zh' ? t('deck.builtin_zh') : t('deck.builtin_en');
    list.appendChild(makeRow({
      title: builtinTitle,
      count: builtinCount,
      active: !activeBankId && this._catOf(track) === cat,
      sandbox: false,
      onClick: () => {
        if (cat === 'en' && track !== 'en') this.onSelectTrack('en');
        else if (cat === 'zh' && !capabilities(track).isChinese) this.onSelectTrack('zh-quanpin');
        else if (cat === 'code' && track !== 'code') this.onSelectTrack('code');
        this.onSelectDeck('');
      },
    }));

    if (cat !== 'code') {
      const langFilter = cat === 'zh' ? 'zh' : 'en';
      for (const d of (customDecks || []).filter((x) => x.lang === langFilter)) {
        list.appendChild(makeRow({
          title: d.name,
          count: Array.isArray(d.entries) ? d.entries.length : (d.entryCount || 0),
          active: activeBankId === bankKey(d) && this._catOf(track) === cat,
          sandbox: Boolean(d.sandbox),
          onClick: () => {
            if (cat === 'en' && track !== 'en') this.onSelectTrack('en');
            else if (cat === 'zh' && !capabilities(track).isChinese) this.onSelectTrack('zh-quanpin');
            this.onSelectDeck(d.id,d.lang,d.hash);
          },
        }));
      }
    }
    frag.appendChild(list);

    // 4. Footer actions. Code packs are built in, so the code panel only links to the manager.
    const foot = document.createElement('div');
    foot.className = 'deck-foot';
    if (cat !== 'code') {
      const bImp = document.createElement('button');
      bImp.type = 'button';
      bImp.className = 'btn btn-sm primary';
      bImp.textContent = t('deck.import');
      bImp.disabled = Boolean(demoMode);
      bImp.addEventListener('click', (e) => { e.stopPropagation(); this.close(); this.onOpenLexicon('import'); });
      foot.appendChild(bImp);
    }
    const bMgr = document.createElement('button');
    bMgr.type = 'button';
    bMgr.className = 'btn btn-sm';
    bMgr.textContent = t('deck.manage');
    bMgr.addEventListener('click', (e) => { e.stopPropagation(); this.close(); this.onOpenLexicon('manage'); });
    foot.appendChild(bMgr);
    frag.appendChild(foot);

    this.menu.replaceChildren(frag);
  }
}
