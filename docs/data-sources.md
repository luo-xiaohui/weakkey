# Word List & Bigram Frequency Data Sources

## Common English Word Bank (3,300 words)
WeakKey's practice generator uses a curated single-source-of-truth list of **3,300** common, unique, lowercase ASCII English words (`a–z`, length 2–14 plus `a` at index 5) stored in `spec/en-word-bank.txt` and ordered roughly by everyday usage frequency.

- **Locked Standard Test Pool (Top 360 Words)**: Indices `0..359` are strictly locked in exact spelling and order (`SHA-256: 28c1e69f16733048672ad21bd51ee98bac5ed237326168bb7582e098394b2626`). Because `StandardTestGenerator` draws 60-second standard typing tests exclusively from the top 360 words, locking this prefix guarantees cross-version WPM comparability with historical sessions.
- **Legacy Word Preservation (Top 1,055 Words)**: All 1,055 words from earlier releases remain intact at indices `0..1054` (`SHA-256: 46f6c18d63ee8cfd8c0de54de86782851d4c5b7fefdb021c8d02ba600a9dd27a`). Indices `1055..3299` expand the pool with everyday English vocabulary, common inflections, workplace/technology terms, and targeted real-word coverage for sparse bigrams—bringing coverage of the 400-entry frequency table from 321/400 to **398/400** and eliminating single-candidate islands within the 400-entry frequency table (**0** single-candidate bigrams in the 400-entry table; **13** total across all 428 distinct bigrams, down from 41).
- **Cross-Platform Parity**: Both `src/core/word_bank.cpp` and `web/src/core/word_bank.js` are generated directly from `spec/en-word-bank.txt` with identical word order (`FNV-1a 64-bit wordHash: 0xdcc846e08ca4e06a`).

## English Bigram Frequency Table (400 bigrams)
WeakKey weights each letter and two-letter bigram's excess latency and error cost by how frequently that bigram appears in real English text, producing an interpretable unit: **seconds lost per 1,000 words**.

- **Reference Corpus**: Derived from Peter Norvig's public English unigram frequency list (`count_1w.txt`, compiled from the Google Web Trillion Word Corpus; https://norvig.com/ngrams/).
- **Computation**: Each lowercase alphabetic word in `count_1w.txt` contributes its adjacent letter pairs weighted by word frequency, normalized to occurrences per 1,000 words and truncated to the top 400 bigrams (covering the vast majority of English prose bigrams).
- **Locked Parity**: All 400 entries and numeric values remain strictly unchanged across releases (`FNV-1a 64-bit frequencyHash: 0x86adcea56ccc65`, `SHA-256: 632f85f8bcbf3835aa7044812d92b7ad0b43903b34def73cfb6735f2571e05d3`), embedded identically in both `src/core/word_bank.cpp` and `web/src/core/word_bank.js` and verified by automated cross-platform parity tests.

## Reproducible Generation & Verification
`spec/en-word-bank.txt` is the single source of truth for the built-in English word bank. Never edit `src/core/word_bank.cpp` or `web/src/core/word_bank.js` by hand.

- **Regenerate C++ and Web word banks**:
  ```bash
  node scripts/generate-word-bank.mjs
  ```
- **Verify zero-drift sync (CI / pre-commit check)**:
  ```bash
  node scripts/generate-word-bank.mjs --check
  ```
  The `--check` command validates word format and uniqueness, enforces the `DENYLIST` cleanliness gate, verifies the locked top-360 prefix, top-1,055 legacy prefix, and 400-entry bigram frequency table hashes, confirms byte-for-byte parity of both generated source files, and prints coverage metrics along with the FNV-1a 64-bit `wordHash` and `frequencyHash`.

---

## Offline Chinese Linguistic Assets (100% MIT-Compatible)

WeakKey v3.0 includes a fully offline, deterministic Chinese word bank, 8,105-character inverted default pinyin dictionary, differential polyphone tables, and dual-platform (C++ / JS) Forward Maximum Matching (FMM) annotator. All pinyin syllables are normalized to toneless lowercase ASCII within the standard 411 Mandarin syllable set (`ü` → `v` only in `lv/nv/lve/nve`, `u` after `j/q/x/y`; `n`/`ng` → `en`; `m`/`hm`/`hng` excluded).

### Approved Upstream Whitelist & Provenance
1. **Unicode Unihan Database** (`kMandarin`, `kHanyuPinyin` — License: `Unicode-3.0`): Authoritative Mandarin pronunciation data.
2. **`mozillazg/pinyin-data`** (License: `MIT` + `Unicode-3.0`) — **strictly limited to**:
   - `kMandarin_8105.txt` (8,105 characters of the 2013 *Table of General Standard Chinese Characters*)
   - `kMandarin_overwrite.txt` (curated single-character default corrections)
   - `kHanyuPinyin.txt` (multi-reading candidate pool)
3. **`fxsjy/jieba`** (`jieba/dict.txt` — License: `MIT`): Word/character frequency ranking for selecting the top 3,000 modern Simplified Chinese words and ranking common polyphone characters.
4. **`mozillazg/phrase-pinyin-data`** (License: `MIT`) — **strictly limited to**:
   - `overwrite.txt` and `di.txt`, combined with curated modern Mandarin differential polyphone phrase verification.

### Explicitly Excluded Sources (Zero-Contamination Policy)
The following non-MIT, copyleft, or mixed-provenance datasets are strictly forbidden and verified absent via automated fingerprint scanning:
- `cc_cedict.txt` (CC BY-SA 4.0)
- `zdic.txt`, `zdic_cibs.txt`, `zdic_cybs.txt`
- `large_pinyin.txt`
- `mozillazg/pinyin-data/pinyin.txt` and `mozillazg/phrase-pinyin-data/pinyin.txt`
- `SUBTLEX-CH`, `rime-ice` (GPL-3.0), `rime-essay` (LGPL-3.0), and `THUOCL`

### Canonical Specification Files (`spec/zh-*`)
- **`spec/zh-word-bank.tsv`** (**3,000** words): Top modern Simplified Chinese words (`U+4E00..U+9FFF`, 95.0% 2–4 char words + 150 high-frequency single chars), filtered through `ZH_DENYLIST` with ≥12 candidate words for every common initial (23 initials, min=81) and final (34 finals, min=20). Locks `kZhCoreWordCount = 1055`, `kZhTestWordCount = 360`, and deterministic 20% holdout (`SHA256("wk-h1\0zh\0" + word)` first 32-bit BE word `% 5 == 0`, 601/3,000 = 20.0%).
- **`spec/zh-char-default.txt`** (**8,105** characters across 400 syllables): Inverted `syllable:chars` default reading map covering the full 2013 *Table of General Standard Chinese Characters*.
- **`spec/zh-polyphone-alts.txt`** (**750** characters): Differential non-default modern Mandarin readings (`char:alt1,alt2`). `isPolyphone(ch)` is equivalent to membership in this table; `getCandidates(ch)` returns `[default, ...alts]`.
- **`spec/zh-polyphone-phrases.tsv`** (**1,907** phrases): 2–4 character modern Mandarin phrases where at least one character deviates from its default single-character reading.

### Reproducible Offline Generation & Verification
`scripts/generate-zh-assets.mjs` runs **100% offline with zero network access**, generating `src/core/zh_word_bank.{hpp,cpp}`, `web/src/core/zh_word_bank.js`, `src/core/zh_fmm_annotator.{hpp,cpp}`, and `web/src/core/zh_fmm_annotator.js`. All generated C++ files are 100% pure ASCII (UTF-8 byte arrays chunked ≤8 KB, 0 raw Hanzi literals, 0 Qt dependencies).

- **Regenerate C++ and Web Chinese assets**:
  ```bash
  node scripts/generate-zh-assets.mjs
  ```
- **Verify zero-drift sync, budgets, and license compliance (offline)**:
  ```bash
  node scripts/generate-zh-assets.mjs --check
  ```
  Enforces hard byte budgets (`zh_word_bank.js` ≤ 55,000 B; `zh_fmm_annotator.js` ≤ 105,000 B with per-table budgets ≤ 32,000 B / 10,000 B / 65,000 B), pure-ASCII C++ chunk checks, coverage gates, and forbidden-source fingerprint scanning.
