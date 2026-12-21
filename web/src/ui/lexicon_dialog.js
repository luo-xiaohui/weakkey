import {
  EXPORT_FORMATS,
  computeEffectiveFrequencies,
  exportBuiltinTemplate,
  exportWordBankCsvBom,
  exportWordBankPackJson,
  exportWordBankTsv,
  normalizePinyinReading,
  parseWordlistPreview,
} from '../core/wordlist_codec.js';
import { FREQ_MODES } from '../core/canonical_v3.js';
import { lookupSyllable } from '../core/pinyin_tables.js';
import { t } from '../i18n/index.js';

const POLY_LIMIT = 80;
const el = (tag, cls, txt) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (txt !== undefined) n.textContent = txt;
  return n;
};
const btn = (cls, txt, fn, dis = false) => {
  const b = el('button', cls, txt);
  b.type = 'button';
  if (dis) b.disabled = true;
  if (fn) b.addEventListener('click', fn);
  return b;
};
const dl = (name, body, mime) => {
  const url = URL.createObjectURL(new Blob([body], { type: mime }));
  const a = el('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
};
const slugify = (s) => String(s || 'wordlist').trim().replace(/[^\w\u4e00-\u9fff-]+/g, '_').slice(0, 48) || 'wordlist';
const freqLbl = (m) => (m === 'auto' ? t('lexicon.freq.auto') : m === 'bank_only' ? t('lexicon.freq.bank_only') : t('lexicon.freq.general'));
const kindLbl = (k) => (k === 'corpus' ? t('lexicon.kind.corpus') : t('lexicon.kind.list'));
const langLbl = (l) => (l === 'zh' ? t('lex.wiz.lang_zh') : t('lex.wiz.lang_en'));
const mkWiz = () => ({ step: 1, rawText: '', name: '', overrideLang: '', overrideKind: '', polyphoneOverrides: {}, sandbox: false, preview: null, error: '' });

export class LexiconDialog {
  constructor(dialogEl, opts = {}) {
    this.el = dialogEl;
    this.getCustomDecks = opts.getCustomDecks || (() => []);
    this.getActiveBankId = opts.getActiveBankId || (() => '');
    this.getCurrentLang = opts.getCurrentLang || (() => 'en');
    this.onSaveDeck = opts.onSaveDeck || (async () => {});
    this.onUpdateDeck = opts.onUpdateDeck || (async () => {});
    this.onDeleteDeck = opts.onDeleteDeck || (async () => {});
    this.onSelectDeck = opts.onSelectDeck || (() => {});
    this.view = 'manage';
    this.selectedId = 'builtin-en';
    this.deleteArmedId = null;
    this.wiz = mkWiz();
  }

  open({ initialMode = 'manage', selectedId = null, lang = null } = {}) {
    this.view = initialMode === 'wizard' ? 'wizard' : 'manage';
    this.deleteArmedId = null;
    if (this.view === 'wizard') {
      this.wiz = mkWiz();
      if (lang === 'en' || lang === 'zh') this.wiz.overrideLang = lang;
    } else {
      const l = lang || this.getCurrentLang();
      this.selectedId = selectedId || this.getActiveBankId() || (l === 'zh' ? 'builtin-zh' : 'builtin-en');
    }
    this._render();
    if (!this.el.open) this.el.showModal();
  }

  openImportWizard({ lang = null } = {}) { this.open({ initialMode: 'wizard', lang }); }
  close() { if (this.el.open) this.el.close(); }
  refresh() { if (this.el.open) this._render(); }

  _runPreflight() {
    const w = this.wiz;
    if (!w.rawText.trim()) { w.error = t('lex.wiz.err_empty'); w.preview = null; return false; }
    const p = parseWordlistPreview(w.rawText, {
      name: w.name.trim() || undefined,
      overrideLang: w.overrideLang || undefined,
      overrideKind: w.overrideKind || undefined,
      polyphoneOverrides: w.polyphoneOverrides,
      sandbox: w.sandbox,
      createdAtMs: Date.now(),
    });
    w.preview = p;
    if (p.error === 'input_exceeds_max_bytes') { w.error = t('lex.wiz.err_too_large'); return false; }
    if (p.validEntries <= 0) { w.error = t('lex.wiz.err_no_valid'); return false; }
    if (!w.name.trim() && p.wordBankRecord.name) w.name = p.wordBankRecord.name;
    w.error = '';
    return true;
  }

  _render() {
    this.el.replaceChildren();
    const head = el('div', 'row2');
    head.style.justifyContent = 'space-between';
    head.append(el('h2', '', this.view === 'wizard' ? t('lex.wiz.title') : t('lex.title')), btn('btn btn-sm', '×', () => this.close()));
    this.el.appendChild(head);
    if (this.view === 'wizard') this._renderWizard();
    else this._renderManager();
  }

  _renderManager() {
    const decks = this.getCustomDecks() || [];
    const activeId = this.getActiveBankId() || '';
    const split = el('div', 'lex-split');
    const sb = el('div', 'lex-sidebar');
    sb.append(
      btn('btn primary', t('lex.new_import'), () => { this.view = 'wizard'; this.wiz = mkWiz(); this._render(); }),
      el('div', 'lex-group-hdr', t('lex.builtin_group'))
    );
    for (const [id, name] of [['builtin-en', t('deck.builtin_en_name')], ['builtin-zh', t('deck.builtin_zh_name')]]) {
      const b = btn(`lex-item${this.selectedId === id ? ' on' : ''}`, undefined, () => { this.selectedId = id; this.deleteArmedId = null; this._render(); });
      b.append(el('span', 'lex-item-name', name), el('span', 'tag', t('lex.readonly_badge')));
      sb.appendChild(b);
    }
    sb.appendChild(el('div', 'lex-group-hdr', t('lex.custom_group')));
    const cl = el('div', 'lex-list');
    if (!decks.length) cl.appendChild(el('div', 'deck-empty', t('lex.empty_custom')));
    else for (const d of decks) {
      const b = btn(`lex-item${this.selectedId === d.id ? ' on' : ''}`, undefined, () => { this.selectedId = d.id; this.deleteArmedId = null; this._render(); });
      b.appendChild(el('span', 'lex-item-name', d.name));
      if (d.sandbox) b.appendChild(el('span', 'deck-sandbox-pill', t('deck.sandbox_tag')));
      cl.appendChild(b);
    }
    sb.appendChild(cl);
    split.appendChild(sb);

    const dt = el('div', 'lex-detail');
    if (this.selectedId === 'builtin-en' || this.selectedId === 'builtin-zh') {
      const lang = this.selectedId === 'builtin-zh' ? 'zh' : 'en';
      const tr = el('div', 'row2');
      const h4 = el('h4', '', lang === 'zh' ? t('deck.builtin_zh_name') : t('deck.builtin_en_name'));
      h4.style.margin = '0';
      tr.append(h4, el('span', 'tag', t('lex.readonly_badge')));
      const isCur = !activeId && this.getCurrentLang() === lang;
      const ar = el('div', 'row2');
      ar.appendChild(btn(`btn${isCur ? ' on' : ' primary'}`, isCur ? t('lex.active_badge') : t('lex.set_active'), () => { this.onSelectDeck({ bankId: '', lang }); this.close(); }, isCur));
      const tpl = el('div', 'row2');
      tpl.append(
        btn('btn btn-sm', t('lex.export_tsv'), () => dl(`weakkey-builtin-${lang}.tsv`, exportBuiltinTemplate(lang, EXPORT_FORMATS.TSV), 'text/tab-separated-values;charset=utf-8')),
        btn('btn btn-sm', t('lex.export_csv'), () => dl(`weakkey-builtin-${lang}.csv`, exportBuiltinTemplate(lang, EXPORT_FORMATS.CSV_BOM), 'text/csv;charset=utf-8'))
      );
      dt.append(tr, el('p', '', lang === 'zh' ? t('deck.builtin_zh_meta') : t('deck.builtin_en_meta')), ar, el('h4', '', t('lex.export_template')), tpl);
    } else {
      const deck = decks.find((d) => d.id === this.selectedId);
      if (!deck) { this.selectedId = 'builtin-en'; this._render(); return; }
      const nr = el('div', 'row2');
      const inp = el('input', 'lex-input');
      inp.type = 'text';
      inp.value = deck.name || '';
      inp.placeholder = t('lex.rename_ph');
      nr.append(inp, btn('btn btn-sm', t('lex.save_name'), async () => {
        const v = inp.value.trim();
        if (!v || v === deck.name) return;
        if(await this.onUpdateDeck(deck.id, { name: v })===false) return;
        this._render();
      }));
      const n = Array.isArray(deck.entries) ? deck.entries.length : (deck.entryCount || 0);
      const prov = computeEffectiveFrequencies(deck, deck.freqMode || 'general').provenance;
      const seg = el('div', 'mseg');
      for (const fm of FREQ_MODES) {
        const dis = fm === 'bank_only' && !prov.bankOnlyAllowed;
        const on = (deck.freqMode || 'general') === fm;
        const b = btn(`btn${on ? ' on' : ''}`, freqLbl(fm), async () => {
          if (dis || on) return;
          if(await this.onUpdateDeck(deck.id, { freqMode: fm })===false) return;
          this._render();
        }, dis);
        if (dis) b.title = t('lex.bank_only_disabled_tip');
        seg.appendChild(b);
      }
      const sbLbl = el('label', 'chk-row');
      const sbChk = el('input');
      sbChk.type = 'checkbox';
      sbChk.checked = Boolean(deck.sandbox);
      sbChk.addEventListener('change', async () => { if(await this.onUpdateDeck(deck.id, { sandbox: sbChk.checked })===false) return; this._render(); });
      sbLbl.append(sbChk, el('span', '', t('lex.sandbox_label')));

      const isCur = activeId === deck.id;
      const armed = this.deleteArmedId === deck.id;
      const ar = el('div', 'row2');
      ar.append(
        btn(`btn${isCur ? ' on' : ' primary'}`, isCur ? t('lex.active_badge') : t('lex.set_active'), () => { this.onSelectDeck({ bankId: deck.id, lang: deck.lang }); this.close(); }, isCur),
        btn(`btn danger${armed ? ' armed' : ''}`, armed ? t('lex.delete_confirm') : t('lex.delete'), async () => {
          if (!armed) { this.deleteArmedId = deck.id; this._render(); return; }
          if(await this.onDeleteDeck(deck.id)===false) return;
          this.deleteArmedId = null;
          this.selectedId = deck.lang === 'zh' ? 'builtin-zh' : 'builtin-en';
          this._render();
        })
      );
      const s = slugify(deck.name);
      const er = el('div', 'row2');
      er.append(
        btn('btn btn-sm', t('lex.export_tsv'), () => dl(`${s}.tsv`, exportWordBankTsv(deck), 'text/tab-separated-values;charset=utf-8')),
        btn('btn btn-sm', t('lex.export_csv'), () => dl(`${s}.csv`, exportWordBankCsvBom(deck), 'text/csv;charset=utf-8')),
        btn('btn btn-sm', t('lex.export_json'), () => dl(`${s}.wkpack.json`, exportWordBankPackJson(deck), 'application/json'))
      );
      dt.append(
        nr,
        el('div', 'sub', t('lex.meta_line', { lang: langLbl(deck.lang), kind: kindLbl(deck.kind), entries: n, tokens: deck.tokenCount || n })),
        el('div', 'mlbl', t('lex.freq_label')),
        seg,
        el('div', 'lex-prov', prov.effectiveMode === 'general' ? t('lex.prov_general') : t('lex.prov_line', { name: prov.sourceName || deck.name, tokens: prov.tokenCount, pct: Math.round(prov.shrinkagePct) })),
        sbLbl,
        el('div', 'sub', t('lex.sandbox_desc')),
        ar,
        el('div', 'mlbl', t('lex.export_deck')),
        er
      );
    }
    split.appendChild(dt);
    this.el.appendChild(split);
  }

  _renderWizard() {
    const w = this.wiz;
    const st = el('div', 'lex-steps');
    [t('lex.wiz.step1'), t('lex.wiz.step2'), t('lex.wiz.step3'), t('lex.wiz.step4')].forEach((lbl, i) => {
      const k = i + 1;
      st.appendChild(el('span', `lex-step${w.step === k ? ' on' : w.step > k ? ' done' : ''}`, lbl));
    });
    this.el.appendChild(st);
    if (w.error) this.el.appendChild(el('div', 'banner', w.error));
    if (w.step === 1) this._wiz1();
    else if (w.step === 2) this._wiz2();
    else if (w.step === 3) this._wiz3();
    else this._wiz4();
  }

  _wiz1() {
    const w = this.wiz;
    const fi = el('input');
    fi.type = 'file';
    fi.accept = '.txt,.tsv,.csv,.json,text/plain,text/csv,application/json';
    fi.hidden = true;
    const load = async (f) => {
      if (!f) return;
      w.rawText = await f.text();
      if (!w.name.trim()) w.name = f.name.replace(/\.[^.]+$/, '');
      w.error = '';
      this._render();
    };
    fi.addEventListener('change', () => { if (fi.files?.[0]) load(fi.files[0]); fi.value = ''; });
    const drop = el('div', 'dropzone', t('lex.wiz.drop_hint'));
    drop.addEventListener('click', () => fi.click());
    drop.addEventListener('dragover', (e) => { e.preventDefault(); drop.classList.add('dragover'); });
    drop.addEventListener('dragleave', () => drop.classList.remove('dragover'));
    drop.addEventListener('drop', (e) => { e.preventDefault(); drop.classList.remove('dragover'); if (e.dataTransfer?.files?.[0]) load(e.dataTransfer.files[0]); });
    const inp = el('input', 'lex-input');
    inp.type = 'text';
    inp.style.width = '100%';
    inp.value = w.name;
    inp.placeholder = t('lex.wiz.deck_name_ph');
    inp.addEventListener('input', () => { w.name = inp.value; });
    const ta = el('textarea', 'custom-textarea');
    ta.value = w.rawText;
    ta.placeholder = t('lex.wiz.paste_ph');
    ta.addEventListener('input', () => { w.rawText = ta.value; w.error = ''; });
    this.el.append(fi, drop, el('h4', '', t('lex.wiz.deck_name')), inp, el('h4', '', t('lex.wiz.paste_label')), ta);
    this._wizFoot(t('lex.wiz.cancel'), () => { this.view = 'manage'; this._render(); }, t('lex.wiz.next'), () => { if (this._runPreflight()) w.step = 2; this._render(); });
  }

  _wiz2() {
    const w = this.wiz;
    const p = w.preview;
    if (!p) { w.step = 1; this._render(); return; }
    const g = el('div', 'lex-grid4');
    for (const [l, v] of [
      [t('lex.wiz.stat_format'), p.detectedFormat],
      [t('lex.wiz.stat_valid'), String(p.validEntries)],
      [t('lex.wiz.stat_skipped'), String(p.skippedCount)],
      [t('lex.wiz.stat_coverage'), `${Math.round(p.coverageRatio * 100)}%`],
    ]) {
      const c = el('div', 'lex-stat-card');
      c.append(el('div', 'v', v), el('div', 'l', l));
      g.appendChild(c);
    }
    this.el.appendChild(g);
    if (p.deduplicatedCount > 0) this.el.appendChild(el('p', '', t('lex.wiz.dedup_note', { n: p.deduplicatedCount })));
    if (p.unmappedLines.length > 0) this.el.appendChild(el('div', 'deck-warn', t('lex.wiz.unmapped_warn', { n: p.unmappedLines.length })));
    const sL = el('div', 'mseg');
    for (const lg of ['en', 'zh']) sL.appendChild(btn(`btn${p.detectedLang === lg ? ' on' : ''}`, langLbl(lg), () => { w.overrideLang = lg; w.polyphoneOverrides = {}; this._runPreflight(); this._render(); }));
    const sK = el('div', 'mseg');
    for (const kd of ['list', 'corpus']) sK.appendChild(btn(`btn${p.detectedKind === kd ? ' on' : ''}`, kindLbl(kd), () => { w.overrideKind = kd; this._runPreflight(); this._render(); }));
    this.el.append(el('h4', '', t('lex.wiz.lang_label')), sL, el('h4', '', t('lex.wiz.kind_label')), sK);
    this._wizFoot(t('lex.wiz.back'), () => { w.step = 1; this._render(); }, t('lex.wiz.next'), () => { if (this._runPreflight()) w.step = 3; this._render(); });
  }

  _wiz3() {
    const w = this.wiz;
    const p = w.preview;
    if (!p) { w.step = 1; this._render(); return; }
    const items = p.ambiguousItems || [];
    const hdr = el('div', 'row2');
    hdr.style.justifyContent = 'space-between';
    const h4 = el('h4', '', t('lex.wiz.poly_title'));
    h4.style.margin = '0';
    hdr.appendChild(h4);
    if (items.length) hdr.appendChild(btn('btn btn-sm', t('lex.wiz.poly_accept_all'), () => {
      for (const it of items) w.polyphoneOverrides[`${it.word}@${it.charIndex}`] = it.recommendedPinyin;
      this._runPreflight();
      this._render();
    }));
    this.el.append(hdr, el('p', '', items.length ? t('lex.wiz.poly_desc', { n: items.length }) : t('lex.wiz.poly_none')));
    if (items.length) {
      const list = el('div', 'lex-poly-list');
      for (const it of items.slice(0, POLY_LIMIT)) {
        const key = `${it.word}@${it.charIndex}`;
        const cur = w.polyphoneOverrides[key] || it.recommendedPinyin;
        const row = el('div', 'lex-poly-row');
        const wd = el('span', 'lex-poly-word');
        Array.from(it.word).forEach((ch, ci) => wd.appendChild(el('span', ci === it.charIndex ? 'lex-poly-hl' : '', ch)));
        row.appendChild(wd);
        for (const c of it.candidates) row.appendChild(btn(`lex-poly-pill${cur === c ? ' on' : ''}`, c, () => { w.polyphoneOverrides[key] = c; this._render(); }));
        const inp = el('input', 'lex-poly-custom');
        inp.type = 'text';
        inp.placeholder = t('lex.wiz.poly_custom_ph');
        if (w.polyphoneOverrides[key] && !it.candidates.includes(w.polyphoneOverrides[key])) inp.value = w.polyphoneOverrides[key];
        inp.addEventListener('change', () => {
          const norm = normalizePinyinReading(inp.value);
          if (!norm) { delete w.polyphoneOverrides[key]; inp.classList.remove('err'); this._render(); return; }
          if (lookupSyllable(norm)) { w.polyphoneOverrides[key] = norm; inp.classList.remove('err'); this._render(); }
          else { inp.classList.add('err'); inp.title = t('lex.wiz.poly_invalid'); }
        });
        row.appendChild(inp);
        list.appendChild(row);
      }
      if (items.length > POLY_LIMIT) list.appendChild(el('div', 'sub', t('lex.wiz.poly_more', { n: items.length - POLY_LIMIT })));
      this.el.appendChild(list);
    }
    this._wizFoot(t('lex.wiz.back'), () => { w.step = 2; this._render(); }, t('lex.wiz.next'), () => { if (this._runPreflight()) w.step = 4; this._render(); });
  }

  _wiz4() {
    const w = this.wiz;
    const p = w.preview;
    if (!p) { w.step = 1; this._render(); return; }
    const rec = p.wordBankRecord;
    const sbLbl = el('label', 'chk-row');
    sbLbl.style.marginTop = '10px';
    const sbChk = el('input');
    sbChk.type = 'checkbox';
    sbChk.checked = w.sandbox;
    sbChk.addEventListener('change', () => { w.sandbox = sbChk.checked; });
    sbLbl.append(sbChk, el('span', '', t('lex.sandbox_label')));
    this.el.append(
      el('h4', '', t('lex.wiz.confirm_title')),
      el('div', 'lex-prov', t('lex.wiz.confirm_meta', { name: w.name.trim() || rec.name, entries: p.validEntries, tokens: rec.tokenCount, kb: Math.max(1, Math.round(p.estimatedBytes / 1024)) })),
      sbLbl,
      el('div', 'sub', t('lex.sandbox_desc'))
    );
    const commit = async (activate) => {
      if (!this._runPreflight()) { this._render(); return; }
      const finalRec = { ...w.preview.wordBankRecord, name: w.name.trim() || w.preview.wordBankRecord.name, sandbox: w.sandbox };
      if(await this.onSaveDeck(finalRec, { activate })===false) return;
      if (activate) this.close();
      else { this.selectedId = finalRec.id; this.view = 'manage'; this._render(); }
    };
    const ft = el('div', 'lex-actions');
    const rg = el('div', 'row2');
    rg.append(btn('btn', t('lex.wiz.save_only'), () => commit(false)), btn('btn primary', t('lex.wiz.save_practice'), () => commit(true)));
    ft.append(btn('btn', t('lex.wiz.back'), () => { w.step = 3; this._render(); }), rg);
    this.el.appendChild(ft);
  }

  _wizFoot(lTxt, onL, rTxt, onR) {
    const ft = el('div', 'lex-actions');
    ft.append(btn('btn', lTxt, onL), btn('btn primary', rTxt, onR));
    this.el.appendChild(ft);
  }
}
