# SQLite3 Amalgamation (Bundled Fallback)

- **Version**: 3.55.0 (3550000)
- **Upstream**: https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip
- **License**: Public Domain (https://www.sqlite.org/copyright.html)
- **Archive SHA-256**: `c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782`
- **sqlite3.c SHA-256**: `d16663a4682aed21b2e595c68d94758b94c1efba655636093cf18f12b4c1df5a`
- **sqlite3.h SHA-256**: `40f64c4288bb9ec835d5f8926bfcbb610e715af625d4041a4d82beaaa3945ed6`

Used automatically on Windows (or when `WEAKKEY_USE_BUNDLED_SQLITE=ON` / system SQLite3 is unavailable) to provide a zero-dependency, offline-buildable static SQLite3 library.
