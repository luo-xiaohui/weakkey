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
- See `docs/data-sources.md` for provenance and methodology of the common English word list and bigram frequency table.
