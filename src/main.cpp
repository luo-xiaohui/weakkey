#include "core/types.hpp"
#include "storage/sqlite_repository.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/dialogs/lexicon_manager_dialog.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"

#include <QApplication>
#include <QColorSpace>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QObject>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#elif defined(Q_OS_MACOS)
#include <stdio.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {

std::optional<weakkey::core::ThemeMode> parseThemeFlag(const QString& raw) {
  const QString low = raw.trimmed().toLower();
  if (low == QStringLiteral("light")) return weakkey::core::ThemeMode::Light;
  if (low == QStringLiteral("dark")) return weakkey::core::ThemeMode::Dark;
  if (low == QStringLiteral("auto")) return weakkey::core::ThemeMode::Auto;
  return std::nullopt;
}

void pumpUiEvents(int rounds = 6) {
  for (int i = 0; i < rounds; ++i) {
    QApplication::processEvents(QEventLoop::AllEvents, 40);
  }
}

bool saveWidgetShot(QWidget& widget, const QString& path) {
  if (widget.isVisible() && widget.grab().save(path, "PNG") && QFileInfo(path).size() > 0) return true;
  std::cerr << "[WeakKey] Cannot save screenshot: " << path.toStdString() << '\n';
  return false;
}

bool saveCompositedShot(QWidget& base, QWidget* overlay, const QString& path, bool centerOverlay = false) {
  if (!base.isVisible()) {
    std::cerr << "[WeakKey] Base window not visible for screenshot: " << path.toStdString() << '\n';
    return false;
  }
  QPixmap canvas = base.grab();
  if (overlay && overlay->isVisible()) {
    QPixmap ov = overlay->grab();
    QPainter p(&canvas);
    if (centerOverlay) {
      p.fillRect(QRect(QPoint(0, 0), base.size()), QColor(0, 0, 0, 48));
      const int x = std::max(0, (base.width() - overlay->width()) / 2);
      const int y = std::max(0, (base.height() - overlay->height()) / 2);
      p.drawPixmap(QPoint(x, y), ov);
    } else {
      QPoint rel = base.mapFromGlobal(overlay->mapToGlobal(QPoint(0, 0)));
      const int maxX = std::max(0, base.width() - overlay->width());
      const int maxY = std::max(0, base.height() - overlay->height());
      rel.setX(std::clamp(rel.x(), 0, maxX));
      rel.setY(std::clamp(rel.y(), 0, maxY));
      p.drawPixmap(rel, ov);
    }
    p.end();
  }
  if (canvas.save(path, "PNG") && QFileInfo(path).size() > 0) return true;
  std::cerr << "[WeakKey] Cannot save composited screenshot: " << path.toStdString() << '\n';
  return false;
}

class LexiconDialogCapture final : public QObject {
 public:
  bool capture(weakkey::ui::MainWindow& window, const QString& path, const QString& selectBankId = {}) {
    window_ = &window;
    path_ = path;
    selectBankId_ = selectBankId;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] {
      timedOut_ = true;
      if (dialog_) dialog_->reject();
      else if (auto* modal = QApplication::activeModalWidget()) modal->close();
    });
    qApp->installEventFilter(this);
    timeout.start(10000);
    window.openLexiconManager();
    qApp->removeEventFilter(this);
    return saved_ && !timedOut_;
  }

 protected:
  bool eventFilter(QObject* object, QEvent* event) override {
    if (event->type() == QEvent::Show && !dialog_) {
      dialog_ = qobject_cast<weakkey::ui::LexiconManagerDialog*>(object);
      if (dialog_) {
        QTimer::singleShot(40, this, [this] {
          if (!dialog_ || timedOut_ || !window_) return;
          if (!selectBankId_.isEmpty()) {
            dialog_->selectBankById(selectBankId_);
          }
          pumpUiEvents(4);
          saved_ = saveCompositedShot(*window_, dialog_, path_, /*centerOverlay=*/true);
          dialog_->accept();
        });
      }
    }
    return false;
  }

 private:
  QPointer<weakkey::ui::MainWindow> window_;
  QPointer<weakkey::ui::LexiconManagerDialog> dialog_;
  QString path_;
  QString selectBankId_;
  bool saved_ = false;
  bool timedOut_ = false;
};

class DetailCapture final : public QObject {
 public:
  bool capture(weakkey::ui::MainWindow& window, const QString& path) {
    path_ = path;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] {
      timedOut_ = true;
      if (dialog_) dialog_->reject();
      else if (auto* modal = QApplication::activeModalWidget()) modal->close();
    });
    qApp->installEventFilter(this);
    timeout.start(10000);
    window.openDetailDialogFor(true, QStringLiteral("e"), {QStringLiteral("r"), QStringLiteral("t")});
    qApp->removeEventFilter(this);
    return saved_ && !timedOut_;
  }

 protected:
  bool eventFilter(QObject* object, QEvent* event) override {
    if (event->type() == QEvent::Show && !dialog_) {
      dialog_ = qobject_cast<weakkey::ui::DetailDialog*>(object);
      if (dialog_) {
        QTimer::singleShot(0, this, [this] {
          if (!dialog_ || timedOut_) return;
          saved_ = saveWidgetShot(*dialog_, path_);
          dialog_->accept();
        });
      }
    }
    return false;
  }

 private:
  QPointer<weakkey::ui::DetailDialog> dialog_;
  QString path_;
  bool saved_ = false;
  bool timedOut_ = false;
};

QString databaseIn(QStandardPaths::StandardLocation kind) {
  const auto directory = QStandardPaths::writableLocation(kind);
  return directory.isEmpty() ? QString{} : QDir(directory).filePath(QStringLiteral("weakkey.sqlite3"));
}

QString defaultDatabasePath() {
#ifdef Q_OS_WIN
  return databaseIn(QStandardPaths::AppLocalDataLocation);
#else
  return databaseIn(QStandardPaths::AppDataLocation);
#endif
}

// Match WeakKey Native 1.1, including its Windows Local / Roaming selection.
QString legacyDatabasePath() {
  const QString org = QCoreApplication::organizationName();
  const QString domain = QCoreApplication::organizationDomain();
  QCoreApplication::setOrganizationName(QStringLiteral("WeakKeyNative"));
  QCoreApplication::setOrganizationDomain(QString());
  const QString previous = databaseIn(QStandardPaths::AppDataLocation);
#ifdef Q_OS_WIN
  const QString local = databaseIn(QStandardPaths::AppLocalDataLocation);
#endif
  QCoreApplication::setOrganizationName(org);
  QCoreApplication::setOrganizationDomain(domain);
#ifdef Q_OS_WIN
  const QFileInfo localFile(local);
  if (QFileInfo(previous).isFile() && (!localFile.exists() || (localFile.isFile() && localFile.size() == 0))) {
    return previous;
  }
  return local;
#else
  return previous;
#endif
}

// QFile::rename may fall back to copying. Publish atomically without replacing
// a database created by a concurrent first launch.
bool publishDatabase(const QString& staging, const QString& target) {
#ifdef Q_OS_WIN
  return MoveFileW(staging.toStdWString().c_str(), target.toStdWString().c_str()) != 0;
#elif defined(Q_OS_MACOS)
  return renamex_np(QFile::encodeName(staging).constData(), QFile::encodeName(target).constData(), RENAME_EXCL) == 0;
#else
  // The temporary directory removes the extra link after publication.
  return ::link(QFile::encodeName(staging).constData(), QFile::encodeName(target).constData()) == 0;
#endif
}

void migrateLegacyDatabase(const QString& legacy, const QString& target) {
  if (QFileInfo::exists(target)) return;
  const QFileInfo info(legacy);
  if (!info.isFile() || info.size() == 0) return;

  const QDir parent = QFileInfo(target).absoluteDir();
  QTemporaryDir staging(parent.filePath(QStringLiteral(".weakkey-migration-XXXXXX")));
  if (!staging.isValid()) throw std::runtime_error("Cannot stage 1.x database: " + staging.errorString().toStdString());
  const QString snapshot = staging.filePath(QStringLiteral("weakkey.sqlite3"));
  weakkey::storage::backupSqliteFile(legacy.toStdString(), snapshot.toStdString());
  if (!QFile::setPermissions(snapshot, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
    throw std::runtime_error("Cannot secure migrated database");
  }
  // Leftovers from interrupted older migrations must never be replayed on the snapshot.
  for (const auto& suffix : {QStringLiteral("-wal"), QStringLiteral("-shm"), QStringLiteral("-journal")}) {
    if (QFileInfo::exists(target + suffix)) throw std::runtime_error("Unexpected journal at migration destination");
  }
  if (!publishDatabase(snapshot, target)) throw std::runtime_error("Cannot publish migrated database");
  std::cerr << "[WeakKey] Migrated practice history from " << legacy.toStdString() << '\n';
}

// Copies 1.x QSettings (window geometry, replay speed, splitter state, ...) exactly once.
void migrateLegacySettings() {
  QSettings current;
  if (!current.allKeys().isEmpty()) return;
  const QSettings legacy(QStringLiteral("WeakKeyNative"), QStringLiteral("WeakKey"));
  const auto keys = legacy.allKeys();
  for (const auto& key : keys) current.setValue(key, legacy.value(key));
  if (!keys.isEmpty()) current.sync();
}

} // namespace

int main(int argc, char* argv[]) try {
  QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
#ifdef Q_OS_MACOS
  QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
  fmt.setColorSpace(QColorSpace(QColorSpace::SRgb));
  QSurfaceFormat::setDefaultFormat(fmt);
#endif
  QApplication app(argc, argv);
  QApplication::setOrganizationName(QStringLiteral("WeakKey"));
  QApplication::setOrganizationDomain(QStringLiteral("io.github.luo-xiaohui.weakkey"));
  QApplication::setApplicationName(QStringLiteral("WeakKey"));
  QApplication::setApplicationVersion(QStringLiteral(WEAKKEY_VERSION));
  QApplication::setApplicationDisplayName(QStringLiteral("WeakKey"));
  app.setWindowIcon(weakkey::ui::appIcon());

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("WeakKey — adaptive typing trainer"));
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption smokeOpt(QStringLiteral("smoke-test"),
                                    QStringLiteral("Exercise all views in isolation (in-memory database) and exit"));
  const QCommandLineOption dbOpt(QStringLiteral("db"), QStringLiteral("Custom SQLite database path"),
                                 QStringLiteral("path"));
  const QCommandLineOption importOpt(QStringLiteral("import"),
                                     QStringLiteral("Import a WeakKey backup JSON at startup"),
                                     QStringLiteral("json_path"));
  const QCommandLineOption themeOpt(QStringLiteral("theme"), QStringLiteral("Override theme (light|dark|auto)"),
                                    QStringLiteral("mode"));
  const QCommandLineOption langOpt(QStringLiteral("lang"),
                                   QStringLiteral("UI language for this run only (en|zh-CN|system)"),
                                   QStringLiteral("lang"));
  const QCommandLineOption shotsOpt(QStringLiteral("capture-shots"),
                                    QStringLiteral("Render UI screenshots into directory (in-memory database)"),
                                    QStringLiteral("dir"));
  const QCommandLineOption v3SamplesOpt(QStringLiteral("capture-v3-samples"),
                                        QStringLiteral("Render WeakKey v3.0 Wave B-1 sample screenshots into directory"),
                                        QStringLiteral("dir"));
  parser.addOption(smokeOpt);
  parser.addOption(dbOpt);
  parser.addOption(importOpt);
  parser.addOption(themeOpt);
  parser.addOption(langOpt);
  parser.addOption(shotsOpt);
  parser.addOption(v3SamplesOpt);
  parser.process(app);

  const bool exerciseViews = parser.isSet(smokeOpt) || parser.isSet(shotsOpt) || parser.isSet(v3SamplesOpt);
  const bool automated = exerciseViews || parser.isSet(importOpt);

  // Automation never touches the user's settings or history: isolated temporary QSettings and an
  // in-memory database unless --db is given explicitly.
  std::optional<QTemporaryDir> tempIniDir;
  if (exerciseViews) {
    tempIniDir.emplace();
    if (!tempIniDir->isValid()) {
      std::cerr << "[WeakKey] Cannot isolate settings: " << tempIniDir->errorString().toStdString() << '\n';
      return 1;
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tempIniDir->path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, tempIniDir->filePath(QStringLiteral("system")));
  } else {
    migrateLegacySettings();
  }

  auto& i18n = weakkey::ui::I18n::instance();
  i18n.loadFromSettings();
  if (parser.isSet(langOpt)) {
    weakkey::ui::Language lang = weakkey::ui::Language::System;
    if (!weakkey::ui::I18n::tryParseLanguage(parser.value(langOpt), &lang)) {
      std::cerr << "[WeakKey] Unknown --lang value: " << parser.value(langOpt).toStdString()
                << " (expected en, zh-CN or system)\n";
      return 2;
    }
    i18n.setLanguage(lang, /*persist=*/false);
  }
  weakkey::ui::I18n::applyPlatformFont();

  QString dbPath = parser.value(dbOpt);
  if (!parser.isSet(dbOpt)) {
    dbPath = exerciseViews ? QStringLiteral(":memory:") : defaultDatabasePath();
  }
  const bool memoryDb = dbPath == QStringLiteral(":memory:");
  std::unique_ptr<weakkey::storage::ISessionRepository> repo;
  QString sqliteFallbackWarning;
  try {
    if (dbPath.isEmpty()) throw std::runtime_error("empty database path");
    if (!memoryDb) {
      const QString directory = QFileInfo(dbPath).absolutePath();
      if (!QDir().mkpath(directory)) {
        throw std::runtime_error("cannot create database directory: " + directory.toStdString());
      }
      if (!parser.isSet(dbOpt) && !QFileInfo::exists(dbPath)) migrateLegacyDatabase(legacyDatabasePath(), dbPath);
    }
    repo = std::make_unique<weakkey::storage::SqliteSessionRepository>(dbPath.toStdString());
  } catch (const std::exception& ex) {
    if (automated) throw;
    std::cerr << "[WeakKey] Failed to open SQLite repository: " << ex.what()
              << " — falling back to in-memory repository.\n";
    sqliteFallbackWarning = QString::fromUtf8(ex.what());
    repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  }

  weakkey::ui::MainWindow window(std::move(repo), memoryDb ? QString() : dbPath);
  if (!sqliteFallbackWarning.isEmpty()) {
    window.setDatabaseOpenFailure(sqliteFallbackWarning);
  }

  if (parser.isSet(importOpt)) {
    QString msg;
    if (!window.importBackupFile(parser.value(importOpt), &msg)) {
      std::cerr << "[WeakKey] Import failed: " << msg.toStdString() << "\n";
      return 1;
    }
  }

  if (parser.isSet(themeOpt)) {
    if (auto tm = parseThemeFlag(parser.value(themeOpt))) {
      if (weakkey::ui::ThemeManager::instance().themeMode() != *tm) {
        weakkey::ui::ThemeManager::instance().setThemeMode(*tm);
        weakkey::ui::ThemeManager::instance().applyToApplication(&app);
      }
    }
  }

  if (parser.isSet(v3SamplesOpt)) {
    const QString outDir = parser.value(v3SamplesOpt);
    if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
      std::cerr << "[WeakKey] Cannot create v3 sample directory: " << outDir.toStdString() << '\n';
      return 1;
    }
    const QDir dir(outDir);
    const auto applyTheme = [&](weakkey::core::ThemeMode mode) {
      auto& theme = weakkey::ui::ThemeManager::instance();
      theme.setThemeMode(mode);
      theme.applyToApplication(&app);
      pumpUiEvents(6);
    };

    i18n.setLanguage(weakkey::ui::Language::Chinese, /*persist=*/false);
    applyTheme(weakkey::core::ThemeMode::Light);
    window.setWindowState(Qt::WindowNoState);
    window.resize(1280, 800);
    window.show();
    pumpUiEvents(8);

    // Seed demo history so StatsView weakness page has realistic data.
    if (!window.hasHistory()) {
      window.enterDemoMode();
      pumpUiEvents(8);
    }

    // 01: Topbar English light
    window.switchToPracticeView();
    window.selectTrackForAutomation(weakkey::v3::Track::En);
    pumpUiEvents(8);
    if (!saveWidgetShot(window, dir.filePath(QStringLiteral("01_topbar_en_light.png")))) return 1;

    // 02: DeckPickerPopover English light
    if (QWidget* pop = window.openDeckPickerForAutomation()) {
      pumpUiEvents(8);
      const bool ok = saveCompositedShot(window, pop, dir.filePath(QStringLiteral("02_deck_picker_en_light.png")));
      pop->close();
      pumpUiEvents(6);
      if (!ok) return 1;
    } else {
      return 1;
    }

    // 03: DeckPickerPopover Chinese light
    window.selectTrackForAutomation(weakkey::v3::Track::ZhQuanpin);
    pumpUiEvents(6);
    if (QWidget* pop = window.openDeckPickerForAutomation()) {
      pumpUiEvents(8);
      const bool ok = saveCompositedShot(window, pop, dir.filePath(QStringLiteral("03_deck_picker_zh_light.png")));
      pop->close();
      pumpUiEvents(6);
      if (!ok) return 1;
    } else {
      return 1;
    }

    // 04: DeckPickerPopover Code light
    window.selectSchemeForAutomation(weakkey::v3::SchemeId::CodeCpp);
    pumpUiEvents(6);
    if (QWidget* pop = window.openDeckPickerForAutomation()) {
      pumpUiEvents(8);
      const bool ok = saveCompositedShot(window, pop, dir.filePath(QStringLiteral("04_deck_picker_code_light.png")));
      pop->close();
      pumpUiEvents(6);
      if (!ok) return 1;
    } else {
      return 1;
    }

    // 05: LexiconManagerDialog light (built-in bank selected)
    window.selectTrackForAutomation(weakkey::v3::Track::En);
    pumpUiEvents(6);
    if (!LexiconDialogCapture().capture(window, dir.filePath(QStringLiteral("05_lexicon_manager_light.png")))) {
      std::cerr << "[WeakKey] Lexicon manager capture failed or timed out.\n";
      return 1;
    }
    pumpUiEvents(6);

    // 05b: LexiconManagerDialog light with a temporary demo custom lexicon selected
    {
      weakkey::core::WordBankRecord demoCustom;
      demoCustom.id = "demo-custom-terms";
      demoCustom.hash = "demo-hash-01";
      demoCustom.name = "计算机专业术语";
      demoCustom.lang = "en";
      demoCustom.kind = "list";
      demoCustom.revision = 1;
      demoCustom.createdAt = 1766000000000;
      demoCustom.tokenCount = 10;
      demoCustom.freqMode = "blend";
      demoCustom.sandbox = true;
      demoCustom.entries = {
          {"{\"word\":\"algorithm\",\"weight\":1}"},
          {"{\"word\":\"concurrency\",\"weight\":1}"},
          {"{\"word\":\"mutex\",\"weight\":1}"},
          {"{\"word\":\"pipeline\",\"weight\":1}"},
          {"{\"word\":\"scheduler\",\"weight\":1}"},
          {"{\"word\":\"throughput\",\"weight\":1}"},
          {"{\"word\":\"allocator\",\"weight\":1}"},
          {"{\"word\":\"coroutine\",\"weight\":1}"},
          {"{\"word\":\"serialize\",\"weight\":1}"},
          {"{\"word\":\"template\",\"weight\":1}"},
      };
      window.injectDemoCustomBankForAutomation(demoCustom);
      pumpUiEvents(4);
      if (!LexiconDialogCapture().capture(window,
                                          dir.filePath(QStringLiteral("05b_lexicon_manager_custom_light.png")),
                                          QStringLiteral("demo-custom-terms"))) {
        std::cerr << "[WeakKey] Custom lexicon manager capture failed or timed out.\n";
        return 1;
      }
      pumpUiEvents(6);
    }

    // 06: StatsView Weakness light (with demo English history)
    window.switchToStatsTab(2);
    pumpUiEvents(10);
    if (!saveWidgetShot(window, dir.filePath(QStringLiteral("06_stats_weakness_light.png")))) return 1;

    // 06b: StatsView Weakness scrolled down to All Letters table
    window.scrollStatsWeaknessToTable();
    pumpUiEvents(8);
    if (!saveWidgetShot(window, dir.filePath(QStringLiteral("06b_stats_weakness_table_light.png")))) return 1;

    // 07: Code C++ Practice light (cursor on '{' or '(' showing opposite-hand Shift dual-key)
    window.switchToPracticeView();
    window.selectSchemeForAutomation(weakkey::v3::SchemeId::CodeCpp);
    pumpUiEvents(8);
    window.advancePracticeToShiftedSymbol();
    pumpUiEvents(8);
    if (!saveWidgetShot(window, dir.filePath(QStringLiteral("07_code_practice_light.png")))) return 1;

    // 08: Code C++ Practice dark (same cursor on '{' or '(')
    applyTheme(weakkey::core::ThemeMode::Dark);
    pumpUiEvents(8);
    if (!saveWidgetShot(window, dir.filePath(QStringLiteral("08_code_practice_dark.png")))) return 1;

    // 09: DisplayPopover Code light (zero grayed Chinese options)
    applyTheme(weakkey::core::ThemeMode::Light);
    pumpUiEvents(6);
    if (QWidget* pop = window.openDisplayPopoverForAutomation()) {
      pumpUiEvents(8);
      const bool ok = saveCompositedShot(window, pop, dir.filePath(QStringLiteral("09_display_popover_code_light.png")));
      pop->close();
      pumpUiEvents(6);
      if (!ok) return 1;
    } else {
      return 1;
    }

    window.exitDemoMode();
    window.close();
    return 0;
  }

  if (exerciseViews) {
    const bool capture = parser.isSet(shotsOpt);
    const auto output = parser.value(shotsOpt);
    if (capture && (output.isEmpty() || !QDir().mkpath(output))) {
      std::cerr << "[WeakKey] Cannot create screenshot directory: " << output.toStdString() << '\n';
      return 1;
    }
    const QDir directory(output);
    const auto visit = [&](int tab, const QString& file) {
      if (tab < 0) window.switchToPracticeView();
      else window.switchToStatsTab(tab);
      pumpUiEvents();
      return window.isVisible() && (!capture || file.isEmpty() || saveWidgetShot(window, directory.filePath(file)));
    };
    const auto applyTheme = [&](weakkey::core::ThemeMode mode) {
      auto& theme = weakkey::ui::ThemeManager::instance();
      theme.setThemeMode(mode);
      theme.applyToApplication(&app);
    };
    window.setWindowState(Qt::WindowNoState);
    window.resize(1280, 820);
    window.show();
    pumpUiEvents();

    // Empty-history paths first (calibration hint, unified empty stats page).
    if (!window.hasHistory() && (!visit(-1, QStringLiteral("00_first_run.png")) ||
                                 !visit(0, QStringLiteral("00_stats_empty.png")))) {
      return 1;
    }
    // Stats pages need data: fall back to the in-memory demo history.
    const bool demo = !window.hasHistory();
    if (demo) window.enterDemoMode();
    if (capture) applyTheme(weakkey::core::ThemeMode::Light);
    if (!visit(-1, QStringLiteral("01_practice_light.png")) ||
        !visit(0, QStringLiteral("02_stats_overview_light.png")) ||
        !visit(1, QStringLiteral("03_stats_trend_light.png")) ||
        !visit(2, QStringLiteral("04_stats_weakness_light.png")) ||
        !visit(3, QStringLiteral("05_stats_errors_light.png")) ||
        !visit(4, QStringLiteral("06_stats_records_light.png"))) return 1;

    // Hot language switch round-trip on a live window (no rebuild, no session restart).
    const auto original = i18n.language();
    for (const auto lang : {weakkey::ui::Language::Chinese, weakkey::ui::Language::English}) {
      i18n.setLanguage(lang, /*persist=*/false);
      if (!visit(0, QString()) || !visit(-1, QString())) return 1;
    }
    i18n.setLanguage(original, /*persist=*/false);
    pumpUiEvents();

    if (capture) {
      if (!DetailCapture().capture(window, directory.filePath(QStringLiteral("07_detail_dialog_light.png")))) {
        std::cerr << "[WeakKey] Detail dialog capture failed or timed out.\n";
        return 1;
      }
      applyTheme(weakkey::core::ThemeMode::Dark);
      if (!visit(-1, QStringLiteral("08_practice_dark.png")) ||
          !visit(2, QStringLiteral("09_stats_weakness_dark.png"))) return 1;
      // Minimum-width English & Chinese toolbars must fit without clipping or overlap.
      applyTheme(weakkey::core::ThemeMode::Light);
      i18n.setLanguage(weakkey::ui::Language::English, /*persist=*/false);
      window.resize(window.minimumWidth(), 620);
      if (!visit(-1, QStringLiteral("10_practice_min_width_en.png")) ||
          !visit(0, QStringLiteral("11_stats_min_width_en.png"))) return 1;
      i18n.setLanguage(weakkey::ui::Language::Chinese, /*persist=*/false);
      if (!visit(-1, QStringLiteral("12_practice_min_width_zh.png"))) return 1;
      i18n.setLanguage(original, /*persist=*/false);
    }
    if (demo) {
      window.exitDemoMode();
      if (window.hasHistory() || !visit(0, QString())) {
        std::cerr << "[WeakKey] Demo data leaked into the real repository.\n";
        return 1;
      }
    }
    window.close();
    return 0;
  }

  window.show();
  return app.exec();
} catch (const std::exception& error) {
  std::cerr << "[WeakKey] " << error.what() << '\n';
  return 1;
}
