# Word List & Bigram Frequency Data Sources

## Common English Word Bank (1,055 words)
WeakKey's practice generator uses a curated list of 1,055 common, lowercase ASCII English words (`a–z`) ordered roughly by everyday usage frequency. The list is embedded in both `src/core/word_bank.cpp` and `web/src/core/word_bank.js` with identical word order so all platforms produce consistent coverage and standard 60-second test pools (top 360 words).

## English Bigram Frequency Table (400 bigrams)
WeakKey weights each letter and two-letter bigram's excess latency and error cost by how frequently that bigram appears in real English text, producing an interpretable unit: **seconds lost per 1,000 words**.

- **Reference Corpus**: Derived from Peter Norvig's public English unigram frequency list (`count_1w.txt`, compiled from the Google Web Trillion Word Corpus; https://norvig.com/ngrams/).
- **Computation**: Each lowercase alphabetic word in `count_1w.txt` contributes its adjacent letter pairs weighted by word frequency, normalized to occurrences per 1,000 words and truncated to the top 400 bigrams (covering the vast majority of English prose bigrams).
- **Reproducibility**: Both `src/core/word_bank.cpp` and `web/src/core/word_bank.js` embed the exact same 400-entry frequency table, verified by automated cross-platform parity tests.
