# Adaptive training and impact

WeakKey estimates how much time a transition costs over 1,000 words of English. A common pair with a small delay can outrank an infrequent pair with a large delay. The implementation lives in [MetricsEngine](../src/core/metrics_engine.cpp), [AdaptiveEngine](../src/core/adaptive_engine.cpp) and [KeyboardLayout](../src/core/keyboard_layout.cpp).

## Which sessions count?

The five flags in [TrainingPolicy](../src/core/training_policy.hpp) control each calculation separately.

| Record | Impact | Cold-start count | Focus rotation | Auto-Pace | Probe metrics |
| --- | --- | --- | --- | --- | --- |
| Letter, bigram or standard test | Yes | Yes | Yes | Yes | Yes |
| Drill | Yes | No | No | No | No |
| Custom text | No | No | No | No | No |

Custom text retains its own events, history and session summary. Adding custom records leaves both the observations and the ages of adaptive samples unchanged. Drills supply evidence about transitions while the regular practice schedule advances on ordinary sessions.

## Impact in five steps

### 1. Weight recent observations

Process eligible records in chronological order. For a session with `a` newer eligible sessions, assign every observation weight `w = 2^(-a/8)`. The latest session weighs 1. Eight sessions later it weighs 0.5.

Consider transitions between adjacent lowercase letters within a word. Skip backspaces. For each pair, accumulate effective first attempts `N = Σw` and charged first-attempt errors `E = Σw_error`. A clean, correct transition with latency below 2,000 ms contributes to latency weight `L = Σw_clean` and sum `S = Σ(w_clean × latency_ms)`. Positions with an error go into a separate correction pool. A long pause can therefore affect the attempt count without setting the speed baseline.

### 2. Estimate the cost of correcting an error

Let `M` be the weighted mean clean latency across all pairs, defaulting to 190 ms, and let `H` be their weighted median. For correct events at previously mistyped positions, cap each measured latency at 3,000 ms. Let `R` be their weighted median and `W` their total weight.

- With `W < 5`, use `C = 450 ms`.
- Otherwise use `C = clamp(R − H, 150 ms, 1,200 ms)`.

Using the weighted median clamped to `[150, 1200] ms` prevents isolated distractions from distorting error cost. A correction already includes the normal time to type the character, so subtracting the clean median isolates the extra time.

### 3. Compare like movements

Classify each pair under the **layout recorded for that session**. The categories are mutually exclusive and evaluated in this order.

| Code | Movement | QWERTY example | Rhythm fallback |
| --- | --- | --- | --- |
| `same` | Repeat the same physical key | ll | 0.86 |
| `finger` | Same finger, different keys | ed | 1.36 |
| `hand` | Same hand, different fingers | st | 1.12 |
| `alt` | Alternate hands | th | 0.92 |

For impact, a category with at least 20 clean observations uses its own weighted median latency. Smaller samples use the pooled weighted median, falling back to `M` if empty. The weighted median is the first sorted value whose cumulative weight reaches half the total. A category with effective attempts of at least 20 uses its own error rate. Otherwise it uses `ΣE / max(1, ΣN)`.

A pair can change categories between QWERTY, Colemak, Colemak-DH and Dvorak. The native engine mixes category latency baselines by the pair's clean weights and category error rates by its attempt weights. If clean weights are absent, attempt weights supply the latency mix. Call the resulting expectations `B` in milliseconds and `P` as a probability. The most frequent category by attempt weight supplies the display label.

The rhythm column applies to a separate single-session calculation. With at least six timed in-word transitions and a positive median, divide each latency by its category median, using the overall median times the listed ratio for categories with fewer than five samples. Relative rhythm spread is the interquartile range of those normalized values divided by their median when positive.

### 4. Smooth the estimates and isolate excess time

Use eight prior observations for latency and twenty for errors. Latencies are right-skewed while `B` is a median, so remove the gap `G = max(0, M − H)` before comparing. All probabilities are fractions between zero and one.

```text
latency difference V = (S − L × (B + G)) / (L + 8)
smoothed error     Q = (E + 20 × P) / (N + 20)
latency penalty    D = max(0, V)
error penalty      F = max(0, Q − P) × C
excess per use     X = D + F
```

The explanation can show the signed latency difference `V`. The ranker clips the penalties separately so a speed gain cannot cancel a reliability problem.

### 5. Convert a penalty to time lost

Use the pair's [frequency](data-sources.md) `f` in occurrences per 1,000 words. An unlisted pair receives 0.05. Internal impact is `I = f × X` milliseconds per 1,000 words. Display `I / 1000` in seconds. A letter receives the sum of all incoming pair impacts. Its excess is that sum divided by the sum of their frequencies.

For example, suppose `B = 180`, `G = 0`, `P = 0.02`, `C = 450`, `S = 4000`, `L = 20`, `E = 2` and `N = 22`. Then `V ≈ 14.29` and `Q ≈ 0.0571`. The two penalties total about 31.00 ms. At 40 occurrences per 1,000 words the estimated loss is **1.24 seconds**.

## Physical error attribution

Classify a wrong character using the target text and the recorded layout. The first matching rule wins.

| Code | Rule |
| --- | --- |
| `ahead` | The typed character matches the next target. |
| `repeat` | It matches the previous target. |
| `samefinger` | The two physical keys use the same finger. |
| `adjacent` | The keys are neighbors on the same or a neighboring staggered row. |
| `samehand` | Both keys use the same hand. |
| `crosshand` | The keys belong to opposite hands. |
| `other` | The remaining cases include unmapped characters and space mismatches. |

The ANSI maps normalize case and shifted symbols for physical lookup. Colemak-DH uses the Angle Mod assignment on the bottom row. At an in-word position, typing the next letter early charges the outgoing pair. For example, typing `e` at the `h` in `the` charges `he`. Add an attempt if the next position never gets its own first attempt, and suppress a second incoming charge there.

## Selecting and rotating focus

English history is modelled per keyboard layout, so a new layout starts its own calibration, focus and pace. Automatic practice starts with three eligible sessions of probe words (strictly scoped by `isEnBaselineSession` for English baseline or `trainingScope` for v3 tracks). A manual selection takes precedence. After cold start, require at least four effective attempts, a matching practice word, a confident excess of at least 2 ms and a mean excess of at least `max(8 ms, 4% of H)`. Rank by descending lower-confidence-bound impact (`impactLow` / `excessLow`), breaking ties alphabetically. Choose up to three letters or four bigrams. The focus strength sets the share of targeted words (70% for Standard, 80% for Strong and Max) and probes fill the balance. Built-in English practice reserves at least six random common words even in a short round. Strong and Max also multiply each targeted word's weight by `(focus hits / length)^3` and `^5` (Max uses `^7` for English bigrams), so words where the focus is dense win. An empty selection produces a probe session. The interface calls probe words "random words".

For each focus, count the latest consecutive run and the number of eligible same-mode sessions since its last appearance. Compute the starting baseline from history strictly before the run. Evaluate the following rules in order.

1. **Graduate** a previously weak item (starting excess above the same `max(8 ms, 4% of H)` threshold) after at least six fresh attempts, when impact falls to at most 40% of a positive starting impact or excess returns to the threshold. Exclude it while fewer than six sessions have elapsed.
2. Mark a previously non-weak item **past** once it leaves focus.
3. **Rest** an item after at least four consecutive sessions if the starting estimate is missing, impact remains above 80% of its initial value, or the run reaches eight sessions. Rest expires after four sessions away.
4. Other items are **active** on their latest appearance and **past** once absent.

## Auto-Pace

A nonzero pace lock wins. Otherwise use eligible summaries from the requested mode when at least two exist, falling back to all eligible modes. Take the latest five records, retain finite positive speeds, then choose the upper median in words per minute (WPM). Use 40 WPM for an empty sample. Call this base speed `b`.

Start at `round(1.03 × b)`. If a previous paced session in this mode exists, let its pace be `p`. Compare accuracy rounded to one tenth of a percentage point.

1. Below the target, reduce pace to `round(0.95 × p)`.
2. Otherwise, if `p < round(b)` and achieved speed reaches `b`, return to `round(b)`.
3. Otherwise, if the last two paced sessions were both within 0.5 WPM of `p` and at least one percentage point above target, raise pace to `round(max(p + 2, 1.05 × p))`.
4. Otherwise, if the last four paced sessions were all within 0.5 WPM of `p`, on target and at least as fast as `p`, raise pace to `round(p + 1)`.
5. Otherwise retain `round(p)`.

Clamp the automatic result between `lo = max(15, round(0.92 × b))` and `hi = max(lo, round(1.18 × b))`. Practice speed counts five characters per word and caps each correct latency at two seconds. Standard tests count correct characters over elapsed time with a minimum duration of 60 seconds.

## v3 Multi-Track Engine (`EngineV3` & `TrainingEngineV3`)

WeakKey v3.0 extends the adaptive loop to **Chinese Quanpin**, **5-Scheme Shuangpin**, and **Custom Word Decks** with bit-exact C++/JS math (`deterministic_math.{hpp,cpp,js}`):

- **Strict Scope Isolation**: `trainingScope(s)` partitions evidence by `(layout, track, schemeId, partitionId)` so English baseline (`isEnBaselineSession`), Chinese Quanpin, each Shuangpin scheme, and sandbox custom decks (`source == "sandbox"`) never contaminate one another.
- **Dynamic 26/27-Key Domain**: `KeyDomain` activates the `;` key alongside `a–z` for Microsoft and Sogou Shuangpin schemes (`ing`).
- **Chinese 58-Dimension & 4-Group Phonetic Attribution**: Full Pinyin tracks 23 initials, the zero initial and 34 finals (`dim:*`) and syllable units (`syl:*`); `ZhErrorClassifier` separates 4 Mandarin confusion groups (flat/retroflex `z/c/s ↔ zh/ch/sh`, front/back nasal `n ↔ ng`, `n ↔ l`, `f ↔ h`) from physical key slips with swap suppression on `zhi→zi` and dropped `g`.
- **Shuangpin 3-Channel Mastery & SmartFade**: Tracks `final:<key>:<final>`, `in_syllable`, and `cross_syllable` transitions, driving 4-level SmartFade keyboard hint progression (`L0`–`L3`) with per-key L0 reset (auto-expiring after 3 regular Shuangpin sessions).
- **Custom Word Bank Frequency Shrinkage (`τ = 5,000`)**: Shrinks custom deck frequencies toward the built-in general prior via empirical Bayes (`n / (n + τ)`), disabling `bank_only` for unweighted word lists.
- **Each key is compared with its own kind.** The table below lists the context of a key. A context expects the average log latency of its pool, without the share of the key that is being judged, and shrinks towards the next pool. The focus inside targeted text and all drills stay out of the pools, so practising weak keys does not slow down what other keys are compared with. The residual of every key is stored once its round is complete, after the common shift of a fast or slow day has been taken out. The focus, Space and Enter do not count towards that shift.

| Track | Context, from narrow to wide |
| --- | --- |
| English decks, letter groups, inside a syllable | 13 movements → 4 movements → all keys |
| First key of a word, line or group | other first keys |
| First key of a later syllable | 4 movements across syllables → all such keys → all keys |
| Code symbols | digit, plain or Shift → all symbols → all keys |
| Two code symbols in a row | the same, and whether Shift changes in between |
| Code after a space | digit, plain or Shift after a space → all keys after a space |
| Letters inside code | other letters → all keys |

- **Ranking.** A unit is weak when the lower bound of its extra time is at least 2 ms and the estimate reaches `max(8 ms, 4% of H)`. Weak units are ranked by the estimate times a reference frequency. That frequency comes from the built-in material, never from how often a unit was practised. The 26 keys of letter groups count equally. Isolated decks use the untargeted part of their rounds.
- **When a unit is mastered.** The last 36 appearances decide, across rounds, with at least 20. A syllable is one appearance. Mistakes may reach one and a half times what the user's own rate predicts for the keys involved, counting at most 5.5% per key. The average log residual plus `0.15 / √n` must stay below 0.10. Little fingers, ring fingers and rows away from home get up to 0.05 more. Finger speed plays no part in the ranking. The unit then waits for the next day or the third round after that. It must pass six held-out words from at least two rounds, with an average residual of at most 0.15, while the latest 36 appearances still average at most 0.10 without the allowance for chance. Reviews follow after 1, 3, 7 and 21 days. A failed check needs new evidence. A focus rests for four rounds after eight rounds in a row, or after four without progress.
- **Names on screen.** The interface shows Practising, Resting, To check (waiting for or in the held-out check, with the number passed), To review, Mastered and Practised before. The built-in English deck has no held-out check, so it uses the first two and the last two.
- **Held-out words.** Custom decks use FNV-1a over UTF-8 words to reserve approximately 20% of entries. A unit with fewer than three held-out words borrows ordinary ones, and each word may then count more often. Verification takes about a tenth of a round, more when many units wait, and never opens a round.
- **Progress** compares the first 36 appearances of the current run with the last 36, once there are 48.
- **Letter groups** (`keys` track). `keys_random` deals keys from shuffled decks, so all 26 take turns and no key follows itself. A key comes from the focus deck with probability 0.35, 0.5 or 0.65 by focus strength. `keys_smooth` walks the letter transitions of the word bank. 70%, 85% or all of its targeted groups are pieces of real words around a focus key, so rare keys are trained as often as common ones. Most of calibration and a small part of every later round visit the keys seen least. Both schemes keep their own statistics and only use single keys as units.
- **Affix rounds** (`affix` mode, English only). Half of the affixes are chosen by the slowest letter pairs they contain, the rest rotates, and an affix rests for two rounds. These rounds never feed the weak-key model, because repeating one affix says little about ordinary typing.
- **Round composition**. The first three rounds of every track only measure. Later rounds keep 10–20% random material and about 10% exploration or verification, shuffled among the targeted part. Each stream uses an independently mixed seed. Neighbours never match and an entry appears at most twice unless the deck is too small. Automatic focus keeps one unit per physical key. Timed tests draw fresh text from the 360 most frequent words or the selected code pack.
