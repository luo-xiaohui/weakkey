# Third-Party Notices

WeakKey's own C++, JavaScript, CSS, and build scripts are licensed under the MIT License (see `LICENSE`).
Binary releases dynamically link or bundle the following third-party components:

## 1. Qt 6.8.3 (QtCore, QtGui, QtWidgets, QtSvg and plugins)
- **License**: GNU Lesser General Public License v3.0 (LGPL-3.0) / GPL-3.0
- **Website & Source Code**: https://www.qt.io/ and https://download.qt.io/official_releases/qt/
- **Dynamic Linking Notice**: WeakKey Desktop dynamically links unmodified Qt 6 shared libraries (`.framework` on macOS, `.dll` on Windows). Users may replace the bundled Qt 6 libraries with compatible binary-equivalent Qt 6 builds (on macOS, re-sign the app bundle locally with `codesign --force --deep --sign - WeakKey.app` after replacing frameworks).
- WeakKey links to Qt Widgets, Gui and Core. Platform, style, icon and image plugins may load additional libraries such as QtSvg. The desktop packages exclude QtNetwork.
- [Qt third-party notices](licenses/Qt-Third-Party.txt) cover PCRE2, double-conversion, libpng, libjpeg-turbo, FreeType, HarfBuzz, zlib, md4c and other Qt components. See the [Qt 6.8 attribution index](https://doc.qt.io/qt-6.8/licenses-used-in-qt.html) and [Qt 6.8.3 sources](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/).
- The package includes [Qt replacement instructions](licenses/LGPL-3.0-NOTICE.txt), [LGPL v3](licenses/LGPL-3.0.txt) and [GPL v3](licenses/GPL-3.0.txt).

## 2. SQLite 3.55.0 Amalgamation
- **Location**: `third_party/sqlite3/`
- **License**: Public Domain (https://www.sqlite.org/copyright.html)
- **Website**: https://www.sqlite.org/

## 3. Microsoft Visual C++ Redistributable Runtime (Windows Release Only)
- **Components**: App-local MSVC C/C++ runtime DLLs (`vcruntime140*.dll`, `msvcp140*.dll`, `concrt140.dll`) redistributed from Microsoft Visual Studio 2022 under the Microsoft Software License Terms for Visual Studio.

## 4. Word List & Bigram Frequency Data
- See `docs/data-sources.md` for provenance and methodology of the common English word list, bigram frequency table, and offline Chinese linguistic assets.

## 5. Offline Chinese Word Bank, 8,105-Character Pinyin Dictionary & Polyphone Data (MIT-Compatible Whitelist)
All Chinese linguistic assets (`spec/zh-word-bank.tsv`, `spec/zh-char-default.txt`, `spec/zh-polyphone-alts.txt`, `spec/zh-polyphone-phrases.tsv`, and their generated C++/JS artifacts) are derived exclusively from the following MIT-compatible upstream whitelist:

- **Unicode Unihan Database** (`kMandarin`, `kHanyuPinyin`)
  - **License**: Unicode License v3 (`Unicode-3.0`, see [licenses/Unicode-3.0.txt](licenses/Unicode-3.0.txt) and https://www.unicode.org/license.txt)
  - **Usage**: Authoritative Mandarin single-character default readings and polyphone candidate pool.
- **`mozillazg/pinyin-data`** (strictly whitelisted files only: `kMandarin_8105.txt`, `kMandarin_overwrite.txt`, `kHanyuPinyin.txt`)
  - **License**: MIT License + Unicode-3.0 (see [licenses/pinyin-data-MIT.txt](licenses/pinyin-data-MIT.txt) and https://github.com/mozillazg/pinyin-data)
  - **Usage**: Coverage of the 8,105 characters in the *Table of General Standard Chinese Characters* (2013) and modern polyphone candidates.
- **`fxsjy/jieba`** (`jieba/dict.txt`)
  - **License**: MIT License (see [licenses/jieba-MIT.txt](licenses/jieba-MIT.txt) and https://github.com/fxsjy/jieba)
  - **Usage**: Frequency ranking for selecting the top 3,000 modern Simplified Chinese words and ranking common polyphone characters.
- **`mozillazg/phrase-pinyin-data`** (strictly whitelisted files only: `overwrite.txt`, `di.txt`)
  - **License**: MIT License (see [licenses/phrase-pinyin-data-MIT.txt](licenses/phrase-pinyin-data-MIT.txt) and https://github.com/mozillazg/phrase-pinyin-data)
  - **Usage**: Seeded with curated modern Mandarin differential polyphone phrase exceptions.

**Explicitly Excluded Sources (Never Downloaded or Used)**: `cc_cedict.txt` (CC BY-SA 4.0), `zdic.txt` / `zdic_cibs.txt` / `zdic_cybs.txt`, `large_pinyin.txt`, `mozillazg/pinyin-data/pinyin.txt`, `mozillazg/phrase-pinyin-data/pinyin.txt`, `SUBTLEX-CH`, `rime-ice` (GPL-3.0), `rime-essay` (LGPL-3.0), and `THUOCL`.
