#include "storage/sqlite_repository.hpp"

#include "storage/mini_json.hpp"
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
  settings.statsTab = text("tab", settings.statsTab);
  settings.minBigramN = readInt(value.find("minBigramN"), settings.minBigramN);
  settings.basis = text("basis", settings.basis);
  settings.lookahead = flag("look", settings.lookahead);
  settings.wrongCharHint = flag("wrongCharHint", settings.wrongCharHint);
  settings.paceOn = flag("paceOn", settings.paceOn);
  settings.paceCaret = flag("paceCaret", settings.paceCaret);
  if (const auto* pace = value.find("paceLock"); pace && pace->integer()) {
    settings.paceLock = readInt(pace, 0);
  }
  const auto theme = text("theme", "auto");
  if (theme == "light") settings.theme = ThemeMode::Light;
  if (theme == "dark") settings.theme = ThemeMode::Dark;
  if (const auto* ts = value.find("backupTs"); ts && ts->integer()) settings.backupTsMs = *ts->integer();
  return settings;
}

std::optional<double> optionalColumn(const SqliteStmt& stmt, int column) {
  return stmt.isNull(column) ? std::nullopt : std::optional<double>(stmt.columnDouble(column));
}

void bindOptional(SqliteStmt& stmt, int index, std::optional<double> value) {
  if (value) stmt.bind(index, *value);
  else stmt.bindNull(index);
}

void bindSession(SqliteStmt& stmt, const SessionRecord& session) {
  stmt.bind(1, session.id);
  stmt.bind(2, modeToString(session.mode));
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
}

class SessionWriter {
 public:
  SessionWriter(const SqliteDb& db, bool replaceEntries)
      : db_(db), replaceEntries_(replaceEntries),
        session_(db, std::string(
            "INSERT INTO sessions(id, mode, started_at_ms, text, parts, focus, cold, manual, drill, "
            "pace, pace_keep, pos, layout) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ") +
            (replaceEntries ?
             "ON CONFLICT(id) DO UPDATE SET mode=excluded.mode, started_at_ms=excluded.started_at_ms, "
             "text=excluded.text, parts=excluded.parts, focus=excluded.focus, cold=excluded.cold, "
             "manual=excluded.manual, drill=excluded.drill, pace=excluded.pace, "
             "pace_keep=excluded.pace_keep, pos=excluded.pos, layout=excluded.layout" : "ON CONFLICT(id) DO NOTHING")),
        removeEvents_(db, "DELETE FROM keystrokes WHERE session_id = ?"),
        event_(db, "INSERT INTO keystrokes(session_id, seq, pos, target, typed, ok, first_try, "
                   "is_backspace, dt_ms, lat_ms, ts_ms) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)") {}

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
      event_.bind(4, static_cast<unsigned char>(event.target));
      if (!isUnicodeScalar(event.typed)) throw std::runtime_error("Invalid keystroke scalar");
      event_.bind(5, static_cast<int>(event.typed));
      event_.bind(6, event.ok);
      event_.bind(7, event.firstTry);
      event_.bind(8, event.isBackspace);
      event_.bind(9, event.dtMs);
      bindOptional(event_, 10, event.latMs);
      event_.bind(11, event.tsMs);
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
    }
    if (!stmt.isNull(12)) {
      const auto typed = stmt.columnInt64(15);
      if (typed < 0 || typed > 0x10ffff || !isUnicodeScalar(static_cast<char32_t>(typed))) {
        throw std::runtime_error("Invalid stored keystroke scalar");
      }
      sessions.back().events.push_back({stmt.columnInt(13), static_cast<char>(stmt.columnInt(14)),
          static_cast<char32_t>(typed), stmt.columnInt(16) != 0, stmt.columnInt(17) != 0,
          stmt.columnInt(18) != 0, stmt.columnDouble(19), optionalColumn(stmt, 20), stmt.columnDouble(21)});
    }
  }
  return sessions;
}

constexpr auto kSelect = R"sql(
    SELECT s.id, s.mode, s.started_at_ms, s.text, s.parts, s.focus, s.cold, s.manual,
           s.drill, s.pace, s.pace_keep, s.pos,
           k.seq, k.pos, k.target, k.typed, k.ok, k.first_try, k.is_backspace, k.dt_ms, k.lat_ms, k.ts_ms, s.layout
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

void validateSchema(const SqliteDb& db) {
  validateColumns(db, "sessions", {
      {"id", "TEXT", 1}, {"mode", "TEXT"}, {"started_at_ms", "INTEGER"}, {"text", "TEXT"},
      {"parts", "TEXT"}, {"focus", "TEXT"}, {"cold", "INTEGER"}, {"manual", "INTEGER"},
      {"drill", "INTEGER"}, {"pace", "REAL", 0, false}, {"pace_keep", "REAL", 0, false},
      {"pos", "INTEGER"}, {"layout", "TEXT"}});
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

void snapshotV1(const SqliteDb& source) {
  const auto* filename = sqlite3_db_filename(source.handle(), "main");
  if (!filename || !*filename) return;
  SqliteDb target(std::string(filename) + ".v1-backup");
  copyDatabase(source, target);
  if (scalar(target, "PRAGMA user_version") != 1) {
    throw std::runtime_error("Incomplete SQLite v1 backup");
  }
}

int schemaVersion(const SqliteDb& db) {
  const auto current = scalar(db, "PRAGMA user_version");
  if (current < 0 || current > 2) {
    throw std::runtime_error("Unsupported SQLite schema version: " + std::to_string(current));
  }
  return static_cast<int>(current);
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
    return std::pair{scalar(db, "SELECT count(*) FROM sessions"),
                     scalar(db, "SELECT count(*) FROM keystrokes")};
  };
  const auto before = counts();
  if (current == 1 || !scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name='layout'")) {
    db.exec("ALTER TABLE sessions ADD COLUMN layout TEXT NOT NULL DEFAULT 'qwerty'");
  }
  validateSchema(db);
  if (existing == 1) throw std::runtime_error("Incomplete SQLite v0 sessions/keystrokes schema");
  SqliteStmt orphan(db, "PRAGMA foreign_key_check(keystrokes)");
  if (orphan.step()) throw std::runtime_error("Orphaned SQLite keystrokes");
  if (counts() != before) throw std::runtime_error("SQLite migration changed record counts");
  db.exec("PRAGMA user_version = 2");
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
  if (version < 2) {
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
  return Value::Object{
      {"mode", modeToString(settings.mode)}, {"len", settings.len}, {"target", settings.targetAcc},
      {"hl", settings.highlightFocus}, {"kbmode", settings.kbMode == KeyboardDisplayMode::Hide ? "hide" : "show"},
      {"heat", heatName(settings.heatMode)},
      {"manual", Value::Object{{"letter", stringArray(settings.manualLetter)},
                               {"bigram", stringArray(settings.manualBigram)}}},
      {"statsRange", statsRangeToString(settings.statsRange)}, {"layout", layoutToString(settings.layout)},
      {"smode", settings.statsMode}, {"tab", settings.statsTab},
      {"minBigramN", settings.minBigramN}, {"basis", settings.basis}, {"look", settings.lookahead},
      {"wrongCharHint", settings.wrongCharHint},
      {"paceOn", settings.paceOn}, {"paceCaret", settings.paceCaret},
      {"paceLock", settings.paceLock ? Value(*settings.paceLock) : Value{}},
      {"theme", themeName(settings.theme)}, {"backupTs", settings.backupTsMs}};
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
  {
    SqliteStmt journal(*db_, "PRAGMA journal_mode = WAL");
    if (!journal.step()) throw std::runtime_error("Cannot read SQLite journal_mode");
    const auto mode = journal.columnText(0);
    if (mode != "wal" && !(dbPath_ == ":memory:" && mode == "memory")) {
      throw std::runtime_error("Cannot enable SQLite WAL, journal_mode: " + mode);
    }
  }
  if (current == 2) {
    validateSchema(*db_);
    return;
  }
  const auto revision = scalar(*db_, "PRAGMA data_version");
  if (current == 1) snapshotV1(*db_);
  SqliteTransaction transaction(*db_);
  if (schemaVersion(*db_) != current || revision != scalar(*db_, "PRAGMA data_version")) {
    throw std::runtime_error("Database changed during schema migration");
  }
  upgradeSchema(*db_, current);
  transaction.commit();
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
  const auto lock = db_->lockConnection();
  SqliteTransaction transaction(*db_);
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

} // namespace weakkey::storage
