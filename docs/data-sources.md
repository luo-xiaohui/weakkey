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
