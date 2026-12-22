# WeakKey architecture

WeakKey records a practice session as a prompt, its keyboard layout and an ordered stream of typing events. A session can move between macOS, Windows and the Web Edition through a [versioned JSON backup](backup-format.md). Each client computes the training model locally from those records.

## Desktop dependency boundaries

| Layer | Build target and location | Responsibility |
| --- | --- | --- |
| Domain | `weakkey_core` in `src/core/` | ISO C++20 value types, 26/27-key domain, keyboard geometry, deterministic math, English & offline MIT Chinese word banks, 5-scheme Pinyin tables, 8,105-char FMM annotator, 6-format wordlist codec, phonetic error classifier, prompt generation, input state, v2/v3 metrics and adaptation |
| Persistence | `weakkey_storage` in `src/storage/` | Core records, SQLite v3 transactions & v1/v2→v3 atomic migrations (`word_banks`, `derived_cache`), import validation, and v1/v2/v3 JSON + CSV conversion |
| Presentation | `weakkey_widgets` and `WeakKey` in `src/ui/` and `src/main.cpp` (scripted screenshots in `src/ui/automation.cpp`) | Qt 6 Widgets, Ruby 3-line canvas, 3-zone Shuangpin heatmap, Deck Picker & Lexicon dialogs, 5-tab stats IA, event delivery, localization, theme, custom painting and startup |

The first two layers build with **zero Qt dependencies**. Storage depends on the core. The executable wires both into the UI. The core sees ordinary values, strings and spans. It has no access to the database, system locale or window state. The presentation layer converts between Qt and domain types at the boundary and translates stable identifiers into labels.

### From key press to next prompt

1. A generator receives a `GeneratorContext` containing settings, history, aggregate statistics, impact estimates and a random engine. The resulting prompt includes a per-character part mask and a snapshot of the selected layout.
2. `TypingController` moves through Ready, Running and Done. The first accepted character starts the clock. An incorrect input leaves the cursor in place. A subsequent correct input advances it. The controller records both attempts, so measurements can distinguish clean transitions from corrections.
3. The UI stores the completed `SessionRecord` through `ISessionRepository`. SQLite keeps sessions, keystrokes and settings in separate tables. The event order determines the time series even when several events have identical timestamps.
4. `MetricsEngine` computes session summaries and weighted impact. `AdaptiveEngine` uses the results to rank candidates, rotate focus and set pace. `TrainingPolicy` determines which history each calculation may use. See [the algorithm](ALGORITHM.md).
5. Views draw the practice text, keyboard, trends and scatter plots with Qt painting primitives. They can refresh derived results without changing recorded events.

## Design choices

- **Strategy and factory.** `ISessionGenerator` encapsulates prompt selection. `createSessionGenerator` selects a strategy by mode. A drill takes its source record and summary explicitly. The controller can process all prompts with the same input rules.
- **Repository and dependency injection.** The window receives a repository. SQLite and the in-memory implementation share the same interface. Tests can supply a clock and random engine to reproduce input timing and generation.
- **Resource management.** SQLite wrappers own connections, statements and transactions. The native import service parses a bounded input first, then inserts the accepted batch in one transaction. Duplicate IDs are compared inside that transaction. Only committed insertions count toward the result.
- **Derived state.** `HistoryCache` indexes summaries by immutable session ID and caches impact for prefixes of chronological history. A changed suffix invalidates affected prefix results. Code replacing the contents of an existing ID must clear the cache.
- **Stable storage contracts.** SQLite schema migrations, the JSON backup version and the application version evolve independently. Treat the database as local state and the backup as the interchange format.

## Web Edition

The JavaScript modules mirror the native responsibilities. Each browser instance has its own storage and event loop.

| Module tree | Desktop counterpart | Browser implementation |
| --- | --- | --- |
| `web/src/core/` | Domain | Pure functions, deterministic math, English/Chinese word banks, 5-scheme Pinyin tables, FMM annotator, wordlist codec, phonetic classifier, typing engine, layout maps, v2/v3 metrics and adaptive selection |
| `web/src/storage/` | Persistence | IndexedDB v3 (`sessions`, `word_banks`, `settings`, `derived_cache`, `meta`), local settings, and v1/v2/v3 JSON + CSV codec |
| `web/src/ui/`, `web/src/i18n/` | Presentation | Zero-`innerHTML` DOM views, Ruby canvas, 3-zone Shuangpin keyboard, Deck Picker, Lexicon wizard, 5-tab stats IA, charts, dialogs and EN/ZH strings |

`scripts/build-web.mjs` reads the root `VERSION`, resolves the listed modules into a local module registry and embeds scripts, CSS, icon data and a synthetic fixture in the HTML. The build checks the generated JavaScript syntax. Pages serves `web/dist/index.html`. The versioned offline HTML contains the same application. Browser storage is scoped to the browser profile and origin. Export a backup before switching between a local file and a hosted copy.

## Verification and release

Use the following commands from the repository root to exercise both engines.

```sh
python3 scripts/verify-release.py --check-repo --check-core
node scripts/sync-tokens.mjs --check
node scripts/generate-word-bank.mjs --check
node scripts/generate-canonical.mjs --check
node scripts/generate-pinyin-tables.mjs --check
node scripts/generate-zh-assets.mjs --check
node scripts/generate-math-tables.mjs --check
cmake --preset headless-test
cmake --build --preset headless-test --parallel
ctest --preset headless-test --output-on-failure
node scripts/build-web.mjs
node web/tests/parity.test.mjs
node web/tests/flows.test.mjs   # drives a local Chrome
node web/tests/wordlist_codec.test.mjs
```

The native and JavaScript suites use synthetic records and golden expectations. They cover selected calculations, format compatibility and training isolation. Add mixed-layout cases whenever changing how a transition is attributed across sessions.

For a desktop release, set `QT_ROOT_DIR` to the Qt desktop kit. Run `./scripts/build-macos.sh --capture-shots` on Apple silicon or `./scripts/build-windows.ps1 -CaptureShots` in PowerShell with MSVC x64. Each build tests a copy of the packaged application in a directory containing spaces and Chinese characters. macOS uses an ad-hoc signature. It provides a local integrity check and carries no Developer ID or notarization.

The release workflow checks the tag against `VERSION` before building. Only package artifacts are downloaded into the release directory. A macOS runner rechecks digests, notices and versions inside the ZIP, mounted DMG and offline HTML before publishing. Test screenshots and logs stay in Actions. Pages deployment uses a separate job with its own permissions.
