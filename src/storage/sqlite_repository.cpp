#include "storage/sqlite_repository.hpp"

#include "storage/mini_json.hpp"
#include "storage/sqlite_raii.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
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
  settings.mode = modeFromString(text("mode", modeToString(settings.mode)));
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
  settings.range = text("range", settings.range);
  settings.statsMode = text("smode", settings.statsMode);
  settings.statsTab = text("tab", settings.statsTab);
  settings.minBigramN = readInt(value.find("minBigramN"), settings.minBigramN);
  settings.basis = text("basis", settings.basis);
  settings.lookahead = flag("look", settings.lookahead);
  settings.paceOn = flag("paceOn", settings.paceOn);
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
}

class SessionWriter {
 public:
  SessionWriter(const SqliteDb& db, bool replaceEntries)
      : db_(db), replaceEntries_(replaceEntries),
        session_(db, std::string(
            "INSERT INTO sessions(id, mode, started_at_ms, text, parts, focus, cold, manual, drill, "
            "pace, pace_keep, pos) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ") +
            (replaceEntries ?
             "ON CONFLICT(id) DO UPDATE SET mode=excluded.mode, started_at_ms=excluded.started_at_ms, "
             "text=excluded.text, parts=excluded.parts, focus=excluded.focus, cold=excluded.cold, "
             "manual=excluded.manual, drill=excluded.drill, pace=excluded.pace, "
             "pace_keep=excluded.pace_keep, pos=excluded.pos" : "ON CONFLICT(id) DO NOTHING")),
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
      event_.bind(5, static_cast<unsigned char>(event.typed));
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

} // namespace

json::Value settingsToJson(const AppSettings& settings) {
  return Value::Object{
      {"mode", modeToString(settings.mode)}, {"len", settings.len}, {"target", settings.targetAcc},
      {"hl", settings.highlightFocus}, {"kbmode", settings.kbMode == KeyboardDisplayMode::Hide ? "hide" : "show"},
      {"heat", heatName(settings.heatMode)},
      {"manual", Value::Object{{"letter", stringArray(settings.manualLetter)},
                               {"bigram", stringArray(settings.manualBigram)}}},
      {"range", settings.range}, {"smode", settings.statsMode}, {"tab", settings.statsTab},
      {"minBigramN", settings.minBigramN}, {"basis", settings.basis}, {"look", settings.lookahead},
      {"paceOn", settings.paceOn}, {"paceLock", settings.paceLock ? Value(*settings.paceLock) : Value{}},
      {"theme", themeName(settings.theme)}, {"backupTs", settings.backupTsMs}};
}

std::vector<SessionRecord> InMemorySessionRepository::loadAllSessions() {
  auto result = sessions_;
  std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
    return a.startedAtMs < b.startedAtMs;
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

int InMemorySessionRepository::saveSessions(const std::vector<SessionRecord>& sessions) {
  auto merged = sessions_;
  std::unordered_set<std::string> ids;
  for (const auto& session : merged) ids.insert(session.id);
  for (const auto& session : sessions) {
    if (ids.insert(session.id).second) merged.push_back(session);
  }
  const auto added = static_cast<int>(merged.size() - sessions_.size());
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
  const auto schemaVersion = [this] {
    SqliteStmt version(*db_, "PRAGMA user_version");
    if (!version.step()) throw std::runtime_error("Cannot read SQLite user_version");
    const int current = version.columnInt(0);
    if (current < 0 || current > 1) {
      throw std::runtime_error("Unsupported SQLite schema version: " + std::to_string(current));
    }
    return current;
  };
  const int current = schemaVersion();
  {
    SqliteStmt journal(*db_, "PRAGMA journal_mode = WAL");
    if (!journal.step()) throw std::runtime_error("Cannot read SQLite journal_mode");
    const auto mode = journal.columnText(0);
    if (mode != "wal" && !(dbPath_ == ":memory:" && mode == "memory")) {
      throw std::runtime_error("Cannot enable SQLite WAL, journal_mode: " + mode);
    }
  }
  if (current == 1) return;
  SqliteTransaction transaction(*db_);
  if (schemaVersion() == 1) return;
  {
    SqliteStmt info(*db_, "PRAGMA table_info(sessions)");
    std::unordered_set<std::string> columns;
    while (info.step()) columns.insert(info.columnText(1));
    if (!columns.empty()) {
      for (const char* required : {"id", "mode", "started_at_ms", "text", "parts", "focus",
                                   "cold", "manual", "drill", "pace", "pace_keep", "pos"}) {
        if (!columns.contains(required)) {
          throw std::runtime_error(std::string("Incompatible SQLite v0 sessions table: missing column ") + required);
        }
      }
    }
  }
  db_->exec(R"sql(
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
  db_->exec("PRAGMA user_version = 1");
  transaction.commit();
}

std::vector<SessionRecord> SqliteSessionRepository::loadAllSessions() {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, R"sql(
    SELECT s.id, s.mode, s.started_at_ms, s.text, s.parts, s.focus, s.cold, s.manual,
           s.drill, s.pace, s.pace_keep, s.pos,
           k.seq, k.pos, k.target, k.typed, k.ok, k.first_try, k.is_backspace, k.dt_ms, k.lat_ms, k.ts_ms
    FROM sessions s LEFT JOIN keystrokes k ON k.session_id = s.id
    ORDER BY s.started_at_ms, s.rowid, k.seq
  )sql");
  std::vector<SessionRecord> sessions;
  while (stmt.step()) {
    if (auto id = stmt.columnText(0); sessions.empty() || sessions.back().id != id) {
      auto& record = sessions.emplace_back();
      record.id = std::move(id);
      record.mode = modeFromString(stmt.columnText(1));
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
      sessions.back().events.push_back({stmt.columnInt(13), static_cast<char>(stmt.columnInt(14)),
          static_cast<char>(stmt.columnInt(15)), stmt.columnInt(16) != 0, stmt.columnInt(17) != 0,
          stmt.columnInt(18) != 0, stmt.columnDouble(19), optionalColumn(stmt, 20), stmt.columnDouble(21)});
    }
  }
  return sessions;
}

void SqliteSessionRepository::saveSession(const SessionRecord& session) {
  const auto lock = db_->lockConnection();
  SqliteTransaction transaction(*db_);
  SessionWriter(*db_, true).write(session);
  transaction.commit();
}

int SqliteSessionRepository::saveSessions(const std::vector<SessionRecord>& sessions) {
  const auto lock = db_->lockConnection();
  SqliteTransaction transaction(*db_);
  SessionWriter writer(*db_, false);
  int inserted = 0;
  for (const auto& session : sessions) {
    if (writer.write(session)) ++inserted;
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
    } catch (const std::runtime_error&) {
      // An unreadable settings value falls back to the application defaults.
    }
  }
  return {};
}

void SqliteSessionRepository::saveSettings(const AppSettings& settings) {
  const auto lock = db_->lockConnection();
  SqliteStmt stmt(*db_, "INSERT INTO settings(key, value) VALUES('app', ?) "
                        "ON CONFLICT(key) DO UPDATE SET value = excluded.value");
  stmt.bind(1, json::stringify(settingsToJson(settings)));
  stmt.step();
}

} // namespace weakkey::storage
