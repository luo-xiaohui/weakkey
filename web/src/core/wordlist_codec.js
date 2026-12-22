// Deterministic custom wordlist codec mirroring src/core/wordlist_codec.{hpp,cpp}.
import { WORDS, bigramFrequency } from './word_bank.js';
import { ZH_WORDS, wordFreqWeight as zhWordFreqWeight } from './zh_word_bank.js';
import { SYLLABLES, INITIALS_23, ZERO_INITIAL_ID, FINALS_34, lookupSyllable } from './pinyin_tables.js';
import { annotate as annotateZhFmm } from './zh_fmm_annotator.js';

export const MAX_WORDLIST_BYTES = 5 * 1024 * 1024;
export const MAX_WORDLIST_ENTRIES = 50000;
export const MAX_ENTRY_CODEPOINTS = 64;
export const WORDLIST_FORMAT_VERSION = 1;
export const WORDLIST_NORMALIZER_VERSION = 1;
export const WORDLIST_TOKENIZER_VERSION = 1;
export const SHRINKAGE_TAU = 5000;
export const ZERO_OCCURRENCE_FLOOR_FREQ = 0.05;

export const WORDLIST_FORMATS = Object.freeze({
  UNKNOWN: 'unknown', WKPACK_JSON: 'wkpack_json', QWERTY_LEARNER_JSON: 'qwerty_learner_json',
  WEAKKEY_TSV: 'weakkey_tsv', ANKI_TEXT: 'anki_text', CSV: 'csv', TXT: 'txt',
});
export const EXPORT_FORMATS = Object.freeze({ TSV: 'tsv', CSV_BOM: 'csv_bom', PACK_JSON: 'wkpack_json' });

const QUANPIN_DIMS = INITIALS_23.length + 1 + FINALS_34.length;
const ENC = new TextEncoder();
const DEC = new TextDecoder('utf-8');
const CJK_RE = /[\u4e00-\u9fff\u3400-\u4dbf\uf900-\ufaff\u{20000}-\u{2a6df}\u{2a700}-\u{2b73f}\u{2b740}-\u{2b81f}\u{2b820}-\u{2ceaf}]/u;
const CJK_G = new RegExp(CJK_RE.source, 'gu');
const ENT = { nbsp: ' ', amp: '&', lt: '<', gt: '>', quot: '"', '#39': "'", apos: "'" };
const ANKI_SEPS = { tab: '\t', '\\t': '\t', comma: ',', ',': ',', semicolon: ';', ';': ';', space: ' ', pipe: '|', '|': '|', colon: ':', ':': ':' };
const HDR_WORD = new Set(['word', 'text', 'term', 'hanzi', 'entry']);
const HDR_PY = new Set(['pinyin', 'reading', 'py']);
const HDR_WT = new Set(['weight', 'freq', 'frequency', 'count']);
const HDR_NOTE = new Set(['note', 'notes', 'meaning', 'trans', 'translation', 'definition', 'gloss']);
const VALID_MODES = new Set(['general', 'auto', 'bank_only']);

const SHA256_K = (() => {
  const k = new Uint32Array(64);
  for (let p = 2, n = 0; n < 64; p++) {
    let ok = 1;
    for (let d = 2; d * d <= p; d++) if (p % d === 0) { ok = 0; break; }
    if (ok) k[n++] = ((Math.cbrt(p) % 1) * 4294967296) >>> 0;
  }
  return k;
})();

const PY_ACCENT = (() => {
  const m = new Map();
  for (const grp of 'üÜǕǖǗǘǙǚǛǜ:v ĀāÁáǍǎÀà:a ĒēÉéĚěÈè:e ĪīÍíǏǐÌì:i ŌōÓóǑǒÒò:o ŪūÚúǓǔÙù:u ŃńŇňǸǹ:n Ḿḿ:m'.split(' ')) {
    const [chars, to] = grp.split(':');
    for (const ch of chars) m.set(ch.codePointAt(0), to);
  }
  return m;
})();

const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const trimAscii = (s) => s.replace(/^[ \t\r\n]+|[ \t\r\n]+$/g, '');
const lowerAscii = (s) => s.replace(/[A-Z]/g, (c) => String.fromCharCode(c.charCodeAt(0) + 32));
const splitWs = (s) => { const t = trimAscii(s); return t ? t.split(/[ \t\r\n]+/) : []; };
const cpLen = (s) => { let n = 0; for (const _ of s) n++; return n; };
const posNum = (v) => typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : null;

function parsePosDouble(raw) {
  const s = trimAscii(raw);
  if (!s || /^0[bBoO]/.test(s) || /\s/.test(s)) return null;
  return posNum(Number(s));
}

function fmtCount(v) {
  if (!Number.isFinite(v) || v <= 0) return '1';
  const r = Math.round(v);
  return Math.abs(v - r) < 1e-9 && r >= 1 && r <= 9007199254740991 ? String(r) : String(v);
}

function cmpBytes(a, b) {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) if (a[i] !== b[i]) return a[i] - b[i];
  return a.length - b.length;
}

export function sha256Hex(input) {
  const src = typeof input === 'string' ? ENC.encode(input) : input;
  const len = src.length;
  const pad = (((len + 9) + 63) >> 6) << 6;
  const msg = new Uint8Array(pad);
  msg.set(src);
  msg[len] = 0x80;
  const dv = new DataView(msg.buffer);
  dv.setUint32(pad - 8, Math.floor(len / 0x20000000), false);
  dv.setUint32(pad - 4, (len << 3) >>> 0, false);

  let h0 = 0x6a09e667, h1 = 0xbb67ae85, h2 = 0x3c6ef372, h3 = 0xa54ff53a;
  let h4 = 0x510e527f, h5 = 0x9b05688c, h6 = 0x1f83d9ab, h7 = 0x5be0cd19;
  const w = new Uint32Array(64);

  for (let o = 0; o < pad; o += 64) {
    for (let i = 0; i < 16; i++) w[i] = dv.getUint32(o + i * 4, false);
    for (let i = 16; i < 64; i++) {
      const x = w[i - 15], y = w[i - 2];
      const s0 = ((x >>> 7) | (x << 25)) ^ ((x >>> 18) | (x << 14)) ^ (x >>> 3);
      const s1 = ((y >>> 17) | (y << 15)) ^ ((y >>> 19) | (y << 13)) ^ (y >>> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
    }
    let a = h0, b = h1, c = h2, d = h3, e = h4, f = h5, g = h6, h = h7;
    for (let i = 0; i < 64; i++) {
      const S1 = ((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7));
      const t1 = (h + S1 + ((e & f) ^ (~e & g)) + SHA256_K[i] + w[i]) >>> 0;
      const S0 = ((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10));
      const t2 = (S0 + ((a & b) ^ (a & c) ^ (b & c))) >>> 0;
      h = g; g = f; f = e; e = (d + t1) >>> 0;
      d = c; c = b; b = a; a = (t1 + t2) >>> 0;
    }
    h0 = (h0 + a) >>> 0; h1 = (h1 + b) >>> 0; h2 = (h2 + c) >>> 0; h3 = (h3 + d) >>> 0;
    h4 = (h4 + e) >>> 0; h5 = (h5 + f) >>> 0; h6 = (h6 + g) >>> 0; h7 = (h7 + h) >>> 0;
  }
  return [h0, h1, h2, h3, h4, h5, h6, h7].map((v) => v.toString(16).padStart(8, '0')).join('');
}

export function computeBankHash(arg0, lang, kind, normalizerVersion, tokenizerVersion, entries) {
  let fmt = arg0;
  if (isObj(arg0)) {
    fmt = arg0.formatVersion ?? WORDLIST_FORMAT_VERSION;
    lang = arg0.lang ?? 'en';
    kind = arg0.kind ?? 'list';
    normalizerVersion = arg0.normalizerVersion ?? WORDLIST_NORMALIZER_VERSION;
    tokenizerVersion = arg0.tokenizerVersion ?? WORDLIST_TOKENIZER_VERSION;
    entries = arg0.entries ?? [];
  }
  const items = (entries || []).map((e) => {
    const text = String(e.text ?? '');
    const reading = String(e.normalizedReading ?? e.pinyin ?? '');
    return { text, tb: ENC.encode(text), reading, rb: ENC.encode(reading), count: Number(e.count ?? e.weight ?? 1) };
  });
  items.sort((a, b) => cmpBytes(a.tb, b.tb) || cmpBytes(a.rb, b.rb) || a.count - b.count);
  const parts = [`${fmt}|${lang}|${kind}|${normalizerVersion}|${tokenizerVersion}\n`];
  for (const e of items) parts.push(`${e.tb.length}|${e.text}|${e.reading}|${fmtCount(e.count)}\n`);
  return 'sha256:' + sha256Hex(parts.join(''));
}
export const computeWordBankHash = computeBankHash;

export function preprocessText(raw) {
  let s = typeof raw === 'string' ? raw : DEC.decode(raw);
  if (s.charCodeAt(0) === 0xfeff) s = s.slice(1);
  return s.replace(/\r\n?/g, '\n').replace(/\u3000/g, ' ').replace(/[\u200b-\u200d\ufeff\x00-\x08\x0b\x0c\x0e-\x1f\x7f-\x9f]/g, '');
}

export function normalizePinyinReading(raw) {
  const syls = [];
  let cur = '';
  const flush = () => { if (cur) { syls.push(cur); cur = ''; } };
  for (const ch of String(raw || '')) {
    const cp = ch.codePointAt(0);
    if (cp >= 65 && cp <= 90) cur += String.fromCharCode(cp + 32);
    else if (cp >= 97 && cp <= 122) cur += ch;
    else if ((cp >= 48 && cp <= 53) || cp === 32 || cp === 9 || cp === 39 || cp === 0x2019 || cp === 44 || cp === 47 || cp === 45) flush();
    else { const m = PY_ACCENT.get(cp); if (m) cur += m; }
  }
  flush();
  return syls.join(' ');
}

function stripHtmlAndSound(raw) {
  return trimAscii(
    raw
      .replace(/\[sound:[^\]]*\]|<([^>]*)>/gi, (m, tag) =>
        tag === undefined ? '' : (/^(?:\/?(?:div|p)|br\/?|br \/)$/i.test(tag) ? ' ' : '')
      )
      .replace(/&(nbsp|amp|lt|gt|quot|#39|apos);/g, (_, e) => ENT[e])
  );
}

function parseRfc4180Csv(text, delim = ',') {
  const recs = [];
  let fields = [], lineNo = 1, field = '', inQ = false, has = false, curLine = 1;
  const commit = () => {
    fields.push(field);
    field = '';
    has = false;
    if (fields.some((f) => trimAscii(f))) recs.push({ lineNo, fields });
  };
  for (let i = 0; i < text.length; i++) {
    const c = text[i];
    if (inQ) {
      if (c === '"') { if (text[i + 1] === '"') { field += '"'; i++; } else inQ = false; }
      else { if (c === '\n') curLine++; field += c; }
    } else if (c === '"' && !field && !has) { inQ = true; has = true; }
    else if (c === delim) { fields.push(field); field = ''; has = false; }
    else if (c === '\n') { commit(); curLine++; fields = []; lineNo = curLine; }
    else { field += c; has = true; }
  }
  if (has || field || fields.length) commit();
  return recs;
}

function detectHeader(cols) {
  const m = { w: -1, p: -1, wt: -1, n: -1, ok: false };
  let hits = 0;
  for (let i = 0; i < cols.length; i++) {
    const k = lowerAscii(trimAscii(cols[i]));
    if (HDR_WORD.has(k)) { if (m.w < 0) m.w = i; hits++; }
    else if (HDR_PY.has(k)) { if (m.p < 0) m.p = i; hits++; }
    else if (HDR_WT.has(k)) { if (m.wt < 0) m.wt = i; hits++; }
    else if (HDR_NOTE.has(k)) { if (m.n < 0) m.n = i; hits++; }
  }
  if (m.w >= 0 && hits >= 1 && (cols.length === 1 || hits >= 2 || cols.length <= 4)) m.ok = true;
  return m;
}

function looksLikePinyin(raw) {
  const syls = splitWs(normalizePinyinReading(raw));
  return syls.length > 0 && syls.every((s) => lookupSyllable(s) !== null);
}

function rowFromCols(cols, map, lineNo) {
  const row = { lineNo, word: '', pinyin: '', weight: null, note: '' };
  if (map && map.ok) {
    if (map.w >= 0 && map.w < cols.length) row.word = trimAscii(cols[map.w]);
    if (map.p >= 0 && map.p < cols.length) row.pinyin = trimAscii(cols[map.p]);
    if (map.wt >= 0 && map.wt < cols.length) row.weight = parsePosDouble(cols[map.wt]);
    if (map.n >= 0 && map.n < cols.length) row.note = trimAscii(cols[map.n]);
    return row;
  }
  if (!cols.length) return row;
  row.word = trimAscii(cols[0]);
  const isCjk = CJK_RE.test(row.word);
  for (let i = 1; i < cols.length; i++) {
    const v = trimAscii(cols[i]);
    if (!v) continue;
    if (row.weight === null) { const w = parsePosDouble(v); if (w !== null) { row.weight = w; continue; } }
    if (!row.pinyin && isCjk && looksLikePinyin(v)) { row.pinyin = v; continue; }
    if (!row.note) row.note = v;
  }
  return row;
}

function splitLines(text) {
  const out = [];
  let pos = 0, lineNo = 1;
  while (pos <= text.length) {
    const nl = text.indexOf('\n', pos);
    if (nl === -1) { if (pos < text.length) out.push({ lineNo, text: text.slice(pos) }); break; }
    out.push({ lineNo, text: text.slice(pos, nl) });
    pos = nl + 1; lineNo++;
  }
  return out;
}

function tryPackJson(text, doc) {
  const t = trimAscii(text);
  if (!t || t[0] !== '{') return false;
  let root;
  try { root = JSON.parse(t); } catch { return false; }
  if (!isObj(root) || root.format !== 'weakkey-pack') return false;
  doc.format = WORDLIST_FORMATS.WKPACK_JSON;
  const m = isObj(root.meta) ? root.meta : {};
  const str = (v) => (typeof v === 'string' ? v : '');
  doc.name = str(m.name) || str(root.name);
  doc.lang = lowerAscii(str(m.lang) || str(root.lang));
  doc.kind = lowerAscii(str(m.kind) || str(root.kind));
  doc.freqMode = lowerAscii(str(m.freqMode));
  doc.id = str(m.id);
  if (typeof m.revision === 'number' && Number.isFinite(m.revision)) doc.rev = Math.trunc(m.revision);

  if (Array.isArray(root.entries)) {
    doc.totalLines = root.entries.length;
    root.entries.forEach((item, i) => {
      if (!isObj(item)) { doc.skipped.push({ lineNo: i + 1, reason: 'invalid_json_entry' }); return; }
      const py = typeof item.pinyin === 'string' ? item.pinyin
        : Array.isArray(item.pinyin) ? item.pinyin.filter((s) => typeof s === 'string' && s).join(' ') : '';
      doc.rows.push({
        lineNo: i + 1,
        word: str(item.text) || str(item.word) || str(item.w) || str(item.term),
        pinyin: py,
        weight: posNum(item.weight) ?? posNum(item.count) ?? posNum(item.freq),
        note: str(item.note),
      });
    });
  }
  return true;
}

function tryQwertyJson(text, doc) {
  const t = trimAscii(text);
  if (!t || t[0] !== '[') return false;
  let root;
  try { root = JSON.parse(t); } catch { return false; }
  if (!Array.isArray(root) || !root.length || !root.some((x) => isObj(x) && typeof x.name === 'string')) return false;
  doc.format = WORDLIST_FORMATS.QWERTY_LEARNER_JSON;
  doc.forceList = true;
  doc.totalLines = root.length;
  root.forEach((item, i) => {
    if (!isObj(item)) { doc.skipped.push({ lineNo: i + 1, reason: 'invalid_json_entry' }); return; }
    if (typeof item.name !== 'string') { doc.skipped.push({ lineNo: i + 1, reason: 'missing_name' }); return; }
    const note = Array.isArray(item.trans) && typeof item.trans[0] === 'string' ? item.trans[0]
      : typeof item.trans === 'string' ? item.trans : '';
    doc.rows.push({ lineNo: i + 1, word: item.name, pinyin: '', weight: null, note });
  });
  return true;
}

function tryWeakkeyTsv(lines, doc) {
  const first = lines.findIndex((l) => trimAscii(l.text));
  if (first < 0 || !trimAscii(lines[first].text).startsWith('#! weakkey-wordlist')) return false;
  doc.format = WORDLIST_FORMATS.WEAKKEY_TSV;
  doc.totalLines = lines.length;
  let map = null;
  for (let i = first + 1; i < lines.length; i++) {
    const { lineNo, text } = lines[i];
    const t = trimAscii(text);
    if (!t) continue;
    if (t[0] === '#') {
      const c = t.indexOf(':');
      if (c > 0) {
        const k = lowerAscii(trimAscii(t.slice(1, c)));
        const v = trimAscii(t.slice(c + 1));
        if (k === 'name') doc.name = v;
        else if (k === 'lang') doc.lang = lowerAscii(v);
        else if (k === 'kind') doc.kind = lowerAscii(v);
        else if (k === 'freqmode' || k === 'freq_mode') doc.freqMode = lowerAscii(v);
        else if (k === 'version') { const n = parsePosDouble(v); if (n !== null) doc.rev = Math.trunc(n); }
        else if (k === 'columns') map = detectHeader(v.includes('\t') ? v.split('\t') : v.includes(',') ? v.split(',') : splitWs(v));
      }
      continue;
    }
    doc.rows.push(rowFromCols(text.split('\t'), map, lineNo));
  }
  return true;
}

function tryAnkiText(lines, doc) {
  let hasHdr = false, hasHtml = false, sep = '\t';
  for (const { text } of lines) {
    const t = trimAscii(text);
    if (!t) continue;
    const lo = lowerAscii(t);
    if (/^#(separator|html|notetype|deck|tags column|columns):/.test(lo)) {
      hasHdr = true;
      if (lo.startsWith('#separator:')) {
        const sv = lowerAscii(trimAscii(t.slice(11)));
        sep = ANKI_SEPS[sv] ?? (sv.length === 1 ? sv : sep);
      }
      continue;
    }
    if (t[0] !== '#') {
      if (text.includes('\t') && (/\[sound:/i.test(text) || /<[A-Za-z/][^>]*>/.test(text))) hasHtml = true;
      break;
    }
  }
  if (!hasHdr && !hasHtml) return false;
  doc.format = WORDLIST_FORMATS.ANKI_TEXT;
  doc.totalLines = lines.length;
  for (const { lineNo, text } of lines) {
    const t = trimAscii(text);
    if (!t || t[0] === '#') continue;
    const rawCols = sep === ',' ? (parseRfc4180Csv(text, ',')[0]?.fields || []) : text.split(sep);
    const cols = rawCols.map(stripHtmlAndSound);
    if (!cols.length) continue;
    const word = trimAscii(cols[0]);
    let pinyin = '', note = '';
    if (cols.length >= 2) {
      const c1 = trimAscii(cols[1]);
      if (CJK_RE.test(word) && looksLikePinyin(c1)) { pinyin = c1; if (cols.length >= 3) note = trimAscii(cols[2]); }
      else note = c1;
    }
    doc.rows.push({ lineNo, word, pinyin, weight: null, note });
  }
  return true;
}

function looksLikeCsv(text, lines) {
  let first = -1, tabs = 0, commas = 0, nonEmpty = 0, shortComma = 0;
  for (let i = 0; i < lines.length; i++) {
    const l = lines[i].text;
    if (!trimAscii(l)) continue;
    if (first < 0) first = i;
    nonEmpty++;
    if (l.includes('\t')) tabs++;
    const ci = l.indexOf(',');
    if (ci !== -1) {
      commas++;
      const c0 = trimAscii(l.slice(0, ci));
      if (splitWs(c0).length <= 3 || c0.startsWith('"')) shortComma++;
    }
  }
  if (first < 0 || !commas) return false;
  const r0 = parseRfc4180Csv(lines[first].text, ',')[0];
  if (r0 && r0.fields.length >= 2 && detectHeader(r0.fields).ok) return true;
  if (tabs > 0 && tabs >= commas) return false;
  return text.includes('","') || text.includes('""') || shortComma * 2 >= nonEmpty;
}

function parseCsvOrTxt(text, lines, doc) {
  doc.totalLines = lines.length;
  if (looksLikeCsv(text, lines)) {
    doc.format = WORDLIST_FORMATS.CSV;
    const recs = parseRfc4180Csv(text, ',');
    if (!recs.length) return;
    const map = detectHeader(recs[0].fields);
    for (let i = map.ok ? 1 : 0; i < recs.length; i++) doc.rows.push(rowFromCols(recs[i].fields, map, recs[i].lineNo));
    return;
  }
  doc.format = WORDLIST_FORMATS.TXT;
  if (lines.some((l) => l.text.includes('\t'))) {
    let map = null, checked = false;
    for (const { lineNo, text: line } of lines) {
      if (!trimAscii(line)) continue;
      doc.nonEmpty++;
      const cols = line.split('\t');
      if (!checked) { checked = true; map = detectHeader(cols); if (map.ok) continue; }
      doc.rawTokens++;
      doc.rows.push(rowFromCols(cols, map, lineNo));
    }
    return;
  }
  for (const { lineNo, text: line } of lines) {
    const t = trimAscii(line);
    if (!t) continue;
    doc.nonEmpty++;
    const toks = splitWs(t);
    doc.rawTokens += toks.length;
    for (const word of toks) doc.rows.push({ lineNo, word, pinyin: '', weight: null, note: '' });
  }
}

function normEn(raw) {
  const m = raw.replace(/^[^A-Za-z]+|[^A-Za-z]+$/g, '');
  return m && /^[A-Za-z]+$/.test(m) ? lowerAscii(m) : '';
}

let _ref = null;
function refTables() {
  if (_ref) return _ref;
  const enBg = new Set();
  for (const w of WORDS) {
    for (let i = 1; i < w.length; i++) {
      if (w[i - 1] >= 'a' && w[i - 1] <= 'z' && w[i] >= 'a' && w[i] <= 'z') enBg.add(w.slice(i - 1, i + 1));
    }
  }
  const wc = new Map();
  let tot = 0;
  for (let i = 0; i < ZH_WORDS.length; i++) {
    const w = zhWordFreqWeight(i);
    for (const s of ZH_WORDS[i].syllables) { wc.set(s, (wc.get(s) || 0) + w); tot += w; }
  }
  const zhFreq = new Map();
  for (const s of SYLLABLES) {
    const c = wc.get(s);
    zhFreq.set(s, c !== undefined && tot > 0 ? (1000 * c) / tot : ZERO_OCCURRENCE_FLOOR_FREQ);
  }
  _ref = { enBg, zhFreq };
  return _ref;
}

function decodeEntry(raw) {
  let o = raw;
  if (typeof o === 'string') { try { o = JSON.parse(o); } catch { return null; } }
  else if (isObj(o) && typeof o.json === 'string' && !('text' in o) && !('word' in o)) {
    try { o = JSON.parse(o.json); } catch { return null; }
  }
  if (!isObj(o)) return null;
  const text = typeof o.text === 'string' ? o.text : typeof o.word === 'string' ? o.word : typeof o.w==='string'?o.w:null;
  if (text === null) return null;
  let pinyin = typeof o.pinyin === 'string' ? normalizePinyinReading(o.pinyin) : '';
  let syllables = Array.isArray(o.syllables) ? o.syllables.filter((s) => typeof s === 'string' && s) : [];
  if (!syllables.length && pinyin) syllables = splitWs(pinyin);
  if (!pinyin && syllables.length) pinyin = syllables.join(' ');
  return { text, pinyin, syllables, count: posNum(o.count) ?? posNum(o.weight) ?? 1, note: typeof o.note === 'string' ? o.note : '' };
}

export function parseWordlistPreview(rawInput, options = {}) {
  const p = {
    detectedFormat: WORDLIST_FORMATS.UNKNOWN, totalLines: 0, validEntries: 0, deduplicatedCount: 0,
    skippedCount: 0, skippedReasons: [], ambiguousItems: [], unmappedLines: [], coverageRatio: 0,
    detectedLang: 'en', detectedKind: 'list', hasExplicitWeights: false, estimatedBytes: 0, bankHash: '', error: '',
    wordBankRecord: {
      id: '', hash: '', name: '', lang: '', kind: 'list', revision: 1, createdAt: 0,
      normalizerVersion: WORDLIST_NORMALIZER_VERSION, tokenizerVersion: WORDLIST_TOKENIZER_VERSION,
      tokenCount: 0, freqMode: 'general', sandbox: false, entries: [],
    },
  };
  const bytes = typeof rawInput === 'string' ? ENC.encode(rawInput).length : (rawInput ? rawInput.byteLength : 0);
  if (bytes > MAX_WORDLIST_BYTES) {
    p.error = 'input_exceeds_max_bytes';
    p.skippedCount = 1;
    p.skippedReasons.push({ lineNo: 0, reason: p.error });
    return p;
  }

  const cleaned = preprocessText(rawInput ?? '');
  const lines = splitLines(cleaned);
  const doc = { format: WORDLIST_FORMATS.UNKNOWN, name: '', lang: '', kind: '', freqMode: '', id: '', rev: 1, forceList: false, totalLines: 0, nonEmpty: 0, rawTokens: 0, rows: [], skipped: [] };
  if (!tryPackJson(cleaned, doc) && !tryQwertyJson(cleaned, doc) && !tryWeakkeyTsv(lines, doc) && !tryAnkiText(lines, doc)) {
    parseCsvOrTxt(cleaned, lines, doc);
  }
  p.detectedFormat = doc.format;
  p.totalLines = doc.totalLines;
  p.skippedReasons = doc.skipped;
  p.skippedCount = doc.skipped.length;

  let inspected = 0, cjkHits = 0;
  for (const r of doc.rows) {
    const t = trimAscii(r.word);
    if (!t) continue;
    if (CJK_RE.test(t)) cjkHits++;
    if (++inspected >= 50) break;
  }
  let lang = inspected > 0 && cjkHits * 100 >= inspected * 30 ? 'zh' : 'en';
  if (doc.lang === 'en' || doc.lang === 'zh') lang = doc.lang;
  if (options.overrideLang === 'en' || options.overrideLang === 'zh') lang = options.overrideLang;
  p.detectedLang = lang;

  const merged = [], idxMap = new Map(), weights = new Set();
  let totalM = 0;
  const skip = (lineNo, reason) => { p.skippedCount++; p.skippedReasons.push({ lineNo, reason }); };

  for (const r of doc.rows) {
    const rawW = trimAscii(r.word);
    if (!rawW) { skip(r.lineNo, 'empty_entry'); continue; }
    const normW = lang === 'zh' ? (rawW.match(CJK_G) || []).join('') : normEn(rawW);
    if (!normW) { skip(r.lineNo, lang === 'zh' ? 'no_cjk_chars' : 'invalid_en_word'); continue; }
    if (cpLen(normW) > MAX_ENTRY_CODEPOINTS) { skip(r.lineNo, 'exceeds_max_codepoints'); continue; }
    const normPy = lang === 'zh' && r.pinyin ? normalizePinyinReading(r.pinyin) : '';
    const w = r.weight !== null ? r.weight : 1;
    if (r.weight !== null) weights.add(fmtCount(r.weight));
    totalM++;

    const key = lang === 'zh' && normPy ? `${normW}\x1f${normPy}` : normW;
    const hit = idxMap.get(key);
    if (hit !== undefined) {
      const ex = merged[hit];
      ex.count += w;
      if (!ex.note && r.note) ex.note = r.note;
      if (!ex.pinyin && normPy) ex.pinyin = normPy;
      p.deduplicatedCount++;
      continue;
    }
    if (merged.length >= MAX_WORDLIST_ENTRIES) { skip(r.lineNo, 'exceeds_max_entries'); continue; }
    idxMap.set(key, merged.length);
    merged.push({ lineNo: r.lineNo, text: normW, pinyin: normPy, syllables: [], count: w, note: trimAscii(r.note) });
  }
  p.hasExplicitWeights = weights.size >= 2;

  let clean = merged;
  if (lang === 'zh') {
    clean = [];
    const ov = options.polyphoneOverrides;
    const getOv = (k) => !ov ? undefined : ov instanceof Map ? ov.get(k) : (Object.prototype.hasOwnProperty.call(ov, k) ? ov[k] : undefined);
    for (let rawIdx = 0; rawIdx < merged.length; rawIdx++) {
      const it = merged[rawIdx];
      let validPy = false;
      if (it.pinyin) {
        const syls = splitWs(it.pinyin);
        if (syls.length === cpLen(it.text) && syls.every((s) => lookupSyllable(s) !== null)) {
          it.syllables = syls; it.pinyin = syls.join(' '); validPy = true;
        }
      }
      if (!validPy) {
        const ann = annotateZhFmm(it.text);
        if (ann.unmappedPositions.length) {
          p.unmappedLines.push({ lineNo: it.lineNo, entryIndex: rawIdx, word: it.text, unmappedCharIndices: ann.unmappedPositions });
          skip(it.lineNo, 'unmapped_hanzi');
          continue;
        }
        const syls = ann.syllables.slice(), cleanIdx = clean.length;
        for (const a of ann.ambiguousPositions) {
          const rawOv = getOv(`${it.text}@${a.index}`) ?? getOv(`${cleanIdx}:${a.index}`) ?? getOv(`${rawIdx}:${a.index}`) ?? getOv(a.character);
          const chosen = rawOv !== undefined ? normalizePinyinReading(rawOv) : '';
          if (chosen && lookupSyllable(chosen) !== null) { if (a.index < syls.length) syls[a.index] = chosen; }
          else p.ambiguousItems.push({ entryIndex: cleanIdx, word: it.text, charIndex: a.index, occurrenceCount: Math.max(1, Math.round(it.count)), recommendedPinyin: a.defaultSyllable, candidates: a.candidates.slice() });
        }
        it.syllables = syls; it.pinyin = syls.join(' ');
      }
      clean.push(it);
    }
  }

  const repeatRatio = totalM > 0 ? 1 - clean.length / totalM : 0;
  const proseLike = /[.!?。！？]/.test(cleaned) && (doc.nonEmpty > 0 ? doc.rawTokens / doc.nonEmpty : 0) >= 6;
  let kind = 'list';
  if (doc.forceList) kind = 'list';
  else if (doc.kind === 'list' || doc.kind === 'corpus') kind = doc.kind;
  else if (p.hasExplicitWeights || (totalM >= 80 && repeatRatio >= 0.2) || proseLike) kind = 'corpus';
  if (options.overrideKind === 'list' || options.overrideKind === 'corpus') kind = options.overrideKind;
  p.detectedKind = kind;

  const hashEntries = [], entriesOut = [];
  let tokAccum = 0, byteAccum = 0;

  if (lang === 'en') {
    const { enBg } = refTables(), cov = new Set();
    for (const e of clean) {
      tokAccum += e.count;
      for (let i = 1; i < e.text.length; i++) { const bg = e.text.slice(i - 1, i + 1); if (enBg.has(bg)) cov.add(bg); }
      const obj = e.note ? { count: e.count, note: e.note, text: e.text } : { count: e.count, text: e.text };
      byteAccum += ENC.encode(JSON.stringify(obj)).length;
      entriesOut.push(obj);
      hashEntries.push({ text: e.text, normalizedReading: '', count: e.count });
    }
    p.coverageRatio = enBg.size ? Math.min(1, cov.size / enBg.size) : 0;
  } else {
    const dims = new Uint8Array(QUANPIN_DIMS);
    for (const e of clean) {
      tokAccum += e.syllables.length * e.count;
      for (const s of e.syllables) {
        const info = lookupSyllable(s);
        if (info) {
          if (info.initialId <= ZERO_INITIAL_ID) dims[info.initialId] = 1;
          const fs = INITIALS_23.length + 1 + info.finalId;
          if (fs < QUANPIN_DIMS) dims[fs] = 1;
        }
      }
      const obj = e.note
        ? { count: e.count, note: e.note, pinyin: e.pinyin, syllables: e.syllables, text: e.text }
        : { count: e.count, pinyin: e.pinyin, syllables: e.syllables, text: e.text };
      byteAccum += ENC.encode(JSON.stringify(obj)).length;
      entriesOut.push(obj);
      hashEntries.push({ text: e.text, normalizedReading: e.pinyin, count: e.count });
    }
    let hits = 0;
    for (const v of dims) hits += v;
    p.coverageRatio = hits / QUANPIN_DIMS;
  }

  p.validEntries = clean.length;
  p.estimatedBytes = byteAccum;
  p.bankHash = computeBankHash(WORDLIST_FORMAT_VERSION, lang, kind, WORDLIST_NORMALIZER_VERSION, WORDLIST_TOKENIZER_VERSION, hashEntries);

  const rec = p.wordBankRecord;
  rec.entries = entriesOut;
  rec.hash = p.bankHash;
  rec.id = options.bankId || doc.id || ('bank-' + p.bankHash.slice(7, 19));
  rec.name = options.name || doc.name || 'Untitled Wordlist';
  rec.lang = lang;
  rec.kind = kind;
  rec.revision = Math.max(1, doc.rev);
  rec.createdAt = options.createdAtMs ?? 0;
  rec.tokenCount = Math.round(Math.min(tokAccum, 2147483647));
  rec.freqMode = VALID_MODES.has(options.freqMode) ? options.freqMode : VALID_MODES.has(doc.freqMode) ? doc.freqMode : 'general';
  rec.sandbox = Boolean(options.sandbox);
  return p;
}

export function computeEffectiveFrequencies(bank, requestedMode = '', hasExplicitWeightsOverride = null) {
  let mode = requestedMode || bank?.freqMode || 'general';
  if (!VALID_MODES.has(mode)) mode = 'general';

  const decoded = [], weights = new Set();
  let totalTok = 0;
  for (const raw of bank?.entries || []) {
    const d = decodeEntry(raw);
    if (!d) continue;
    weights.add(fmtCount(d.count));
    totalTok += bank.lang === 'zh' ? d.syllables.length * d.count : d.count;
    decoded.push(d);
  }
  const tokenCount = totalTok > 0 ? Math.round(totalTok) : (bank?.tokenCount || 0);
  const hasExplicit = typeof hasExplicitWeightsOverride === 'boolean' ? hasExplicitWeightsOverride : weights.size >= 2;
  const isUnweightedList = bank?.kind === 'list' && !hasExplicit;

  const general = new Map(), counts = new Map(), ref = refTables();
  if (bank?.lang === 'zh') {
    for (const [k, v] of ref.zhFreq) general.set(k, v);
    for (const e of decoded) {
      for (const s of e.syllables) {
        counts.set(s, (counts.get(s) || 0) + e.count);
        if (!general.has(s)) general.set(s, ZERO_OCCURRENCE_FLOOR_FREQ);
      }
    }
  } else {
    for (const bg of ref.enBg) general.set(bg, bigramFrequency(bg));
    for (const e of decoded) {
      for (let i = 1; i < e.text.length; i++) {
        const a = e.text[i - 1], b = e.text[i];
        if (a >= 'a' && a <= 'z' && b >= 'a' && b <= 'z') {
          const bg = a + b;
          counts.set(bg, (counts.get(bg) || 0) + e.count);
          if (!general.has(bg)) general.set(bg, bigramFrequency(bg));
        }
      }
    }
  }

  const units = Array.from(general.keys()).sort();
  const frequencies = {};
  const provenance = { sourceName: bank?.name || '', tokenCount, shrinkagePct: 0, effectiveMode: 'general', bankOnlyAllowed: !isUnweightedList && tokenCount > 0 };

  if (mode === 'general' || tokenCount <= 0 || ((mode === 'auto' || mode === 'bank_only') && isUnweightedList)) {
    for (const u of units) frequencies[u] = general.get(u);
    return { frequencies, provenance, lambda: 0 };
  }
  if (mode === 'bank_only') {
    provenance.effectiveMode = 'bank_only';
    provenance.shrinkagePct = 100;
    for (const u of units) { const c = counts.get(u) || 0; frequencies[u] = c > 0 ? (1000 * c) / tokenCount : ZERO_OCCURRENCE_FLOOR_FREQ; }
    return { frequencies, provenance, lambda: 1 };
  }
  provenance.effectiveMode = 'auto';
  const lambda = tokenCount / (tokenCount + SHRINKAGE_TAU);
  provenance.shrinkagePct = lambda * 100;
  for (const u of units) {
    const c = counts.get(u) || 0;
    frequencies[u] = (1 - lambda) * general.get(u) + lambda * (c > 0 ? (1000 * c) / tokenCount : 0);
  }
  return { frequencies, provenance, lambda };
}

const cleanTsv = (s) => String(s || '').replace(/[\t\r\n]/g, ' ');
function escCsv(raw, protect) {
  let c = String(raw ?? '');
  if (protect && c && /^[=+\-@\t\r]/.test(c)) c = "'" + c;
  return /[,"\r\n]/.test(c) ? '"' + c.replace(/"/g, '""') + '"' : c;
}

export function exportWordBankTsv(bank) {
  const zh = bank.lang === 'zh';
  const lines = [
    '#! weakkey-wordlist 1',
    '# name: ' + cleanTsv(bank.name || 'Untitled Wordlist'),
    '# lang: ' + (zh ? 'zh' : 'en'),
    '# kind: ' + (bank.kind === 'corpus' ? 'corpus' : 'list'),
    '# version: ' + Math.max(1, bank.revision || 1),
    zh ? '# columns: word,pinyin,weight,note' : '# columns: word,weight,note',
  ];
  for (const raw of bank.entries || []) {
    const d = decodeEntry(raw);
    if (!d) continue;
    let l = cleanTsv(d.text) + '\t' + (zh ? cleanTsv(d.pinyin) + '\t' : '') + fmtCount(d.count);
    if (d.note) l += '\t' + cleanTsv(d.note);
    lines.push(l);
  }
  return lines.join('\n') + '\n';
}

export function exportWordBankCsvBom(bank) {
  const zh = bank.lang === 'zh';
  const lines = [zh ? 'word,pinyin,weight,note' : 'word,weight,note'];
  for (const raw of bank.entries || []) {
    const d = decodeEntry(raw);
    if (!d) continue;
    const cols = [escCsv(d.text, true)];
    if (zh) cols.push(escCsv(d.pinyin, true));
    cols.push(escCsv(fmtCount(d.count), false), escCsv(d.note, true));
    lines.push(cols.join(','));
  }
  return '\ufeff' + lines.join('\r\n') + '\r\n';
}

export function exportWordBankPackJson(bank) {
  const entries = [];
  for (const raw of bank.entries || []) {
    const d = decodeEntry(raw);
    if (!d) continue;
    const o = {};
    if (d.note) o.note = d.note;
    if (d.pinyin) o.pinyin = d.pinyin;
    o.text = d.text;
    o.weight = d.count;
    entries.push(o);
  }
  return JSON.stringify({
    entries,
    format: 'weakkey-pack',
    meta: {
      freqMode: bank.freqMode, hash: bank.hash, id: bank.id, kind: bank.kind, lang: bank.lang,
      name: bank.name, normalizerVersion: bank.normalizerVersion, revision: bank.revision,
      tokenCount: bank.tokenCount, tokenizerVersion: bank.tokenizerVersion,
    },
    version: WORDLIST_FORMAT_VERSION,
  }, null, 2);
}

export function exportBuiltinTemplate(lang, format = EXPORT_FORMATS.TSV) {
  const zh = lang === 'zh';
  const entries = [], hashEntries = [];
  let tokenCount = 0;
  if (zh) {
    for (const e of ZH_WORDS) {
      entries.push({ count: 1, pinyin: e.pinyin, text: e.word });
      hashEntries.push({ text: e.word, normalizedReading: e.pinyin, count: 1 });
      tokenCount += e.syllables.length;
    }
  } else {
    for (const w of WORDS) {
      entries.push({ count: 1, text: w });
      hashEntries.push({ text: w, normalizedReading: '', count: 1 });
      tokenCount++;
    }
  }
  const bank = {
    id: zh ? 'builtin-zh' : 'builtin-en',
    hash: computeBankHash(WORDLIST_FORMAT_VERSION, zh ? 'zh' : 'en', 'list', WORDLIST_NORMALIZER_VERSION, WORDLIST_TOKENIZER_VERSION, hashEntries),
    name: zh ? 'WeakKey Builtin Chinese' : 'WeakKey Builtin English',
    lang: zh ? 'zh' : 'en', kind: 'list', revision: 1, createdAt: 0,
    normalizerVersion: WORDLIST_NORMALIZER_VERSION, tokenizerVersion: WORDLIST_TOKENIZER_VERSION,
    tokenCount, freqMode: 'general', sandbox: false, entries,
  };
  if (format === EXPORT_FORMATS.CSV_BOM) return exportWordBankCsvBom(bank);
  if (format === EXPORT_FORMATS.PACK_JSON) return exportWordBankPackJson(bank);
  return exportWordBankTsv(bank);
}
