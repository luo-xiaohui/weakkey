#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "storage/backup_codec.hpp"
#include "storage/mini_json.hpp"
#include "storage/sqlite_raii.hpp"
#include "storage/sqlite_repository.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <random>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace weakkey::core;
using namespace weakkey::storage;

namespace {

void check(bool passed, std::string_view description,
           const std::source_location& at = std::source_location::current()) {
  if (!passed) throw std::runtime_error(std::to_string(at.line()) + ": " + std::string(description));
}

bool near(double actual, double expected, double tolerance = 1e-10) {
  return std::abs(actual - expected) <= tolerance;
}

template <typename Action>
void checkThrows(Action action, std::string_view description) {
  bool threw = false;
  try {
    action();
  } catch (const std::runtime_error&) {
    threw = true;
  }
  check(threw, description);
}

const json::Value& field(const json::Value& object, std::string_view key) {
  if (const auto* value = object.find(key)) return *value;
  throw std::runtime_error("Missing JSON field " + std::string(key));
}

std::uint64_t byteHash(std::string_view bytes) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (char byte : bytes) hash = (hash ^ static_cast<unsigned char>(byte)) * 1099511628211ULL;
  return hash;
}

struct TestDirectory {
  TestDirectory() {
    std::random_device random;
    for (int attempt = 0; attempt < 10; ++attempt) {
      path = std::filesystem::current_path() / ("weakkey-test-" + std::to_string(random()));
      if (std::filesystem::create_directory(path)) return;
    }
    throw std::runtime_error("Could not create a temporary repository directory");
  }
  ~TestDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  std::filesystem::path path;
};

void testJson() {
  const auto input = json::parse(R"json(
    {"keys":["\u4f60\u597d","\uD83D\uDE80","你好","\u0000\b\f\r\n\t\/\"\\"],
     "values":[-2.5e-3,0,5E+21,-0,9223372036854775807,null,true,false],
     "duplicate":3,"duplicate":4}
  )json");
  const auto& keys = *field(input, "keys").array();
  check(*keys[0].string() == "你好" && *keys[1].string() == "🚀" && *keys[2].string() == "你好" &&
        *keys[3].string() == std::string("\0\b\f\r\n\t/\"\\", 9), "JSON Unicode, surrogate pairs and all escapes");
  const auto& values = *field(input, "values").array();
  check(near(values[0].number(), -0.0025) && values[1].number() == 0 && values[2].number() == 5e21 &&
        std::signbit(values[3].number()) && *values[4].integer() == std::numeric_limits<std::int64_t>::max() &&
        values[5].isNull() && *values[6].boolean() && !*values[7].boolean() &&
        field(input, "duplicate").number() == 4, "JSON primitive values and duplicate key policy");
  const auto output = json::stringify(input);
  const auto pretty = json::stringify(input, 2);
  check(pretty.starts_with("{\n  ") && json::stringify(json::parse(pretty)) == output &&
        json::stringify(json::parse(output)) == output, "JSON compact and pretty serialization");
  check(json::formatNumber(1e-6) == "0.000001" && json::formatNumber(1e-7) == "1e-7" &&
        json::formatNumber(1e20) == "100000000000000000000" && json::formatNumber(1e21) == "1e+21",
        "JavaScript-compatible CSV number formatting");
  const double underflow = json::parse("-1e-400").number();
  check(underflow == 0.0 && std::signbit(underflow) && json::parse("1e-400").number() == 0.0 &&
        json::parse("5e-324").number() == std::numeric_limits<double>::denorm_min(),
        "underflow and representable subnormal JSON numbers");
  checkThrows([] { json::parse("1e400"); }, "JSON numeric overflow is rejected");
  for (const std::string_view invalid : {"[1,]", "{\"x\":}", "\"\\x\"", "\"\\uD800\"", "\"\\uDC00\"",
                                          "NaN", "01", "1.", "1e+", "false true",
                                          "\"\xC0\xAF\"", "\"\xED\xA0\x80\"", "\"\n\""}) {
    checkThrows([&] { json::parse(invalid); }, "malformed JSON is rejected");
  }
}

int scalar(const SqliteDb& db, std::string_view sql) {
  SqliteStmt read(db, sql);
  check(read.step(), "query returned one value");
  return read.columnInt(0);
}

void testTransactions() {
  static_assert(!std::is_copy_constructible_v<SqliteDb> && std::is_move_assignable_v<SqliteDb>);
  static_assert(!std::is_copy_constructible_v<SqliteStmt> && std::is_move_assignable_v<SqliteStmt>);
  static_assert(!std::is_copy_constructible_v<SqliteTransaction> &&
                std::is_move_assignable_v<SqliteTransaction>);
  SqliteDb original(":memory:");
  SqliteDb db = std::move(original);
  check(scalar(db, "PRAGMA foreign_keys") == 1, "foreign keys active on open");
  db.exec("CREATE TABLE parent(id INTEGER PRIMARY KEY); "
          "CREATE TABLE child(id INTEGER PRIMARY KEY REFERENCES parent(id))");
  {
    SqliteTransaction originalTransaction(db);
    SqliteTransaction transaction = std::move(originalTransaction);
    SqliteStmt initial(db, "INSERT INTO parent VALUES(?)");
    SqliteStmt insert = std::move(initial);
    insert.bind(1, 10);
    check(!insert.step(), "insert completed");
    transaction.commit();
  }
  check(scalar(db, "SELECT count(*) FROM parent") == 1, "commit survives scope exit");
  auto pinned = [] {
    SqliteDb temporary(":memory:");
    return SqliteStmt(temporary, "SELECT 42");
  }();
  SqliteStmt reassigned(db, "SELECT 0");
  reassigned = std::move(pinned);
  check(reassigned.step() && reassigned.columnInt(0) == 42,
        "moved statement pins the original connection past wrapper destruction");
  checkThrows([&] {
    SqliteTransaction transaction(db);
    db.exec("INSERT INTO parent VALUES(20)");
    db.exec("INSERT INTO child VALUES(20)");
    db.exec("INSERT INTO child VALUES(999)");
    transaction.commit();
  }, "foreign key violation throws");
  check(scalar(db, "SELECT count(*) FROM parent") == 1 &&
        scalar(db, "SELECT count(*) FROM child") == 0, "foreign key exception rolls back both inserts");
  {
    SqliteTransaction transaction(db);
    db.exec("INSERT INTO parent VALUES(30)");
  }
  check(scalar(db, "SELECT count(*) FROM parent") == 1, "destructor rolls back an uncommitted scope");
}

SessionRecord sample(std::string id, std::int64_t startedAt) {
  SessionRecord record;
  record.id = std::move(id);
  record.mode = Mode::Bigram;
  record.startedAtMs = startedAt;
  record.text = "the it";
  record.parts = "tttppp";
  record.focus = {"th", "it"};
  record.cold = true;
  record.manual = true;
  record.drill = true;
  record.pace = 48.5;
  record.paceKeep = 0.75;
  record.pos = 2;
  record.events = {{0, 't', 'h', false, true, false, 0, {}, 0},
                   {0, 't', '\b', false, false, true, 15.8, {}, 15.8},
                   {0, 't', 't', true, false, false, 48, {}, 63.8},
                   {1, 'h', 'h', true, true, false, 100.1, 100.1, 163.9}};
  return record;
}

AppSettings sampleSettings() {
  AppSettings settings;
  settings.mode = Mode::Test;
  settings.len = 120;
  settings.targetAcc = 98;
  settings.highlightFocus = false;
  settings.kbMode = KeyboardDisplayMode::Hide;
  settings.heatMode = HeatmapMode::ErrorRate;
  settings.manualLetter = {"e", "r"};
  settings.manualBigram = {"th", "er"};
  settings.range = "7d";
  settings.statsMode = "bigram";
  settings.statsTab = "errors";
  settings.minBigramN = 20;
  settings.basis = "all";
  settings.lookahead = false;
  settings.paceOn = false;
  settings.paceLock = 89;
  settings.theme = ThemeMode::Dark;
  settings.backupTsMs = std::numeric_limits<std::int64_t>::max();
  return settings;
}

void checkSettings(const AppSettings& actual, const AppSettings& expected) {
  check(actual.mode == expected.mode && actual.len == expected.len && actual.targetAcc == expected.targetAcc &&
        actual.highlightFocus == expected.highlightFocus && actual.kbMode == expected.kbMode &&
        actual.heatMode == expected.heatMode && actual.manualLetter == expected.manualLetter &&
        actual.manualBigram == expected.manualBigram && actual.range == expected.range &&
        actual.statsMode == expected.statsMode && actual.statsTab == expected.statsTab &&
        actual.minBigramN == expected.minBigramN && actual.basis == expected.basis &&
        actual.lookahead == expected.lookahead && actual.paceOn == expected.paceOn &&
        actual.paceLock == expected.paceLock && actual.theme == expected.theme &&
        actual.backupTsMs == expected.backupTsMs, "all settings fields roundtrip");
}

std::string recordPayload(const std::vector<SessionRecord>& records) {
  return json::stringify(field(json::parse(BackupCodec::exportBackupJson(records)), "sessions"));
}

bool sameRecord(const SessionRecord& a, const SessionRecord& b) {
  return a.id == b.id && a.mode == b.mode && a.startedAtMs == b.startedAtMs &&
      a.text == b.text && a.parts == b.parts && a.focus == b.focus &&
      a.cold == b.cold && a.manual == b.manual && a.drill == b.drill &&
      a.pace == b.pace && a.paceKeep == b.paceKeep && a.pos == b.pos &&
      std::equal(a.events.begin(), a.events.end(), b.events.begin(), b.events.end(),
                 [](const auto& left, const auto& right) {
        return left.pos == right.pos && left.target == right.target && left.typed == right.typed &&
            left.ok == right.ok && left.firstTry == right.firstTry && left.isBackspace == right.isBackspace &&
            left.dtMs == right.dtMs && left.latMs == right.latMs && left.tsMs == right.tsMs;
      });
}

void testRepository(ISessionRepository& repo) {
  check(repo.loadAllSessions().empty(), "new repository is empty");
  checkSettings(repo.loadSettings(), {});
  const auto late = sample("late", 2001);
  const auto early = sample("早,\"\n", 1001);
  auto duplicate = late;
  duplicate.pos = 1;
  duplicate.events.resize(1);
  check(repo.saveSessions({late, early, duplicate}) == 2 && repo.saveSessions({late, early}) == 0,
        "batch insert skips repeated ids");
  check(recordPayload(repo.loadAllSessions()) == recordPayload({early, late}), "ordered record roundtrip");
  repo.saveSession(duplicate);
  check(recordPayload(repo.loadAllSessions()) == recordPayload({early, duplicate}), "single save replaces keystrokes");
  repo.saveSession(sample("same timestamp", 2001));
  check(repo.deleteSession(early.id) && !repo.deleteSession(early.id), "delete returns whether a row existed");
  const auto left = repo.loadAllSessions();
  check(left.size() == 2 && left[0].id == late.id && left[1].id == "same timestamp",
        "stable chronological order for equal timestamps");
  const auto settings = sampleSettings();
  repo.saveSettings(settings);
  checkSettings(repo.loadSettings(), settings);
  repo.saveSettings({});
  checkSettings(repo.loadSettings(), {});
  repo.saveSettings(settings);
}

void testStorage() {
  InMemorySessionRepository memory;
  testRepository(memory);
  const TestDirectory temp;
  const auto directory = temp.path / u8"中文 路径";
  std::filesystem::create_directory(directory);
  const auto file = directory / u8"练习记录.sqlite3";
  const auto bytes = file.u8string();
  const std::string path(bytes.begin(), bytes.end());
  {
    SqliteSessionRepository sqlite(path);
    check(sqlite.dbPath() == path, "repository retains the requested path");
    testRepository(sqlite);
  }
  check(std::filesystem::is_regular_file(file), "SQLite uses the actual UTF-8 path");
  SqliteSessionRepository reopened(path);
  checkSettings(reopened.loadSettings(), sampleSettings());
  check(reopened.loadAllSessions().size() == 2, "sessions survive closing and reopening SQLite");
  SqliteDb inspection(path);
  {
    SqliteStmt journal(inspection, "PRAGMA journal_mode");
    check(journal.step() && journal.columnText(0) == "wal" &&
          scalar(inspection, "PRAGMA user_version") == 1, "WAL and schema version are persistent");
  }
  check(scalar(inspection, "SELECT count(*) FROM keystrokes") == 5 &&
        scalar(inspection, "SELECT count(*) FROM pragma_foreign_key_check") == 0,
        "replacement and cascading deletion remove stale keystrokes");
  check(scalar(inspection, "SELECT count(*) FROM pragma_index_list('sessions')") >= 2 &&
        scalar(inspection, "SELECT count(*) FROM pragma_index_list('keystrokes')") >= 1 &&
        scalar(inspection, "SELECT count(*) FROM pragma_index_list('settings')") >= 1, "repository tables are indexed");

  inspection.exec("CREATE TRIGGER reject_test_record BEFORE INSERT ON keystrokes "
                  "WHEN NEW.session_id='reject' BEGIN SELECT RAISE(ABORT, 'forced failure'); END");
  checkThrows([&] { reopened.saveSessions({sample("first in batch", 2), sample("reject", 3)}); },
              "repository reports a mid-batch failure");
  check(reopened.loadAllSessions().size() == 2 && scalar(inspection, "SELECT count(*) FROM keystrokes") == 5,
        "failed batch leaves sessions and keystrokes at their pre-transaction counts");
  check(reopened.saveSessions({sample("first in batch", 2)}) == 1, "failed batch can be retried");

  inspection.exec("UPDATE sessions SET focus='{' WHERE id='late'; "
                  "UPDATE settings SET value='[' WHERE key='app'");
  const auto afterCorruption = reopened.loadAllSessions();
  check(afterCorruption.size() == 3 && afterCorruption[0].focus == sample("first in batch", 2).focus &&
        afterCorruption[1].id == "late" && afterCorruption[1].focus.empty() &&
        afterCorruption[1].events.size() == 1 && afterCorruption[2].focus == afterCorruption[0].focus,
        "corrupt focus JSON leaves session, keystrokes and adjacent sessions readable");
  checkSettings(reopened.loadSettings(), {});
}

void testUnversionedSchema() {
  const TestDirectory temp;
  const auto bytes = (temp.path / "unversioned.sqlite3").u8string();
  const std::string path(bytes.begin(), bytes.end());
  {
    SqliteDb database(path);
    database.exec(R"sql(
      CREATE TABLE sessions (
        id TEXT PRIMARY KEY NOT NULL, mode TEXT NOT NULL, started_at_ms INTEGER NOT NULL,
        text TEXT NOT NULL, parts TEXT NOT NULL, focus TEXT NOT NULL, cold INTEGER NOT NULL,
        manual INTEGER NOT NULL, drill INTEGER NOT NULL, pace REAL, pos INTEGER NOT NULL
      );
      INSERT INTO sessions VALUES('existing', 'letter', 42, 'ab', 'pp', '[]', 0, 0, 0, NULL, 0);
    )sql");
  }
  std::string message;
  try {
    SqliteSessionRepository incomplete(path);
  } catch (const std::runtime_error& error) {
    message = error.what();
  }
  check(message.find("sessions") != std::string::npos && message.find("pace_keep") != std::string::npos,
        "incomplete v0 schema rejected with the missing sessions column");
  {
    SqliteDb database(path);
    check(scalar(database, "PRAGMA user_version") == 0 &&
          scalar(database, "SELECT count(*) FROM sqlite_master WHERE type='table'") == 1,
          "rejected schema remains unversioned without additional tables");
    database.exec("ALTER TABLE sessions ADD COLUMN pace_keep REAL");
  }
  SqliteSessionRepository upgraded(path);
  const auto sessions = upgraded.loadAllSessions();
  SqliteDb inspection(path);
  check(scalar(inspection, "PRAGMA user_version") == 1 && sessions.size() == 1 &&
        sessions.front().id == "existing" && sessions.front().startedAtMs == 42,
        "complete v0 schema advances to v1 and keeps existing sessions");
}

void testFutureSchema() {
  const TestDirectory temp;
  const auto bytes = (temp.path / "future.sqlite3").u8string();
  const std::string path(bytes.begin(), bytes.end());
  {
    SqliteDb future(path);
    future.exec("PRAGMA journal_mode=DELETE; CREATE TABLE marker(value INTEGER); "
                "INSERT INTO marker VALUES(42); PRAGMA user_version=2");
  }
  checkThrows([&] { SqliteSessionRepository unsupported(path); }, "future schema rejected");
  SqliteDb inspection(path);
  SqliteStmt journal(inspection, "PRAGMA journal_mode");
  check(scalar(inspection, "PRAGMA user_version") == 2 && scalar(inspection, "SELECT value FROM marker") == 42 &&
        scalar(inspection, "SELECT COUNT(*) FROM sqlite_master WHERE type='table'") == 1 &&
        journal.step() && journal.columnText(0) == "delete", "future database and journal remain untouched");
}

void testImportExportEdges() {
  const auto repaired = BackupCodec::parseBackupJson(R"json([{"id":"soft","startedAt":0,"text":"ab",
    "parts":"pp","events":[],"pos":99,"paceKeep":1.5,"pace":-2}])json");
  check(repaired.ok() && repaired.sessions.size() == 1 && repaired.sessions.front().pos == 2 &&
        repaired.sessions.front().paceKeep == 1.0 && !repaired.sessions.front().pace, "repair optional metadata");
  const std::string practiceArray = R"json([
    {"id":"practice","mode":"practice","startedAt":-1,"text":"aa","parts":"tp",
     "events":[{"p":0,"t":"a","k":"a","ok":true,"ft":true,"bs":false,"dt":null,"lat":null,"ts":0}]},
    {"id":12,"startedAt":0,"text":"","parts":"","events":[]}
  ])json";
  const auto imported = BackupCodec::parseBackupJson(practiceArray);
  check(imported.ok() && imported.totalParsed == 1 && imported.invalidSkipped == 1 &&
        imported.sessions.front().mode == Mode::Bigram &&
        imported.sessions.front().pos == 1 && !imported.sessions.front().pace &&
        imported.sessions.front().focus.empty(), "array import handles practice mode, missing fields and invalid entries");
  check(!BackupCodec::parseBackupJson("{").ok() && !BackupCodec::parseBackupJson("{\"sessions\":1}").ok() &&
        !BackupCodec::parseBackupJson("{\"sessions\":[{\"id\":\"summary\"}]}").ok(), "import rejects incompatible JSON");
  const auto unicode = BackupCodec::parseBackupJson(R"json({"sessions":[
    {"id":"unicode","startedAt":0,"text":"ab","parts":"","events":[
      {"p":0,"t":"a","k":"中","ok":0,"ft":1,"bs":0,"ts":0},
      {"p":1,"t":"b","k":"🚀","ok":0,"ft":1,"bs":0,"ts":1}
    ]},
    {"id":"","startedAt":0,"text":"ab","parts":"pp","events":[]},
    {"id":"mismatched","startedAt":0,"text":"ab","parts":"p","events":[]},
    {"id":"two keys","startedAt":0,"text":"ab","parts":"pp","events":[
      {"p":0,"t":"a","k":"中a","ok":0,"ft":1,"bs":0,"ts":0}
    ]}
  ]})json");
  check(unicode.ok() && unicode.totalParsed == 1 && unicode.invalidSkipped == 3 &&
        unicode.sessions.front().events.size() == 2 && unicode.sessions.front().events[0].typed == '?' &&
        unicode.sessions.front().events[1].typed == '?' &&
        MetricsEngine::aggregate(unicode.sessions).errorKinds.at(ErrorKind::Other) == 2,
        "single Unicode keys are mapped to Other and malformed record structures are counted");
  const auto escaped = sample("含,\"\n", -1);
  const auto csv = BackupCodec::exportKeystrokesCsv({escaped});
  check(csv.find("\"含,\"\"\n\",bigram,1969-12-31T23:59:59.999Z,target,0,0,t,h,0,1,0,ahead,1,,,,the,0,48.5")
            != std::string::npos && csv.find(",t,backspace,0,0,1,,1,15.8,,,the,15.8,48.5") != std::string::npos,
        "CSV escapes fields, uses ISO UTC and preserves null intervals");
}

void testSummaryRounding() {
  AggregateStats aggregate;
  aggregate.errRate = 0.00005;
  aggregate.meanLat = 1.25;
  aggregate.startLat = std::numeric_limits<double>::quiet_NaN();
  aggregate.bigrams["ab"].n = 5;
  ImpactModel impact;
  impact.bigrams["ab"].exLatSigned = -1.25;
  impact.errCost = std::numeric_limits<double>::infinity();
  const auto summary = json::parse(BackupCodec::exportSummaryJson({}, {}, {}, aggregate, impact));
  const auto& overall = field(summary, "overall");
  check(field(overall, "letter_error_rate").number() == 0.0001 &&
        field(overall, "in_word_latency_ms").number() == 1.3 &&
        field(overall, "word_initial_latency_ms").number() == 0.0 &&
        field(field(summary, "impact_model"), "error_cost_ms").number() == 0.0 &&
        field(field(summary, "bigrams").array()->front(), "smoothed_latency_excess_ms").number() == -1.3,
        "decimal half steps round away from zero and non-finite export numbers become zero");
}

ImportResult loadFixture(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  check(input.is_open(), "regression fixture available");
  return BackupCodec::parseBackupJson({std::istreambuf_iterator<char>(input), {}});
}

void testSyntheticRegression(const std::filesystem::path& root) {
  const auto imported = loadFixture(root / "tests/fixtures/synthetic_regression.json");
  const auto& sessions = imported.sessions;
  check(imported.ok() && sessions.size() == 6 && imported.invalidSkipped == 0, "synthetic fixture imports");
  SqliteSessionRepository database(":memory:");
  check(database.saveSessions(sessions) == 6 && database.saveSessions(sessions) == 0, "synthetic deduplication");
  const auto persisted = database.loadAllSessions();
  const auto backup = BackupCodec::exportBackupJson(persisted);
  const auto roundtrip = BackupCodec::parseBackupJson(backup);
  check(*field(json::parse(backup), "app").string() == "WeakKey Native 1.1" && roundtrip.ok() &&
        std::equal(sessions.begin(), sessions.end(), persisted.begin(), persisted.end(), sameRecord) &&
        std::equal(sessions.begin(), sessions.end(), roundtrip.sessions.begin(), roundtrip.sessions.end(), sameRecord),
        "synthetic SQLite and backup roundtrip");
  const auto aggregate = MetricsEngine::aggregate(persisted);
  const auto impact = MetricsEngine::computeImpact(persisted);
  check(aggregate.firstTryLetters == 144 && near(aggregate.errRate, 3.0 / 144) &&
        aggregate.bigrams.at("he").n == 18 && aggregate.bigrams.at("he").err == 1 &&
        aggregate.bigrams.at("th").err == 0 && aggregate.confMeta.at("h>e").ahead == 1,
        "synthetic swap and first attempts");
  check(near(impact.bigrams.at("he").err, std::sqrt(0.5)) && impact.categories.size() == 4,
        "synthetic historical weighting");
  std::unordered_map<std::string, SessionSummary> summaries;
  for (const auto& record : persisted) summaries.emplace(record.id, MetricsEngine::computeSummary(record));
  check(near(summaries.at("synthetic-1").wpm, 60) && summaries.at("synthetic-2").backspaces == 1 &&
        summaries.at("synthetic-3").hesitations == 1 && near(summaries.at("synthetic-6").wpm, 6.2),
        "synthetic practice and standard test metrics");
  check(AdaptiveEngine::computeAutoPace(Mode::Letter, {}, persisted, summaries) == 63 &&
        AdaptiveEngine::computeAutoPace(Mode::Bigram, {}, persisted, summaries) == 63,
        "synthetic per-mode pace");
  const auto csv = BackupCodec::exportKeystrokesCsv(persisted);
  check(std::count(csv.begin(), csv.end(), '\n') == 190 && csv.find(",ahead,") != std::string::npos &&
        csv.find(",backspace,") != std::string::npos, "synthetic CSV rows and key types");
  const auto summary = json::parse(BackupCodec::exportSummaryJson({}, persisted, summaries, aggregate, impact));
  check(*field(summary, "app").string() == "WeakKey Native 1.1" && field(summary, "sessions").array()->size() == 6 &&
        field(field(summary, "overall"), "letter_error_rate").number() == 0.0208 &&
        !field(summary, "bigrams").array()->empty(), "synthetic summary export");
  std::cout << "Synthetic regression: 6 sessions, 190 keystrokes passed.\n";
}

void testReferenceRegression(const std::filesystem::path& path) {
  const auto imported = loadFixture(path);
  check(imported.ok() && imported.totalParsed == 27 && imported.invalidSkipped == 0 &&
        imported.sessions.size() == 27, "27 reference sessions");
  const auto& sessions = imported.sessions;
  const auto aggregate = MetricsEngine::aggregate(sessions);
  const auto impact = MetricsEngine::computeImpact(sessions);

  std::size_t keystrokes = 0;
  int bigramSessions = 0;
  std::unordered_map<std::string, SessionSummary> summaries;
  for (const auto& record : sessions) {
    keystrokes += record.events.size();
    if (record.mode == Mode::Bigram) ++bigramSessions;
    auto summary = MetricsEngine::computeSummary(record);
    check(std::isfinite(summary.wpm) && std::isfinite(summary.rhythmIqr) && summary.acc >= 0 &&
          summary.acc <= 1.0, "valid per-session metrics");
    const auto one = MetricsEngine::aggregate({record});
    for (const auto& [key, stats] : one.bigrams) {
      check(stats.errRate() <= 1.0 && stats.err <= stats.n, "no per-session bigram rate exceeds 100%");
    }
    summaries.emplace(record.id, std::move(summary));
  }
  check(keystrokes == 7351 && bigramSessions == 6, "7,351 keystrokes and six bigram sessions");
  for (const auto& [key, stats] : aggregate.letters) {
    check(stats.errRate() <= 1.0 && stats.err <= stats.n, "no aggregate letter rate exceeds 100%");
  }
  for (const auto& [key, stats] : aggregate.bigrams) {
    check(stats.errRate() <= 1.0 && stats.err <= stats.n, "no aggregate bigram rate exceeds 100%");
  }
  for (const auto& [key, item] : impact.bigrams) {
    check(std::isfinite(item.impact) && item.impact >= 0.0 && item.err <= item.n + 1e-10,
          "finite impact and bounded weighted errors");
  }

  check(aggregate.firstTryLetters == 6063 && near(aggregate.errRate, 0.03150255649018638) &&
        near(aggregate.meanLat, 193.769861312357), "reference global error rate and latency");
  check(near(impact.meanIn, 194.15866040755964) && near(impact.medIn, 170.8) &&
        near(impact.errCost, 449.538479241789), "reference impact baselines and error cost");
  check(impact.categories.size() == 4 &&
        near(impact.categories.at(BigramCategory::SameKey).expectedLatMs, 136.8) &&
        near(impact.categories.at(BigramCategory::SameFinger).expectedLatMs, 219.0) &&
        near(impact.categories.at(BigramCategory::SameHand).expectedLatMs, 183.2) &&
        near(impact.categories.at(BigramCategory::Alternate).expectedLatMs, 148.1),
        "reference category medians");
  const auto& first = summaries.at(sessions.front().id);
  check(near(first.wpm, 56.95323715610361) && near(first.rhythmIqr, 0.5225337118523776) &&
        near(first.cv, 0.5399879011491413) && first.hesitations == 5, "reference rhythm and WPM");

  const auto letter = AdaptiveEngine::selectAutoFocus(Mode::Letter, sessions, impact);
  const auto bigram = AdaptiveEngine::selectAutoFocus(Mode::Bigram, sessions, impact);
  const auto letterPace = AdaptiveEngine::computeAutoPace(Mode::Letter, {}, sessions, summaries);
  const auto bigramPace = AdaptiveEngine::computeAutoPace(Mode::Bigram, {}, sessions, summaries);
  check(letter == std::vector<std::string>{"t", "a", "c"} &&
        bigram == std::vector<std::string>{"es", "ne", "or", "ra"} &&
        letterPace == 52 && bigramPace == 56, "reference focus selections and mode-specific pace");
  const auto letterStatus = AdaptiveEngine::computeFocusStatus(Mode::Letter, sessions, impact);
  const auto bigramStatus = AdaptiveEngine::computeFocusStatus(Mode::Bigram, sessions, impact);
  check(letterStatus.at("e").status == FocusState::Rest && letterStatus.at("e").run == 4 &&
        bigramStatus.at("io").status == FocusState::Done && bigramStatus.at("io").excluded &&
        near(bigramStatus.at("io").startImpact.value_or(0), 840.3587508714434), "reference focus status");

  SqliteSessionRepository database(":memory:");
  check(database.saveSessions(sessions) == 27 && database.saveSessions(sessions) == 0,
        "real backup imports into SQLite without duplicates");
  const auto persisted = database.loadAllSessions();
  const auto backup = BackupCodec::exportBackupJson(persisted);
  const auto roundtrip = BackupCodec::parseBackupJson(backup);
  const auto backupRoot = json::parse(backup);
  check(roundtrip.ok() && roundtrip.sessions.size() == 27 &&
        *field(backupRoot, "app").string() == "WeakKey Native 1.1" && field(backupRoot, "version").number() == 2 &&
        std::equal(sessions.begin(), sessions.end(), persisted.begin(), persisted.end(), sameRecord) &&
        std::equal(sessions.begin(), sessions.end(), roundtrip.sessions.begin(), roundtrip.sessions.end(), sameRecord),
        "lossless JSON backup and SQLite roundtrip");
  const auto csv = BackupCodec::exportKeystrokesCsv(roundtrip.sessions);
  check(std::count(csv.begin(), csv.end(), '\n') == 7351 && csv.size() == 761029 &&
        byteHash(csv) == 0x555b4047f8d2960cULL, "all 7,351 CSV rows match the reference export byte-for-byte");

  const auto jsonText = BackupCodec::exportSummaryJson({}, roundtrip.sessions, summaries, aggregate, impact);
  const auto summary = json::parse(jsonText);
  const auto& overall = field(summary, "overall");
  const auto& categories = field(field(summary, "impact_model"), "categories");
  const auto& bigrams = *field(summary, "bigrams").array();
  check(*field(summary, "app").string() == "WeakKey Native 1.1" &&
        field(summary, "sessions").array()->size() == 27 &&
        field(overall, "letter_error_rate").number() == 0.0315 &&
        field(overall, "in_word_latency_ms").number() == 193.8 &&
        field(field(categories, "alt"), "weighted_n").number() == 975.9 &&
        *field(bigrams.front(), "key").string() == "es" &&
        field(bigrams.front(), "impact_s_per_1000_words").number() == 2.84 &&
        field(field(summary, "auto_focus"), "bigram").array()->size() == 4, "summary JSON fields and values");
  check(json::stringify(json::parse(json::stringify(summary))) == json::stringify(summary),
        "summary JSON parses and roundtrips");

  std::cout << std::setprecision(16)
            << "Reference backup: sessions=" << sessions.size() << ", keystrokes=" << keystrokes
            << ", errRate=" << aggregate.errRate << ", meanLat=" << aggregate.meanLat << " ms\n"
            << "Letter autoFocus=[" << letter[0] << ", " << letter[1] << ", " << letter[2]
            << "], autoPace=" << letterPace << " WPM\n"
            << "Bigram autoFocus=[" << bigram[0] << ", " << bigram[1] << ", " << bigram[2] << ", " << bigram[3]
            << "], autoPace=" << bigramPace << " WPM\n";
}

} // namespace

int main(int argc, char** argv) {
  try {
    testJson();
    testTransactions();
    testStorage();
    testUnversionedSchema();
    testFutureSchema();
    testImportExportEdges();
    testSummaryRounding();
    const std::filesystem::path root(u8"" WEAKKEY_SOURCE_DIR);
    testSyntheticRegression(root);
    const auto reference = root / "reference/weakkey-backup.json";
    if (argc > 1) testReferenceRegression(argv[1]);
    else if (std::filesystem::exists(reference)) testReferenceRegression(reference);
    else std::cout << "Optional reference backup absent.\n";
    std::cout << "All JSON, SQLite, repository and regression checks passed.\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
