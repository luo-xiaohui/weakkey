#!/usr/bin/env node
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const SPEC_PATH = path.join(ROOT, 'spec', 'en-word-bank.txt');
const CPP_OUT = path.join(ROOT, 'src', 'core', 'word_bank.cpp');
const JS_OUT = path.join(ROOT, 'web', 'src', 'core', 'word_bank.js');

const LOCKED_PREFIX_COUNT = 360;
const LOCKED_PREFIX_SHA256 = '28c1e69f16733048672ad21bd51ee98bac5ed237326168bb7582e098394b2626';
const LOCKED_LEGACY_COUNT = 1055;
const LOCKED_LEGACY_SHA256 = '46f6c18d63ee8cfd8c0de54de86782851d4c5b7fefdb021c8d02ba600a9dd27a';
const LOCKED_FREQ_COUNT = 400;
const LOCKED_FREQ_SHA256 = '632f85f8bcbf3835aa7044812d92b7ad0b43903b34def73cfb6735f2571e05d3';
const LOCKED_FREQ_FNV1A = 0x86adcea56ccc65n;

// Curated denylist enforced during both generation and --check:
// blocks profanity/vulgarity, sensitive/inappropriate terms, non-standard spellings,
// overly niche jargon, and awkward/unnatural inflections.
const DENYLIST = new Set([
  // Removed non-word / niche tech jargon
  'keygen', 'keypair', 'lexer', 'symlink', 'gzip', 'updater', 'oilrig',
  // Removed inappropriate / sensitive words
  'damn', 'naked', 'obese', 'insane', 'lame', 'kidnap', 'shotgun', 'alcoholic', 'liquor',
  // Removed non-standard spellings / awkward compounds
  'alright', 'majorly', 'backbite', 'bankbook',
  // Removed unnatural / rare inflections
  'pinks', 'wets', 'stiffs', 'golfs', 'roughs', 'toughs', 'deeps', 'damps',
  // Common profanity, slurs, vulgarity & non-standard jargon guardrails
  'ass', 'asshole', 'assholes', 'bastard', 'bastards', 'bitch', 'bitched', 'bitches', 'bitching',
  'bollocks', 'bullshit', 'cock', 'cocks', 'crap', 'cunt', 'cunts',
  'dick', 'dicks', 'dildo', 'dildos', 'douche', 'douches', 'fag', 'fags', 'faggot', 'faggots',
  'fuck', 'fucked', 'fucker', 'fuckers', 'fucking',
  'goddamn', 'goddamned', 'hellish', 'horny', 'idiot', 'idiots', 'jackass', 'jerkoff', 'moron', 'morons',
  'nigger', 'nigga', 'penis', 'piss', 'pissed', 'porn', 'porno', 'prick', 'pricks', 'pussy', 'pussies',
  'rape', 'raped', 'raping', 'rapist', 'rapists', 'retard', 'retarded', 'retards', 'scrotum', 'sex', 'sexy',
  'shit', 'shits', 'shitting', 'shitty',
  'slut', 'sluts', 'spic', 'suck', 'sucks', 'tits', 'turd', 'turds', 'twat', 'twats',
  'vagina', 'wanker', 'wankers', 'whore', 'whores', 'whoring',
  'lmao', 'rofl', 'wtf', 'stfu', 'nsfw', 'yolo', 'gonna', 'wanna', 'gotta', 'ain', 'kinda', 'sorta',
]);

const FNV_OFFSET = 14695981039346656037n;
const FNV_PRIME = 1099511628211n;
const MASK64 = 0xffffffffffffffffn;

const CANONICAL_BIGRAM_FREQS = `in92.7 th85.5 er78.4 re73.7 an70 he70 on68.8 es59.3 or57.8 at55 te54.8 ti52.4
en50.6 ar46.4 st46.3 nd44.2 al43.5 nt41.8 it41.1 to41.1 se38.6 ng38 is37.8 ed36.2
le35.5 me35.2 ou35 co34.5 io32.7 ri31.4 ic31.3 ne31.2 de30.7 ro29.9 li29.6 ve29.1
ra28.6 ea28.6 of27.8 as27.2 ce26.3 ma26 ha25.4 ur24.4 ca24.2 om23.9 ta23.9 ll23.8
si23.7 ch23.3 el22.9 ho22.2 hi22.2 la21.9 pr21.6 fo21.3 us20.7 il20.5 ac20.3 ec20.2
ct20.1 di19.5 ns19.3 ge19.2 et18.5 ot18.2 lo18.2 rs18 be17.9 ie17.3 pe17.2 tr17.1
rt17.1 ss16.8 ts16.8 pa16.7 no16.5 na16.3 vi16.1 po15.9 un15.7 em15.6 ee15.5 ol15.3
ad15.2 ut15.1 so15.1 ni14.4 am14.2 nc14.1 mo14 wi14 ai13.5 ow12.9 fi12.8 ia12.7
we12.7 mi12.5 sh12.5 ag12 su11.8 id11.8 pl11.8 op11.7 os11.4 ir11.4 ly11.3 da11.2
ay11.2 oo11.1 ig10.9 ry10.7 iv10.7 wa10.6 ul10.6 yo10.4 ci10.2 im10 tu9.8 bo9.7
bl9.6 ck9.6 ty9.5 sa9.5 ke9.5 ab9.4 fr9.3 ev9.3 ew9.3 mp9.2 ba9.1 ex9
do9 ap8.9 od8.9 fe8.7 rd8.5 sp8.1 cl8.1 wh8.1 av8 bu7.9 gr7.8 ov7.7
gh7.7 wo7.5 oc7.5 ld7.5 rm7.4 rc7.4 ga7.4 sc7.3 ls7.2 if7.2 rn7.1 gi7
ep6.9 uc6.9 va6.7 cr6.7 by6.6 um6.5 cu6.5 du6.4 pp6.4 up6.3 pi6.3 tt6.2
fa6.1 go6.1 ds6 ue5.8 bi5.8 qu5.8 eg5.7 og5.7 au5.7 lu5.6 ff5.6 ip5.6
ru5.3 lt5.3 ki5.3 ua5.2 br5.1 mm5 ht5 rk5 ph4.9 pu4.9 ef4.8 mb4.7
ms4.7 ui4.7 ub4.5 ey4.5 rv4.4 ei4.4 rr4.4 mu4.4 ys4.3 nu4.3 ny4.2 ud4.1
ob4.1 pt4.1 ok4.1 ak4.1 eb4.1 nn4.1 nf4 ye4 ws3.9 fu3.9 ks3.9 gu3.8
rg3.8 ug3.8 ib3.7 dr3.7 oa3.6 nl3.5 nk3.5 cc3.5 rl3.4 ft3.3 jo3.2 eo3.1
tl3.1 oi3.1 wn3 dd3 tw2.9 ps2.9 gn2.9 af2.9 hr2.8 ju2.8 gs2.7 ja2.7
cy2.7 bs2.6 my2.6 je2.6 fl2.6 sy2.6 vo2.4 hu2.4 iz2.3 sl2.3 cs2.3 xt2.3
gl2.2 sk2.2 xp2.2 eq2.1 aw2.1 dv2.1 sm2 pm2 nv2 ze2 tc1.9 ik1.8
lp1.8 dy1.7 oy1.7 rp1.6 tm1.6 hy1.6 hn1.5 oe1.5 sw1.4 kn1.4 gy1.4 eu1.4
lf1.4 rf1.3 py1.3 ka1.3 yp1.2 nm1.2 dl1.2 ax1.2 wr1.2 dg1.1 xi1.1 uy1.1
ym1.1 rb1.1 yr1.1 ox1.1 ek1.1 ah1 az1 oh1 ya1 xe1 lv1 xa0.9
ix0.9 za0.9 yi0.9 gg0.9 lm0.9 xc0.9 bj0.9 yl0.9 eh0.9 zi0.8 lk0.8 uf0.8
lc0.8 dm0.8 pd0.8 gt0.8 sb0.7 sd0.7 oj0.7 tn0.7 cd0.7 yt0.7 hs0.6 uk0.6
bb0.6 ii0.6 rw0.6 iu0.6 yn0.6 lb0.6 bm0.6 sn0.6 sf0.6 dw0.6 ko0.6 db0.6
zo0.6 vd0.6 kl0.6 hl0.6 ae0.5 uo0.5 yc0.5 pc0.5 aq0.5 sr0.5 wl0.5 iq0.5
dc0.5 ml0.5 dn0.4 mc0.4 tp0.4 nh0.4 nj0.4 fy0.4 ky0.4 lr0.4 hm0.4 bt0.4
tv0.4 tb0.4 yw0.4 gm0.4 nr0.4 td0.4 aj0.4 ux0.4 rh0.4 tf0.4 sq0.4 bc0.3
yb0.3 mn0.3 lg0.3 lw0.3 yd0.3 fs0.3 dt0.3 nb0.3 ji0.3 tg0.3 aa0.3 kb0.3
df0.3 hp0.3 np0.3 wt0.3 xx0.3 dj0.3 mt0.2 ez0.2 zz0.2 pg0.2 nw0.2 ao0.2
hd0.2 hw0.2 xu0.2 ku0.2`;

function sha256(text) {
  return crypto.createHash('sha256').update(text, 'utf8').digest('hex');
}

function stepFnv1a64(hash, value) {
  return ((hash ^ BigInt(value)) * FNV_PRIME) & MASK64;
}

function computeWordHash(words) {
  let hash = FNV_OFFSET;
  for (let i = 0; i < words.length; i++) {
    if (i !== 0) hash = stepFnv1a64(hash, 32);
    const word = words[i];
    for (let j = 0; j < word.length; j++) {
      hash = stepFnv1a64(hash, word.charCodeAt(j));
    }
  }
  return hash;
}

function parseAndVerifyBigramFreqs() {
  const entries = CANONICAL_BIGRAM_FREQS.trim().split(/\s+/);
  const freqMap = new Map();
  for (const entry of entries) {
    if (!/^[a-z]{2}\d+(?:\.\d)?$/.test(entry)) {
      throw new Error(`Invalid canonical bigram frequency entry: ${entry}`);
    }
    const bg = entry.slice(0, 2);
    const val = Number(entry.slice(2));
    if (freqMap.has(bg)) {
      throw new Error(`Duplicate bigram frequency entry: ${bg}`);
    }
    freqMap.set(bg, val);
  }

  let freqHash = FNV_OFFSET;
  let nonDefault = 0;
  for (let a = 97; a <= 122; a++) {
    for (let b = 97; b <= 122; b++) {
      const bg = String.fromCharCode(a, b);
      const freq = freqMap.has(bg) ? freqMap.get(bg) : 0.05;
      if (freq !== 0.05) nonDefault++;
      freqHash = stepFnv1a64(freqHash, Math.round(freq * 100));
    }
  }

  const normalized = [...freqMap.entries()].map(([k, v]) => `${k}${v}`).join(' ');
  const freqSha256 = sha256(normalized);

  if (freqMap.size !== LOCKED_FREQ_COUNT || nonDefault !== LOCKED_FREQ_COUNT) {
    throw new Error(`Bigram frequency count drift: expected ${LOCKED_FREQ_COUNT}, got ${freqMap.size} (nonDefault=${nonDefault})`);
  }
  if (freqHash !== LOCKED_FREQ_FNV1A) {
    throw new Error(`Bigram frequency FNV-1a drift: expected 0x${LOCKED_FREQ_FNV1A.toString(16)}, got 0x${freqHash.toString(16)}`);
  }
  if (freqSha256 !== LOCKED_FREQ_SHA256) {
    throw new Error(`Bigram frequency SHA-256 drift: expected ${LOCKED_FREQ_SHA256}, got ${freqSha256}`);
  }

  return { freqMap, freqHash, freqSha256, nonDefault };
}

function loadAndValidateWords() {
  if (!fs.existsSync(SPEC_PATH)) {
    throw new Error(`Missing word bank spec file: ${SPEC_PATH}`);
  }
  const raw = fs.readFileSync(SPEC_PATH, 'utf8');
  const lines = raw.replace(/\r\n/g, '\n').split('\n');
  if (lines.length > 0 && lines[lines.length - 1] === '') {
    lines.pop();
  }

  const seen = new Set();
  const words = [];
  for (let i = 0; i < lines.length; i++) {
    const word = lines[i];
    const isAllowedSingleA = i === 5 && word === 'a';
    if (!isAllowedSingleA && !/^[a-z]{2,14}$/.test(word)) {
      throw new Error(`Invalid word at line ${i + 1}: ${JSON.stringify(word)}`);
    }
    if (seen.has(word)) {
      throw new Error(`Duplicate word at line ${i + 1}: ${word}`);
    }
    if (i >= LOCKED_LEGACY_COUNT && DENYLIST.has(word)) {
      throw new Error(`Denylisted word at line ${i + 1}: ${word}`);
    }
    seen.add(word);
    words.push(word);
  }

  if (words.length < LOCKED_LEGACY_COUNT) {
    throw new Error(`Word bank too small: ${words.length} < ${LOCKED_LEGACY_COUNT}`);
  }

  const prefixSha = sha256(words.slice(0, LOCKED_PREFIX_COUNT).join('\n'));
  if (prefixSha !== LOCKED_PREFIX_SHA256) {
    throw new Error(`First ${LOCKED_PREFIX_COUNT} standard-test words drifted! Expected SHA-256 ${LOCKED_PREFIX_SHA256}, got ${prefixSha}`);
  }

  const legacySha = sha256(words.slice(0, LOCKED_LEGACY_COUNT).join('\n'));
  if (legacySha !== LOCKED_LEGACY_SHA256) {
    throw new Error(`Legacy ${LOCKED_LEGACY_COUNT} prefix words drifted! Expected SHA-256 ${LOCKED_LEGACY_SHA256}, got ${legacySha}`);
  }

  return { words, prefixSha, legacySha };
}

function wrapWords(words, perLine = 14) {
  const lines = [];
  for (let i = 0; i < words.length; i += perLine) {
    lines.push(words.slice(i, i + perLine).join(' '));
  }
  return lines.join('\n');
}

function generateCpp(words) {
  // Split into chunks well under MSVC's 16,380-byte single string literal limit (C2026).
  const CHUNK_SIZE = 500;
  const chunks = [];
  for (let i = 0; i < words.length; i += CHUNK_SIZE) {
    const slice = words.slice(i, i + CHUNK_SIZE);
    chunks.push(`R"(\n${wrapWords(slice, 14)}\n)"`);
  }

  return `// AUTO-GENERATED from spec/en-word-bank.txt via scripts/generate-word-bank.mjs — DO NOT EDIT DIRECTLY
#include "core/word_bank.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace weakkey::core {
namespace {

constexpr std::array<std::string_view, ${chunks.length}> kWordChunks = {
${chunks.join(',\n')}
};

constexpr auto kBigramFrequencies = R"(
${CANONICAL_BIGRAM_FREQS}
)";

} // namespace

const std::vector<int> WordBank::kEmptyIndices;

const WordBank& WordBank::instance() {
  static const WordBank bank;
  return bank;
}

WordBank::WordBank() {
  words_.reserve(${words.length});
  for (const auto chunk : kWordChunks) {
    std::istringstream words{std::string(chunk)};
    words.imbue(std::locale::classic());
    for (std::string word; words >> word;) {
      const auto index = static_cast<int>(words_.size());
      for (std::size_t i = 0; i < word.size(); ++i) {
        auto& letters = letterIndex_[word[i]];
        if (letters.empty() || letters.back() != index) letters.push_back(index);
        if (i == 0) continue;
        auto& bigrams = bigramIndex_[word.substr(i - 1, 2)];
        if (bigrams.empty() || bigrams.back() != index) bigrams.push_back(index);
      }
      words_.push_back(std::move(word));
    }
  }

  constexpr std::string_view whitespace = " \\t\\r\\n";
  const std::string_view frequencies(kBigramFrequencies);
  bigramFreq_.reserve(400);
  for (auto start = frequencies.find_first_not_of(whitespace); start != std::string_view::npos;) {
    const auto end = frequencies.find_first_of(whitespace, start);
    const auto entry = frequencies.substr(start, end - start);
    const char* last = entry.data() + entry.size();
    int whole = 0;
    const auto parsed = std::from_chars(entry.data() + 2, last, whole);
    if (parsed.ec != std::errc{}) throw std::logic_error("Invalid built-in bigram frequency");
    int tenths = whole * 10;
    if (parsed.ptr != last) {
      const auto fraction = entry.substr(static_cast<std::size_t>(parsed.ptr - entry.data()));
      if (fraction.size() != 2 || fraction[0] != '.' || fraction[1] < '0' || fraction[1] > '9') {
        throw std::logic_error("Invalid built-in bigram frequency");
      }
      tenths += fraction[1] - '0';
    }
    bigramFreq_.emplace(entry.substr(0, 2), tenths / 10.0);
    start = end == std::string_view::npos ? end : frequencies.find_first_not_of(whitespace, end);
  }
}

const std::vector<int>& WordBank::wordsForLetter(char c) const {
  const auto it = letterIndex_.find(c);
  return it == letterIndex_.end() ? kEmptyIndices : it->second;
}

const std::vector<int>& WordBank::wordsForBigram(const std::string& bigram) const {
  const auto it = bigramIndex_.find(bigram);
  return it == bigramIndex_.end() ? kEmptyIndices : it->second;
}

double WordBank::bigramFrequency(const std::string& bigram) const {
  const auto it = bigramFreq_.find(bigram);
  return it == bigramFreq_.end() ? 0.05 : it->second;
}

double WordBank::wordFreqWeight(int index) const {
  return 1.0 / std::sqrt(index + 15.0);
}

} // namespace weakkey::core
`;
}

function generateJs(words) {
  return `// AUTO-GENERATED from spec/en-word-bank.txt via scripts/generate-word-bank.mjs — DO NOT EDIT DIRECTLY
const RAW_WORDS = \`
${wrapWords(words, 14)}
\`;

const RAW_BIGRAM_FREQS = \`
${CANONICAL_BIGRAM_FREQS}
\`;

export const CORE_WORD_COUNT = ${LOCKED_LEGACY_COUNT};
export const WORDS = Object.freeze(RAW_WORDS.trim().split(/\\s+/));

export const LETTER_INDEX = new Map();
export const BIGRAM_INDEX = new Map();

for (let idx = 0; idx < WORDS.length; idx++) {
  const word = WORDS[idx];
  for (let i = 0; i < word.length; i++) {
    const ch = word[i];
    let lArr = LETTER_INDEX.get(ch);
    if (!lArr) {
      lArr = [];
      LETTER_INDEX.set(ch, lArr);
    }
    if (lArr.length === 0 || lArr[lArr.length - 1] !== idx) {
      lArr.push(idx);
    }
    if (i > 0) {
      const bg = word.slice(i - 1, i + 1);
      let bArr = BIGRAM_INDEX.get(bg);
      if (!bArr) {
        bArr = [];
        BIGRAM_INDEX.set(bg, bArr);
      }
      if (bArr.length === 0 || bArr[bArr.length - 1] !== idx) {
        bArr.push(idx);
      }
    }
  }
}

export const BIGRAM_FREQ = new Map();
for (const entry of RAW_BIGRAM_FREQS.trim().split(/\\s+/)) {
  const bg = entry.slice(0, 2);
  const val = Number(entry.slice(2));
  BIGRAM_FREQ.set(bg, val);
}

const EMPTY_LIST = Object.freeze([]);

export function wordsForLetter(ch) {
  return LETTER_INDEX.get(ch) || EMPTY_LIST;
}

export function wordsForBigram(bg) {
  return BIGRAM_INDEX.get(bg) || EMPTY_LIST;
}

export function bigramFrequency(bg) {
  const val = BIGRAM_FREQ.get(bg);
  return val === undefined ? 0.05 : val;
}

export function wordFreqWeight(index) {
  return 1 / Math.sqrt(index + 15);
}
`;
}

function analyzeCoverage(words, freqMap) {
  const bigramIndex = new Map();
  for (let idx = 0; idx < words.length; idx++) {
    const word = words[idx];
    const seenInWord = new Set();
    for (let i = 1; i < word.length; i++) {
      const bg = word.slice(i - 1, i + 1);
      if (!seenInWord.has(bg)) {
        seenInWord.add(bg);
        let list = bigramIndex.get(bg);
        if (!list) {
          list = [];
          bigramIndex.set(bg, list);
        }
        list.push(idx);
      }
    }
  }

  let coveredFreqBigrams = 0;
  const zeroFreqBigrams = [];
  const singleFreqBigrams = [];
  for (const [bg] of freqMap.entries()) {
    const list = bigramIndex.get(bg) || [];
    if (list.length > 0) coveredFreqBigrams++;
    if (list.length === 0) zeroFreqBigrams.push(bg);
    else if (list.length === 1) singleFreqBigrams.push(`${bg}(${words[list[0]]})`);
  }

  const allSingleBigrams = [];
  for (const [bg, list] of bigramIndex.entries()) {
    if (list.length === 1) {
      allSingleBigrams.push(`${bg}(${words[list[0]]})`);
    }
  }

  return {
    totalDistinctBigrams: bigramIndex.size,
    coveredFreqBigrams,
    zeroFreqBigrams,
    singleFreqBigrams,
    allSingleBigrams,
  };
}

function main() {
  const check = process.argv.includes('--check');
  const { words, prefixSha, legacySha } = loadAndValidateWords();
  const { freqMap, freqHash, freqSha256, nonDefault } = parseAndVerifyBigramFreqs();
  const wordHash = computeWordHash(words);
  const stats = analyzeCoverage(words, freqMap);

  const cpp = generateCpp(words);
  const js = generateJs(words);

  if (check) {
    const curCpp = fs.existsSync(CPP_OUT) ? fs.readFileSync(CPP_OUT, 'utf8') : '';
    const curJs = fs.existsSync(JS_OUT) ? fs.readFileSync(JS_OUT, 'utf8') : '';
    if (curCpp !== cpp || curJs !== js) {
      console.error('Word bank outputs are out of sync! Run: node scripts/generate-word-bank.mjs');
      process.exit(1);
    }
  } else {
    fs.writeFileSync(CPP_OUT, cpp, 'utf8');
    fs.writeFileSync(JS_OUT, js, 'utf8');
  }

  console.log(`Word bank ${check ? 'verified' : 'generated'} successfully.`);
  console.log(`- Total words: ${words.length} (unique lowercase ASCII)`);
  console.log(`- Prefix-360 lock: OK (sha256=${prefixSha})`);
  console.log(`- Legacy-1055 lock: OK (sha256=${legacySha})`);
  console.log(`- Denylist gate: OK (0 hits across ${DENYLIST.size} blocked terms)`);
  console.log(`- Bigram frequencies: ${nonDefault}/400 non-default, OK (sha256=${freqSha256})`);
  console.log(`- wordHash (FNV-1a 64-bit): 0x${wordHash.toString(16)}`);
  console.log(`- frequencyHash (FNV-1a 64-bit): 0x${freqHash.toString(16)}`);
  console.log(`- Covered freq bigrams: ${stats.coveredFreqBigrams}/400 (0-candidate: ${stats.zeroFreqBigrams.length})`);
  console.log(`- Total distinct bigrams in word bank: ${stats.totalDistinctBigrams}`);
  console.log(`- Single-candidate bigrams: ${stats.allSingleBigrams.length} total (${stats.singleFreqBigrams.length} in 400-freq table)`);
  if (stats.zeroFreqBigrams.length > 0) {
    console.log(`- Zero-candidate freq bigrams: ${stats.zeroFreqBigrams.join(', ')}`);
  }
  if (stats.singleFreqBigrams.length > 0) {
    console.log(`- Single-candidate freq bigrams: ${stats.singleFreqBigrams.join(', ')}`);
  }
}

main();
