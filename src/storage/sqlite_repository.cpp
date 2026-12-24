#include "storage/sqlite_repository.hpp"
#include "storage/stored_mode.hpp"

#include "storage/mini_json.hpp"
#include "storage/track_settings.hpp"
#include "storage/sqlite_raii.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <tuple>
#include <utility>

namespace weakkey::storage {
namespace {

using namespace core;
using json::Value;

Value::Array stringArray(const std::vector<std::string>& strings) {
  return {strings.begin(), strings.end()};
}

std::vector<std::string> readStringArray(const Value* value) {
  std::vector<std::string> result;
  if (value && value->array()) {
    for (const auto& entry : *value->array()) {
      if (const auto* text = entry.string()) result.push_back(*text);
    }
  }
  return result;
}

const char* heatName(HeatmapMode mode) {
  switch (mode) {
    case HeatmapMode::Latency: return "lat";
    case HeatmapMode::ErrorRate: return "err";
    case HeatmapMode::Off: return "off";
  }
  return "off";
}

const char* themeName(ThemeMode mode) {
  switch (mode) {
    case ThemeMode::Light: return "light";
    case ThemeMode::Dark: return "dark";
    case ThemeMode::Auto: return "auto";
  }
  return "auto";
}

int readInt(const Value* value, int fallback) {
  if (value && value->integer() && *value->integer() >= std::numeric_limits<int>::min() &&
      *value->integer() <= std::numeric_limits<int>::max()) return static_cast<int>(*value->integer());
  return fallback;
}

AppSettings readSettings(const Value& value) {
  AppSettings settings;
  const auto text = [&](std::string_view key, const std::string& fallback) {
    const auto* entry = value.find(key);
    return entry && entry->string() ? *entry->string() : fallback;
  };
  const auto flag = [&](std::string_view key, bool fallback) {
    const auto* entry = value.find(key);
    return entry && entry->boolean() ? *entry->boolean() : fallback;
  };
  settings.mode = tryParseMode(text("mode", "")).value_or(settings.mode);
  settings.layout = tryParseLayout(text("layout", "")).value_or(settings.layout);
  settings.len = readInt(value.find("len"), settings.len);
  settings.targetAcc = readInt(value.find("target"), settings.targetAcc);
  settings.highlightFocus = flag("hl", settings.highlightFocus);
  if (text("kbmode", "show") == "hide") settings.kbMode = KeyboardDisplayMode::Hide;
  const auto heat = text("heat", "off");
  if (heat == "lat") settings.heatMode = HeatmapMode::Latency;
  if (heat == "err") settings.heatMode = HeatmapMode::ErrorRate;
  if (const auto* manual = value.find("manual")) {
    settings.manualLetter = readStringArray(manual->find("letter"));
    settings.manualBigram = readStringArray(manual->find("bigram"));
  }
  const auto range = text("statsRange", text("range", "all"));
  if (range == "7d") settings.statsRange = StatsRange::Last7Days;
  else if (range == "10") settings.statsRange = StatsRange::Last10Sessions;
  else if (range == "30") settings.statsRange = StatsRange::Last30Sessions;
  else settings.statsRange = tryParseStatsRange(range).value_or(StatsRange::All);
  settings.statsMode = text("smode", settings.statsMode);
  settings.statsTab = text("statsTab", text("tab", settings.statsTab));
  if (settings.statsTab == "letters" || settings.statsTab == "bigrams") settings.statsTab = "weakness";
  settings.track = text("track", settings.track);
  settings.schemeId = text("schemeId", settings.schemeId);
  settings.activeBankId = text("activeBankId", settings.activeBankId);
  settings.freqMode = text("freqMode", settings.freqMode);
  settings.rubyLayout = text("rubyLayout", settings.rubyLayout);
  settings.hintMode = text("hintMode", settings.hintMode);

  settings.minBigramN = readInt(value.find("minBigramN"), settings.minBigramN);
  settings.basis = text("basis", settings.basis);
  settings.lookahead = flag("look", settings.lookahead);
  settings.wrongCharHint = flag("wrongCharHint", settings.wrongCharHint);
  if(const auto level=text("focusStrength","");isFocusStrength(level)) settings.focusStrength=level;
  settings.paceOn = flag("paceOn", settings.paceOn);
  settings.paceCaret = flag("paceCaret", settings.paceCaret);
  if (const auto* pace = value.find("paceLock"); pace && pace->integer()) {
    settings.paceLock = readInt(pace, 0);
  }
  const auto theme = text("theme", "auto");
  if (theme == "light") settings.theme = ThemeMode::Light;
  if (theme == "dark") settings.theme = ThemeMode::Dark;
  if (const auto* ts = value.find("backupTs"); ts && ts->integer()) settings.backupTsMs = *ts->integer();
  if(!v3::parseTrack(settings.track)) settings.track="en";
  if(!v3::isValidTrackScheme(settings.track,settings.schemeId))
    settings.schemeId=v3::toString(v3::defaultSchemeForTrack(*v3::parseTrack(settings.track)));
  readTrackSettings(settings,value);
  settings.codeLenMigrated = flag("codeLenMigrated", false);
  settings.migrateCodeLength();
  if(!settings.allowsMode(settings.mode)) settings.mode=Mode::Letter;
  return settings;
}

std::optional<double> optionalColumn(const SqliteStmt& stmt, int column) {
  return stmt.isNull(column) ? std::nullopt : std::optional<double>(stmt.columnDouble(column));
}

void bindOptional(SqliteStmt& stmt, int index, std::optional<double> value) {
  if (value) stmt.bind(index, *value);
  else stmt.bindNull(index);
}

template<class T>
std::string encodeItems(const std::vector<T>& items) {
  Value::Array out;
  for (const auto& item : items) out.push_back(json::parse(item.json, {}, true));
  return json::stringify(out);
}

template<class T>
void decodeItems(const std::string& text, std::vector<T>& items) {
  auto value = json::parse(text);
  if (!value.array()) throw std::runtime_error("Invalid item array");
  for (const auto& item : *value.array()) items.push_back({json::stringify(item)});
}

void bindSession(SqliteStmt& stmt, const SessionRecord& session) {
  stmt.bind(1, session.id);
  stmt.bind(2, storedMode(session));
  stmt.bind(3, session.startedAtMs);
  stmt.bind(4, session.text);
  stmt.bind(5, session.parts);
  stmt.bind(6, json::stringify(stringArray(session.focus)));
  stmt.bind(7, session.cold);
  stmt.bind(8, session.manual);
  stmt.bind(9, session.drill);
  bindOptional(stmt, 10, session.pace);
  bindOptional(stmt, 11, session.paceKeep);
  stmt.bind(12, session.pos);
  stmt.bind(13, layoutToString(session.layout));
  stmt.bind(14, session.track);
  stmt.bind(15, session.schemeId);
  stmt.bind(16, session.schemeVersion);
  if (session.bankId) stmt.bind(17, *session.bankId); else stmt.bindNull(17);
  if (session.bankHash) stmt.bind(18, *session.bankHash); else stmt.bindNull(18);
  stmt.bind(19, session.source);
  stmt.bind(20, session.displayText);
  stmt.bind(21, encodeItems(session.units));
  stmt.bind(22, session.utcOffsetMin);
  stmt.bind(23, session.seed);
  stmt.bind(24, session.policyVersion);
  stmt.bind(25, session.probeVersion);
  stmt.bind(26, encodeItems(session.probePlan));
  stmt.bind(27, storedLegacy(session));
}

class SessionWriter {
 public:
  SessionWriter(const SqliteDb& db, bool replaceEntries)
      : db_(db), replaceEntries_(replaceEntries),
        session_(db, std::string(
            "INSERT INTO sessions(id, mode, started_at_ms, text, parts, focus, cold, manual, drill, "
            "pace, pace_keep, pos, layout, "
            "track, scheme_id, scheme_version, bank_id, bank_hash, source, "
            "display_text, units, utc_offset_min, seed, policy_version, probe_version, "
            "probe_plan, legacy_json) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ") +
            (replaceEntries ?
             "ON CONFLICT(id) DO UPDATE SET mode=excluded.mode, started_at_ms=excluded.started_at_ms, "
             "text=excluded.text, parts=excluded.parts, focus=excluded.focus, cold=excluded.cold, "
             "manual=excluded.manual, drill=excluded.drill, pace=excluded.pace, "
             "pace_keep=excluded.pace_keep, pos=excluded.pos, layout=excluded.layout, "
             "track=excluded.track, scheme_id=excluded.scheme_id, "
             "scheme_version=excluded.scheme_version, bank_id=excluded.bank_id, "
             "bank_hash=excluded.bank_hash, source=excluded.source, "
             "display_text=excluded.display_text, units=excluded.units, "
             "utc_offset_min=excluded.utc_offset_min, seed=excluded.seed, "
             "policy_version=excluded.policy_version, probe_version=excluded.probe_version, "
             "probe_plan=excluded.probe_plan, legacy_json=excluded.legacy_json" : "ON CONFLICT(id) DO NOTHING")),
        removeEvents_(db, "DELETE FROM keystrokes WHERE session_id = ?"),
        event_(db, "INSERT INTO keystrokes(session_id, seq, pos, target, typed, ok, first_try, "
                   "is_backspace, dt_ms, lat_ms, ts_ms, shift_side, up_ms, null_dt) "
                   "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)") {}

  bool write(const SessionRecord& record) {
    bindSession(session_, record);
    session_.step();
    const bool changed = db_.changes() != 0;
    session_.reset();
    if (!changed) return false;

    if (replaceEntries_) {
      removeEvents_.bind(1, record.id);
      removeEvents_.step();
      removeEvents_.reset();
    }
    std::int64_t sequence = 0;
    for (const auto& event : record.events) {
      event_.bind(1, record.id);
      event_.bind(2, sequence++);
      event_.bind(3, event.pos);
      if (!isUnicodeScalar(event.target)) throw std::runtime_error("Invalid target scalar");
      event_.bind(4, static_cast<int>(event.target));
      if (!isUnicodeScalar(event.typed)) throw std::runtime_error("Invalid keystroke scalar");
      event_.bind(5, static_cast<int>(event.typed));
      event_.bind(6, event.ok);
      event_.bind(7, event.firstTry);
      event_.bind(8, event.isBackspace);
      event_.bind(9, event.dtMs);
      bindOptional(event_, 10, event.latMs);
      event_.bind(11, event.tsMs);
      if (event.shift) event_.bind(12, static_cast<int>(*event.shift)); else event_.bindNull(12);
      if (event.upMs && *event.upMs < event.tsMs) throw std::runtime_error("Invalid release time");
      bindOptional(event_, 13, event.upMs);
      event_.bind(14, event.nullDt);
      event_.step();
      event_.reset();
    }
    return true;
  }

 private:
  const SqliteDb& db_;
  bool replaceEntries_;
  SqliteStmt session_;
  SqliteStmt removeEvents_;
  SqliteStmt event_;
};

std::vector<SessionRecord> readRows(SqliteStmt& stmt) {
  std::vector<SessionRecord> sessions;
  while (stmt.step()) {
    if (auto id = stmt.columnText(0); sessions.empty() || sessions.back().id != id) {
      auto& record = sessions.emplace_back();
      record.id = std::move(id);
      const auto mode = tryParseMode(stmt.columnText(1));
      const auto layout = tryParseLayout(stmt.columnText(22));
      if (!mode || !layout) throw std::runtime_error("Unknown session mode or layout");
      record.mode = *mode;
      record.layout = *layout;
      record.startedAtMs = stmt.columnInt64(2);
      record.text = stmt.columnText(3);
      record.parts = stmt.columnText(4);
      try {
        const auto focus = json::parse(stmt.columnText(5));
        record.focus = readStringArray(&focus);
      } catch (const std::runtime_error&) {
        // Keep the session and its keystrokes with an empty focus list.
      }
      record.cold = stmt.columnInt(6) != 0;
      record.manual = stmt.columnInt(7) != 0;
      record.drill = stmt.columnInt(8) != 0;
      record.pace = optionalColumn(stmt, 9);
      record.paceKeep = optionalColumn(stmt, 10);
      record.pos = stmt.columnInt(11);
      record.track = stmt.columnText(23);
      record.schemeId = stmt.columnText(24);
      record.schemeVersion = stmt.columnInt(25);
      if (!stmt.isNull(26)) record.bankId = stmt.columnText(26);
      if (!stmt.isNull(27)) record.bankHash = stmt.columnText(27);
      record.source = stmt.columnText(28);
      record.displayText = stmt.columnText(29);
      decodeItems(stmt.columnText(30), record.units);
      record.utcOffsetMin = stmt.columnInt(31);
      record.seed = stmt.columnInt64(32);
      record.policyVersion = stmt.columnInt(33);
      record.probeVersion = stmt.columnInt(34);
      decodeItems(stmt.columnText(35), record.probePlan);
      record.legacyJson = stmt.columnText(36);
      restoreMode(record);
    }
    if (!stmt.isNull(12)) {
      const auto target = stmt.columnInt64(14);
      const auto typed = stmt.columnInt64(15);
      if (target < 0 || target > 0x10ffff || !isUnicodeScalar(static_cast<char32_t>(target)) ||
          typed < 0 || typed > 0x10ffff || !isUnicodeScalar(static_cast<char32_t>(typed))) {
        throw std::runtime_error("Invalid stored keystroke scalar");
      }
      sessions.back().events.push_back({stmt.columnInt(13), static_cast<char32_t>(target),
          static_cast<char32_t>(typed), stmt.columnInt(16) != 0, stmt.columnInt(17) != 0,
          stmt.columnInt(18) != 0, stmt.columnDouble(19), optionalColumn(stmt, 20), stmt.columnDouble(21)});
      auto& event = sessions.back().events.back();
      if (!stmt.isNull(37)) event.shift = static_cast<ShiftSide>(stmt.columnInt(37));
      event.upMs = optionalColumn(stmt, 38);
      event.nullDt = stmt.columnInt(39) != 0;
    }
  }
  return sessions;
}

constexpr auto kSelect = R"sql(
    SELECT s.id, s.mode, s.started_at_ms, s.text, s.parts, s.focus, s.cold, s.manual,
           s.drill, s.pace, s.pace_keep, s.pos,
           k.seq, k.pos, k.target, k.typed, k.ok, k.first_try, k.is_backspace, k.dt_ms, k.lat_ms, k.ts_ms, s.layout,
           s.track, s.scheme_id, s.scheme_version, s.bank_id, s.bank_hash, s.source, s.display_text,
           s.units, s.utc_offset_min, s.seed, s.policy_version, s.probe_version, s.probe_plan, s.legacy_json,
           k.shift_side, k.up_ms, k.null_dt
    FROM sessions s LEFT JOIN keystrokes k ON k.session_id = s.id
  )sql";
const auto kLoad = std::string(kSelect) + " ORDER BY s.started_at_ms ASC, s.id ASC, k.seq ASC";
const auto kLookup = std::string(kSelect) + " WHERE s.id = ? ORDER BY k.seq ASC";

constexpr auto kSaveSettings = "INSERT INTO settings(key, value) VALUES('app', ?) "
                               "ON CONFLICT(key) DO UPDATE SET value = excluded.value";

std::int64_t scalar(const SqliteDb& db, std::string_view sql) {
  SqliteStmt stmt(db, sql);
  if (!stmt.step()) throw std::runtime_error("Missing SQLite scalar");
  return stmt.columnInt64(0);
}

struct Column {
  const char* name;
  const char* type;
  int primaryKey = 0;
  bool required = true;
};

void validateColumns(const SqliteDb& db, const std::string& table, std::initializer_list<Column> expected) {
  SqliteStmt info(db, "PRAGMA table_info(" + table + ")");
  std::unordered_set<std::string> found;
  while (info.step()) {
    const auto name = info.columnText(1);
    const auto it = std::find_if(expected.begin(), expected.end(), [&](const Column& c) { return name == c.name; });
    if (it == expected.end()) {
      if (info.columnInt(5) || (info.columnInt(3) && info.isNull(4))) {
        throw std::runtime_error("Unsupported required column " + table + "." + name);
      }
      continue;
    }
    if (info.columnText(2) != it->type || info.columnInt(5) != it->primaryKey ||
        (info.columnInt(3) != 0) != it->required) {
      throw std::runtime_error("Incompatible column " + table + "." + name);
    }
    found.insert(name);
  }
  for (const auto& c : expected) {
    if (!found.contains(c.name)) throw std::runtime_error("Missing column " + table + "." + c.name);
  }
}

void validateSchema(const SqliteDb& db, int version = 3) {
  validateColumns(db, "sessions", {
      {"id", "TEXT", 1}, {"mode", "TEXT"}, {"started_at_ms", "INTEGER"}, {"text", "TEXT"},
      {"parts", "TEXT"}, {"focus", "TEXT"}, {"cold", "INTEGER"}, {"manual", "INTEGER"},
      {"drill", "INTEGER"}, {"pace", "REAL", 0, false}, {"pace_keep", "REAL", 0, false},
      {"pos", "INTEGER"}});
  if (version >= 2 && !scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') "
                                  "WHERE name='layout' AND type='TEXT' AND [notnull]=1"))
    throw std::runtime_error("Invalid sessions.layout");
  validateColumns(db, "keystrokes", {
      {"session_id", "TEXT", 1}, {"seq", "INTEGER", 2}, {"pos", "INTEGER"}, {"target", "INTEGER"},
      {"typed", "INTEGER"}, {"ok", "INTEGER"}, {"first_try", "INTEGER"}, {"is_backspace", "INTEGER"},
      {"dt_ms", "REAL"}, {"lat_ms", "REAL", 0, false}, {"ts_ms", "REAL"}});
  validateColumns(db, "settings", {{"key", "TEXT", 1}, {"value", "TEXT"}});
  SqliteStmt fk(db, "PRAGMA foreign_key_list(keystrokes)");
  if (!fk.step() || fk.columnText(2) != "sessions" || fk.columnText(3) != "session_id" ||
      fk.columnText(4) != "id" || fk.columnText(6) != "CASCADE" || fk.step()) {
    throw std::runtime_error("Incompatible keystrokes foreign key");
  }
  if (version < 3) {
    if (scalar(db, "SELECT count(*) FROM sqlite_master WHERE name IN "
                   "('word_banks','derived_cache','sessions_by_scope_time','sessions_by_bank')") ||
        scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name IN "
                   "('track','scheme_id','scheme_version','bank_id','bank_hash','source','display_text',"
                   "'units','utc_offset_min','seed','policy_version','probe_version','probe_plan','legacy_json')") ||
        scalar(db, "SELECT count(*) FROM pragma_table_info('keystrokes') WHERE name IN "
                   "('shift_side','up_ms','null_dt')") ||
        (version == 1 && scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name='layout'")))
      throw std::runtime_error("Inconsistent pre-migration schema");
    SqliteStmt insert(db, "INSERT INTO keystrokes DEFAULT VALUES");
    SqliteStmt update(db, "UPDATE sessions SET text=text");
    return;
  }
  validateColumns(db, "word_banks", {{"id","TEXT",1},{"hash","TEXT",2},{"payload","TEXT"}});
  validateColumns(db, "derived_cache", {{"scope_key","TEXT",1},{"algo_version","INTEGER",2},{"payload","TEXT"}});
  // Prepare the same SQL used at runtime, including both ON CONFLICT paths.
  SqliteStmt load(db, kLoad);
  SqliteStmt lookup(db, kLookup);
  SqliteStmt settings(db, kSaveSettings);
  SqliteStmt remove(db, "DELETE FROM sessions WHERE id = ?");
  SessionWriter replace(db, true);
  SessionWriter append(db, false);
}

void copyDatabase(const SqliteDb& source, const SqliteDb& target) {
  auto* backup = sqlite3_backup_init(target.handle(), "main", source.handle(), "main");
  if (!backup) throw std::runtime_error("Cannot start SQLite backup: " + std::string(sqlite3_errmsg(target.handle())));
  const int step = sqlite3_backup_step(backup, -1);
  const int finish = sqlite3_backup_finish(backup);
  target.check(finish, "Finish SQLite backup");
  if (step != SQLITE_DONE) throw std::runtime_error("Incomplete SQLite backup: " + std::string(sqlite3_errstr(step)));
}

void snapshot(const SqliteDb& source, int version) {
  const auto* filename = sqlite3_db_filename(source.handle(), "main");
  if (!filename || !*filename) return;
  auto path = std::string(filename) + ".v" + std::to_string(version) + "-backup";
  const auto base = path;
  for (int i = 1; std::filesystem::exists(std::u8string(path.begin(), path.end())); ++i)
    path = base + "." + std::to_string(i);
  SqliteDb target(path);
  copyDatabase(source, target);
  target.exec("PRAGMA journal_mode=DELETE");
  if (scalar(target, "PRAGMA user_version") != version)
    throw std::runtime_error("Incomplete SQLite backup");
  for (auto table : {"sessions", "keystrokes", "settings"}) {
    auto sql = std::string("SELECT count(*) FROM ") + table;
    if (scalar(target,sql) != scalar(source,sql)) throw std::runtime_error("SQLite snapshot count mismatch");
  }
}

int schemaVersion(const SqliteDb& db) {
  const auto current = scalar(db, "PRAGMA user_version");
  if (current < 0 || current > 3) {
    throw std::runtime_error("Unsupported SQLite schema version: " + std::to_string(current));
  }
  return static_cast<int>(current);
}

bool replaceBank(const WordBankRecord& old, const WordBankRecord& next, bool local) {
  if (old.lang != next.lang || old.kind != next.kind || old.normalizerVersion != next.normalizerVersion ||
      old.tokenizerVersion != next.tokenizerVersion || old.entries != next.entries)
    throw std::runtime_error("Immutable bank conflict");
  return local || next.revision > old.revision;
}

void writeBank(SqliteDb& db, const WordBankRecord& bank, bool local) {
  const auto data = BackupCodec::encodeWordBank(bank);
  SqliteStmt lookup(db, "SELECT payload FROM word_banks WHERE id=? AND hash=?");
  lookup.bind(1, bank.id);
  lookup.bind(2, bank.hash);
  if (lookup.step() && !replaceBank(BackupCodec::decodeWordBank(lookup.columnText(0)),
                                    BackupCodec::decodeWordBank(data), local)) return;
  SqliteStmt stmt(db, "INSERT INTO word_banks VALUES(?,?,?) "
                      "ON CONFLICT(id,hash) DO UPDATE SET payload=excluded.payload");
  stmt.bind(1, bank.id);
  stmt.bind(2, bank.hash);
  stmt.bind(3, data);
  stmt.step();
}

void writeBank(std::vector<WordBankRecord>& banks, const WordBankRecord& bank, bool local) {
  auto next = BackupCodec::decodeWordBank(BackupCodec::encodeWordBank(bank));
  auto it = std::find_if(banks.begin(), banks.end(), [&](const auto& b) {
    return b.id == bank.id && b.hash == bank.hash;
  });
  if (it == banks.end()) banks.push_back(std::move(next));
  else if (replaceBank(*it, next, local)) *it = std::move(next);
}

Value mergeClock(const Value& old, const Value& next) {
  if (old.isNumber() && next.isNumber()) return old.number() >= next.number() ? old : next;
  if (old.object() || next.object()) {
    Value::Object fields;
    if (old.object()) fields = *old.object();
    else if (old.isNumber()) fields["maxTs"] = old;
    if (next.object()) {
      for (const auto& [key, value] : *next.object()) fields[key] = mergeClock(fields[key], value);
    } else if (next.isNumber()) fields["maxTs"] = mergeClock(fields["maxTs"], next);
    return fields;
  }
  return old.isNumber() ? old : next;
}

void upgradeSchema(const SqliteDb& db, int current) {
  const auto existing = scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='table' "
                                   "AND name IN ('sessions','keystrokes')");
  if (current == 1 && existing != 2) throw std::runtime_error("Incomplete SQLite v1 schema");
  db.exec(R"sql(
    CREATE TABLE IF NOT EXISTS sessions (
      id TEXT PRIMARY KEY NOT NULL,
      mode TEXT NOT NULL,
      started_at_ms INTEGER NOT NULL,
      text TEXT NOT NULL,
      parts TEXT NOT NULL,
      focus TEXT NOT NULL,
      cold INTEGER NOT NULL,
      manual INTEGER NOT NULL,
      drill INTEGER NOT NULL,
      pace REAL,
      pace_keep REAL,
      pos INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS sessions_by_started_at ON sessions(started_at_ms);
    CREATE TABLE IF NOT EXISTS keystrokes (
      session_id TEXT NOT NULL REFERENCES sessions(id) ON DELETE CASCADE,
      seq INTEGER NOT NULL,
      pos INTEGER NOT NULL,
      target INTEGER NOT NULL,
      typed INTEGER NOT NULL,
      ok INTEGER NOT NULL,
      first_try INTEGER NOT NULL,
      is_backspace INTEGER NOT NULL,
      dt_ms REAL NOT NULL,
      lat_ms REAL,
      ts_ms REAL NOT NULL,
      PRIMARY KEY(session_id, seq)
    ) WITHOUT ROWID;
    CREATE TABLE IF NOT EXISTS settings (
      key TEXT PRIMARY KEY NOT NULL,
      value TEXT NOT NULL
    ) WITHOUT ROWID;
  )sql");
  const auto counts = [&] {
    return std::tuple{scalar(db, "SELECT count(*) FROM sessions"),
                      scalar(db, "SELECT count(*) FROM keystrokes"),
                      scalar(db, "SELECT count(*) FROM settings")};
  };
  const auto before = counts();
  if (current == 1 || !scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name='layout'")) {
    db.exec("ALTER TABLE sessions ADD COLUMN layout TEXT NOT NULL DEFAULT 'qwerty'");
  }
  db.exec(R"sql(
    ALTER TABLE sessions ADD COLUMN track TEXT NOT NULL DEFAULT 'en';
    ALTER TABLE sessions ADD COLUMN scheme_id TEXT NOT NULL DEFAULT 'none';
    ALTER TABLE sessions ADD COLUMN scheme_version INTEGER NOT NULL DEFAULT 1;
    ALTER TABLE sessions ADD COLUMN bank_id TEXT;
    ALTER TABLE sessions ADD COLUMN bank_hash TEXT;
    ALTER TABLE sessions ADD COLUMN source TEXT NOT NULL DEFAULT 'legacy';
    ALTER TABLE sessions ADD COLUMN display_text TEXT NOT NULL DEFAULT '';
    ALTER TABLE sessions ADD COLUMN units TEXT NOT NULL DEFAULT '[]';
    ALTER TABLE sessions ADD COLUMN utc_offset_min INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE sessions ADD COLUMN seed INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE sessions ADD COLUMN policy_version INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE sessions ADD COLUMN probe_version INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE sessions ADD COLUMN probe_plan TEXT NOT NULL DEFAULT '[]';
    ALTER TABLE sessions ADD COLUMN legacy_json TEXT;
    ALTER TABLE keystrokes ADD COLUMN shift_side INTEGER CHECK(shift_side BETWEEN 0 AND 2);
    ALTER TABLE keystrokes ADD COLUMN up_ms REAL CHECK(up_ms >= ts_ms);
    ALTER TABLE keystrokes ADD COLUMN null_dt INTEGER NOT NULL DEFAULT 0;
    CREATE TABLE word_banks(id TEXT NOT NULL, hash TEXT NOT NULL, payload TEXT NOT NULL,
                            PRIMARY KEY(id,hash)) WITHOUT ROWID;
    CREATE TABLE derived_cache(scope_key TEXT NOT NULL, algo_version INTEGER NOT NULL, payload TEXT NOT NULL,
                               PRIMARY KEY(scope_key,algo_version)) WITHOUT ROWID;
    CREATE INDEX sessions_by_scope_time ON sessions(track,scheme_id,scheme_version,layout,started_at_ms);
    CREATE INDEX sessions_by_bank ON sessions(bank_id,bank_hash);
    UPDATE sessions SET display_text=text, source=CASE WHEN mode='custom' THEN 'temporary' ELSE 'legacy' END,
      parts=CASE WHEN parts='' THEN replace(printf('%*s',length(text),''),' ',
                 CASE WHEN mode='custom' THEN 'c' ELSE 'p' END) ELSE parts END;
  )sql");
  validateSchema(db);
  if (scalar(db, "SELECT count(*) FROM sessions WHERE display_text<>text OR track<>'en' OR scheme_id<>'none' "
                 "OR bank_hash IS NOT NULL OR source<>CASE WHEN mode='custom' THEN 'temporary' ELSE 'legacy' END"))
    throw std::runtime_error("Incomplete session backfill");
  if (existing == 1) throw std::runtime_error("Incomplete SQLite v0 sessions/keystrokes schema");
  SqliteStmt orphan(db, "PRAGMA foreign_key_check");
  if (orphan.step()) throw std::runtime_error("Orphaned SQLite keystrokes");
  if (counts() != before) throw std::runtime_error("SQLite migration changed record counts");
  if (scalar(db, "SELECT EXISTS(SELECT 1 FROM keystrokes WHERE "
                 "typeof(target) <> 'integer' OR target NOT BETWEEN 0 AND 0x10FFFF OR target BETWEEN 0xD800 AND 0xDFFF OR "
                 "typeof(typed) <> 'integer' OR typed NOT BETWEEN 0 AND 0x10FFFF OR typed BETWEEN 0xD800 AND 0xDFFF)"))
    throw std::runtime_error("Invalid Unicode scalar in migrated keystrokes");
  db.exec("PRAGMA user_version = 3");
}

} // namespace

void backupSqliteFile(const std::string& sourcePath, const std::string& stagingPath) {
  if (stagingPath.empty() || std::filesystem::exists(std::u8string(stagingPath.begin(), stagingPath.end()))) {
    throw std::runtime_error("SQLite staging path must be new");
  }
  const SqliteDb source(sourcePath, SqliteDb::Access::ReadOnly);
  const SqliteDb target(stagingPath);
  copyDatabase(source, target);
  // Only the main file will be published. Keep all changes in that file.
  const int version = schemaVersion(target);
  {
    SqliteStmt journal(target, "PRAGMA journal_mode = DELETE");
    if (!journal.step() || journal.columnText(0) != "delete") {
      throw std::runtime_error("Cannot create a standalone SQLite snapshot");
    }
  }
  SqliteStmt integrity(target, "PRAGMA integrity_check");
  if (!integrity.step() || integrity.columnText(0) != "ok" || integrity.step() ||
      scalar(target, "SELECT count(*) FROM sqlite_master WHERE type='table' "
                     "AND name IN ('sessions','keystrokes')") != 2) {
    throw std::runtime_error("Invalid WeakKey database snapshot");
  }
  // Exercise the real upgrade before publication, then roll it back so that
  // first open can still retain the original v1 backup next to the new file.
  if (version < 3) {
    target.exec("BEGIN IMMEDIATE");
    upgradeSchema(target, version);
    target.exec("ROLLBACK");
  } else {
    validateSchema(target);
    SqliteStmt orphan(target, "PRAGMA foreign_key_check");
    if (orphan.step()) throw std::runtime_error("Invalid snapshot foreign keys");
  }
}

json::Value settingsToJson(const AppSettings& settings) {
  auto tracks=trackSettingsJson(settings);
  return Value::Object{
      {"trackPrefs",*tracks.find("trackPrefs")},{"manualFocusByScope",*tracks.find("manualFocusByScope")},
      {"mode", modeToString(settings.mode)}, {"len", settings.len}, {"target", settings.targetAcc},
      {"hl", settings.highlightFocus}, {"kbmode", settings.kbMode == KeyboardDisplayMode::Hide ? "hide" : "show"},
      {"heat", heatName(settings.heatMode)},
      {"manual", Value::Object{{"letter", stringArray(settings.manualLetter)},
                               {"bigram", stringArray(settings.manualBigram)}}},
      {"statsRange", statsRangeToString(settings.statsRange)}, {"layout", layoutToString(settings.layout)},
      {"track", settings.track},
      {"schemeId", settings.schemeId},
      {"activeBankId", settings.activeBankId},{"activeBankHash",settings.activeBankHash},
      {"freqMode", settings.freqMode},
      {"rubyLayout", settings.rubyLayout},
      {"hintMode", settings.hintMode},
      {"smode", settings.statsMode}, {"tab", settings.statsTab},
      {"minBigramN", settings.minBigramN}, {"basis", settings.basis}, {"look", settings.lookahead},
      {"wrongCharHint", settings.wrongCharHint}, {"focusStrength", settings.focusStrength},
      {"paceOn", settings.paceOn}, {"paceCaret", settings.paceCaret},
      {"paceLock", settings.paceLock ? Value(*settings.paceLock) : Value{}},
      {"theme", themeName(settings.theme)}, {"codeLenMigrated", settings.codeLenMigrated}, {"backupTs", settings.backupTsMs}};
}

std::vector<SessionRecord> InMemorySessionRepository::loadAllSessions() {
  auto result = sessions_;
  std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
    return std::tie(a.startedAtMs, a.id) < std::tie(b.startedAtMs, b.id);
  });
  return result;
}

void InMemorySessionRepository::saveSession(const SessionRecord& session) {
  const auto it = std::find_if(sessions_.begin(), sessions_.end(), [&](const auto& s) {
    return s.id == session.id;
  });
  if (it == sessions_.end()) sessions_.push_back(session);
  else *it = session;
}

std::vector<std::string> InMemorySessionRepository::insertSessions(
    const std::vector<SessionRecord>& sessions, const DuplicateHandler& onDuplicate) {
  std::vector<std::string> added;
  auto merged = sessions_;
  std::unordered_map<std::string, std::size_t> ids;
  for (std::size_t i = 0; i < merged.size(); ++i) ids.emplace(merged[i].id, i);
  for (const auto& session : sessions) {
    const auto [it, inserted] = ids.try_emplace(session.id, merged.size());
    if (inserted) {
      merged.push_back(session);
      added.push_back(session.id);
    } else if (onDuplicate) {
      onDuplicate(merged[it->second], session);
    }
  }
  sessions_.swap(merged);
  return added;
}

bool InMemorySessionRepository::deleteSession(const std::string& sessionId) {
  return std::erase_if(sessions_, [&](const auto& session) { return session.id == sessionId; }) != 0;
}

AppSettings InMemorySessionRepository::loadSettings() {
  return settings_;
}

void InMemorySessionRepository::saveSettings(const AppSettings& settings) {
  settings_ = settings;
}

SqliteSessionRepository::SqliteSessionRepository(const std::string& dbPath)
    : dbPath_(dbPath), db_(std::make_unique<SqliteDb>(dbPath)) {
  initializeSchema();
}

SqliteSessionRepository::~SqliteSessionRepository() = default;

void SqliteSessionRepository::initializeSchema() {
  // Changing journal mode persists on disk, even if we later refuse the file.
  const int current = schemaVersion(*db_);
  if (current == 3) {
    validateSchema(*db_);
  } else {
    const auto revision = scalar(*db_, "PRAGMA data_version");
    if (current > 0) {
      validateSchema(*db_, current);
      snapshot(*db_, current);
    }
    SqliteTransaction transaction(*db_);
    if (schemaVersion(*db_) != current || revision != scalar(*db_, "PRAGMA data_version"))
      throw std::runtime_error("Database changed during schema migration");
    upgradeSchema(*db_, current);
    transaction.commit();
  }
  {
    SqliteStmt journal(*db_, "PRAGMA journal_mode = WAL");
    if (!journal.step()) throw std::runtime_error("Cannot read SQLite journal_mode");
    const auto mode = journal.columnText(0);
    if (mode != "wal" && !(dbPath_ == ":memory:" && mode == "memory")) {
      throw std::runtime_error("Cannot enable SQLite WAL, journal_mode: " + mode);
    }
  }
  // Early builds stored the mode itself, which older versions cannot read.
  db_->exec(R"(UPDATE sessions SET mode='custom', legacy_json=json_set(
      CASE WHEN json_valid(legacy_json) THEN legacy_json ELSE '{}' END, '$.weakkey', json('{"mode":"affix"}')) WHERE mode='affix')");
}

std::vector<SessionRecord> SqliteSessionRepository::loadAllSessions() {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, kLoad);
  return readRows(stmt);
}

void SqliteSessionRepository::saveSession(const SessionRecord& session) {
  const auto lock = db_->lockConnection();
  SqliteTransaction transaction(*db_);
  SessionWriter(*db_, true).write(session);
  transaction.commit();
}

std::vector<std::string> SqliteSessionRepository::insertSessions(
    const std::vector<SessionRecord>& sessions, const DuplicateHandler& onDuplicate) {
  return insertBackup(sessions, {}, onDuplicate);
}

void SqliteSessionRepository::saveWordBank(const WordBankRecord& bank) {
  const auto lock = db_->lockConnection();
  SqliteTransaction transaction(*db_);
  writeBank(*db_, bank, true);
  transaction.commit();
}

void InMemorySessionRepository::saveWordBank(const WordBankRecord& bank) {
  writeBank(extras_.wordBanks, bank, true);
}

std::vector<std::string> SqliteSessionRepository::insertBackup(
    const std::vector<SessionRecord>& sessions, const BackupExtras& extras, const DuplicateHandler& onDuplicate) {
  const auto lock = db_->lockConnection();
  SqliteTransaction transaction(*db_);
  for (const auto& bank : extras.wordBanks) writeBank(*db_, bank, false);
  const auto save = [&](const char* key, const Value& incoming) {
    if (!incoming.object()) throw std::runtime_error("Invalid backup metadata");
    Value::Object merged;
    SqliteStmt read(*db_, "SELECT value FROM settings WHERE key=?");
    read.bind(1,key);
    if (read.step()) {
      auto existing = json::parse(read.columnText(0));
      if (!existing.object()) throw std::runtime_error("Invalid stored metadata");
      merged = *existing.object();
    }
    for (const auto& [name,item] : *incoming.object())
      merged[name] = std::string_view(key) == "clockWatermarks" ? mergeClock(merged[name], item) : item;
    SqliteStmt stmt(*db_, "INSERT OR REPLACE INTO settings(key,value) VALUES(?,?)");
    stmt.bind(1,key);
    stmt.bind(2,json::stringify(merged));
    stmt.step();
  };
  if (!extras.extensionsJson.empty()) save("extensions", json::parse(extras.extensionsJson, {}, true));
  if (!extras.clockWatermarks.empty()) {
    Value::Object clocks;
    for (const auto& c : extras.clockWatermarks) clocks[c.scopeKey] = mergeClock(clocks[c.scopeKey], json::parse(c.json));
    save("clockWatermarks", std::move(clocks));
  }
  SessionWriter writer(*db_, false);
  std::vector<std::string> inserted;
  std::optional<SqliteStmt> lookup;
  for (const auto& session : sessions) {
    if (writer.write(session)) {
      inserted.push_back(session.id);
    } else if (onDuplicate) {
      if (!lookup) lookup.emplace(*db_, kLookup);
      lookup->bind(1, session.id);
      const auto existing = readRows(*lookup);
      lookup->reset();
      if (existing.size() != 1) throw std::runtime_error("Missing duplicate session");
      onDuplicate(existing.front(), session);
    }
  }
  transaction.commit();
  return inserted;
}

bool SqliteSessionRepository::deleteSession(const std::string& sessionId) {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, "DELETE FROM sessions WHERE id = ?");
  stmt.bind(1, sessionId);
  stmt.step();
  return db_->changes() != 0;
}

AppSettings SqliteSessionRepository::loadSettings() {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, "SELECT value FROM settings WHERE key = 'app'");
  if (stmt.step()) {
    try {
      return readSettings(json::parse(stmt.columnText(0)));
    } catch (const std::exception&) {
      // An unreadable settings value falls back to the application defaults.
    }
  }
  return {};
}

void SqliteSessionRepository::saveSettings(const AppSettings& settings) {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, kSaveSettings);
  stmt.bind(1, json::stringify(settingsToJson(settings)));
  stmt.step();
}

BackupExtras SqliteSessionRepository::loadBackupExtras() {
  const auto lock = db_->lockConnection();
  BackupExtras result;
  SqliteStmt banks(*db_, "SELECT payload FROM word_banks ORDER BY id,hash");
  while (banks.step()) result.wordBanks.push_back(BackupCodec::decodeWordBank(banks.columnText(0)));
  SqliteStmt meta(*db_, "SELECT key,value FROM settings WHERE key IN ('extensions','clockWatermarks')");
  while (meta.step()) {
    if (meta.columnText(0) == "extensions") result.extensionsJson = meta.columnText(1);
    else {
      auto clocks = json::parse(meta.columnText(1));
      if (!clocks.object()) throw std::runtime_error("Invalid clock metadata");
      for (const auto& [key,item] : *clocks.object()) result.clockWatermarks.push_back({key,json::stringify(item)});
    }
  }
  return result;
}

bool SqliteSessionRepository::deleteWordBank(const std::string& id, const std::string& hash) {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, "DELETE FROM word_banks WHERE id=? AND hash=?");
  stmt.bind(1,id);
  stmt.bind(2,hash);
  stmt.step();
  return db_->changes() != 0;
}

void SqliteSessionRepository::saveDerivedCache(const std::string& scope, int version, const std::string& data) {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, "INSERT OR REPLACE INTO derived_cache VALUES(?,?,?)");
  stmt.bind(1,scope);
  stmt.bind(2,version);
  stmt.bind(3,data);
  stmt.step();
}

std::optional<std::string> SqliteSessionRepository::loadDerivedCache(const std::string& scope, int version) {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, "SELECT payload FROM derived_cache WHERE scope_key=? AND algo_version=?");
  stmt.bind(1,scope);
  stmt.bind(2,version);
  if (stmt.step()) return stmt.columnText(0);
  return std::nullopt;
}

void SqliteSessionRepository::clearSessions() {
  const auto lock=db_->lockConnection();
  SqliteTransaction tx(*db_);
  db_->exec("DELETE FROM sessions; DELETE FROM derived_cache");
  tx.commit();
}
void SqliteSessionRepository::clearAllPracticeData() {
  const auto lock=db_->lockConnection();
  SqliteTransaction tx(*db_);
  db_->exec("DELETE FROM sessions; DELETE FROM derived_cache; DELETE FROM word_banks;"
            "DELETE FROM settings WHERE key IN ('extensions','clockWatermarks')");
  tx.commit();
}
void InMemorySessionRepository::clearSessions() {
  sessions_.clear();
  cache_.clear();
}
void InMemorySessionRepository::clearAllPracticeData() {
  clearSessions();
  extras_={};
}

void SqliteSessionRepository::clearDerivedCache() {
  const auto lock = db_->lockConnection();
  db_->exec("DELETE FROM derived_cache");
}

std::vector<std::string> InMemorySessionRepository::insertBackup(
    const std::vector<SessionRecord>& sessions, const BackupExtras& extras, const DuplicateHandler& onDuplicate) {
  auto merged = extras_;
  for (const auto& bank : extras.wordBanks) writeBank(merged.wordBanks, bank, false);
  if (!extras.extensionsJson.empty()) {
    auto before = json::parse(merged.extensionsJson.empty() ? "{}" : merged.extensionsJson);
    const auto next = json::parse(extras.extensionsJson, {}, true);
    if (!before.object() || !next.object()) throw std::runtime_error("Invalid backup metadata");
    auto value = *before.object();
    for (const auto& [name,item] : *next.object()) value[name] = item;
    merged.extensionsJson = json::stringify(value);
  }
  for (const auto& clock : extras.clockWatermarks) {
    auto& clocks = merged.clockWatermarks;
    auto it = std::find_if(clocks.begin(), clocks.end(), [&](const auto& c) { return c.scopeKey == clock.scopeKey; });
    if (it == clocks.end()) clocks.push_back(clock);
    else it->json = json::stringify(mergeClock(json::parse(it->json), json::parse(clock.json)));
  }
  auto ids = insertSessions(sessions, onDuplicate);
  extras_ = std::move(merged);
  return ids;
}

BackupExtras InMemorySessionRepository::loadBackupExtras() { return extras_; }

bool InMemorySessionRepository::deleteWordBank(const std::string& id, const std::string& hash) {
  return std::erase_if(extras_.wordBanks, [&](const auto& b) { return b.id == id && b.hash == hash; }) != 0;
}

void InMemorySessionRepository::saveDerivedCache(const std::string& scope, int version, const std::string& data) {
  cache_[{scope,version}] = data;
}

std::optional<std::string> InMemorySessionRepository::loadDerivedCache(const std::string& scope, int version) {
  const auto it = cache_.find({scope,version});
  if (it != cache_.end()) return it->second;
  return std::nullopt;
}

void InMemorySessionRepository::clearDerivedCache() { cache_.clear(); }

} // namespace weakkey::storage
