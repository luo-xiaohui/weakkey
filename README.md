<p align="center">
  <img src="resources/AppIcon.png" alt="" width="88" height="88" />
</p>

<h1 align="center">WeakKey</h1>

<p align="center">
  A typing trainer that finds the keys slowing you down,<br />
  then builds your practice around them.
</p>

<p align="center">
  <a href="https://luo-xiaohui.github.io/weakkey/"><strong>Try it in your browser</strong></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><strong>Download for macOS or Windows</strong></a>
  &nbsp;·&nbsp;
  <a href="README_zh.md">简体中文</a>
</p>

<p align="center">
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><img src="https://img.shields.io/github/v/release/luo-xiaohui/weakkey?color=e8892f" alt="Latest release" /></a>
  <a href="https://github.com/luo-xiaohui/weakkey/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/luo-xiaohui/weakkey/ci.yml?branch=main&label=CI" alt="CI status" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2f9e5b" alt="MIT license" /></a>
</p>

![A practice round. The words are chosen because they contain v and b, the two keys in focus this round.](docs/screenshots/practice-en.png)

A speed test tells you that you type 65 WPM. It doesn't tell you that `y` and `b` are holding you back. WeakKey times every keystroke, works out which keys and letter pairs cost you the most, and fills the next round with real words that use them.

It covers English, Chinese pinyin and code. It is free, works offline and needs no account.

## How it works

1. **Type three rounds.** They use ordinary words, so WeakKey can learn how you type.
2. **See what costs you time.** Each key is compared with similar finger movements, then weighted by how often it comes up. You get a plain number, such as "`y` costs you 2.7 seconds per 1,000 words".
3. **Practise in real words.** About 80% of the words in an English round target your weak keys. The rest is random, which shows whether you are getting faster in general or only on the drill. You choose how densely the weak keys are packed.
4. **Move on.** In the built-in English deck, recent speed and accuracy decide when you have mastered a key. Everywhere else a key is then checked on material you have not practised, and again some days later. A key that stops improving rests for a few rounds, so you don't grind on it.

![The weakness map. Keys further right are slower and keys higher up are missed more often.](docs/screenshots/weakness-en.png)

The full method is in the [algorithm notes](docs/ALGORITHM.md).

## What you can practise

| | Material | What WeakKey looks for |
| :-- | :-- | :-- |
| **English** | 3,300 common words, plus prefixes, suffixes and roots | Slow letters and letter pairs |
| **Letter groups** | Groups of 4–5 letters, shuffled or in common English order | Which of the 26 keys you don't know well yet |
| **Chinese, full pinyin** | 3,000 common words | Initials, finals and syllables, plus mix-ups such as `zh`/`z`, `n`/`ng`, `n`/`l` and `f`/`h` |
| **Chinese, shuangpin** | The same words in Xiaohe, Ziranma, Microsoft, Sogou or Smart ABC | Each key of your scheme. On-screen hints fade as you learn them |
| **Code** | Snippets in C/C++, Python, JavaScript/TypeScript and Java, plus a symbols pack | Slow symbols, missed Shift, mismatched brackets and Shift pressed with the wrong hand |
| **Your own words** | Word lists from Anki, Qwerty Learner, CSV or plain text, or columns pasted from Excel | The same analysis. A list can be kept separate from your main statistics |
| **Any text** | Paste a passage | Nothing. It never affects your weak keys |

For Chinese, keep your input method in English and type the pinyin letters directly.

| Shuangpin, with your scheme on the keys | Code, with a hint for which Shift to use |
| :-: | :-: |
| ![Shuangpin practice](docs/screenshots/shuangpin-en.png) | ![Code practice](docs/screenshots/code-en.png) |

There is also a 60-second test, a pacer to type against, trend charts, error types and a replay of every round. Keyboards can be QWERTY, Colemak, Colemak-DH or Dvorak. The interface is in English and Chinese, light and dark.

To look around before you have any history, open **Data → Explore with sample data**.

## Install

**Web.** [Open the page](https://luo-xiaohui.github.io/weakkey/) and start typing. To use it offline, download the `web-offline.html` file from [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) and double-click it. You need a physical keyboard.

**macOS 13.3 or later, Apple silicon.** Download the `.dmg` from [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) and drag WeakKey into Applications. The app is not notarized by Apple, so macOS blocks the first launch. Try to open it once and close the warning. Then go to **System Settings → Privacy & Security** and click **Open Anyway**.

**Windows 10 or 11, x64.** Download the `.zip` from [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest), extract the whole folder and run `WeakKey.exe`. The app is not signed. If SmartScreen appears, choose **More info → Run anyway**.

`SHA256SUMS.txt` in each release lets you check your download. On an Intel Mac, use the web version. On Linux, use the web version or [build the desktop app](#build-from-source).

## Your data

WeakKey makes no network requests of its own. There is no telemetry and no update check.

| Version | Where your history is stored |
| :-- | :-- |
| Web | Your browser's storage for this site |
| macOS | `~/Library/Application Support/WeakKey/WeakKey/weakkey.sqlite3` |
| Windows | `%LOCALAPPDATA%\WeakKey\WeakKey\weakkey.sqlite3` |

**Clearing site data in your browser also deletes your web history, so export a backup now and then.** The same backup file opens in all three versions, which is also how you move between them. You can export every keystroke as CSV too. See [Privacy](PRIVACY.md) and the [backup format](docs/backup-format.md).

## Build from source

<details>
<summary>Requirements and commands</summary>

You need CMake 3.21 or later and a C++20 compiler (Apple Clang 15, GCC 12 or MSVC 2022). The desktop app also needs Qt 6 Widgets. The web version needs Node.js 22 and nothing else.

**Web**

```bash
node scripts/build-web.mjs
node web/tests/parity.test.mjs
node web/tests/flows.test.mjs   # drives a local Chrome
```

**macOS**

```bash
brew install cmake qtbase
cmake --preset macos-arm64-release
cmake --build --preset macos-arm64-release -j
ctest --preset macos-arm64-release
open build/macos-arm64-release/WeakKey.app
```

`./scripts/build-macos.sh` makes the `.dmg`.

**Windows**

```powershell
.\scripts\build-windows.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"
```

**Linux**

```bash
cmake -B build/linux-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-release -j
ctest --test-dir build/linux-release --output-on-failure
```

**Core tests only, without Qt**

```bash
cmake --preset headless-test
cmake --build --preset headless-test -j
ctest --preset headless-test
```

</details>

## More

- [Changelog](CHANGELOG.md)
- [How the algorithm works](docs/ALGORITHM.md)
- [Architecture](docs/ARCHITECTURE.md)
- [Where the word lists come from](docs/data-sources.md)
- [Contributing](CONTRIBUTING.md)

Found a bug or missing something? [Open an issue](https://github.com/luo-xiaohui/weakkey/issues).

## License

WeakKey is released under the [MIT License](LICENSE). The desktop apps dynamically link unmodified Qt 6 libraries under LGPL-3.0 and include SQLite, which is in the public domain. The Windows package also contains Microsoft's C++ runtime. Full notices and relinking instructions are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Thanks to [Monkeytype](https://github.com/monkeytypegame/monkeytype), [Keybr](https://www.keybr.com/) and [Ngram Type](https://github.com/ranelpadon/ngram-type) for the ideas they brought to typing practice.
