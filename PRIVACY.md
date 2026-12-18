# Privacy Policy

WeakKey is designed to be **100% local-first and offline-capable**:

- **Zero network requests**: Neither the macOS/Windows desktop app nor the HTML web edition makes outbound network calls, analytics pings, crash reports, or update checks.
- **Zero telemetry or accounts**: No sign-up, no tracking IDs, no cookies.
- **Local storage only**:
  - **macOS / Windows**: Typing sessions and settings are stored locally in an SQLite3 database on your device (`QStandardPaths::AppDataLocation`).
  - **HTML Web Edition**: Typing sessions are stored locally in your browser's `IndexedDB`, and UI preferences in `localStorage`.
  - **Demo Mode**: Loading sample data uses in-memory storage only and never writes to your real database or `IndexedDB`.
  - **Custom Text Mode**: Custom passages default to in-memory practice unless you explicitly choose to save them.
- **Full data ownership**: Export all raw sessions as standard JSON (`weakkey-backup-*.json`), analytical summaries (`summary.json`), or 19-column keystroke logs (`keystrokes.csv`) at any time, or delete your local database cleanly.
