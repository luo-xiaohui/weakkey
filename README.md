<p align="center">
  <img src="resources/AppIcon.png" alt="WeakKey icon" width="84" height="84" />
</p>

<h1 align="center">WeakKey</h1>

<p align="center">
  <strong>Stop practicing what you're already good at.</strong><br />
  An offline-first, adaptive touch-typing trainer for <strong>macOS</strong>, <strong>Windows</strong>, and the <strong>Web</strong> covering <strong>English</strong>, <strong>Chinese Quanpin &amp; 5-Scheme Shuangpin</strong>, <strong>Code &amp; Symbols</strong>, and <strong>Custom Word Decks</strong>—with independent per-track UI &amp; settings and quantified <em>seconds lost per 1,000 units</em> diagnosis.
</p>

<p align="center">
  <a href="README.md"><strong>English</strong></a> · <a href="README_zh.md">简体中文</a>
</p>

<p align="center">
  <a href="https://github.com/luo-xiaohui/weakkey/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/luo-xiaohui/weakkey/ci.yml?branch=main&label=CI" alt="CI" /></a>
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><img src="https://img.shields.io/badge/Release-v3.0.1-e8892f" alt="Release v3.0.1" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-2f9e5b" alt="MIT License" /></a>
  <img src="https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Web-1d1d1f" alt="Platforms" />
</p>

<p align="center">
  <a href="https://luo-xiaohui.github.io/weakkey/"><strong>▶ Try in Browser</strong></a> &nbsp;·&nbsp;
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><strong>⬇ Download macOS (Apple Silicon .dmg)</strong></a> &nbsp;·&nbsp;
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><strong>⬇ Download Windows x64 (.zip)</strong></a>
</p>

---

## Preview

| Practice (Light) | Code &amp; Symbols (Opposite-Hand Shift Guide) |
| :---: | :---: |
| ![WeakKey Practice Light](docs/screenshots/01_practice_light.png) | ![WeakKey Code Practice](docs/screenshots/code_practice_light.png) |

| Chinese Shuangpin (Ruby + 3-Zone Keys) | Overview &amp; Practice Dark |
| :---: | :---: |
| ![WeakKey Chinese Shuangpin](docs/screenshots/zh_shuangpin_light.png) | ![WeakKey Practice Dark](docs/screenshots/09_practice_dark.png) |

---

## Why WeakKey?

Most typing tools score your speed, but leave you guessing what to drill next—or force you onto random pseudowords that stop transferring once you pass 50 WPM.

WeakKey measures every keystroke's latency and first-try accuracy, compares each bigram against its **physical finger-category baseline** (same key, same finger, same hand, or alternating hands), smooths small samples with empirical Bayes, and multiplies by real English bigram frequency:

```text
impact (seconds lost / 1,000 words) = bigram_freq × (excess_latency + error_cost) ÷ 1,000
```

It then builds drills from **real English words** (70% targeted at your top bottlenecks + 30% random **probe words** to measure unbiased transfer), automatically **graduates** mastered keys, and **rests** plateaued ones so you never grind in circles.

| Tool | What it does best | What WeakKey adds |
| :--- | :--- | :--- |
| **Monkeytype** | Themes, speed tests, leaderboards, huge community | Quantified per-key/bigram **seconds lost per 1k words** ranking and automatic focus rotation |
| **Keybr** | Beginner progressive letter-by-letter unlock | **Real English words** + bigram-level diagnosis + physical finger baselines + unbiased probe tracking |
| **Ngram Type** | Preset high-frequency N-gram drills | Automatic personal diagnosis, error-kind attribution, adaptive pacer, and mastery graduation |

---

## Key Features

- **Interpretable Log-Space & Impact Diagnosis (v3 Engine)**: Exponential decay (half-life = 8 rounds), physical finger/movement baselines, empirical Bayes shrinkage, lower-confidence-bound ranking, 6-state focus lifecycle (`Active`, `PendingVerify`, `Graduated`, `ReviewDue`, `Relapsed`, `Resting`), and unbiased 20–30% holdout verification.
- **Code &amp; Symbol Studio (5 Offline Packs &amp; Dual-Key Shift Guide)**: 100% original MIT offline corpus packs for **Symbols**, **C/C++**, **Python**, **JS/TS**, and **Java**; monospace ligature-free canvas, **opposite-hand Shift dual-key keyboard highlighting**, left/right Shift capture, and symbol / pair / Shift diagnosis (missed Shift, extra Shift, bracket mismatch, and non-penalized same-hand Shift ergonomic hints).
- **Three Independent Track Studios**: **English**, **Chinese (Quanpin / Shuangpin)**, and **Code** each keep dedicated toolbar controls, track-only Display settings, per-track preferences, native result cards, and isolated WPM / CPM statistics without cross-track clutter.
- **Chinese Quanpin & 5-Scheme Shuangpin Studio**: Built-in 100% offline MIT-compatible 3,000-word Chinese lexicon + 8,105-character FMM polyphone annotator, 58-dimension initial/final diagnosis & 4-group phonetic confusion analysis (flat/retroflex, front/back nasal, `n/l`, `f/h`), **5 Shuangpin schemes** (Xiaohe, Ziranma, Microsoft, Sogou, Smart ABC) with dynamic 26/27-key domain (`;` key), Ruby 3-line canvas, 3-zone Shuangpin keycaps, and SmartFade mastery hints.
- **Custom Word Decks (6 Formats & Sandbox Isolation)**: Import `.wkpack.json`, Qwerty Learner JSON, WeakKey TSV, Anki exports, RFC 4180 CSV, or Excel/TXT pastes with interactive Chinese polyphone disambiguation, `τ = 5,000` empirical Bayes frequency shrinkage, and optional **Sandbox Isolation** so specialized decks never skew your long-term baseline.
- **4 Physical Keyboard Layouts**: Native geometry, finger assignment, and error-kind attribution for **QWERTY**, **Colemak**, **Colemak-DH**, and **Dvorak**, recorded per session (with automatic non-QWERTY `;` key guidance for Microsoft/Sogou Shuangpin).
- **Custom Text Mode (Isolated)**: Paste any passage (with optional case & punctuation preservation) without polluting your adaptive weak-key model.
- **Stable 5-Tab Statistics IA**: Unified **Overview**, **Trend**, **Weakness**, **Errors**, and **Records** sidebar with global Scope filters (Track / Layout / Deck), strict WPM vs. CPM single-track isolation, dynamic weakness sub-tabs, and true-timestamp `tsMs` replay.
- **Instant EN / 中文 Hot-Switch**: Switch between English and Simplified Chinese on the fly across macOS, Windows, and Web without interrupting your current round or replay.
- **100% Local-First & Backup v3 (with v2 Compatibility)**: Zero network code, zero telemetry, zero accounts. Export/import lossless **v3 JSON backups** (including sessions, custom `word_banks`, preferences, and monotonic `clockWatermarks`) seamlessly across macOS, Windows, and Web—plus optional v2-compatible English-baseline export and 19-column CSVs.
- **Built-In Demo Mode**: Click **Explore with sample data** to inspect every chart and drill-down immediately in memory without touching your real database or custom decks.

---

## Installation

### macOS (Apple Silicon, macOS 13.3+)
1. Download `WeakKey-3.0.1-macos-arm64.dmg` from [GitHub Releases](https://github.com/luo-xiaohui/weakkey/releases/latest).
2. Drag `WeakKey.app` into `/Applications`.
3. **First-launch note**: Open-source builds are ad-hoc signed (not Apple-notarized). If macOS Gatekeeper blocks the first launch, right-click `WeakKey.app` → **Open**, or allow it under *System Settings → Privacy & Security*.
4. Database location: `~/Library/Application Support/WeakKey/WeakKey/weakkey.sqlite3` (automatically migrates data from v1/v2 or older `WeakKeyNative` installs on first launch).

### Windows 10 / 11 (x64 Portable)
1. Download `WeakKey-3.0.1-windows-x64.zip` from [GitHub Releases](https://github.com/luo-xiaohui/weakkey/releases/latest).
2. **Extract the entire archive** to any folder (UTF-8 and paths with spaces are fully supported) and launch `WeakKey.exe`.
3. **First-launch note**: Unsigned builds may trigger Windows SmartScreen (*More info → Run anyway*). Verify integrity against `SHA256SUMS.txt`.
4. Database location: `%LOCALAPPDATA%\WeakKey\WeakKey\weakkey.sqlite3` (automatically migrates data from v1/v2 or older `WeakKeyNative` installs).

### HTML Web Edition (Online or Single-File Offline)
- Use directly on [GitHub Pages](https://luo-xiaohui.github.io/weakkey/), or download `WeakKey-3.0.1-web-offline.html` from [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) and double-click it offline—zero servers, zero CDNs, zero external fetches.

---

## Privacy & Data Ownership

WeakKey contains **zero networking code** (the Windows release is CI-verified to contain no `Qt6Network.dll`, and the macOS bundle is audited via `otool -L`). Everything stays on your machine in SQLite3 (Desktop) or IndexedDB (Web). See [PRIVACY.md](PRIVACY.md) and [docs/backup-format.md](docs/backup-format.md).

---

## Build from Source

<details>
<summary>macOS, Windows, Linux, Headless C++20 Tests & Web Single-File Build</summary>

### Prerequisites
- CMake >= 3.21, C++20 compiler (AppleClang 15+ / GCC 12+ / MSVC 2022)
- Qt 6 (`Qt6::Widgets` only; not needed for `headless-test`)
- Node.js >= 22 (for building and testing the HTML Web Edition)

### Headless Core & Storage Tests (Zero Qt)
```bash
cmake --preset headless-test
cmake --build --preset headless-test -j
ctest --preset headless-test --output-on-failure
```

### macOS (Apple Silicon)
```bash
brew install cmake qtbase
cmake --preset macos-arm64-release
cmake --build --preset macos-arm64-release -j
ctest --preset macos-arm64-release --output-on-failure
open build/macos-arm64-release/WeakKey.app
# Full standalone .dmg package:
./scripts/build-macos.sh
```

### Windows (MSVC 2022 x64)
```powershell
.\scripts\build-windows.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"
```

### Linux
```bash
cmake -B build/linux-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-release -j
ctest --test-dir build/linux-release --output-on-failure
```

### HTML Web Edition
```bash
node scripts/build-web.mjs
node web/tests/parity.test.mjs
node web/tests/flows.test.mjs   # drives a local Chrome
```

</details>

---

## Documentation

- [Architecture Overview](docs/ARCHITECTURE.md) — 3-layer zero-Qt C++20 core, custom `QPainter` widgets, modular zero-framework Web architecture
- [Algorithm Specification](docs/ALGORITHM.md) — full math behind the 5-step impact score, finger baselines, focus lifecycle, auto-pacer, and `TrainingPolicy` isolation
- [Cross-Platform Backup Format](docs/backup-format.md) — v3 JSON schema (with `word_banks`), v1/v2 compatibility, and 19-column CSV export
- [Word Bank & Bigram Data Sources](docs/data-sources.md)
- [Contributing](CONTRIBUTING.md) · [Privacy](PRIVACY.md)

---

## License & Credits

- **WeakKey** source code is licensed under the [MIT License](LICENSE).
- Desktop binaries dynamically link unmodified **Qt 6** libraries under the **LGPL-3.0** license, bundle public-domain **SQLite 3.55.0**, and (on Windows) include app-local MSVC runtime DLLs. Full notices and relinking instructions are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [`licenses/`](licenses/).
- Inspired by the typing craft of [Monkeytype](https://github.com/monkeytypegame/monkeytype), [Keybr](https://www.keybr.com/), and [Ngram Type](https://github.com/ranelpadon/ngram-type).
