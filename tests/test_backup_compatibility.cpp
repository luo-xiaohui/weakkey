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
    require(scalar(old, "PRAGMA user_version") == 3 && upgraded.deleteSession("old"), "v3 commit");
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
  for (const int version : {1, 2}) {
    const auto path = (temp.path / ("scalar" + std::to_string(version))).string();
    SqliteDb db(path);
    oldSchema(db);
    if (version == 2) db.exec("ALTER TABLE sessions ADD COLUMN layout TEXT NOT NULL DEFAULT 'qwerty'");
    db.exec("PRAGMA user_version=" + std::to_string(version));
    db.exec(version == 1 ? "UPDATE keystrokes SET target=0xD800" : "UPDATE keystrokes SET typed=0x110000");
    bool rejected = false;
    try { SqliteSessionRepository invalid(path); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected && scalar(db, "PRAGMA user_version") == version &&
            scalar(db, "SELECT count(*) FROM pragma_table_info('sessions') WHERE name='track'") == 0,
            "invalid scalar must roll back schema migration");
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
  require(*root.find("app")->string() == "weakkey" && root.find("version")->number() == 3 &&
          root.find("schema_revision")->number() == 1 && *root.find("app_version")->string() == release &&
          root.find("sessions")->array()->size() == 5 && root.find("settings")->object() &&
          root.find("word_banks")->array()->empty(), "v3 envelope");
  const auto again = BackupCodec::parseBackupJson(exported);
  require(again.sessions == golden.sessions && again.preferences == BackupPreferences::fromSettings(settings), "lossless v2 roundtrip");
  const auto compat = BackupCodec::encodeV2CompatBackup(golden.sessions);
  require(compat.included == 4 && compat.excludedCustom == 1, "v2 compatible subset");
  const auto legacy = BackupCodec::parseBackupJson(json::stringify(*json::parse(compat.payload).find("sessions")));
  require(legacy.sessions.size() == 4 && std::none_of(legacy.sessions.begin(), legacy.sessions.end(),
          [](const auto& s) { return s.mode == Mode::Custom; }), "legacy client sees only standard records");
  auto changed = golden.sessions[0];
  changed.events[0].typed = U'β';
  auto fresh = golden.sessions[0];
  fresh.id = "new";
  auto conflict = fresh;
  conflict.layout = Layout::Dvorak;
  --conflict.startedAtMs;
  const auto batch = BackupCodec::exportBackupJson({changed, golden.sessions[0], fresh, fresh, conflict});
  const auto unique = BackupCodec::parseBackupJson(batch);
  require(unique.sessions.size() == 2 && unique.sessions.back() == fresh && unique.totalParsed == 2,
          "first occurrence wins before timestamp sort");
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

void migrationV2() {
  TestDirectory temp;
  for (bool abort : {false,true}) {
    const auto path = (temp.path / (abort ? "abort.db" : "normal.db")).string();
    SqliteDb db(path);
    oldSchema(db);
    db.exec("ALTER TABLE sessions ADD COLUMN layout TEXT NOT NULL DEFAULT 'qwerty';"
            "UPDATE sessions SET mode='custom',parts=''; PRAGMA user_version=2");
    if (abort) db.exec("CREATE TRIGGER stop BEFORE UPDATE ON sessions BEGIN SELECT RAISE(ABORT,'stop'); END");
    bool failed = false;
    try { SqliteSessionRepository upgraded(path); }
    catch (const std::runtime_error&) { failed = true; }
    require(failed == abort, "v2 trigger rollback");
    require(std::filesystem::exists(path + ".v2-backup"), "v2 snapshot missing");
    SqliteDb snapshot(path + ".v2-backup", SqliteDb::Access::ReadOnly);
    require(scalar(snapshot,"PRAGMA user_version") == 2 &&
            scalar(snapshot,"SELECT count(*) FROM keystrokes") == 1, "snapshot count");
    require(scalar(db,"PRAGMA user_version") == (abort ? 2 : 3) &&
            scalar(db,"SELECT count(*) FROM pragma_table_info('sessions') WHERE name='track'") == !abort &&
            scalar(db,"SELECT count(*) FROM pragma_table_info('keystrokes') WHERE name='up_ms'") == !abort &&
            scalar(db,"SELECT count(*) FROM sqlite_master WHERE name IN ('word_banks','derived_cache')") ==
              (abort ? 0 : 2), "transactional DDL");
    if (abort) {
      SqliteStmt journal(db,"PRAGMA journal_mode");
      require(journal.step() && journal.columnText(0) == "delete", "failed migration changed journal");
    } else {
      require(scalar(db,"SELECT count(*) FROM sessions WHERE source='temporary' AND bank_hash IS NULL "
                        "AND track='en' AND scheme_id='none' AND display_text=text AND parts='c'") == 1, "v2 backfill");
      require(scalar(db,"SELECT count(*) FROM sqlite_master WHERE type='index' "
                        "AND name IN ('sessions_by_scope_time','sessions_by_bank')") == 2, "scope indexes");
    }
  }
}

void mergeExtras(ISessionRepository& repo, WordBankRecord bank) {
  repo.saveWordBank(bank);
  bank.name = "Local edit";
  bank.sandbox = true;
  repo.saveWordBank(bank);
  require(repo.loadWordBanks().front() == bank, "local edit at same revision");
  ++bank.revision;
  bank.freqMode = "auto";
  BackupExtras newer;
  newer.wordBanks = {bank};
  newer.clockWatermarks = {{"en","100"}, {"zh",R"({"maxTs":100,"day":2})"}};
  repo.insertBackup({}, newer);
  auto stale = newer;
  stale.wordBanks.front().name = "tie";
  stale.clockWatermarks = {{"en","10"}, {"zh",R"({"maxTs":80,"day":3})"}};
  repo.insertBackup({}, stale);
  --stale.wordBanks.front().revision;
  repo.insertBackup({}, stale);
  auto roundtrip = BackupCodec::parseBackupJson(BackupCodec::exportBackupJson({}, {}, repo.loadBackupExtras()));
  require(roundtrip.ok() && roundtrip.wordBanks == newer.wordBanks &&
          roundtrip.clockWatermarks == std::vector<ClockWatermark>{{"en","100"},{"zh",R"({"day":3,"maxTs":100})"}},
          "bank revision and monotonic clock roundtrip");
  stale.wordBanks.front().tokenizerVersion++;
  bool rejected = false;
  try { repo.insertBackup({}, stale); }
  catch (const std::runtime_error& e) { rejected = std::string_view(e.what()) == "Immutable bank conflict"; }
  require(rejected && repo.loadWordBanks() == newer.wordBanks, "immutable conflict even for stale revision");
}

void releaseSafety() {
  const auto fixture=readFile("tests/fixtures/golden_v3_backup.json");
  const auto parsed=BackupCodec::parseBackupJson(fixture);
  auto rec=parsed.sessions.front();
  for(const auto* bad:{R"({"start":-1,"end":1})",R"({"start":1,"length":2147483647})",
      R"({"start":0,"length":1,"end":2})",R"({"nested":{"start":0},"end":2})"}) {
    rec.units={{bad}};
    bool rejected=false;
    try {BackupCodec::exportBackupJson({rec});}catch(const std::exception&){rejected=true;}
    require(rejected,"invalid unit export");
  }
  rec.units.assign(50001,{R"({"start":0,"end":1})"});
  bool rejected=false;
  try {BackupCodec::exportBackupJson({rec});}catch(const std::exception&){rejected=true;}
  require(rejected,"per-array limit");
  rec.units.resize(50000);
  rejected=false;
  try {BackupCodec::exportBackupJson(std::vector<SessionRecord>(10,rec));}
  catch(const std::runtime_error& e){rejected=std::string(e.what()).find("500000")!=std::string::npos;}
  require(rejected,"combined unit and plan limit");
  TestDirectory temp;
  const auto path=(temp.path/"clear.db").string();
  SqliteSessionRepository repo(path);
  require(ImportService::importJson(repo,fixture).ok(),"clear seed");
  repo.saveDerivedCache("a",1,"v");
  SqliteDb db(path);
  db.exec("CREATE TRIGGER prevent_clear BEFORE DELETE ON word_banks BEGIN SELECT RAISE(ABORT,'rollback'); END");
  rejected=false;
  try {repo.clearAllPracticeData();}catch(const std::exception&){rejected=true;}
  require(rejected && repo.loadAllSessions()==parsed.sessions && repo.loadDerivedCache("a",1)=="v","rollback clear");
  db.exec("DROP TRIGGER prevent_clear");
  repo.clearSessions();
  require(repo.loadAllSessions().empty() && !repo.loadWordBanks().empty() && !repo.loadDerivedCache("a",1),"history only");
  repo.clearAllPracticeData();
  auto extras=repo.loadBackupExtras();
  require(extras.wordBanks.empty() && extras.clockWatermarks.empty() && extras.extensionsJson.empty(),"full clear");
}

// Version 3.1.1 must be able to open a history with affix rounds, and they must come back as they were.
void affixStorage() {
  SessionRecord s;
  s.id = "affix-1";
  s.mode = Mode::Affix;
  s.text = "tion nation";
  s.parts = "ttttttttttt";
  s.pos = 11;
  s.focus = {"suffix:tion"};
  s.legacyJson = R"({"source":"elsewhere"})";
  const auto json = BackupCodec::exportBackupJson({s});
  require(json.find("\"affix\"") != json.npos && json.find("\"mode\":\"affix\"") == json.rfind("\"mode\":\"affix\"") &&
          json.find("\"mode\":\"custom\"") != json.npos, "stored as custom text with a mark");
  const auto back = BackupCodec::parseBackupJson(json);
  const auto same = [&](const SessionRecord& x) {
    return x.mode == Mode::Affix && x.focus == s.focus && x.text == s.text && x.legacyJson == s.legacyJson;
  };
  require(back.ok() && back.sessions.size() == 1 && same(back.sessions.front()), "affix backup roundtrip");
  TestDirectory temp;
  const auto path = (temp.path / "affix.db").string();
  {
    SqliteSessionRepository repo(path);
    repo.saveSession(s);
    auto plain = s;
    plain.id = "affix-2";
    plain.legacyJson.clear();
    repo.saveSession(plain);
  }
  SqliteDb db(path);
  {
    SqliteStmt row(db, "SELECT count(*) FROM sessions WHERE mode='custom'");
    require(row.step() && row.columnInt(0) == 2, "old versions read custom text");
  }
  // Rows written by a build before this rule.
  db.exec("UPDATE sessions SET mode='affix', legacy_json='{\"source\":\"elsewhere\"}' WHERE id='affix-1'");
  db.exec("UPDATE sessions SET mode='affix', legacy_json='' WHERE id='affix-2'");
  SqliteSessionRepository again(path);
  const auto rows = again.loadAllSessions();
  require(rows.size() == 2 && rows[0].mode == Mode::Affix && rows[1].mode == Mode::Affix &&
          std::any_of(rows.begin(), rows.end(), same), "affix rows come back");
  SqliteStmt left(db, "SELECT count(*) FROM sessions WHERE mode='affix'");
  require(left.step() && left.columnInt(0) == 0, "old rows are rewritten once");
}

// The track comes first, then what it remembers, then the values of the page that was open.
void preferenceOrder() {
  AppSettings source;
  source.track = "keys";
  source.schemeId = "keys_smooth";
  source.mode = Mode::Custom;
  source.targetAcc = 98;
  source.len = 25;
  source.prefs("code").mode = Mode::Custom;
  source.rememberTrack();
  source.targetAcc = 97;
  const auto parsed = BackupCodec::parseBackupJson(BackupCodec::exportBackupJson({}, BackupPreferences::fromSettings(source)));
  const auto preferences = parsed.preferences.value_or(BackupPreferences::fromSettings(source));
  AppSettings target;
  target.targetAcc = 93;
  preferences.applyTo(target);
  require(target.track == "keys" && target.targetAcc == 97 && target.len == 25 && target.mode == Mode::Letter,
          "restored settings of the open track");
  require(target.prefs("code").mode == Mode::Letter && target.prefs("keys").targetAcc == 97, "no track waits for lost text");
  require(target.targetFor("keys") == 97 && target.targetFor("en") == TrackPrefs{}.targetAcc, "each track has its target");
}

void goldenV3() {
  const auto fixture = readFile("tests/fixtures/golden_v3_backup.json");
  const auto parsed = BackupCodec::parseBackupJson(fixture);
  require(parsed.ok() && parsed.sessions.size() == 4 && parsed.wordBanks.size() == 1 &&
          parsed.clockWatermarks.size() == 1 && parsed.preferences, "v3 golden import");
  SqliteSessionRepository repo(":memory:");
  const auto report = ImportService::importParsed(repo, parsed);
  require(report.ok() && report.insertedIds.size() == 4, "v3 atomic import");
  const auto sessions = repo.loadAllSessions();
  require(sessions == parsed.sessions && sessions[2].events[1].target == U';' &&
          sessions[3].events[1].target == U'\U0001F680' && sessions[3].events[1].typed == U'\u4F60' &&
          sessions[3].events[1].nullDt && sessions[3].events[2].shift == ShiftSide::R &&
          sessions[3].events[2].upMs == 320, "scalar index and key release");
  const auto extras = repo.loadBackupExtras();
  const auto restored = BackupCodec::parseBackupJson(BackupCodec::exportBackupJson(sessions,report.preferences,extras));
  require(restored.ok() && restored.sessions == parsed.sessions && restored.wordBanks == parsed.wordBanks &&
          restored.clockWatermarks == parsed.clockWatermarks && restored.extensionsJson == parsed.extensionsJson &&
          restored.preferences == parsed.preferences, "v3 full roundtrip");
  auto zh = parsed.wordBanks.front();
  zh.lang = "zh";
  zh.entries = {{R"({"w":"中","pinyin":"zhong","weight":2})"}, {R"({"word":"中","syllables":["zhong"]})"}};
  const auto encoded = BackupCodec::encodeWordBank(zh);
  require(BackupCodec::decodeWordBank(encoded).entries.size() == 2, "valid Chinese bank aliases");
  auto invalid = encoded;
  constexpr std::string_view syllables = R"(["zhong"])";
  invalid.replace(invalid.find(syllables), syllables.size(), "[]");
  bool rejected = false;
  try { BackupCodec::decodeWordBank(invalid); }
  catch (const std::runtime_error&) { rejected = true; }
  require(rejected, "empty Chinese syllables");
  auto bank = parsed.wordBanks.front();
  InMemorySessionRepository memory;
  SqliteSessionRepository sqlite(":memory:");
  mergeExtras(memory, bank);
  mergeExtras(sqlite, bank);
  bank.hash = "rev-2";
  repo.saveWordBank(bank);
  require(repo.loadWordBanks().size() == 2, "immutable versions coexist");
  auto conflict = parsed;
  conflict.wordBanks.front().entries.front().json = R"({"text":"changed"})";
  conflict.sessions.front().id = "not inserted";
  require(!ImportService::importParsed(repo,conflict).ok() && repo.loadAllSessions() == sessions,
          "bank collision aborts session import");
  require(repo.deleteWordBank(bank.id,bank.hash) && repo.loadWordBanks() == parsed.wordBanks, "delete one revision");

  auto old = sessions.front();
  old.displayText.clear();
  require(BackupCodec::encodeV2CompatBackup({old}).included == 1, "legacy empty displayText");
  auto cases = sessions;
  cases.push_back(sessions.front());
  cases.back().source = "sandbox";
  cases.push_back(sessions.front());
  cases.back().displayText = "different";
  const auto preview = BackupCodec::previewV2CompatExport(cases);
  const auto compat = BackupCodec::encodeV2CompatBackup(cases);
  require(preview.included == 1 && compat.excluded == 5 && compat.excludedZh == 2 &&
          compat.excludedCustom == 1 && compat.excludedSandbox == 1 && compat.excludedOther == 1,
          "compatibility breakdown");
  const auto v2 = json::parse(compat.payload);
  const auto& row = v2.find("sessions")->array()->front();
  require(v2.find("version")->number() == 2 && !v2.find("word_banks") && row.find("text") &&
          !row.find("targetKeys") && !row.find("events")->array()->back().find("sh") &&
          BackupCodec::parseBackupJson(compat.payload).sessions.size() == 1, "clean v2 payload");

  for (const auto& [from,to] : std::vector<std::pair<std::string,std::string>>{
      {"\"version\": 3", "\"version\": 3, \"ver\\u0073ion\": 3"},
      {R"("schemeId": "none")", R"("schemeId": "quanpin")"},
      {R"({"text": "a🚀中", "count": 1})", "{}"},
      {R"("count": 1)", R"("count": 0)"},
      {"\"up\": 170","\"up\": 1"}, {"\"go\"","\"\\ud800\""}, {"\"go\"","\"\xC0\xAF\""}}) {
    auto bad = fixture;
    bad.replace(bad.find(from),from.size(),to);
    require(!BackupCodec::parseBackupJson(bad).ok(), "unsafe v3 input accepted");
  }
  auto legacy = BackupCodec::parseBackupJson(R"([{"id":"c","mode":"custom","startedAt":1,
    "text":"hi","parts":"","events":[]}])");
  require(legacy.ok() && legacy.sessions.front().parts == "cc" &&
          legacy.sessions.front().source == "temporary", "legacy custom repair");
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
  reject(R"({"version":4,"sessions":[]})", Code::UnsupportedVersion);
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
  const auto exportRejected = [](const std::vector<SessionRecord>& rows, std::string_view limit) {
    try { BackupCodec::exportBackupJson(rows); }
    catch (const std::runtime_error& e) { return std::string_view(e.what()).find(limit) != std::string_view::npos; }
    return false;
  };
  std::vector<SessionRecord> rows(10001);
  require(exportRejected(rows, "10000"), "export session count");
  rows.resize(1);
  rows.front().events.resize(25001);
  require(exportRejected(rows, "25000"), "export per-session event count");
  rows.front().events.resize(25000);
  rows.resize(21, rows.front());
  require(exportRejected(rows, "500000"), "export total event count");
  require(BackupCodec::planVolumes(rows) ==
          std::vector<std::pair<std::size_t, std::size_t>>({{0,20},{20,21}}), "event budget opens a second volume");
  rows.clear();
  rows.emplace_back().displayText.assign(BackupCodec::kMaxFileBytes, 'x');
  require(exportRejected(rows, "64 MiB"), "export byte count");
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
    migrationV2();
    goldenV3();
    affixStorage();
    preferenceOrder();
    releaseSafety();
    compatibility();
    roundtrip();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
