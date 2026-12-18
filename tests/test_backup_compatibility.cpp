#include "test_support.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "storage/import_service.hpp"
#include "storage/mini_json.hpp"
#include "storage/sqlite_raii.hpp"
#include "storage/sqlite_repository.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

using namespace weakkey::core;
using namespace weakkey::storage;
using namespace weakkey::test;

namespace {

using Code = BackupErrorCode;
using Layout = KeyboardLayoutId;

int scalar(const SqliteDb& db, std::string_view query) {
  SqliteStmt stmt(db, query);
  require(stmt.step(), "missing query result");
  return stmt.columnInt(0);
}

void oldSchema(const SqliteDb& db) {
  db.exec(R"(
    CREATE TABLE sessions (
      id TEXT PRIMARY KEY NOT NULL, mode TEXT NOT NULL, started_at_ms INTEGER NOT NULL,
      text TEXT NOT NULL, parts TEXT NOT NULL, focus TEXT NOT NULL, cold INTEGER NOT NULL,
      manual INTEGER NOT NULL, drill INTEGER NOT NULL, pace REAL, pace_keep REAL, pos INTEGER NOT NULL);
    CREATE TABLE keystrokes (
      session_id TEXT NOT NULL REFERENCES sessions(id) ON DELETE CASCADE,
      seq INTEGER NOT NULL, pos INTEGER NOT NULL, target INTEGER NOT NULL, typed INTEGER NOT NULL,
      ok INTEGER NOT NULL, first_try INTEGER NOT NULL, is_backspace INTEGER NOT NULL, dt_ms REAL NOT NULL,
      lat_ms REAL, ts_ms REAL NOT NULL, PRIMARY KEY(session_id, seq)) WITHOUT ROWID;
    CREATE TABLE settings(key TEXT PRIMARY KEY NOT NULL, value TEXT NOT NULL) WITHOUT ROWID;
    INSERT INTO sessions VALUES ('old','practice',12,'a','p','[]',0,0,0,NULL,NULL,1);
    INSERT INTO keystrokes VALUES ('old',0,0,97,97,1,1,0,0,NULL,0);
    INSERT INTO settings VALUES ('app','{"range":"7d"}');
  )");
}

void migration() {
  TestDirectory temp;
  const auto path = (temp.path / "history.db").string();
  SqliteDb old(path);
  old.exec("PRAGMA journal_mode=WAL");
  oldSchema(old);
  old.exec("PRAGMA user_version=1");
  {
    const auto staged = (temp.path / "snapshot.db").string();
    require(std::filesystem::file_size(path + "-wal") > 0, "v1 history is still in WAL");
    old.exec("BEGIN IMMEDIATE; DELETE FROM sessions");
    const auto readBytes = [](const std::string& file) {
      std::ifstream input(file, std::ios::binary);
      require(input.good(), "cannot inspect migration input");
      return std::string{std::istreambuf_iterator<char>(input), {}};
    };
    const auto original = readBytes(path);
    const auto wal = readBytes(path + "-wal");
    backupSqliteFile(path, staged);
    require(readBytes(path) == original && readBytes(path + "-wal") == wal &&
            scalar(old, "PRAGMA user_version") == 1, "migration must not change source or WAL");
    old.exec("ROLLBACK");
    // A platform SQLite may retain an unused -shm in the staging directory.
    // Publish only the main file and open it under a different basename.
    const auto published = (temp.path / "published.db").string();
    std::filesystem::rename(staged, published);
    {
      SqliteDb standalone(published, SqliteDb::Access::ReadOnly);
      SqliteStmt journal(standalone, "PRAGMA journal_mode");
      require(scalar(standalone, "PRAGMA user_version") == 1 &&
              journal.step() && journal.columnText(0) == "delete", "standalone v1 snapshot");
    }
    SqliteSessionRepository restored(published);
    const auto rows = restored.loadAllSessions();
    require(rows.size() == 1 && rows.front().id == "old" && rows.front().events.size() == 1 &&
            restored.loadSettings().statsRange == StatsRange::Last7Days, "snapshot includes only committed WAL data");
    require(restored.deleteSession("old") && scalar(old, "SELECT count(*) FROM sessions") == 1,
            "migrated repository is independent");
  }
  {
    SqliteSessionRepository upgraded(path);
    const auto rows = upgraded.loadAllSessions();
    require(rows.size() == 1 && rows[0].mode == Mode::Bigram && rows[0].layout == Layout::QwertyUs &&
            rows[0].events.size() == 1 && rows[0].events[0].typed == 'a' &&
            upgraded.loadSettings().statsRange == StatsRange::Last7Days, "v1 payload migration");
    require(scalar(old, "PRAGMA user_version") == 2 && upgraded.deleteSession("old"), "v2 commit");
  }
  require(std::filesystem::is_regular_file(path + ".v1-backup"), "backup missing");
  SqliteDb snapshot(path + ".v1-backup");
  require(scalar(snapshot, "PRAGMA user_version") == 1 &&
          scalar(snapshot, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name='layout'") == 0 &&
          scalar(snapshot, "SELECT count(*) FROM sessions") == 1 &&
          scalar(snapshot, "SELECT typed FROM keystrokes") == 97, "v1 snapshot was not independent");

  // Valid columns are insufficient when the writer cannot be prepared.
  {
    const auto blocked = (temp.path / "unpreparable.db").string();
    SqliteDb db(blocked);
    oldSchema(db);
    db.exec("CREATE TRIGGER broken_writer AFTER INSERT ON keystrokes "
            "BEGIN INSERT INTO missing_table VALUES (NEW.typed); END");
    bool rejected = false;
    try { SqliteSessionRepository invalid(blocked); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected && scalar(db, "PRAGMA user_version") == 0, "v0 writer prepare must precede upgrade");
  }
  for (const int version : {0, 1}) {
    const auto broken = (temp.path / ("broken" + std::to_string(version))).string();
    SqliteDb db(broken);
    oldSchema(db);
    db.exec("ALTER TABLE keystrokes RENAME COLUMN typed TO bad; PRAGMA user_version=" + std::to_string(version));
    bool rejected = false;
    try { backupSqliteFile(broken, broken + ".staging"); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "incompatible schema rejected before publication");
    rejected = false;
    try { SqliteSessionRepository invalid(broken); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected && scalar(db, "PRAGMA user_version") == version &&
            scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name='layout'") == 0 &&
            scalar(db, "SELECT bad FROM keystrokes") == 97, "malformed keystrokes migration must roll back");
  }
}

void layouts(const std::vector<SessionRecord>& records) {
  require(!tryParseMode("mystery") && !tryParseLayout("azerty") && tryParseMode("practice") == Mode::Bigram,
          "unknown mode or layout");
  for (auto layout : {Layout::QwertyUs, Layout::Colemak, Layout::ColemakDh, Layout::Dvorak}) {
    require(tryParseLayout(layoutToString(layout)) == layout, "layout identifier");
    for (auto platform : {KeyboardPlatform::MacOS, KeyboardPlatform::Windows}) {
      std::set<char> seen;
      int row = 0;
      for (const auto& caps : KeyboardLayout::ansiRows(platform, layout)) {
        int col = 0;
        for (const auto& cap : caps) {
          if (!cap.printable) continue;
          const auto pos = KeyboardLayout::position(static_cast<unsigned char>(cap.code), layout);
          require(seen.insert(cap.code).second && pos && pos->row == row && pos->column == col &&
                  (cap.code == ' ' || (pos->finger && pos->hand)), "keycap position or finger");
          ++col;
        }
        ++row;
      }
      require(seen.size() == 48, "missing keycap");
    }
    for (char32_t key = 32; key <= 126; ++key)
      require(KeyboardLayout::position(key, layout).has_value(), "printable ASCII coverage");
  }
  require(KeyboardLayout::finger('d', Layout::ColemakDh) == Finger::LeftIndex &&
          KeyboardLayout::position('d', Layout::ColemakDh)->row == 3 &&
          KeyboardLayout::position('d', Layout::Colemak)->row == 2 &&
          KeyboardLayout::hand('e', Layout::Dvorak) == Hand::Left &&
          KeyboardLayout::areAdjacent('e', 'i', Layout::Colemak), "layout-specific physical map");
  require(KeyboardLayout::bigramCategory('e', 'd') == BigramCategory::SameFinger &&
          KeyboardLayout::bigramCategory('e', 'd', Layout::Colemak) == BigramCategory::Alternate,
          "layout-specific category");
  const auto stats = MetricsEngine::aggregate(records);
  const auto& meta = stats.confMeta.at({'e', 'd'});
  require(meta.relations.at(KeyRelation::SameFinger) == 1 && meta.relations.at(KeyRelation::CrossHand) == 1 &&
          MetricsEngine::computeSummary(records[0]).kinds.at(ErrorKind::CrossHand) == 1 &&
          MetricsEngine::computeSummary(records[1]).kinds.at(ErrorKind::SameFinger) == 1 &&
          stats.confusions.at({'t', U'中'}) == 1 && stats.confusions.at({'c', U'🚀'}) == 1,
          "mixed layout attribution and Unicode confusion");
  const auto detail = MetricsEngine::buildItemDetail(records, true, "e");
  require(detail.confusions.size() == 2 && detail.confusions[0].kind != detail.confusions[1].kind,
          "detail attribution");

  SessionRecord q;
  for (int i = 0; i < 30; ++i) {
    q.text += "ed ";
    q.parts += "ppp";
    q.events.push_back({3*i + 1, 'd', 'd', true, true, false, 100, 100, 100.0*i});
  }
  auto c = q;
  c.layout = Layout::Colemak;
  for (auto& event : c.events) event.latMs = 300;
  c.text += "ed";
  c.parts += "pp";
  c.events.push_back({91, 'd', 'x', false, true, false, 100, {}, 3000});
  const auto impact = MetricsEngine::computeImpact({q, c});
  const auto& pair = impact.bigrams.at("ed");
  const auto w = std::pow(0.5, 1.0 / kHalfLifeSessions);
  require(pair.categoryWeights.size() == 2 &&
          impact.categories.at(BigramCategory::SameFinger).expectedLatMs == 100 &&
          impact.categories.at(BigramCategory::Alternate).expectedLatMs == 300 &&
          std::abs(pair.exp - (100*w + 300)/(w+1)) < 1e-10 &&
          std::abs(pair.catErr - 1/(30*w + 31)) < 1e-10, "mixed layout weighted baselines");
}

void roundtrip() {
  const auto fixture = readFile("tests/fixtures/golden_v2.json");
  const auto golden = BackupCodec::parseBackupJson(fixture);
  require(golden.ok() && golden.invalidSkipped == 0 && golden.totalParsed == 5 &&
          golden.sessions[0].id == "colemak" && golden.sessions[1].id == "qwerty" &&
          golden.sessions[2].mode == Mode::Custom && golden.preferences, "golden v2 import");
  layouts(golden.sessions);
  AppSettings settings;
  golden.preferences->applyTo(settings);
  require(settings.statsRange == StatsRange::Last30Days && settings.layout == Layout::ColemakDh &&
          !settings.paceOn && settings.targetAcc == 97 && settings.manualBigram.at(0) == "he", "preferences");
  SqliteSessionRepository repo(":memory:");
  const auto imported = ImportService::importFile(repo, std::filesystem::path(u8"" WEAKKEY_SOURCE_DIR) /
                                                   "tests/fixtures/golden_v2.json");
  require(imported.ok() && imported.insertedIds.size() == 5 && repo.loadAllSessions() == golden.sessions,
          "SQLite Unicode and layout roundtrip");
  const auto exported = BackupCodec::exportBackupJson(repo.loadAllSessions(), BackupPreferences::fromSettings(settings));
  const auto root = json::parse(exported);
  std::string release = readFile("VERSION");
  release.erase(release.find_last_not_of(" \r\n\t") + 1);
  require(*root.find("app")->string() == "weakkey" && root.find("version")->number() == 2 &&
          root.find("schema_revision")->number() == 1 && *root.find("app_version")->string() == release &&
          root.find("sessions")->array()->size() == 4 &&
          root.find("extensions")->find("custom_sessions")->array()->size() == 1, "v2 envelope");
  const auto again = BackupCodec::parseBackupJson(exported);
  require(again.sessions == golden.sessions && again.preferences == golden.preferences, "lossless v2 roundtrip");
  const auto legacy = BackupCodec::parseBackupJson(json::stringify(*root.find("sessions")));
  require(legacy.sessions.size() == 4 && std::none_of(legacy.sessions.begin(), legacy.sessions.end(),
          [](const auto& s) { return s.mode == Mode::Custom; }), "legacy client sees only standard records");
  auto changed = golden.sessions[0];
  changed.events[0].typed = U'β';
  auto fresh = golden.sessions[0];
  fresh.id = "new";
  auto conflict = fresh;
  conflict.layout = Layout::Dvorak;
  const auto batch = BackupCodec::exportBackupJson({changed, golden.sessions[0], fresh, fresh, conflict});
  const auto report = ImportService::importJson(repo, batch);
  require(report.ok() && report.insertedIds == std::vector<std::string>{"new"} &&
          report.identicalSkipped == 2 && report.conflicts == 2 && repo.loadAllSessions().size() == 6,
          "stored and same-file duplicate classification");

  InMemorySessionRepository memory;
  require(ImportService::importJson(memory, fixture).ok(), "in-memory import");
  const auto replay = ImportService::importJson(memory, batch);
  require(replay.insertedIds == report.insertedIds && replay.conflicts == report.conflicts &&
          replay.identicalSkipped == report.identicalSkipped && memory.loadAllSessions() == repo.loadAllSessions(),
          "in-memory and SQLite import parity");

  TestDirectory temp;
  const auto file = (temp.path / "atomic.db").string();
  SqliteSessionRepository atomic(file);
  SqliteDb inspection(file);
  inspection.exec("CREATE TRIGGER refuse BEFORE INSERT ON sessions WHEN NEW.id='custom' "
                  "BEGIN SELECT RAISE(ABORT, 'forced failure'); END");
  const auto rollback = ImportService::importJson(atomic, fixture);
  require(rollback.errorCode == Code::StorageFailure && rollback.insertedIds.empty() &&
          atomic.loadAllSessions().empty(), "rolled-back batch reported committed IDs");

  auto custom = golden.sessions[2];
  custom.id = " =SUM(1,2)";
  custom.text = "=1";
  custom.parts = "cc";
  custom.events = {{0,'=',U'@',false,true,false,0,{},0}};
  const auto csv = BackupCodec::exportKeystrokesCsv({custom});
  require(csv.find("\"' =SUM(1,2)\"") != csv.npos && csv.find(",custom,0,0,'=,'@,") != csv.npos &&
          csv.find(",'=1,") != csv.npos && std::count(csv.begin(), csv.begin() +
          static_cast<std::ptrdiff_t>(csv.find('\n')), ',') == 18, "safe 19-column CSV");
}

void compatibility() {
  const auto v1 = R"({"version":1,"app":"WeakKey Native 1.1","sessions":[{"id":"v1","mode":"practice",
    "text":"a","parts":"p","startedAt":0,"events":[{"p":0,"k":"\ud83d\ude80","t":"a","ok":0,
    "ft":1,"bs":0,"ts":0,"dt":0}]}]})";
  const auto legacy = BackupCodec::parseBackupJson(v1);
  require(legacy.ok() && legacy.sessions.at(0).mode == Mode::Bigram &&
          legacy.sessions[0].layout == Layout::QwertyUs && legacy.sessions[0].events.at(0).typed == U'🚀' &&
          BackupCodec::parseBackupJson(BackupCodec::exportBackupJson(legacy.sessions)).sessions == legacy.sessions,
          "legacy v1 normalizes losslessly");
  const auto reject = [](std::string_view json, Code code) {
    const auto result = BackupCodec::parseBackupJson(json);
    require(result.errorCode == code && result.sessions.empty(), "wrong rejection reason");
  };
  reject(R"({"sessions":[]})", Code::InvalidEnvelope);
  reject(R"({"version":3,"sessions":[]})", Code::UnsupportedVersion);
  reject(R"({"version":"2","sessions":[]})", Code::UnsupportedVersion);
  reject(R"({"version":2,"app":"other","sessions":[]})", Code::UnsupportedApp);
  reject(R"({"version":2,"sessions":[],"extensions":{"preferences":{"targetAcc":89}}})", Code::InvalidPreferences);
  reject(BackupCodec::exportSummaryJson({}, legacy.sessions, {}, {}, {}), Code::SummaryFile);
  reject(R"([{"id":"b","mode":"unknown","startedAt":0,"text":"x","parts":"p","events":[]}])", Code::NoValidSessions);
  reject(R"([{"id":"b","mode":"letter","layout":"bad","startedAt":0,"text":"x","parts":"p","events":[]}])",
         Code::NoValidSessions);
  reject(std::string(BackupCodec::kMaxFileBytes + 1, ' '), Code::FileTooLarge);
  const auto many = [](std::size_t count) {
    std::string array = "[0";
    for (std::size_t i = 1; i < count; ++i) array += ",0";
    return array + "]";
  };
  reject(many(BackupCodec::kMaxSessions + 1), Code::TooManySessions);
  reject("[{\"events\":" + many(BackupCodec::kMaxEventsPerSession + 1) + "}]", Code::TooManyEvents);
  std::string large = "[";
  const std::string events = "{\"events\":" + many(BackupCodec::kMaxEventsPerSession) + "}";
  for (std::size_t i = 0; i <= BackupCodec::kMaxEvents / BackupCodec::kMaxEventsPerSession; ++i) {
    if (i) large += ',';
    large += events;
  }
  reject(large + "]", Code::TooManyEvents);
  for (char32_t key : {U'\0', U'\b', U'ÿ', U'中', U'🚀', U'\U0010ffff'})
    require(tryDecodeSingleUtf8(utf8FromCodepoint(key)) == key, "UTF-8 scalar roundtrip");
  for (const auto* invalid : {"", "xy", "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe0\x80\x80"})
    require(!tryDecodeSingleUtf8(invalid), "invalid UTF-8 accepted");
}

} // namespace

int main() {
  try {
    migration();
    compatibility();
    roundtrip();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
