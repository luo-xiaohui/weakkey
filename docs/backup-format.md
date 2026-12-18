# WeakKey backup format v2

A **full JSON backup** transfers practice history between macOS, Windows and the Web Edition. It carries target text, individual keystrokes, corrections and timing. Store it privately. Summary JSON contains derived statistics, and CSV serves event-level analysis. Only full backups contain the records needed to reconstruct training history.

## Moving between clients

1. On the source client, open the data export/import dialog and export a full JSON backup. Keep a separate backup of any history already on the destination.
2. Copy the file to the destination. For a browser, open the intended profile and site or offline file first. Browser storage can differ between a hosted copy and a local file.
3. Import the JSON through the destination's data dialog. On the Web Edition, select the file or drop it on the import area. Both desktop clients also accept `--import <path>` at startup.
4. Review the counts of inserted, duplicate and invalid sessions. Compare the newest record, its layout and a custom session if present. Confirm preferences on the destination. Keep the original backup until the new client has reopened with the expected history.

Import merges by session ID. Existing records win. A repeat import of identical IDs adds no sessions. Desktop import distinguishes identical duplicates from conflicting content under the same ID. Resolve conflicts from the original files before deleting either copy. A successful merge does not imply every input record was valid.

## Envelope

Use UTF-8 JSON. The [JSON Schema](../spec/backup-v2.schema.json) describes the wire types. The following minimal example includes one two-character session.

```json
{
  "app": "weakkey",
  "version": 2,
  "schema_revision": 1,
  "app_version": "2.0.0",
  "exported_at": "2026-01-01T00:00:01.000Z",
  "sessions": [{
    "id": "example-one",
    "mode": "letter",
    "layout": "qwerty",
    "startedAt": 1767225600000,
    "text": "at",
    "parts": "pp",
    "pos": 2,
    "events": [
      {"p":0,"t":"a","k":"a","ok":1,"ft":1,"bs":0,"dt":null,"lat":null,"ts":0},
      {"p":1,"t":"t","k":"t","ok":1,"ft":1,"bs":0,"dt":180,"lat":180,"ts":180}
    ]
  }],
  "extensions": {
    "custom_sessions": [],
    "preferences": {"targetAcc": 96, "sessionLen": 40, "paceOn": true}
  }
}
```

- `version` is the integer format major. Writers emit 2 and readers reject newer majors. `schema_revision` starts at 1. `app_version` identifies the exporting build. `exported_at` is a UTC timestamp.
- `sessions` is required, even for a custom-only backup. Put letter, bigram and test sessions here, including drills.
- `extensions.custom_sessions` holds custom text separately. Older readers that ignore extensions can still process the standard records. Retain the v2 original when using an older reader.
- Optional `extensions.preferences` can contain `targetAcc` (90–99), `sessionLen` (10–200), `paceOn` (boolean), `layout`, `manual.letter` and `manual.bigram` (string arrays), and `statsRange`. Ranges are `all`, `today`, `last_7_days`, `last_30_days`, `last_10_sessions` and `last_30_sessions`. Preference application depends on the receiving client.

## Session records

| Field | Meaning and constraints |
| --- | --- |
| `id` | Stable nonempty string, unique across both arrays. Preserve it on export. |
| `mode` | `letter`, `bigram`, `test` or `custom`. Use the matching array. |
| `startedAt` | Nonnegative integer milliseconds since the Unix epoch, at most 8,640,000,000,000,000. |
| `layout` | `qwerty` (default), `colemak`, `colemak-dh` or `dvorak`. This snapshot determines physical error attribution. |
| `text` | Nonempty printable ASCII prompt. Custom text supports up to 10,000 characters. |
| `parts` | One marker per character including spaces. Use `t` for targets, `p` for probes or all `c` for custom text. A generated separator inherits the preceding word's marker. |
| `events` | Ordered array of keystrokes, including retries and backspaces. |
| `pos` | Final cursor position from zero through the prompt length. When absent the native reader counts correct non-backspace events, capped at the prompt length. |
| `focus`, `cold`, `manual`, `drill` | Focus strings and three boolean flags for cold start, manual selection and drill generation. |
| `pace`, `paceKeep` | Nullable target WPM and nullable fraction of correct inputs on pace, from 0 through 1. |

The required session fields are `id`, `mode`, `startedAt`, `text`, `parts` and `events`. Keep records chronological. For equal start times the native reader sorts by ID.

### Keystrokes

Each event has a zero-based position `p` within the prompt, the one-character target `t = text[p]` and the typed Unicode scalar `k`. Encode a backspace as JSON `"\b"` with a single escape in the file. The flags `ok` (correct), `ft` (first attempt at this position) and `bs` (backspace) are numeric 0 or 1. A wrong key and its eventual correction share the same position.

All timing values are nonnegative milliseconds. `ts` measures elapsed time since the session began. `dt` measures time since the previous event and is normally null on the first input. `lat` measures time since the preceding correct input, including intervening corrections. Use null for unavailable timing. Preserve zero for measured zero-length intervals.

## Compatibility and limits

The native reader accepts a v1 envelope or a legacy bare array of sessions. The `app` field can be absent or contain `weakkey` or `WeakKey Native 1.1`. Legacy `practice` maps to `bigram`, omitted layouts default to QWERTY and empty legacy part masks expand to probes. The native legacy reader also accepts boolean event flags and numeric session flags. Export again from a v2 client to obtain the canonical structure.

For cross-client imports, stay within the native reader's limits of 64 MiB, 10,000 sessions across both arrays, 50,000 events per session and 500,000 events overall. Invalid envelopes, unsupported versions, summary files and batches with no valid sessions fail import. Individual malformed sessions can be skipped. Valid native records commit together in a transaction.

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
