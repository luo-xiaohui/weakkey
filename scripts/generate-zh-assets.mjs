#!/usr/bin/env node
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');

const SPEC_WORD_BANK = path.join(ROOT, 'spec', 'zh-word-bank.tsv');
const SPEC_CHAR_DEFAULT = path.join(ROOT, 'spec', 'zh-char-default.txt');
const SPEC_POLY_ALTS = path.join(ROOT, 'spec', 'zh-polyphone-alts.txt');
const SPEC_POLY_PHRASES = path.join(ROOT, 'spec', 'zh-polyphone-phrases.tsv');

const OUT_WB_HPP = path.join(ROOT, 'src', 'core', 'zh_word_bank.hpp');
const OUT_WB_CPP = path.join(ROOT, 'src', 'core', 'zh_word_bank.cpp');
const OUT_WB_JS = path.join(ROOT, 'web', 'src', 'core', 'zh_word_bank.js');

const OUT_FMM_HPP = path.join(ROOT, 'src', 'core', 'zh_fmm_annotator.hpp');
const OUT_FMM_CPP = path.join(ROOT, 'src', 'core', 'zh_fmm_annotator.cpp');
const OUT_FMM_JS = path.join(ROOT, 'web', 'src', 'core', 'zh_fmm_annotator.js');

const ZH_CORE_WORD_COUNT = 1055;
const ZH_TEST_WORD_COUNT = 360;

// Hard byte budgets
const BUDGET_WB_JS = 55000;
const BUDGET_CHAR_DEFAULT_JS = 32000;
const BUDGET_POLY_ALTS_JS = 10000;
const BUDGET_POLY_PHRASES_JS = 65000;
const BUDGET_FMM_JS = 105000;
const CPP_CHUNK_MAX_BYTES = 8192; // Strictly under 12 KB MSVC C2026 limit

// Standard 411 Mandarin toneless syllables (ü -> v only in lv/nv/lve/nve; n/ng -> en; no m/hm/hng)
const VALID_SYLLABLES = new Set(
  (
    'a ai an ang ao ba bai ban bang bao bei ben beng bi bian biao bie bin bing bo bu ' +
    'ca cai can cang cao ce cen ceng cha chai chan chang chao che chen cheng chi chong chou chu chua chuai chuan chuang chui chun chuo ci cong cou cu cuan cui cun cuo ' +
    'da dai dan dang dao de dei den deng di dia dian diao die ding diu dong dou du duan dui dun duo ' +
    'e ei en eng er fa fan fang fei fen feng fou fu ' +
    'ga gai gan gang gao ge gei gen geng gong gou gu gua guai guan guang gui gun guo ' +
    'ha hai han hang hao he hei hen heng hong hou hu hua huai huan huang hui hun huo ' +
    'ji jia jian jiang jiao jie jin jing jiong jiu ju juan jue jun ' +
    'ka kai kan kang kao ke kei ken keng kong kou ku kua kuai kuan kuang kui kun kuo ' +
    'la lai lan lang lao le lei leng li lia lian liang liao lie lin ling liu lo long lou lu luan lun luo lv lve ' +
    'ma mai man mang mao me mei men meng mi mian miao mie min ming miu mo mou mu ' +
    'na nai nan nang nao ne nei nen neng ni nian niang niao nie nin ning niu nong nou nu nuan nun nuo nv nve ' +
    'o ou pa pai pan pang pao pei pen peng pi pian piao pie pin ping po pou pu ' +
    'qi qia qian qiang qiao qie qin qing qiong qiu qu quan que qun ' +
    'ran rang rao re ren reng ri rong rou ru rua ruan rui run ruo ' +
    'sa sai san sang sao se sei sen seng sha shai shan shang shao she shei shen sheng shi shou shu shua shuai shuan shuang shui shun shuo si song sou su suan sui sun suo ' +
    'ta tai tan tang tao te teng ti tian tiao tie ting tong tou tu tuan tui tun tuo ' +
    'wa wai wan wang wei wen weng wo wu ' +
    'xi xia xian xiang xiao xie xin xing xiong xiu xu xuan xue xun ' +
    'ya yan yang yao ye yi yin ying yo yong you yu yuan yue yun ' +
    'za zai zan zang zao ze zei zen zeng zha zhai zhan zhang zhao zhe zhei zhen zheng zhi zhong zhou zhu zhua zhuai zhuan zhuang zhui zhun zhuo zi zong zou zu zuan zui zun zuo'
  ).split(/\s+/)
);

const ALLOWED_V_SYLLABLES = new Set(['lv', 'nv', 'lve', 'nve']);

const INITIALS = ['b', 'p', 'm', 'f', 'd', 't', 'n', 'l', 'g', 'k', 'h', 'j', 'q', 'x', 'zh', 'ch', 'sh', 'r', 'z', 'c', 's', 'y', 'w'];
const FINALS = [
  'a', 'o', 'e', 'i', 'u', 'v', 'ai', 'ei', 'ui', 'ao', 'ou', 'iu', 'ie', 've', 'er',
  'an', 'en', 'in', 'un', 'vn', 'ang', 'eng', 'ing', 'ong',
  'ia', 'iao', 'ian', 'iang', 'iong', 'ua', 'uo', 'uai', 'uan', 'uang',
];

// Curated denylist gate for Chinese word bank
const ZH_DENYLIST = new Set([
  '他妈', '他妈的', '妈的', '操你', '傻逼', '牛逼', '装逼', '撕逼', '逗逼', '草泥马', '卧槽', '我靠', '尼玛', '滚蛋', '王八蛋',
  '混蛋', '杂种', '畜生', '蠢货', '白痴', '智障', '神经病', '变态', '流氓', '强奸', '强暴', '淫秽', '色情', '嫖娼',
  '卖淫', '妓女', '娼妓', '自杀', '自残', '屠杀', '血腥', '虐待', '绑架', '勒索', '抢劫', '杀人', '谋杀', '枪杀', '暗杀',
  '毒品', '吸毒', '贩毒', '海洛因', '冰毒', '大麻', '赌博', '赌徒', '诈骗', '贪污', '受贿', '腐败',
  '共产党', '国民党', '民进党', '中共', '中南海', '党中央', '党政', '党委', '党员', '党建', '党章', '党组', '党支部',
  '党委书记', '毛泽东', '邓小平', '江泽民', '胡锦涛', '习近平', '周恩来', '朱德', '刘少奇', '林彪', '蒋介石', '孙中山',
  '台独', '港独', '藏独', '疆独', '法轮功', '文革', '文化大革命', '六四', '天安门', '反革命', '右派', '左派', '阶级斗争',
  '无产阶级', '资产阶级', '社会主义', '资本主义', '马克思主义', '列宁主义', '意识形态', '政治局', '人大常委会',
  '政协', '国务院', '中央军委', '中纪委', '统战部', '宣传部', '组织部', '政法委', '省委', '市委', '县委', '区委',
  '常委会', '委员长', '检察长', '解放军', '义和团', '敏感词', '翻墙',
  '给力', '神马', '浮云', '雷人', '囧', '火星文', '灌水', '屌丝', '土豪', '绿茶婊', '奇葩', '坑爹',
]);

// Forbidden upstream license / dataset fingerprints (constructed via join so this script does not trip its own check)
const FORBIDDEN_FINGERPRINTS = [
  ['cc', '_', 'cedict'].join(''),
  ['zdic', '.txt'].join(''),
  ['zdic', '_', 'cibs'].join(''),
  ['zdic', '_', 'cybs'].join(''),
  ['large', '_', 'pinyin'].join(''),
  ['SUBTLEX', '-CH'].join(''),
  ['rime', '-ice'].join(''),
  ['rime', '-essay'].join(''),
  ['THU', 'OCL'].join(''),
  ['CC ', 'BY-SA'].join(''),
  ['GPL', '-3.0'].join(''),
  ['LGPL', '-3.0'].join(''),
];

function validateSyllable(syl, ctx) {
  if (!VALID_SYLLABLES.has(syl)) {
    throw new Error(`Invalid Mandarin toneless syllable ${JSON.stringify(syl)} in ${ctx}`);
  }
  if (syl.includes('v') && !ALLOWED_V_SYLLABLES.has(syl)) {
    throw new Error(`Disallowed 'v' syllable ${JSON.stringify(syl)} in ${ctx}`);
  }
}

function splitSyllable(syl) {
  let init = '';
  for (const cand of ['zh', 'ch', 'sh', 'b', 'p', 'm', 'f', 'd', 't', 'n', 'l', 'g', 'k', 'h', 'j', 'q', 'x', 'r', 'z', 'c', 's', 'y', 'w']) {
    if (syl.startsWith(cand)) {
      init = cand;
      break;
    }
  }
  let fin = syl.slice(init.length);
  if (init === 'y') {
    if (fin === 'i') fin = 'i';
    else if (fin === 'u') fin = 'v';
    else if (fin === 'ue') fin = 've';
    else if (fin === 'uan') fin = 'uan';
    else if (fin === 'un') fin = 'vn';
    else if (fin === 'in') fin = 'in';
    else if (fin === 'ing') fin = 'ing';
    else if (fin === 'ong') fin = 'iong';
    else if (fin === 'a') fin = 'ia';
    else if (fin === 'ao') fin = 'iao';
    else if (fin === 'an') fin = 'ian';
    else if (fin === 'ang') fin = 'iang';
    else if (fin === 'e') fin = 'ie';
    else if (fin === 'ou') fin = 'iu';
  } else if (init === 'w') {
    if (fin === 'u') fin = 'u';
    else if (fin === 'a') fin = 'ua';
    else if (fin === 'o') fin = 'uo';
    else if (fin === 'ai') fin = 'uai';
    else if (fin === 'ei') fin = 'ui';
    else if (fin === 'an') fin = 'uan';
    else if (fin === 'en') fin = 'un';
    else if (fin === 'ang') fin = 'uang';
    else if (fin === 'eng') fin = 'eng';
  } else if (init === 'j' || init === 'q' || init === 'x') {
    if (fin === 'u') fin = 'v';
    else if (fin === 'ue') fin = 've';
    else if (fin === 'un') fin = 'vn';
  }
  return { init, fin };
}

function isHoldoutWord(word) {
  const digest = crypto.createHash('sha256').update(`wk-h1\0zh\0${word}`, 'utf8').digest();
  return (digest.readUInt32BE(0) % 5) === 0;
}

function readLines(filePath) {
  if (!fs.existsSync(filePath)) {
    throw new Error(`Missing spec file: ${filePath}`);
  }
  const raw = fs.readFileSync(filePath, 'utf8').replace(/\r\n/g, '\n');
  const lines = raw.split('\n');
  if (lines.length > 0 && lines[lines.length - 1] === '') lines.pop();
  return { raw, lines };
}

function scanLicenseFingerprints(label, text) {
  for (const fp of FORBIDDEN_FINGERPRINTS) {
    if (text.includes(fp)) {
      throw new Error(`Forbidden upstream/license fingerprint "${fp}" detected in ${label}`);
    }
  }
}

function loadAndValidateSpecs() {
  // 1. spec/zh-char-default.txt
  const defRaw = readLines(SPEC_CHAR_DEFAULT);
  scanLicenseFingerprints('spec/zh-char-default.txt', defRaw.raw);
  const charDefault = new Map();
  const defRows = [];
  let prevSyl = '';
  for (let i = 0; i < defRaw.lines.length; i++) {
    const line = defRaw.lines[i];
    const idx = line.indexOf(':');
    if (idx <= 0) throw new Error(`Invalid zh-char-default.txt line ${i + 1}: ${line}`);
    const syl = line.slice(0, idx);
    const charsStr = line.slice(idx + 1);
    validateSyllable(syl, `zh-char-default.txt:${i + 1}`);
    if (prevSyl && syl <= prevSyl) {
      throw new Error(`zh-char-default.txt not strictly sorted at line ${i + 1}: ${syl} <= ${prevSyl}`);
    }
    prevSyl = syl;
    const cps = Array.from(charsStr);
    if (cps.length === 0) throw new Error(`Empty char list for syllable ${syl}`);
    for (const ch of cps) {
      if (charDefault.has(ch)) {
        throw new Error(`Duplicate character ${ch} in zh-char-default.txt`);
      }
      charDefault.set(ch, syl);
    }
    defRows.push({ syl, charsStr });
  }
  if (charDefault.size !== 8105) {
    throw new Error(`Expected exactly 8105 characters in zh-char-default.txt, got ${charDefault.size}`);
  }

  // 2. spec/zh-polyphone-alts.txt
  const altRaw = readLines(SPEC_POLY_ALTS);
  scanLicenseFingerprints('spec/zh-polyphone-alts.txt', altRaw.raw);
  const polyAlts = new Map();
  const altRows = [];
  for (let i = 0; i < altRaw.lines.length; i++) {
    const line = altRaw.lines[i];
    const idx = line.indexOf(':');
    if (idx <= 0) throw new Error(`Invalid zh-polyphone-alts.txt line ${i + 1}: ${line}`);
    const ch = line.slice(0, idx);
    const alts = line.slice(idx + 1).split(',');
    if (Array.from(ch).length !== 1 || !charDefault.has(ch)) {
      throw new Error(`Polyphone char ${ch} not in 8105 table at line ${i + 1}`);
    }
    if (polyAlts.has(ch)) throw new Error(`Duplicate polyphone char ${ch} at line ${i + 1}`);
    const defSyl = charDefault.get(ch);
    const seenAlt = new Set();
    for (const a of alts) {
      validateSyllable(a, `zh-polyphone-alts.txt:${i + 1}`);
      if (a === defSyl) throw new Error(`Default syllable ${a} repeated in alts for ${ch}`);
      if (seenAlt.has(a)) throw new Error(`Duplicate alt ${a} for ${ch}`);
      seenAlt.add(a);
    }
    polyAlts.set(ch, alts);
    altRows.push({ ch, alts });
  }
  if (polyAlts.size < 700 || polyAlts.size > 800) {
    throw new Error(`Expected 700-800 polyphone chars in zh-polyphone-alts.txt, got ${polyAlts.size}`);
  }

  // 3. spec/zh-polyphone-phrases.tsv
  const phrRaw = readLines(SPEC_POLY_PHRASES);
  scanLicenseFingerprints('spec/zh-polyphone-phrases.tsv', phrRaw.raw);
  const phraseMap = new Map();
  const phraseRows = [];
  for (let i = 0; i < phrRaw.lines.length; i++) {
    const line = phrRaw.lines[i];
    const parts = line.split('\t');
    if (parts.length !== 2) throw new Error(`Invalid zh-polyphone-phrases.tsv line ${i + 1}`);
    const [word, pyStr] = parts;
    const cps = Array.from(word);
    if (cps.length < 2 || cps.length > 4) {
      throw new Error(`Phrase length out of 2..4 range at line ${i + 1}: ${word}`);
    }
    if (!cps.every(c => /^[\u4E00-\u9FFF]$/.test(c) && charDefault.has(c))) {
      throw new Error(`Invalid chars in phrase at line ${i + 1}: ${word}`);
    }
    const pys = pyStr.split(' ');
    if (pys.length !== cps.length) {
      throw new Error(`Syllable count mismatch at line ${i + 1}: ${word} -> ${pyStr}`);
    }
    let differs = false;
    for (let j = 0; j < cps.length; j++) {
      validateSyllable(pys[j], `zh-polyphone-phrases.tsv:${i + 1}`);
      if (pys[j] !== charDefault.get(cps[j])) {
        differs = true;
        const alts = polyAlts.get(cps[j]);
        if (!alts || !alts.includes(pys[j])) {
          throw new Error(`Non-default syllable ${pys[j]} for ${cps[j]} in ${word} missing from zh-polyphone-alts.txt`);
        }
      }
    }
    if (!differs) {
      throw new Error(`Phrase ${word} at line ${i + 1} has no deviation from default single-char readings`);
    }
    if (phraseMap.has(word)) throw new Error(`Duplicate phrase ${word} at line ${i + 1}`);
    phraseMap.set(word, pyStr);
    phraseRows.push({ word, pyStr });
  }
  if (phraseRows.length < 1000 || phraseRows.length > 3500) {
    throw new Error(`Expected 1000-3500 phrases in zh-polyphone-phrases.tsv, got ${phraseRows.length}`);
  }

  // 4. spec/zh-word-bank.tsv
  const wbRaw = readLines(SPEC_WORD_BANK);
  scanLicenseFingerprints('spec/zh-word-bank.tsv', wbRaw.raw);
  const wbSeen = new Set();
  const wbRows = [];
  let multiCharCount = 0;
  const initCounts = new Map(INITIALS.map(x => [x, 0]));
  const finCounts = new Map(FINALS.map(x => [x, 0]));
  for (let i = 0; i < wbRaw.lines.length; i++) {
    const line = wbRaw.lines[i];
    const parts = line.split('\t');
    if (parts.length !== 2) throw new Error(`Invalid zh-word-bank.tsv line ${i + 1}`);
    const [word, pyStr] = parts;
    const cps = Array.from(word);
    if (cps.length < 1 || cps.length > 4) {
      throw new Error(`Word length out of 1..4 range at line ${i + 1}: ${word}`);
    }
    if (!cps.every(c => /^[\u4E00-\u9FFF]$/.test(c) && charDefault.has(c))) {
      throw new Error(`Invalid chars in word bank at line ${i + 1}: ${word}`);
    }
    if (wbSeen.has(word)) throw new Error(`Duplicate word at line ${i + 1}: ${word}`);
    if (ZH_DENYLIST.has(word)) throw new Error(`Denylisted word at line ${i + 1}: ${word}`);
    const pys = pyStr.split(' ');
    if (pys.length !== cps.length) {
      throw new Error(`Syllable count mismatch in word bank at line ${i + 1}: ${word}`);
    }
    const seenI = new Set();
    const seenF = new Set();
    for (const s of pys) {
      validateSyllable(s, `zh-word-bank.tsv:${i + 1}`);
      const { init, fin } = splitSyllable(s);
      if (initCounts.has(init)) seenI.add(init);
      if (finCounts.has(fin)) seenF.add(fin);
    }
    for (const x of seenI) initCounts.set(x, initCounts.get(x) + 1);
    for (const x of seenF) finCounts.set(x, finCounts.get(x) + 1);
    if (cps.length >= 2 && cps.length <= 4) multiCharCount++;
    wbSeen.add(word);
    wbRows.push({ word, pyStr, pys, holdout: isHoldoutWord(word) });
  }
  if (wbRows.length !== 3000) {
    throw new Error(`Expected 3000 words in zh-word-bank.tsv, got ${wbRows.length}`);
  }
  const multiRatio = multiCharCount / wbRows.length;
  if (multiRatio < 0.92) {
    throw new Error(`2-4 char word ratio ${(multiRatio * 100).toFixed(1)}% < 92%`);
  }
  const minInit = Math.min(...initCounts.values());
  const minFin = Math.min(...finCounts.values());
  if (minInit < 12 || minFin < 12) {
    throw new Error(`Coverage gate failed: minInitial=${minInit}, minFinal=${minFin} (need >= 12)`);
  }

  return { defRows, charDefault, altRows, polyAlts, phraseRows, phraseMap, wbRows, multiRatio, minInit, minFin };
}

// Helper: encode UTF-8 text into chunked C++ uint8_t arrays (100% pure ASCII, each chunk <= 8192 bytes)
function emitCppByteChunks(prefix, utf8Text) {
  const buf = Buffer.from(utf8Text, 'utf8');
  const chunkNames = [];
  const decls = [];
  for (let offset = 0, idx = 0; offset < buf.length; offset += CPP_CHUNK_MAX_BYTES, idx++) {
    const slice = buf.subarray(offset, Math.min(offset + CPP_CHUNK_MAX_BYTES, buf.length));
    const name = `${prefix}Chunk${idx}`;
    chunkNames.push(name);
    const rows = [];
    for (let j = 0; j < slice.length; j += 16) {
      const lineBytes = [];
      for (let k = j; k < Math.min(j + 16, slice.length); k++) {
        lineBytes.push(`0x${slice[k].toString(16).padStart(2, '0')}`);
      }
      rows.push('  ' + lineBytes.join(', '));
    }
    decls.push(`constexpr std::array<std::uint8_t, ${slice.length}> ${name} = {\n${rows.join(',\n')}\n};`);
  }
  const spanInit = chunkNames
    .map(n => `  std::string_view(reinterpret_cast<const char*>(${n}.data()), ${n}.size())`)
    .join(',\n');
  decls.push(`const std::array<std::string_view, ${chunkNames.length}> ${prefix}Chunks = {\n${spanInit}\n};`);
  return decls.join('\n\n');
}

function generateZhWordBankHpp() {
  return `// AUTO-GENERATED from spec/zh-word-bank.tsv via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

struct ZhWordEntry {
  std::string word;
  std::string pinyin;
  std::vector<std::string> syllables;
  bool holdout = false;
};

class ZhWordBank {
 public:
  static constexpr std::size_t kZhCoreWordCount = ${ZH_CORE_WORD_COUNT};
  static constexpr std::size_t kZhTestWordCount = ${ZH_TEST_WORD_COUNT};

  static const ZhWordBank& instance();

  const std::vector<ZhWordEntry>& entries() const { return entries_; }
  const ZhWordEntry* find(const std::string& word) const;
  const std::vector<int>& wordsForSyllable(const std::string& syllable) const;
  const std::vector<int>& wordsForInitial(const std::string& initial) const;
  const std::vector<int>& wordsForFinal(const std::string& finalKey) const;
  double wordFreqWeight(int index) const;

  bool isHoldoutIndex(std::size_t index) const;
  static bool isHoldoutWord(const std::string& word);

 private:
  ZhWordBank();

  std::vector<ZhWordEntry> entries_;
  std::unordered_map<std::string, int> wordToIndex_;
  std::unordered_map<std::string, std::vector<int>> syllableIndex_;
  std::unordered_map<std::string, std::vector<int>> initialIndex_;
  std::unordered_map<std::string, std::vector<int>> finalIndex_;
  static const std::vector<int> kEmptyIndices;
};

} // namespace weakkey::core
`;
}

function generateZhWordBankCpp(wbRows) {
  const payload = wbRows.map(r => `${r.word}\t${r.pyStr}`).join('\n');
  const chunksCode = emitCppByteChunks('kZhWordBank', payload);

  // Build deterministic holdout bitset (3000 bits -> 94 uint32_t words)
  const bitWords = new Uint32Array(Math.ceil(wbRows.length / 32));
  for (let i = 0; i < wbRows.length; i++) {
    if (wbRows[i].holdout) {
      bitWords[i >>> 5] |= (1 << (i & 31)) >>> 0;
    }
  }
  const bitRows = [];
  for (let i = 0; i < bitWords.length; i += 8) {
    const seg = [];
    for (let j = i; j < Math.min(i + 8, bitWords.length); j++) {
      seg.push(`0x${bitWords[j].toString(16).padStart(8, '0')}u`);
    }
    bitRows.push('  ' + seg.join(', '));
  }

  return `// AUTO-GENERATED from spec/zh-word-bank.tsv via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
#include "core/zh_word_bank.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <utility>

namespace weakkey::core {
namespace {

${chunksCode}

constexpr std::array<std::uint32_t, ${bitWords.length}> kHoldoutBitset = {
${bitRows.join(',\n')}
};

constexpr std::array<std::uint32_t, 64> kSha256K = {
  0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
  0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
  0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
  0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
  0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
  0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
  0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
  0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

inline std::uint32_t rotr32(std::uint32_t x, std::uint32_t n) {
  return (x >> n) | (x << (32u - n));
}

std::uint32_t sha256FirstWordBE(std::string_view input) {
  std::array<std::uint32_t, 8> h = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };
  const std::uint64_t bitLen = static_cast<std::uint64_t>(input.size()) * 8ull;
  std::vector<std::uint8_t> msg(input.begin(), input.end());
  msg.push_back(0x80u);
  while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xffu));
  }

  std::array<std::uint32_t, 64> w{};
  for (std::size_t off = 0; off < msg.size(); off += 64u) {
    for (std::size_t i = 0; i < 16u; ++i) {
      w[i] = (static_cast<std::uint32_t>(msg[off + i * 4]) << 24u) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 1]) << 16u) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 2]) << 8u) |
             static_cast<std::uint32_t>(msg[off + i * 4 + 3]);
    }
    for (std::size_t i = 16u; i < 64u; ++i) {
      const std::uint32_t s0 = rotr32(w[i - 15], 7u) ^ rotr32(w[i - 15], 18u) ^ (w[i - 15] >> 3u);
      const std::uint32_t s1 = rotr32(w[i - 2], 17u) ^ rotr32(w[i - 2], 19u) ^ (w[i - 2] >> 10u);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (std::size_t i = 0; i < 64u; ++i) {
      const std::uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
      const std::uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = S0 + maj;
      hh = g; g = f; f = e; e = d + temp1;
      d = c; c = b; b = a; a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  return h[0];
}

std::pair<std::string_view, std::string_view> splitSyllable(std::string_view syl) {
  std::string_view init;
  if (syl.size() >= 2 && (syl.substr(0, 2) == "zh" || syl.substr(0, 2) == "ch" || syl.substr(0, 2) == "sh")) {
    init = syl.substr(0, 2);
  } else if (!syl.empty()) {
    const char c = syl[0];
    if (c != 'a' && c != 'e' && c != 'o') {
      init = syl.substr(0, 1);
    }
  }
  std::string_view fin = syl.substr(init.size());
  if (init == "y") {
    if (fin == "u") fin = "v";
    else if (fin == "ue") fin = "ve";
    else if (fin == "un") fin = "vn";
    else if (fin == "ong") fin = "iong";
    else if (fin == "a") fin = "ia";
    else if (fin == "ao") fin = "iao";
    else if (fin == "an") fin = "ian";
    else if (fin == "ang") fin = "iang";
    else if (fin == "e") fin = "ie";
    else if (fin == "ou") fin = "iu";
  } else if (init == "w") {
    if (fin == "a") fin = "ua";
    else if (fin == "o") fin = "uo";
    else if (fin == "ai") fin = "uai";
    else if (fin == "ei") fin = "ui";
    else if (fin == "an") fin = "uan";
    else if (fin == "en") fin = "un";
    else if (fin == "ang") fin = "uang";
  } else if (init == "j" || init == "q" || init == "x") {
    if (fin == "u") fin = "v";
    else if (fin == "ue") fin = "ve";
    else if (fin == "un") fin = "vn";
  }
  return {init, fin};
}

void pushUnique(std::vector<int>& vec, int idx) {
  if (vec.empty() || vec.back() != idx) vec.push_back(idx);
}

} // namespace

const std::vector<int> ZhWordBank::kEmptyIndices;

const ZhWordBank& ZhWordBank::instance() {
  static const ZhWordBank bank;
  return bank;
}

ZhWordBank::ZhWordBank() {
  std::string raw;
  std::size_t totalBytes = 0;
  for (const auto chunk : kZhWordBankChunks) totalBytes += chunk.size();
  raw.reserve(totalBytes);
  for (const auto chunk : kZhWordBankChunks) raw.append(chunk);

  entries_.reserve(${wbRows.length});
  wordToIndex_.reserve(${wbRows.length});

  std::size_t pos = 0;
  while (pos < raw.size()) {
    const std::size_t nl = raw.find('\\n', pos);
    const std::string_view line = nl == std::string_view::npos
      ? std::string_view(raw).substr(pos)
      : std::string_view(raw).substr(pos, nl - pos);
    pos = nl == std::string_view::npos ? raw.size() : nl + 1;
    if (line.empty()) continue;

    const std::size_t tab = line.find('\\t');
    if (tab == std::string_view::npos) continue;

    ZhWordEntry entry;
    entry.word = std::string(line.substr(0, tab));
    entry.pinyin = std::string(line.substr(tab + 1));

    const int index = static_cast<int>(entries_.size());
    entry.holdout = ((kHoldoutBitset[static_cast<std::size_t>(index) >> 5u] >> (static_cast<std::size_t>(index) & 31u)) & 1u) != 0u;

    std::size_t sPos = 0;
    while (sPos < entry.pinyin.size()) {
      const std::size_t sp = entry.pinyin.find(' ', sPos);
      const std::string_view syl = sp == std::string::npos
        ? std::string_view(entry.pinyin).substr(sPos)
        : std::string_view(entry.pinyin).substr(sPos, sp - sPos);
      sPos = sp == std::string::npos ? entry.pinyin.size() : sp + 1;
      if (syl.empty()) continue;
      entry.syllables.emplace_back(syl);
      pushUnique(syllableIndex_[std::string(syl)], index);
      const auto [init, fin] = splitSyllable(syl);
      if (!init.empty()) pushUnique(initialIndex_[std::string(init)], index);
      if (!fin.empty()) pushUnique(finalIndex_[std::string(fin)], index);
    }

    wordToIndex_.emplace(entry.word, index);
    entries_.push_back(std::move(entry));
  }
}

const ZhWordEntry* ZhWordBank::find(const std::string& word) const {
  const auto it = wordToIndex_.find(word);
  return it == wordToIndex_.end() ? nullptr : &entries_[static_cast<std::size_t>(it->second)];
}

const std::vector<int>& ZhWordBank::wordsForSyllable(const std::string& syllable) const {
  const auto it = syllableIndex_.find(syllable);
  return it == syllableIndex_.end() ? kEmptyIndices : it->second;
}

const std::vector<int>& ZhWordBank::wordsForInitial(const std::string& initial) const {
  const auto it = initialIndex_.find(initial);
  return it == initialIndex_.end() ? kEmptyIndices : it->second;
}

const std::vector<int>& ZhWordBank::wordsForFinal(const std::string& finalKey) const {
  const auto it = finalIndex_.find(finalKey);
  return it == finalIndex_.end() ? kEmptyIndices : it->second;
}

double ZhWordBank::wordFreqWeight(int index) const {
  return 1.0 / std::sqrt(index + 15.0);
}

bool ZhWordBank::isHoldoutIndex(std::size_t index) const {
  if (index >= entries_.size()) return false;
  return ((kHoldoutBitset[index >> 5u] >> (index & 31u)) & 1u) != 0u;
}

bool ZhWordBank::isHoldoutWord(const std::string& word) {
  std::string key;
  key.reserve(9u + word.size());
  key.append("wk-h1", 5u);
  key.push_back('\\0');
  key.append("zh", 2u);
  key.push_back('\\0');
  key.append(word);
  return (sha256FirstWordBE(key) % 5u) == 0u;
}

} // namespace weakkey::core
`;
}

function generateZhWordBankJs(wbRows) {
  // Compact format: "word:py\n"
  const rawData = wbRows.map(r => `${r.word}:${r.pyStr}`).join('\n');
  // Compact base64 holdout bitset (375 bytes -> 500 chars)
  const bitBytes = Buffer.alloc(Math.ceil(wbRows.length / 8));
  for (let i = 0; i < wbRows.length; i++) {
    if (wbRows[i].holdout) {
      bitBytes[i >> 3] |= (1 << (i & 7));
    }
  }
  const bitB64 = bitBytes.toString('base64');

  return `// AUTO-GENERATED from spec/zh-word-bank.tsv via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
export const ZH_CORE_WORD_COUNT = ${ZH_CORE_WORD_COUNT};
export const ZH_TEST_WORD_COUNT = ${ZH_TEST_WORD_COUNT};

const RAW_ENTRIES = \`${rawData}\`;
const HOLDOUT_B64 = "${bitB64}";

const SHA_K = [
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
  0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
  0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
  0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
  0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
];
const TE = new TextEncoder();
function rotr(x, n) { return (x >>> n) | (x << (32 - n)); }
function sha256FirstWordBE(str) {
  const bytes = TE.encode(str);
  const bitLen = bytes.length * 8;
  const padLen = ((bytes.length + 9 + 63) >> 6) << 6;
  const msg = new Uint8Array(padLen);
  msg.set(bytes);
  msg[bytes.length] = 0x80;
  const dv = new DataView(msg.buffer);
  dv.setUint32(padLen - 8, Math.floor(bitLen / 0x100000000), false);
  dv.setUint32(padLen - 4, bitLen >>> 0, false);
  let h0=0x6a09e667,h1=0xbb67ae85,h2=0x3c6ef372,h3=0xa54ff53a,h4=0x510e527f,h5=0x9b05688c,h6=0x1f83d9ab,h7=0x5be0cd19;
  const w = new Int32Array(64);
  for (let off = 0; off < padLen; off += 64) {
    for (let i = 0; i < 16; i++) w[i] = dv.getUint32(off + i * 4, false);
    for (let i = 16; i < 64; i++) {
      const s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >>> 3);
      const s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >>> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) | 0;
    }
    let a=h0,b=h1,c=h2,d=h3,e=h4,f=h5,g=h6,h=h7;
    for (let i = 0; i < 64; i++) {
      const S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const ch = (e & f) ^ (~e & g);
      const t1 = (h + S1 + ch + SHA_K[i] + w[i]) | 0;
      const S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const maj = (a & b) ^ (a & c) ^ (b & c);
      const t2 = (S0 + maj) | 0;
      h=g; g=f; f=e; e=(d+t1)|0; d=c; c=b; b=a; a=(t1+t2)|0;
    }
    h0=(h0+a)|0; h1=(h1+b)|0; h2=(h2+c)|0; h3=(h3+d)|0;
    h4=(h4+e)|0; h5=(h5+f)|0; h6=(h6+g)|0; h7=(h7+h)|0;
  }
  return h0 >>> 0;
}

function splitSyllable(syl) {
  let init = '';
  if (syl.startsWith('zh') || syl.startsWith('ch') || syl.startsWith('sh')) init = syl.slice(0, 2);
  else if (syl && syl[0] !== 'a' && syl[0] !== 'e' && syl[0] !== 'o') init = syl[0];
  let fin = syl.slice(init.length);
  if (init === 'y') {
    if (fin === 'u') fin = 'v'; else if (fin === 'ue') fin = 've'; else if (fin === 'un') fin = 'vn';
    else if (fin === 'ong') fin = 'iong'; else if (fin === 'a') fin = 'ia'; else if (fin === 'ao') fin = 'iao';
    else if (fin === 'an') fin = 'ian'; else if (fin === 'ang') fin = 'iang'; else if (fin === 'e') fin = 'ie';
    else if (fin === 'ou') fin = 'iu';
  } else if (init === 'w') {
    if (fin === 'a') fin = 'ua'; else if (fin === 'o') fin = 'uo'; else if (fin === 'ai') fin = 'uai';
    else if (fin === 'ei') fin = 'ui'; else if (fin === 'an') fin = 'uan'; else if (fin === 'en') fin = 'un';
    else if (fin === 'ang') fin = 'uang';
  } else if (init === 'j' || init === 'q' || init === 'x') {
    if (fin === 'u') fin = 'v'; else if (fin === 'ue') fin = 've'; else if (fin === 'un') fin = 'vn';
  }
  return [init, fin];
}

const HOLDOUT_BYTES = (() => {
  const abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const clean = HOLDOUT_B64.replace(/=+$/, '');
  const out = new Uint8Array((clean.length * 3) >> 2);
  let o = 0;
  for (let i = 0; i < clean.length; i += 4) {
    const a = abc.indexOf(clean[i]);
    const b = abc.indexOf(clean[i + 1]);
    const c = i + 2 < clean.length ? abc.indexOf(clean[i + 2]) : 0;
    const d = i + 3 < clean.length ? abc.indexOf(clean[i + 3]) : 0;
    out[o++] = (a << 2) | (b >> 4);
    if (i + 2 < clean.length) out[o++] = ((b & 15) << 4) | (c >> 2);
    if (i + 3 < clean.length) out[o++] = ((c & 3) << 6) | d;
  }
  return out;
})();

export const ZH_WORDS = [];
export const WORD_INDEX = new Map();
export const SYLLABLE_INDEX = new Map();
export const INITIAL_INDEX = new Map();
export const FINAL_INDEX = new Map();

function pushIdx(map, key, idx) {
  let arr = map.get(key);
  if (!arr) { arr = []; map.set(key, arr); }
  if (arr.length === 0 || arr[arr.length - 1] !== idx) arr.push(idx);
}

const lines = RAW_ENTRIES.split('\\n');
for (let idx = 0; idx < lines.length; idx++) {
  const sep = lines[idx].indexOf(':');
  const word = lines[idx].slice(0, sep);
  const pinyin = lines[idx].slice(sep + 1);
  const syllables = pinyin.split(' ');
  const holdout = ((HOLDOUT_BYTES[idx >> 3] >> (idx & 7)) & 1) === 1;
  ZH_WORDS.push(Object.freeze({ word, pinyin, syllables: Object.freeze(syllables), holdout }));
  WORD_INDEX.set(word, idx);
  for (const s of syllables) {
    pushIdx(SYLLABLE_INDEX, s, idx);
    const [init, fin] = splitSyllable(s);
    if (init) pushIdx(INITIAL_INDEX, init, idx);
    if (fin) pushIdx(FINAL_INDEX, fin, idx);
  }
}
Object.freeze(ZH_WORDS);

const EMPTY = Object.freeze([]);
export function findZhWord(word) { const i = WORD_INDEX.get(word); return i === undefined ? null : ZH_WORDS[i]; }
export function wordsForSyllable(syl) { return SYLLABLE_INDEX.get(syl) || EMPTY; }
export function wordsForInitial(init) { return INITIAL_INDEX.get(init) || EMPTY; }
export function wordsForFinal(fin) { return FINAL_INDEX.get(fin) || EMPTY; }
export function wordFreqWeight(index) { return 1 / Math.sqrt(index + 15); }
export function isHoldoutIndex(index) {
  if (index < 0 || index >= ZH_WORDS.length) return false;
  return ((HOLDOUT_BYTES[index >> 3] >> (index & 7)) & 1) === 1;
}
export function isHoldoutWord(word) {
  return (sha256FirstWordBE(\`wk-h1\\0zh\\0\${word}\`) % 5) === 0;
}
`;
}

function generateZhFmmHpp() {
  return `// AUTO-GENERATED from spec/zh-{char-default,polyphone-alts,polyphone-phrases} via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

struct ZhAmbiguousPosition {
  std::size_t index = 0;
  std::string character;
  std::string defaultSyllable;
  std::vector<std::string> candidates;
};

struct ZhFmmAnnotation {
  std::vector<std::string> syllables;
  std::vector<ZhAmbiguousPosition> ambiguousPositions;
  std::vector<std::size_t> unmappedPositions;
};

class ZhFmmAnnotator {
 public:
  static constexpr std::size_t kMaxPhraseLength = 4;

  static const ZhFmmAnnotator& instance();

  std::optional<std::string> defaultPinyin(char32_t cp) const;
  std::optional<std::string> defaultPinyin(const std::string& ch) const;

  bool isPolyphone(char32_t cp) const;
  bool isPolyphone(const std::string& ch) const;

  std::vector<std::string> getCandidates(char32_t cp) const;
  std::vector<std::string> getCandidates(const std::string& ch) const;

  std::optional<std::vector<std::string>> lookupPhrase(const std::string& phrase) const;

  ZhFmmAnnotation annotate(const std::string& utf8Text) const;

  std::size_t charDefaultCount() const { return charDefault_.size(); }
  std::size_t polyphoneCharCount() const { return polyAlts_.size(); }
  std::size_t polyphonePhraseCount() const { return phraseMap_.size(); }

 private:
  ZhFmmAnnotator();

  std::unordered_map<char32_t, std::string> charDefault_;
  std::unordered_map<char32_t, std::vector<std::string>> polyAlts_;
  std::unordered_map<std::u32string, std::vector<std::string>> phraseMap_;
};

} // namespace weakkey::core
`;
}

function generateZhFmmCpp(defRows, altRows, phraseRows) {
  const defText = defRows.map(r => `${r.syl}:${r.charsStr}`).join('\n');
  const altText = altRows.map(r => `${r.ch}:${r.alts.join(',')}`).join('\n');
  const phrText = phraseRows.map(r => `${r.word}\t${r.pyStr}`).join('\n');

  const defChunks = emitCppByteChunks('kCharDefault', defText);
  const altChunks = emitCppByteChunks('kPolyAlts', altText);
  const phrChunks = emitCppByteChunks('kPolyPhrases', phrText);

  return `// AUTO-GENERATED from spec/zh-{char-default,polyphone-alts,polyphone-phrases} via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
#include "core/zh_fmm_annotator.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace weakkey::core {
namespace {

${defChunks}

${altChunks}

${phrChunks}

std::u32string utf8ToU32(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  std::size_t i = 0;
  while (i < s.size()) {
    const auto b0 = static_cast<std::uint8_t>(s[i]);
    if (b0 < 0x80u) {
      out.push_back(static_cast<char32_t>(b0));
      i += 1;
    } else if ((b0 & 0xe0u) == 0xc0u && i + 1 < s.size()) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x1fu) << 6u) |
                          static_cast<char32_t>(static_cast<std::uint8_t>(s[i + 1]) & 0x3fu);
      out.push_back(cp);
      i += 2;
    } else if ((b0 & 0xf0u) == 0xe0u && i + 2 < s.size()) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x0fu) << 12u) |
                          (static_cast<char32_t>(static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 6u) |
                          static_cast<char32_t>(static_cast<std::uint8_t>(s[i + 2]) & 0x3fu);
      out.push_back(cp);
      i += 3;
    } else if ((b0 & 0xf8u) == 0xf0u && i + 3 < s.size()) {
      const char32_t cp = (static_cast<char32_t>(b0 & 0x07u) << 18u) |
                          (static_cast<char32_t>(static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 12u) |
                          (static_cast<char32_t>(static_cast<std::uint8_t>(s[i + 2]) & 0x3fu) << 6u) |
                          static_cast<char32_t>(static_cast<std::uint8_t>(s[i + 3]) & 0x3fu);
      out.push_back(cp);
      i += 4;
    } else {
      out.push_back(0xfffdu);
      i += 1;
    }
  }
  return out;
}

std::string u32CharToUtf8(char32_t cp) {
  std::string out;
  if (cp < 0x80u) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800u) {
    out.push_back(static_cast<char>(0xc0u | (cp >> 6u)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  } else if (cp < 0x10000u) {
    out.push_back(static_cast<char>(0xe0u | (cp >> 12u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  } else {
    out.push_back(static_cast<char>(0xf0u | (cp >> 18u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
  return out;
}

template <std::size_t N>
std::string joinChunks(const std::array<std::string_view, N>& chunks) {
  std::size_t total = 0;
  for (const auto c : chunks) total += c.size();
  std::string out;
  out.reserve(total);
  for (const auto c : chunks) out.append(c);
  return out;
}

std::vector<std::string> splitByChar(std::string_view s, char delim) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos < s.size()) {
    const std::size_t next = s.find(delim, pos);
    const std::string_view tok = next == std::string_view::npos ? s.substr(pos) : s.substr(pos, next - pos);
    if (!tok.empty()) out.emplace_back(tok);
    pos = next == std::string_view::npos ? s.size() : next + 1;
  }
  return out;
}

} // namespace

const ZhFmmAnnotator& ZhFmmAnnotator::instance() {
  static const ZhFmmAnnotator annotator;
  return annotator;
}

ZhFmmAnnotator::ZhFmmAnnotator() {
  // 1. Load 8,105 inverted default syllable table
  const std::string defRaw = joinChunks(kCharDefaultChunks);
  charDefault_.reserve(8192);
  std::size_t pos = 0;
  while (pos < defRaw.size()) {
    const std::size_t nl = defRaw.find('\\n', pos);
    const std::string_view line = nl == std::string_view::npos
      ? std::string_view(defRaw).substr(pos)
      : std::string_view(defRaw).substr(pos, nl - pos);
    pos = nl == std::string_view::npos ? defRaw.size() : nl + 1;
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const std::string syl(line.substr(0, colon));
    const std::u32string cps = utf8ToU32(line.substr(colon + 1));
    for (const char32_t cp : cps) {
      charDefault_.emplace(cp, syl);
    }
  }

  // 2. Load polyphone differential alternatives table
  const std::string altRaw = joinChunks(kPolyAltsChunks);
  polyAlts_.reserve(${altRows.length});
  pos = 0;
  while (pos < altRaw.size()) {
    const std::size_t nl = altRaw.find('\\n', pos);
    const std::string_view line = nl == std::string_view::npos
      ? std::string_view(altRaw).substr(pos)
      : std::string_view(altRaw).substr(pos, nl - pos);
    pos = nl == std::string_view::npos ? altRaw.size() : nl + 1;
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const std::u32string cps = utf8ToU32(line.substr(0, colon));
    if (cps.size() != 1) continue;
    polyAlts_.emplace(cps[0], splitByChar(line.substr(colon + 1), ','));
  }

  // 3. Load polyphone differential phrase exceptions
  const std::string phrRaw = joinChunks(kPolyPhrasesChunks);
  phraseMap_.reserve(${phraseRows.length});
  pos = 0;
  while (pos < phrRaw.size()) {
    const std::size_t nl = phrRaw.find('\\n', pos);
    const std::string_view line = nl == std::string_view::npos
      ? std::string_view(phrRaw).substr(pos)
      : std::string_view(phrRaw).substr(pos, nl - pos);
    pos = nl == std::string_view::npos ? phrRaw.size() : nl + 1;
    const std::size_t tab = line.find('\\t');
    if (tab == std::string_view::npos) continue;
    phraseMap_.emplace(utf8ToU32(line.substr(0, tab)), splitByChar(line.substr(tab + 1), ' '));
  }
}

std::optional<std::string> ZhFmmAnnotator::defaultPinyin(char32_t cp) const {
  const auto it = charDefault_.find(cp);
  if (it == charDefault_.end()) return std::nullopt;
  return it->second;
}

std::optional<std::string> ZhFmmAnnotator::defaultPinyin(const std::string& ch) const {
  const std::u32string cps = utf8ToU32(ch);
  if (cps.size() != 1) return std::nullopt;
  return defaultPinyin(cps[0]);
}

bool ZhFmmAnnotator::isPolyphone(char32_t cp) const {
  return polyAlts_.find(cp) != polyAlts_.end();
}

bool ZhFmmAnnotator::isPolyphone(const std::string& ch) const {
  const std::u32string cps = utf8ToU32(ch);
  if (cps.size() != 1) return false;
  return isPolyphone(cps[0]);
}

std::vector<std::string> ZhFmmAnnotator::getCandidates(char32_t cp) const {
  const auto defIt = charDefault_.find(cp);
  if (defIt == charDefault_.end()) return {};
  std::vector<std::string> result;
  result.push_back(defIt->second);
  const auto altIt = polyAlts_.find(cp);
  if (altIt != polyAlts_.end()) {
    result.insert(result.end(), altIt->second.begin(), altIt->second.end());
  }
  return result;
}

std::vector<std::string> ZhFmmAnnotator::getCandidates(const std::string& ch) const {
  const std::u32string cps = utf8ToU32(ch);
  if (cps.size() != 1) return {};
  return getCandidates(cps[0]);
}

std::optional<std::vector<std::string>> ZhFmmAnnotator::lookupPhrase(const std::string& phrase) const {
  const auto it = phraseMap_.find(utf8ToU32(phrase));
  if (it == phraseMap_.end()) return std::nullopt;
  return it->second;
}

ZhFmmAnnotation ZhFmmAnnotator::annotate(const std::string& utf8Text) const {
  ZhFmmAnnotation result;
  const std::u32string cps = utf8ToU32(utf8Text);
  const std::size_t len = cps.size();
  result.syllables.reserve(len);

  std::size_t i = 0;
  while (i < len) {
    bool matched = false;
    const std::size_t maxLen = std::min<std::size_t>(kMaxPhraseLength, len - i);
    for (std::size_t l = maxLen; l >= 2; --l) {
      const auto it = phraseMap_.find(cps.substr(i, l));
      if (it != phraseMap_.end()) {
        for (const auto& s : it->second) {
          result.syllables.push_back(s);
        }
        i += l;
        matched = true;
        break;
      }
    }
    if (!matched) {
      const char32_t cp = cps[i];
      const auto defIt = charDefault_.find(cp);
      if (defIt != charDefault_.end()) {
        result.syllables.push_back(defIt->second);
        const auto altIt = polyAlts_.find(cp);
        if (altIt != polyAlts_.end()) {
          ZhAmbiguousPosition amb;
          amb.index = i;
          amb.character = u32CharToUtf8(cp);
          amb.defaultSyllable = defIt->second;
          amb.candidates.reserve(1u + altIt->second.size());
          amb.candidates.push_back(defIt->second);
          amb.candidates.insert(amb.candidates.end(), altIt->second.begin(), altIt->second.end());
          result.ambiguousPositions.push_back(std::move(amb));
        }
      } else {
        result.syllables.emplace_back();
        result.unmappedPositions.push_back(i);
      }
      i += 1;
    }
  }
  return result;
}

} // namespace weakkey::core
`;
}

function generateZhFmmJs(defRows, altRows, phraseRows) {
  const rawDefault = defRows.map(r => `${r.syl}:${r.charsStr}`).join('\n');
  const rawAlts = altRows.map(r => `${r.ch}:${r.alts.join(',')}`).join('\n');
  const rawPhrases = phraseRows.map(r => `${r.word}:${r.pyStr}`).join('\n');

  const defBytes = Buffer.byteLength(rawDefault, 'utf8');
  const altBytes = Buffer.byteLength(rawAlts, 'utf8');
  const phrBytes = Buffer.byteLength(rawPhrases, 'utf8');

  const js = `// AUTO-GENERATED from spec/zh-{char-default,polyphone-alts,polyphone-phrases} via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
export const MAX_PHRASE_LENGTH = 4;

const RAW_CHAR_DEFAULT = \`${rawDefault}\`;
const RAW_POLY_ALTS = \`${rawAlts}\`;
const RAW_POLY_PHRASES = \`${rawPhrases}\`;

const CHAR_DEFAULT = new Map();
for (const line of RAW_CHAR_DEFAULT.split('\\n')) {
  const sep = line.indexOf(':');
  const syl = line.slice(0, sep);
  for (const ch of Array.from(line.slice(sep + 1))) {
    CHAR_DEFAULT.set(ch, syl);
  }
}

const POLY_ALTS = new Map();
for (const line of RAW_POLY_ALTS.split('\\n')) {
  const sep = line.indexOf(':');
  POLY_ALTS.set(line.slice(0, sep), Object.freeze(line.slice(sep + 1).split(',')));
}

const POLY_PHRASES = new Map();
for (const line of RAW_POLY_PHRASES.split('\\n')) {
  const sep = line.indexOf(':');
  POLY_PHRASES.set(line.slice(0, sep), Object.freeze(line.slice(sep + 1).split(' ')));
}

export function defaultPinyin(ch) {
  return CHAR_DEFAULT.get(ch) ?? null;
}

export function isPolyphone(ch) {
  return POLY_ALTS.has(ch);
}

export function getCandidates(ch) {
  const def = CHAR_DEFAULT.get(ch);
  if (def === undefined) return [];
  const alts = POLY_ALTS.get(ch);
  return alts ? [def, ...alts] : [def];
}

export function lookupPhrase(phrase) {
  const hit = POLY_PHRASES.get(phrase);
  return hit ? [...hit] : null;
}

export function annotate(text) {
  const cps = Array.from(text);
  const L = cps.length;
  const syllables = [];
  const ambiguousPositions = [];
  const unmappedPositions = [];
  let i = 0;
  while (i < L) {
    let matched = false;
    const maxLen = Math.min(MAX_PHRASE_LENGTH, L - i);
    for (let len = maxLen; len >= 2; len--) {
      const sub = cps.slice(i, i + len).join('');
      const hit = POLY_PHRASES.get(sub);
      if (hit) {
        for (const s of hit) syllables.push(s);
        i += len;
        matched = true;
        break;
      }
    }
    if (!matched) {
      const ch = cps[i];
      const def = CHAR_DEFAULT.get(ch);
      if (def !== undefined) {
        syllables.push(def);
        const alts = POLY_ALTS.get(ch);
        if (alts) {
          ambiguousPositions.push({
            index: i,
            character: ch,
            defaultSyllable: def,
            candidates: [def, ...alts],
          });
        }
      } else {
        syllables.push('');
        unmappedPositions.push(i);
      }
      i += 1;
    }
  }
  return { syllables, ambiguousPositions, unmappedPositions };
}

export const STATS = Object.freeze({
  charDefaultCount: CHAR_DEFAULT.size,
  polyphoneCharCount: POLY_ALTS.size,
  polyphonePhraseCount: POLY_PHRASES.size,
});
`;
  return { js, defBytes, altBytes, phrBytes };
}

function assertPureAsciiCpp(label, code) {
  for (let i = 0; i < code.length; i++) {
    if (code.charCodeAt(i) > 0x7f) {
      throw new Error(`Non-ASCII byte detected in ${label} at offset ${i} (must be 0 raw Hanzi / 100% ASCII)`);
    }
  }
  // Ensure no single string literal exceeds 12 KB
  const strLiterals = code.match(/"(?:\\.|[^"\\])*"/g) || [];
  for (const lit of strLiterals) {
    if (Buffer.byteLength(lit, 'utf8') > 12000) {
      throw new Error(`String literal > 12 KB detected in ${label}`);
    }
  }
}

function main() {
  const check = process.argv.includes('--check');
  const { defRows, charDefault, altRows, polyAlts, phraseRows, wbRows, multiRatio, minInit, minFin } = loadAndValidateSpecs();

  const wbHpp = generateZhWordBankHpp();
  const wbCpp = generateZhWordBankCpp(wbRows);
  const wbJs = generateZhWordBankJs(wbRows);

  const fmmHpp = generateZhFmmHpp();
  const fmmCpp = generateZhFmmCpp(defRows, altRows, phraseRows);
  const { js: fmmJs, defBytes, altBytes, phrBytes } = generateZhFmmJs(defRows, altRows, phraseRows);

  // Enforce 100% ASCII + <=12KB literal guard on all C++ outputs
  assertPureAsciiCpp('src/core/zh_word_bank.hpp', wbHpp);
  assertPureAsciiCpp('src/core/zh_word_bank.cpp', wbCpp);
  assertPureAsciiCpp('src/core/zh_fmm_annotator.hpp', fmmHpp);
  assertPureAsciiCpp('src/core/zh_fmm_annotator.cpp', fmmCpp);

  // Scan all generated files for forbidden upstream/license fingerprints
  const outputs = [
    [OUT_WB_HPP, wbHpp],
    [OUT_WB_CPP, wbCpp],
    [OUT_WB_JS, wbJs],
    [OUT_FMM_HPP, fmmHpp],
    [OUT_FMM_CPP, fmmCpp],
    [OUT_FMM_JS, fmmJs],
  ];
  for (const [p, content] of outputs) {
    scanLicenseFingerprints(path.relative(ROOT, p), content);
  }

  // Enforce hard byte budgets
  const wbJsBytes = Buffer.byteLength(wbJs, 'utf8');
  const fmmJsBytes = Buffer.byteLength(fmmJs, 'utf8');

  const budgets = [
    ['web/src/core/zh_word_bank.js', wbJsBytes, BUDGET_WB_JS],
    ['zh_fmm_annotator.js :: charDefault table', defBytes, BUDGET_CHAR_DEFAULT_JS],
    ['zh_fmm_annotator.js :: polyAlts table', altBytes, BUDGET_POLY_ALTS_JS],
    ['zh_fmm_annotator.js :: polyPhrases table', phrBytes, BUDGET_POLY_PHRASES_JS],
    ['web/src/core/zh_fmm_annotator.js (total)', fmmJsBytes, BUDGET_FMM_JS],
  ];
  for (const [name, actual, limit] of budgets) {
    if (actual > limit) {
      throw new Error(`Budget exceeded for ${name}: ${actual} B > ${limit} B`);
    }
  }

  if (check) {
    for (const [p, expected] of outputs) {
      const actual = fs.existsSync(p) ? fs.readFileSync(p, 'utf8') : '';
      if (actual !== expected) {
        console.error(`Out of sync: ${path.relative(ROOT, p)}. Run: node scripts/generate-zh-assets.mjs`);
        process.exit(1);
      }
    }
  } else {
    for (const [p, content] of outputs) {
      fs.writeFileSync(p, content, 'utf8');
    }
  }

  const holdoutCount = wbRows.filter(r => r.holdout).length;
  console.log(`ZH assets ${check ? 'verified' : 'generated'} successfully (offline, zero network).`);
  console.log(`- spec/zh-word-bank.tsv: ${wbRows.length} words (2-4 char: ${(multiRatio * 100).toFixed(1)}%, holdout: ${holdoutCount}/${wbRows.length} = ${(holdoutCount / wbRows.length * 100).toFixed(1)}%)`);
  console.log(`- Coverage gate: 23 initials min=${minInit} (>=12 PASS), 34 finals min=${minFin} (>=12 PASS)`);
  console.log(`- spec/zh-char-default.txt: ${charDefault.size} chars across ${defRows.length} syllables`);
  console.log(`- spec/zh-polyphone-alts.txt: ${polyAlts.size} polyphone chars (700-800 PASS)`);
  console.log(`- spec/zh-polyphone-phrases.tsv: ${phraseRows.length} differential phrases (all deviate from default PASS)`);
  console.log(`- License fingerprint scan: PASS (0 forbidden markers)`);
  console.log(`- C++ pure-ASCII & <=12KB chunk check: PASS`);
  for (const [name, actual, limit] of budgets) {
    console.log(`- Budget [${name}]: ${actual} B / ${limit} B -> PASS`);
  }
}

main();
