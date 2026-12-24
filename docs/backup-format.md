# WeakKey backup format v3

A **full JSON backup** transfers practice history, custom word banks, settings, and monotonic clock watermarks between macOS, Windows and the Web Edition. It carries target text, individual keystrokes, corrections, timing, and v3 track/scheme/word-bank metadata. Store it privately. Summary JSON contains derived statistics, and CSV serves event-level analysis. Only full backups contain the records needed to reconstruct training history.

## Moving between clients

1. On the source client, open the data export/import dialog and export a full JSON backup. Keep a separate backup of any history already on the destination.
2. Copy the file to the destination. For a browser, open the intended profile and site or offline file first. Browser storage can differ between a hosted copy and a local file.
3. Import the JSON through the destination's data dialog. On the Web Edition, select the file or drop it on the import area. Both desktop clients also accept `--import <path>` at startup.
4. Review the counts of inserted, duplicate and invalid sessions. Compare the newest record, its layout and a custom session if present. Confirm preferences on the destination. Keep the original backup until the new client has reopened with the expected history.

Import merges by session ID. Existing records win. A repeat import of identical IDs adds no sessions. Desktop import distinguishes identical duplicates from conflicting content under the same ID. Resolve conflicts from the original files before deleting either copy. A successful merge does not imply every input record was valid.

## Envelope

Use UTF-8 JSON. The [JSON Schema](../spec/backup-v3.schema.json) describes the v3 wire types (and [backup-v2.schema.json](../spec/backup-v2.schema.json) documents legacy v2 imports and optional v2-compatible exports). The following minimal example includes one v3 session with an empty deck collection:

```json
{
  "app": "weakkey",
  "version": 3,
  "schema_revision": 1,
  "app_version": "3.2.0",
  "exported_at": "2026-12-21T00:00:01.000Z",
  "sessions": [{
    "id": "example-one",
    "mode": "letter",
    "layout": "qwerty",
    "track": "en",
    "schemeId": "none",
    "schemeVersion": 1,
    "bankId": null,
    "bankHash": null,
    "source": "builtin",
    "startedAt": 1767225600000,
    "targetKeys": "at",
    "displayText": "at",
    "parts": "pp",
    "focus": [],
    "cold": false,
    "manual": false,
    "drill": false,
    "pace": null,
    "paceKeep": null,
    "pos": 2,
    "units": [],
    "probePlan": [],
    "utcOffsetMin": 0,
    "seed": 0,
    "policyVersion": 3,
    "probeVersion": 3,
    "events": [
      {"p":0,"t":"a","k":"a","ok":1,"ft":1,"bs":0,"dt":null,"lat":null,"ts":0},
      {"p":1,"t":"t","k":"t","ok":1,"ft":1,"bs":0,"dt":180,"lat":180,"ts":180}
    ]
  }],
  "word_banks": [],
  "settings": {"track": "en", "schemeId": "none", "targetAcc": 96, "sessionLen": 40, "paceOn": true},
  "clockWatermarks": {}
}
```

- `version` is the integer format major. v3.0 writers emit `3` (and readers accept v1, v2, and v3, rejecting newer majors). `schema_revision` starts at 1. `app_version` identifies the exporting build. `exported_at` is a UTC timestamp.
- `sessions` is required (may be empty in v3 when `word_banks` is nonempty). v3 stores all modes (`letter`, `bigram`, `test`, `custom`) uniformly in `sessions`, keyed by `(track, schemeId, source, bankId, bankHash)`.
- `word_banks` carries custom word decks keyed by `(id, hash)`. Content fields (`lang`, `kind`, `normalizerVersion`, `tokenizerVersion`, `entries`) are immutable under `(id, hash)`; mutable presentation fields (`name`, `freqMode`, `sandbox`) merge by highest `revision`.
- `settings` carries v3 preferences including `track`, `schemeId`, `activeBankId`, `activeBankHash`, `freqMode`, `rubyLayout`, `hintMode`, `statsTab`, `targetAcc` (90–99), `sessionLen` (10–200), `paceOn`, `layout`, `manual.{letter,bigram}`, `statsRange`, and the display fields `focusStrength` (`standard`, `strong` or `max`), `highlightFocus`, `lookahead`, `wrongCharHint`, `paceCaret`, `paceLock`, `theme` and `kbMode`. On fresh-install restore, incompatible cross-track `activeBankId` values are cleared automatically.
- `clockWatermarks` merges monotonically per scope key (`max`) so older backups never regress clock state. Each scope uses the key `layout|track|schemeId|partitionId` and stores `{maxTs,day}` in Unix milliseconds and local epoch days. A legacy number supplies `maxTs`. A selected deck is identified by both ID and hash. Legacy IDs resolve only when unique.
- **v2-Compatible Export**: Both clients offer an optional v2-compatible export with an inline preflight preview that exports standard English built-in sessions while counting excluded Chinese, custom, and sandbox sessions.

## Session records

| Field | Meaning and constraints |
| --- | --- |
| `id` | Stable nonempty string, unique across both arrays. Preserve it on export. |
| `mode` | `letter`, `bigram`, `test` or `custom`. Use the matching array. Affix rounds are written as `custom` with `legacy.weakkey.mode` set to `affix`, so version 3.1.1 can still read the file. Their `focus` holds `prefix:`, `suffix:` and `root:` ids. |
| `startedAt` | Integer Unix milliseconds between −8,640,000,000,000,000 and +8,640,000,000,000,000 in v3. |
| `layout` | `qwerty` (default), `colemak`, `colemak-dh` or `dvorak`. This snapshot determines physical error attribution. |
| `targetKeys` | Nonempty target, indexed by Unicode scalar. Code may contain LF. New custom prompts allow 10,000 target keys after normalization and tab expansion. |
| `units`, `probePlan` | Up to 50,000 entries per array. Each entry covers a nonempty, ordered, disjoint interval within the target. A unit may specify `start/end` or `start/length`. Probes require `start/end`. When both are given, `end = start + length`. Timed rounds keep only attempted intervals and necessary readings for the last Chinese word. |
| `parts` | One marker per target scalar, including spaces. Use `t` for targets, `p` for probes, `e` for exploration and verification, and `c` for custom text. A probe's optional part must match the entire interval. |
| `events` | Ordered array of keystrokes, including retries and backspaces. |
| `pos` | Final cursor position from zero through the prompt length. When absent the native reader counts correct non-backspace events, capped at the prompt length. |
| `focus`, `cold`, `manual`, `drill` | Focus strings and three boolean flags for cold start, manual selection and drill generation. |
| `pace`, `paceKeep` | Nullable target WPM and nullable fraction of correct inputs on pace, from 0 through 1. |

The schema lists all required v3 session fields. Legacy v1/v2 records use `text`. Keep records chronological. For equal start times the native reader sorts by ID.

### Keystrokes

Each event has a zero-based position `p` within the prompt, the one-character target `t = targetKeys[p]` and the typed Unicode scalar `k`. Encode a backspace as JSON `"\b"` with a single escape in the file. The flags `ok` (correct), `ft` (first attempt at this position) and `bs` (backspace) are numeric 0 or 1. A wrong key and its eventual correction share the same position.

All timing values are nonnegative milliseconds. The maximum allowed `ts` is 2,147,483,646.5 ms. `ts` measures elapsed time since the session began. `dt` measures time since the previous event and is normally null on the first input. `lat` measures time since the preceding correct input, including intervening corrections. Use null for unavailable timing. Preserve zero for measured zero-length intervals.

## Compatibility and limits

The native reader accepts a v1 envelope or a legacy bare array of sessions. The `app` field can be absent or contain `weakkey` or `WeakKey Native 1.1`. Legacy `practice` maps to `bigram`, omitted layouts default to QWERTY and empty legacy part masks expand to probes. The native legacy reader also accepts boolean event flags and numeric session flags. Export again from a v2 client to obtain the canonical structure.

For cross-client imports and exports, both clients enforce the same hard budgets: 64 MiB UTF-8 payload, 10,000 sessions, 25,000 events per session, 500,000 events overall, 500,000 combined unit and probe-plan entries overall, and 16 MiB / 100,000 entries for `word_banks`. An export beyond a budget is written as several complete v3 files named `-1ofN`, cut in chronological order. Every part carries the decks, settings and clocks, so the wire format is unchanged and older 3.x clients can import the parts one at a time. Select all parts together to restore: they are validated before the first write. Duplicate IDs resolve deterministically by first occurrence before sorting by `(startedAt, id)`. Unknown v3 tracks are skipped and counted. Invalid envelopes, invalid `(track, schemeId)` pairs, malformed bank entries, unsupported versions, and summary files fail import atomically.

## Keystroke CSV

The UTF-8 export has one header row and one row per event. Column order is fixed.

```csv
session_id,session_mode,session_started_at,part,seq,pos,target,typed,correct,first_try,is_backspace,error_kind,word_initial,dt_ms,latency_ms,prev_char,word,ts_ms,pace_wpm
```

| Columns | Interpretation |
| --- | --- |
| 1–3 | Session ID, mode and ISO 8601 start time. |
| 4–6 | Part (`target`, `probe`, `custom`), zero-based event sequence and zero-based target position. |
| 7–8 | Expected and typed characters. Special tokens include `space` and `backspace`. |
| 9–11 | Correct, first attempt and backspace flags as 0 or 1. |
| 12–13 | [Error kind](ALGORITHM.md#physical-error-attribution), blank for correct events or backspaces, then a flag for position zero or a preceding space. |
| 14–15 | Inter-event interval and correct-key latency in milliseconds. Missing measurements are empty. |
| 16–17 | Previous prompt character and word at the target position. |
| 18–19 | Session-relative event time in milliseconds and optional target WPM. |

Quote cells containing commas, quotes or line breaks and double embedded quotes. Import columns as text when using a spreadsheet to preserve IDs and avoid formula evaluation. The native exporter also prefixes potentially executable cells with an apostrophe. Use the JSON backup to preserve original characters and layout metadata.
