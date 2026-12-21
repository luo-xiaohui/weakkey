import assert from 'node:assert/strict';
import {
  EXPORT_FORMATS,
  SHRINKAGE_TAU,
  computeBankHash,
  computeEffectiveFrequencies,
  exportBuiltinTemplate,
  exportWordBankCsvBom,
  exportWordBankPackJson,
  exportWordBankTsv,
  parseWordlistPreview,
  preprocessText,
  sha256Hex,
} from '../src/core/wordlist_codec.js';

let passed = 0;
function test(name, fn) {
  fn();
  passed += 1;
  console.log(`  [PASS] ${name}`);
}

test('preprocess strips BOM, normalizes CRLF, filters zero-width and fullwidth space', () => {
  const out = preprocessText('\uFEFFhello\u200B\u3000world\r\nfoo\rbar');
  assert.equal(out, 'hello world\nfoo\nbar');
});

test('SHA-256 and computeBankHash determinism (order-independent)', () => {
  assert.equal(
    sha256Hex('abc'),
    'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad'
  );
  const h1 = computeBankHash(1, 'en', 'list', 1, 1, [
    { text: 'beta', normalizedReading: '', count: 1 },
    { text: 'alpha', normalizedReading: '', count: 2 },
  ]);
  const h2 = computeBankHash(1, 'en', 'list', 1, 1, [
    { text: 'alpha', normalizedReading: '', count: 2 },
    { text: 'beta', normalizedReading: '', count: 1 },
  ]);
  assert.equal(h1, h2);
  assert.match(h1, /^sha256:[0-9a-f]{64}$/);
});

test('Format 1: .wkpack.json parse and roundtrip', () => {
  const raw = JSON.stringify({
    format: 'weakkey-pack',
    schema_version: 1,
    meta: { name: 'Net Terms', lang: 'zh', kind: 'list' },
    entries: [
      { text: '银行', pinyin: ['yin', 'hang'], weight: 10 },
      { text: '协议', pinyin: ['xie', 'yi'], weight: 5 },
    ],
  });
  const preview = parseWordlistPreview(raw);
  assert.equal(preview.validEntries, 2);
  assert.equal(preview.detectedLang, 'zh');
  const exported = exportWordBankPackJson(preview.wordBankRecord);
  const again = parseWordlistPreview(exported);
  assert.equal(again.wordBankRecord.hash, preview.wordBankRecord.hash);
});

test('Format 2: Qwerty Learner JSON forces list kind', () => {
  const raw = JSON.stringify([
    { name: 'algorithm', trans: ['算法'] },
    { name: 'compiler', trans: ['编译器'] },
  ]);
  const preview = parseWordlistPreview(raw);
  assert.equal(preview.detectedLang, 'en');
  assert.equal(preview.detectedKind, 'list');
  assert.equal(preview.validEntries, 2);
});

test('Format 3: WeakKey TSV header + pinyin normalization', () => {
  const raw = [
    '#! weakkey-wordlist 1',
    '# name: Demo ZH',
    '# lang: zh',
    '# kind: list',
    '# columns: text,pinyin,weight',
    '旅游\tlv3 you2\t8',
    '西安\txi\'an\t6',
  ].join('\n');
  const preview = parseWordlistPreview(raw);
  assert.equal(preview.validEntries, 2);
  assert.deepEqual(preview.wordBankRecord.entries[0].syllables, ['lv', 'you']);
  assert.deepEqual(preview.wordBankRecord.entries[1].syllables, ['xi', 'an']);
});

test('Format 4: Anki text strips HTML and sound markers', () => {
  const raw = [
    '#separator:tab',
    '#html:true',
    '<b>keyboard</b>[sound:k.mp3]\t键盘',
    '<i>typing</i>\t打字',
  ].join('\n');
  const preview = parseWordlistPreview(raw);
  assert.equal(preview.validEntries, 2);
  assert.equal(preview.wordBankRecord.entries[0].text, 'keyboard');
});

test('Format 5: RFC 4180 CSV with quotes and commas', () => {
  const raw = 'word,weight,note\n"hello",5,"a, ""quoted"" note"\n"world",3,"b"\n';
  const preview = parseWordlistPreview(raw);
  assert.equal(preview.validEntries, 2);
  assert.equal(preview.hasExplicitWeights, true);
});

test('Format 6: Excel Tab paste + Chinese FMM polyphone disambiguation & override', () => {
  const raw = '银行\t5\n重庆\t4\n长假\t3\n';
  const preview = parseWordlistPreview(raw);
  assert.equal(preview.detectedLang, 'zh');
  assert.equal(preview.validEntries, 3);
  const bankEntry = preview.wordBankRecord.entries.find((e) => e.text === '银行');
  assert.deepEqual(bankEntry.syllables, ['yin', 'hang']);
  const chongqing = preview.wordBankRecord.entries.find((e) => e.text === '重庆');
  assert.deepEqual(chongqing.syllables, ['chong', 'qing']);
  const changjia = preview.wordBankRecord.entries.find((e) => e.text === '长假');
  assert.ok(changjia);
  const overridden = parseWordlistPreview(raw, {
    polyphoneOverrides: { '2:0': 'chang' },
  });
  const cj2 = overridden.wordBankRecord.entries.find((e) => e.text === '长假');
  assert.equal(cj2.syllables[0], 'chang');
});

test('tau=5000 shrinkage and unweighted list disables bank_only', () => {
  assert.equal(SHRINKAGE_TAU, 5000);
  const listPrev = parseWordlistPreview('alpha\nbeta\ngamma\ndelta\n');
  assert.equal(listPrev.detectedKind, 'list');
  assert.equal(listPrev.hasExplicitWeights, false);
  const res = computeEffectiveFrequencies(listPrev.wordBankRecord, 'bank_only', false);
  assert.equal(res.provenance.bankOnlyAllowed, false);
  assert.equal(res.provenance.effectiveMode, 'general');

  const corpusText = Array.from({ length: 120 }, (_, i) =>
    i % 2 === 0
      ? 'the quick brown fox jumps over the lazy dog.'
      : 'typing speed improves with deliberate practice.'
  ).join('\n');
  const corpusPrev = parseWordlistPreview(corpusText);
  assert.equal(corpusPrev.detectedKind, 'corpus');
  const autoRes = computeEffectiveFrequencies(corpusPrev.wordBankRecord, 'auto');
  assert.equal(autoRes.provenance.bankOnlyAllowed, true);
  assert.ok(autoRes.provenance.shrinkagePct > 0 && autoRes.provenance.shrinkagePct < 100);
});

test('UTF-8-BOM CSV formula injection protection & builtin templates', () => {
  const csv = exportWordBankCsvBom({
    name: 'Safety',
    lang: 'en',
    kind: 'list',
    entries: [
      { text: '=CMD()', pinyin: '', count: 1, note: '+SUM(A1)' },
      { text: '@evil', pinyin: '', count: 1, note: '-1+2' },
    ],
  });
  assert.ok(csv.startsWith('\uFEFF'));
  assert.ok(csv.includes("'=CMD()"));
  assert.ok(csv.includes("'+SUM(A1)"));
  assert.ok(csv.includes("'@evil"));
  assert.ok(csv.includes("'-1+2"));

  const enTsv = exportBuiltinTemplate('en', EXPORT_FORMATS.TSV);
  assert.ok(enTsv.startsWith('#! weakkey-wordlist 1'));
  const zhCsv = exportBuiltinTemplate('zh', EXPORT_FORMATS.CSV_BOM);
  assert.ok(zhCsv.startsWith('\uFEFF'));
  const enTsv2 = exportWordBankTsv({
    name: 'Sample',
    lang: 'en',
    kind: 'list',
    entries: [{ text: 'hello', pinyin: '', count: 3 }],
  });
  assert.ok(enTsv2.includes('hello\t3'));
});

console.log(`All ${passed} JS wordlist_codec tests passed.`);
