import { bankKey } from '../storage/settings.js';
import { WORDS } from '../core/word_bank.js';
import { ZH_WORDS } from '../core/zh_word_bank.js';
import { lookupSyllable } from '../core/pinyin_tables.js';
const isValidSyllable = (s) => Boolean(lookupSyllable(s));
import {
  parseWordlistPreview,
  exportWordBankPackJson,
  exportWordBankTsv,
  exportWordBankCsvBom,
} from '../core/wordlist_codec.js';
import { t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';
const MAX_UPLOAD_BYTES = 5 * 1024 * 1024;
const MAX_POLY_ROWS = 120;

function checkSvg() {
  const svg = document.createElementNS(SVG_NS, 'svg');
  svg.setAttribute('width', '14');
  svg.setAttribute('height', '14');
  svg.setAttribute('viewBox', '0 0 14 14');
  svg.setAttribute('fill', 'none');
  const p = document.createElementNS(SVG_NS, 'path');
  p.setAttribute('d', 'M2.5 7.5 L5.8 10.8 L11.5 3.8');
  p.setAttribute('stroke', 'currentColor');
  p.setAttribute('stroke-width', '1.8');
  p.setAttribute('stroke-linecap', 'round');
  p.setAttribute('stroke-linejoin', 'round');
  svg.appendChild(p);
  return svg;
}

function stripTone(s) { return String(s || '').replace(/[1-5]/g, ''); }

function triggerDownload(filename, content, mime) {
  const blob = new Blob([content], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

// Word lists come from spreadsheets and older editors: UTF-8, UTF-16 with a byte order
// mark, or GB18030 (a superset of GBK). Returns null instead of guessing.
export function decodeTextFile(buffer) {
  const b = new Uint8Array(buffer);
  const utf16 = b[0] === 0xff && b[1] === 0xfe ? 'utf-16le' : b[0] === 0xfe && b[1] === 0xff ? 'utf-16be' : null;
  for (const label of utf16 ? [utf16] : ['utf-8', 'gb18030']) {
    try { return new TextDecoder(label, { fatal: true }).decode(b); } catch { /* Try the next one. */ }
  }
  return null;
}

export class LexiconDialog {
  constructor(dialogEl, callbacks = {}) {
    this.el = dialogEl;
    this.getState = callbacks.getState || (() => ({
      track: 'en', activeBankId: '', customDecks: [], demoMode: false, freqMode: 'general',
    }));
    this.onSaveDeck = callbacks.onSaveDeck || (async () => true);
    this.onDeleteDeck = callbacks.onDeleteDeck || (async () => true);
    this.onSelectDeck = callbacks.onSelectDeck || (() => {});
    this.onSetFreqMode = callbacks.onSetFreqMode || (() => {});
    this.onToast = callbacks.onToast || (() => {});
    this.mode = 'manage';
    this.selectedId = '__builtin_en';
    this.armedDeleteId = null;
    this.errMsg = '';
    this.wiz = this._emptyWiz();
  }

  _emptyWiz() {
    return {
      step: 1, rawText: '', filename: '', name: '', langOverride: 'auto', kindOverride: 'auto',
      freqMode: 'general', sandbox: false, parsed: null, overrides: new Map(), invalidInputs: new Set(), error: '',
    };
  }

  open(mode = 'manage') {
    if (!this.el) return;
    this.mode = mode === 'import' ? 'import' : 'manage';
    this.armedDeleteId = null;
    this.errMsg = '';
    const st = this.getState();
    // The code track has no lexicon of its own: preview the English one, leaving the track untouched.
    this.selectedId = st.activeBankId || (String(st.track).startsWith('zh') ? '__builtin_zh' : '__builtin_en');
    if (this.mode === 'import') this.wiz = this._emptyWiz();
    this.render();
    if (!this.el.open) this.el.showModal();
  }

  close() { if (this.el && this.el.open) this.el.close(); }

  render() {
    if (!this.el) return;
    this.el.replaceChildren();
    if (this.mode === 'import') this._renderWizard();
    else this._renderManager();
  }

  _isActiveItem(id, st) {
    if (id === '__builtin_en') return !st.activeBankId && st.track === 'en';
    if (id === '__builtin_zh') return !st.activeBankId && st.track !== 'en' && st.track !== 'code';
    return st.activeBankId === id;
  }

  _renderManager() {
    const st = this.getState();
    const decks = st.customDecks || [];
    const hdr = document.createElement('div');
    hdr.className = 'row2';
    hdr.style.justifyContent = 'space-between';
    const h2 = document.createElement('h2');
    h2.textContent = t('lex.title');
    const bImp = document.createElement('button');
    bImp.type = 'button';
    bImp.className = 'btn btn-sm primary';
    bImp.textContent = t('deck.import');
    bImp.disabled = Boolean(st.demoMode);
    bImp.addEventListener('click', () => { this.mode = 'import'; this.wiz = this._emptyWiz(); this.render(); });
    hdr.append(h2, bImp);
    this.el.appendChild(hdr);

    const split = document.createElement('div');
    split.className = 'lex-split';

    // Left Sidebar
    const side = document.createElement('div');
    side.className = 'lex-sidebar';

    const makeNavItem = (id, label, count) => {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = `lex-item${this.selectedId === id ? ' on' : ''}`;
      const chk = document.createElement('span');
      chk.className = 'deck-row-chk';
      if (this._isActiveItem(id, st)) chk.appendChild(checkSvg());
      const nm = document.createElement('span');
      nm.className = 'lex-item-name';
      nm.textContent = label;
      const cnt = document.createElement('span');
      cnt.className = 'deck-row-cnt tnum';
      cnt.textContent = String(count);
      btn.append(chk, nm, cnt);
      btn.addEventListener('click', () => { this.selectedId = id; this.armedDeleteId = null; this.errMsg = ''; this.render(); });
      return btn;
    };

    const gBuilt = document.createElement('div');
    gBuilt.className = 'lex-group-hdr';
    gBuilt.textContent = t('lex.group_builtin');
    side.appendChild(gBuilt);
    side.appendChild(makeNavItem('__builtin_en', t('deck.builtin_en'), WORDS.length));
    side.appendChild(makeNavItem('__builtin_zh', t('deck.builtin_zh'), ZH_WORDS.length));

    const div = document.createElement('div');
    div.className = 'lex-div';
    side.appendChild(div);

    const gCust = document.createElement('div');
    gCust.className = 'lex-group-hdr';
    gCust.textContent = t('lex.group_custom');
    side.appendChild(gCust);

    const list = document.createElement('div');
    list.className = 'lex-list';
    if (!decks.length) {
      const empty = document.createElement('p');
      empty.textContent = t('lex.empty_custom');
      list.appendChild(empty);
    } else {
      for (const d of decks) {
        list.appendChild(makeNavItem(bankKey(d), d.name, Array.isArray(d.entries) ? d.entries.length : (d.entryCount || 0)));
      }
    }
    side.appendChild(list);
    split.appendChild(side);

    // Right Detail Card
    const det = document.createElement('div');
    det.className = 'lex-detail';
    const isEnBuilt = this.selectedId === '__builtin_en';
    const isZhBuilt = this.selectedId === '__builtin_zh';
    const deck = !isEnBuilt && !isZhBuilt ? decks.find((d) => bankKey(d) === this.selectedId) : null;
    const active = this._isActiveItem(this.selectedId, st);

    const titleRow = document.createElement('div');
    titleRow.className = 'row2';
    titleRow.style.justifyContent = 'space-between';
    const titleEl = document.createElement('h4');
    titleEl.style.margin = '0';
    titleEl.textContent = isEnBuilt ? t('deck.builtin_en') : isZhBuilt ? t('deck.builtin_zh') : (deck?.name || '');
    titleRow.appendChild(titleEl);
    if (active) {
      const badge = document.createElement('span');
      badge.className = 'lex-inuse';
      badge.append(checkSvg(), document.createTextNode(t('lex.in_use')));
      titleRow.appendChild(badge);
    } else {
      const useBtn = document.createElement('button');
      useBtn.type = 'button';
      useBtn.className = 'btn btn-sm primary';
      useBtn.textContent = t('lex.set_active');
      useBtn.addEventListener('click', () => {
        if (isEnBuilt) this.onSelectDeck('', 'en');
        else if (isZhBuilt) this.onSelectDeck('', 'zh');
        else if (deck) this.onSelectDeck(deck.id, deck.lang, deck.hash);
        this.render();
      });
      titleRow.appendChild(useBtn);
    }
    det.appendChild(titleRow);

    // 10-word preview strip
    const prevLbl = document.createElement('div');
    prevLbl.className = 'mlbl';
    prevLbl.textContent = t('lex.preview_label');
    const prev = document.createElement('div');
    prev.className = 'lex-preview';
    const sampleItems = isEnBuilt
      ? WORDS.slice(0, 10).map((w) => w)
      : isZhBuilt
        ? ZH_WORDS.slice(0, 10).map((w) => `${w.word} (${(w.syllables || []).map(stripTone).join(' ')})`)
        : (deck?.entries || []).slice(0, 10).map((e) => {
          const w = e.word || e.w || e.text || '';
          const sy = Array.isArray(e.syllables) && e.syllables.length ? ` (${e.syllables.map(stripTone).join(' ')})` : '';
          return w + sy;
        });
    for (const s of sampleItems) {
      const chip = document.createElement('span');
      chip.className = 'lex-preview-chip';
      chip.textContent = s;
      prev.appendChild(chip);
    }
    det.append(prevLbl, prev);

    if (deck) {
      // Rename row
      const nameRow = document.createElement('div');
      nameRow.className = 'row2';
      const inp = document.createElement('input');
      inp.type = 'text';
      inp.className = 'lex-input';
      inp.value = deck.name;
      const saveNameBtn = document.createElement('button');
      saveNameBtn.type = 'button';
      saveNameBtn.className = 'btn btn-sm';
      saveNameBtn.textContent = t('lex.rename_save');
      saveNameBtn.disabled = Boolean(st.demoMode);
      saveNameBtn.addEventListener('click', async () => {
        const nextName = inp.value.trim();
        if (!nextName || nextName === deck.name) return;
        saveNameBtn.disabled = true;
        const ok = await this.onSaveDeck({ ...deck, name: nextName });
        saveNameBtn.disabled = false;
        if (!ok) { this.errMsg = t('lex.save_failed'); this.render(); return; }
        this.errMsg = '';
        this.render();
      });
      nameRow.append(inp, saveNameBtn);
      det.appendChild(nameRow);

      // Word Weighting (选词依据)
      const freqGrp = document.createElement('div');
      freqGrp.className = 'mgrp';
      const fLbl = document.createElement('span');
      fLbl.className = 'mlbl';
      fLbl.textContent = t('lex.freq_label');
      const fSeg = document.createElement('div');
      fSeg.className = 'btns';
      const curFreq = deck.freqMode || st.freqMode || 'general';
      const isList = deck.kind === 'list';
      for (const [val, key] of [['general', 'lex.freq_general'], ['auto', 'lex.freq_blend'], ['bank_only', 'lex.freq_bank_only']]) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn btn-sm${curFreq === val ? ' on' : ''}`;
        b.textContent = t(key);
        b.disabled = Boolean(st.demoMode) || (val === 'bank_only' && isList);
        b.addEventListener('click', async () => {
          const ok = await this.onSaveDeck({ ...deck, freqMode: val });
          if (!ok) { this.errMsg = t('lex.save_failed'); this.render(); return; }
          if (active) this.onSetFreqMode(val);
          this.errMsg = '';
          this.render();
        });
        fSeg.appendChild(b);
      }
      freqGrp.append(fLbl, fSeg);
      det.appendChild(freqGrp);

      // Isolated stats toggle
      const isoRow = document.createElement('div');
      isoRow.className = 'mrow';
      const isoTxt = document.createElement('div');
      isoTxt.className = 'mrow-text';
      const isoMain = document.createElement('span');
      isoMain.textContent = t('lex.isolated_stats');
      const isoSub = document.createElement('span');
      isoSub.className = 'mrow-sub';
      isoSub.textContent = t('lex.sandbox_desc');
      isoTxt.append(isoMain, isoSub);
      const sw = document.createElement('button');
      sw.type = 'button';
      sw.className = `switch${deck.sandbox ? ' on' : ''}`;
      sw.setAttribute('aria-pressed', String(Boolean(deck.sandbox)));
      sw.disabled = Boolean(st.demoMode);
      sw.appendChild(document.createElement('i'));
      sw.addEventListener('click', async () => {
        sw.disabled = true;
        const ok = await this.onSaveDeck({ ...deck, sandbox: !deck.sandbox });
        sw.disabled = false;
        if (!ok) { this.errMsg = t('lex.save_failed'); this.render(); return; }
        this.errMsg = '';
        this.render();
      });
      isoRow.append(isoTxt, sw);
      det.appendChild(isoRow);

      // Collapsible technical info
      const tech = document.createElement('details');
      tech.className = 'lex-tech';
      const sum = document.createElement('summary');
      sum.textContent = t('lex.tech_details');
      const info = document.createElement('div');
      info.style.marginTop = '4px';
      const shortHash = String(deck.hash || '').slice(0, 12);
      info.textContent = `ID: ${deck.id} · SHA: ${shortHash} · v${deck.schemaVersion || 3} · ${deck.sourceFormat || deck.kind || 'custom'}`;
      tech.append(sum, info);
      det.appendChild(tech);

      // Export & Delete row
      const ops = document.createElement('div');
      ops.className = 'row2';
      ops.style.justifyContent = 'space-between';
      const expBtns = document.createElement('div');
      expBtns.className = 'row2';
      for (const [lbl, fn] of [
        ['.wkpack.json', () => triggerDownload(`${deck.name}.wkpack.json`, exportWordBankPackJson(deck), 'application/json')],
        ['TSV', () => triggerDownload(`${deck.name}.tsv`, exportWordBankTsv(deck), 'text/tab-separated-values')],
        ['CSV', () => triggerDownload(`${deck.name}.csv`, exportWordBankCsvBom(deck), 'text/csv')],
      ]) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'btn btn-sm';
        b.textContent = lbl;
        b.addEventListener('click', fn);
        expBtns.appendChild(b);
      }
      const bDel = document.createElement('button');
      bDel.type = 'button';
      const armed = this.armedDeleteId === bankKey(deck);
      bDel.className = `btn btn-sm danger${armed ? ' armed' : ''}`;
      bDel.textContent = armed ? t('lex.delete_confirm') : t('lex.delete');
      bDel.disabled = Boolean(st.demoMode);
      bDel.addEventListener('click', async () => {
        if (!armed) { this.armedDeleteId = bankKey(deck); this.render(); return; }
        bDel.disabled = true;
        const ok = await this.onDeleteDeck(deck.id,deck.hash);
        if (!ok) {
          bDel.disabled = false;
          this.armedDeleteId = null;
          this.errMsg = t('lex.delete_failed');
          this.render();
          return;
        }
        this.selectedId = '__builtin_en';
        this.armedDeleteId = null;
        this.errMsg = '';
        this.render();
      });
      ops.append(expBtns, bDel);
      det.appendChild(ops);
    }

    if (this.errMsg) {
      const err = document.createElement('p');
      err.style.color = 'var(--err)';
      err.textContent = this.errMsg;
      det.appendChild(err);
    }

    split.appendChild(det);
    this.el.appendChild(split);

    const actions = document.createElement('div');
    actions.className = 'lex-actions';
    const sp = document.createElement('span');
    const bClose = document.createElement('button');
    bClose.type = 'button';
    bClose.className = 'btn';
    bClose.textContent = t('dlg.close');
    bClose.addEventListener('click', () => this.close());
    actions.append(sp, bClose);
    this.el.appendChild(actions);
  }

  _runPreflight() {
    const w = this.wiz;
    if (!w.rawText.trim()) { w.error = t('lex.wiz.err_empty'); return false; }
    if (new Blob([w.rawText]).size > MAX_UPLOAD_BYTES) { w.error = t('lex.wiz.err_too_large'); return false; }
    const ov = {};
    for (const [k, v] of w.overrides.entries()) ov[k] = v;
    const res = parseWordlistPreview(w.rawText, {
      filename: w.filename,
      name: w.name || undefined,
      createdAtMs: Date.now(),
      overrideLang: w.langOverride === 'auto' ? undefined : w.langOverride,
      overrideKind: w.kindOverride === 'auto' ? undefined : w.kindOverride,
      polyphoneOverrides: ov,
      sandbox: w.sandbox,
    });
    if (res.error || !res.validEntries) { w.error = res.error || t('lex.wiz.err_no_valid'); return false; }
    w.parsed = res;
    if (!w.name) w.name = res.wordBankRecord.name;
    w.error = '';
    return true;
  }

  _renderWizard() {
    const w = this.wiz;
    const h2 = document.createElement('h2');
    h2.textContent = t('lex.wiz.title');
    this.el.appendChild(h2);

    const hasPoly = Boolean(w.parsed?.ambiguousItems?.length);
    const stepsEl = document.createElement('div');
    stepsEl.className = 'lex-steps';
    const stepDefs = [
      [1, 'lex.wiz.step1'],
      [2, 'lex.wiz.step2'],
      ...(hasPoly || w.step < 2 ? [[3, 'lex.wiz.step3']] : []),
      [4, 'lex.wiz.step4'],
    ];
    for (const [num, key] of stepDefs) {
      const s = document.createElement('span');
      s.className = `lex-step${w.step === num ? ' on' : w.step > num ? ' done' : ''}`;
      s.textContent = t(key);
      stepsEl.appendChild(s);
    }
    this.el.appendChild(stepsEl);

    if (w.step === 1) {
      const drop = document.createElement('div');
      drop.className = 'dropzone';
      drop.textContent = w.filename ? `${w.filename} (${Math.round(w.rawText.length / 1024)} KB)` : t('lex.wiz.drop_hint');
      const fileInp = document.createElement('input');
      fileInp.type = 'file';
      fileInp.accept = '.tsv,.csv,.txt,.json';
      fileInp.hidden = true;
      const loadFile = async (f) => {
        if (!f) return;
        if (f.size > MAX_UPLOAD_BYTES) { w.error = t('lex.wiz.err_too_large'); this.render(); return; }
        const text = decodeTextFile(await f.arrayBuffer());
        if (text === null) { w.error = t('lex.wiz.err_encoding'); this.render(); return; }
        w.rawText = text;
        w.filename = f.name;
        w.name = f.name.replace(/\.[^.]+$/, '');
        w.error = '';
        this.render();
      };
      drop.addEventListener('click', () => fileInp.click());
      drop.addEventListener('dragover', (e) => { e.preventDefault(); drop.classList.add('over'); });
      drop.addEventListener('dragleave', () => drop.classList.remove('over'));
      drop.addEventListener('drop', (e) => { e.preventDefault(); drop.classList.remove('over'); loadFile(e.dataTransfer?.files?.[0]); });
      fileInp.addEventListener('change', () => loadFile(fileInp.files?.[0]));
      this.el.append(drop, fileInp);

      const lbl = document.createElement('p');
      lbl.textContent = t('lex.wiz.paste_label');
      const ta = document.createElement('textarea');
      ta.className = 'textarea';
      ta.rows = 6;
      ta.placeholder = t('lex.wiz.paste_ph');
      ta.value = w.rawText;
      ta.addEventListener('input', () => { w.rawText = ta.value; });
      this.el.append(lbl, ta);
    } else if (w.step === 2 && w.parsed) {
      const p = w.parsed;
      const nameRow = document.createElement('div');
      nameRow.className = 'row2';
      const nLbl = document.createElement('span');
      nLbl.className = 'mlbl';
      nLbl.textContent = t('lex.wiz.deck_name');
      const nInp = document.createElement('input');
      nInp.type = 'text';
      nInp.className = 'lex-input';
      nInp.placeholder = t('lex.wiz.deck_name_ph');
      nInp.value = w.name;
      nInp.addEventListener('input', () => { w.name = nInp.value; });
      nameRow.append(nLbl, nInp);
      this.el.appendChild(nameRow);

      const grid = document.createElement('div');
      grid.className = 'lex-grid4';
      for (const [l, v] of [
        [t('lex.wiz.stat_format'), p.detectedFormat || 'text'],
        [t('lex.wiz.stat_valid'), String(p.wordBankRecord.entries.length)],
        [t('lex.wiz.stat_skipped'), String(p.skippedCount || 0)],
        [t('lex.wiz.stat_coverage'), `${Math.round((p.coverageRatio ?? 0) * 100)}%`],
      ]) {
        const c = document.createElement('div');
        c.className = 'lex-stat-card';
        const val = document.createElement('div');
        val.className = 'v';
        val.textContent = v;
        const lb = document.createElement('div');
        lb.className = 'l';
        lb.textContent = l;
        c.append(val, lb);
        grid.appendChild(c);
      }
      this.el.appendChild(grid);
    } else if (w.step === 3 && w.parsed) {
      const ambs = w.parsed.ambiguousItems || [];
      const top = document.createElement('div');
      top.className = 'row2';
      top.style.justifyContent = 'space-between';
      const desc = document.createElement('p');
      desc.textContent = t('lex.wiz.poly_desc', { n: ambs.length });
      const bAll = document.createElement('button');
      bAll.type = 'button';
      bAll.className = 'btn btn-sm';
      bAll.textContent = t('lex.wiz.poly_accept_all');
      bAll.addEventListener('click', () => {
        w.overrides.clear();
        w.invalidInputs.clear();
        w.error = '';
        this.render();
      });
      top.append(desc, bAll);
      this.el.appendChild(top);

      const list = document.createElement('div');
      list.className = 'lex-poly-list';
      for (const amb of ambs.slice(0, MAX_POLY_ROWS)) {
        const key = `${amb.word}@${amb.charIndex}`;
        const row = document.createElement('div');
        row.className = 'lex-poly-row';
        const wd = document.createElement('span');
        wd.className = 'lex-poly-word';
        const chars = [...amb.word];
        chars.forEach((ch, idx) => {
          const sp = document.createElement('span');
          if (idx === amb.charIndex) sp.className = 'lex-poly-hl';
          sp.textContent = ch;
          wd.appendChild(sp);
        });
        row.appendChild(wd);

        const curVal = w.overrides.get(key) || amb.recommendedPinyin;
        const pillEls = [];
        const customInp = document.createElement('input');
        customInp.type = 'text';
        customInp.className = 'lex-poly-custom';
        customInp.placeholder = t('lex.wiz.poly_custom_ph');
        if (w.overrides.has(key) && !amb.candidates.includes(curVal)) customInp.value = curVal;

        for (const cand of amb.candidates) {
          const pill = document.createElement('button');
          pill.type = 'button';
          pill.className = `lex-poly-pill${curVal === cand ? ' on' : ''}`;
          pill.textContent = cand;
          pill.addEventListener('click', () => {
            w.overrides.set(key, cand);
            w.invalidInputs.delete(key);
            customInp.value = '';
            customInp.classList.remove('err');
            for (const pe of pillEls) pe.classList.toggle('on', pe.textContent === cand);
            if (!w.invalidInputs.size) w.error = '';
          });
          pillEls.push(pill);
          row.appendChild(pill);
        }

        customInp.addEventListener('input', () => {
          const v = customInp.value.trim().toLowerCase();
          if (!v) {
            w.overrides.delete(key);
            w.invalidInputs.delete(key);
            customInp.classList.remove('err');
            for (const pe of pillEls) pe.classList.toggle('on', pe.textContent === amb.recommendedPinyin);
            return;
          }
          if (isValidSyllable(v)) {
            w.overrides.set(key, v);
            w.invalidInputs.delete(key);
            customInp.classList.remove('err');
            for (const pe of pillEls) pe.classList.remove('on');
          } else {
            w.invalidInputs.add(key);
            customInp.classList.add('err');
          }
        });
        row.appendChild(customInp);
        list.appendChild(row);
      }
      if (ambs.length > MAX_POLY_ROWS) {
        const more = document.createElement('p');
        more.textContent = t('lex.wiz.poly_more', { n: ambs.length - MAX_POLY_ROWS });
        list.appendChild(more);
      }
      this.el.appendChild(list);
    } else if (w.step === 4 && w.parsed) {
      const rec = w.parsed.wordBankRecord;
      const meta = document.createElement('p');
      meta.textContent = t('lex.wiz.confirm_meta', {
        name: w.name || rec.name,
        entries: rec.entries.length,
        tokens: rec.tokenCount || rec.entries.length,
        kb: Math.max(1, Math.round(JSON.stringify(rec).length / 1024)),
      });
      this.el.appendChild(meta);

      // Word weighting (选词依据)
      const fGrp = document.createElement('div');
      fGrp.className = 'mgrp';
      const fLbl = document.createElement('span');
      fLbl.className = 'mlbl';
      fLbl.textContent = t('lex.freq_label');
      const fSeg = document.createElement('div');
      fSeg.className = 'btns';
      const isList = rec.kind === 'list';
      for (const [val, key] of [['general', 'lex.freq_general'], ['auto', 'lex.freq_blend'], ['bank_only', 'lex.freq_bank_only']]) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn btn-sm${w.freqMode === val ? ' on' : ''}`;
        b.textContent = t(key);
        b.disabled = val === 'bank_only' && isList;
        b.addEventListener('click', () => { w.freqMode = val; this.render(); });
        fSeg.appendChild(b);
      }
      fGrp.append(fLbl, fSeg);
      this.el.appendChild(fGrp);

      // Isolated stats toggle
      const isoRow = document.createElement('div');
      isoRow.className = 'mrow';
      const isoTxt = document.createElement('span');
      isoTxt.textContent = t('lex.isolated_stats');
      const sw = document.createElement('button');
      sw.type = 'button';
      sw.className = `switch${w.sandbox ? ' on' : ''}`;
      sw.appendChild(document.createElement('i'));
      sw.addEventListener('click', () => { w.sandbox = !w.sandbox; this.render(); });
      isoRow.append(isoTxt, sw);
      this.el.appendChild(isoRow);
    }

    if (w.error) {
      const err = document.createElement('p');
      err.style.color = 'var(--err)';
      err.textContent = w.error;
      this.el.appendChild(err);
    }

    // Footer buttons
    const actions = document.createElement('div');
    actions.className = 'lex-actions';
    const bLeft = document.createElement('button');
    bLeft.type = 'button';
    bLeft.className = 'btn';
    bLeft.textContent = w.step === 1 ? t('lex.wiz.cancel') : t('lex.wiz.back');
    bLeft.addEventListener('click', () => {
      if (w.step === 1) { this.mode = 'manage'; this.render(); }
      else if (w.step === 4 && !hasPoly) { w.step = 2; this.render(); }
      else { w.step = Math.max(1, w.step - 1); this.render(); }
    });

    const right = document.createElement('div');
    right.className = 'row2';
    if (w.step < 4) {
      const bNext = document.createElement('button');
      bNext.type = 'button';
      bNext.className = 'btn primary';
      bNext.textContent = t('lex.wiz.next');
      bNext.addEventListener('click', () => {
        if (w.step === 1) {
          if (!this._runPreflight()) { this.render(); return; }
          w.step = 2;
          this.render();
        } else if (w.step === 2) {
          if (!this._runPreflight()) { this.render(); return; }
          w.step = w.parsed.ambiguousItems?.length ? 3 : 4;
          this.render();
        } else if (w.step === 3) {
          if (w.invalidInputs.size) { w.error = t('lex.invalid_pinyin'); this.render(); return; }
          if (!this._runPreflight()) { this.render(); return; }
          w.step = 4;
          this.render();
        }
      });
      right.appendChild(bNext);
    } else {
      const saveAndDone = async (activate) => {
        if (!this._runPreflight()) { this.render(); return; }
        const rec = { ...w.parsed.wordBankRecord, name: w.name.trim() || w.parsed.wordBankRecord.name, freqMode: w.freqMode, sandbox: w.sandbox };
        bSave.disabled = bPractice.disabled = true;
        const ok = await this.onSaveDeck(rec);
        bSave.disabled = bPractice.disabled = false;
        if (!ok) {
          w.error = t('lex.save_failed');
          this.render();
          return;
        }
        this.selectedId = bankKey(rec);
        if (activate) {
          this.onSelectDeck(rec.id, rec.lang, rec.hash);
          this.onSetFreqMode(rec.freqMode);
          this.close();
        } else {
          this.mode = 'manage';
          this.render();
        }
      };
      const bSave = document.createElement('button');
      bSave.type = 'button';
      bSave.className = 'btn';
      bSave.textContent = t('lex.wiz.save_only');
      bSave.addEventListener('click', () => saveAndDone(false));
      const bPractice = document.createElement('button');
      bPractice.type = 'button';
      bPractice.className = 'btn primary';
      bPractice.textContent = t('lex.wiz.save_practice');
      bPractice.addEventListener('click', () => saveAndDone(true));
      right.append(bSave, bPractice);
    }
    actions.append(bLeft, right);
    this.el.appendChild(actions);
  }
}
