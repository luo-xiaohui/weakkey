#include "core/types.hpp"
#include "storage/sqlite_repository.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>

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

// Database locations used by WeakKey Native 1.x (organization "WeakKeyNative").
QStringList legacyDatabaseCandidates() {
  const QString org = QCoreApplication::organizationName();
  const QString domain = QCoreApplication::organizationDomain();
  QCoreApplication::setOrganizationName(QStringLiteral("WeakKeyNative"));
  QCoreApplication::setOrganizationDomain(QString());
  QStringList candidates{databaseIn(QStandardPaths::AppDataLocation)};
#ifdef Q_OS_WIN
  candidates << databaseIn(QStandardPaths::AppLocalDataLocation);
#endif
  QCoreApplication::setOrganizationName(org);
  QCoreApplication::setOrganizationDomain(domain);
  candidates.removeAll(QString());
  candidates.removeDuplicates();
  return candidates;
}

// Copies the 1.x database (and its -wal / -shm companions) into the new location without
// touching the originals. The main file is written last under a temporary name and renamed, so an
// interrupted copy never leaves a half-migrated weakkey.sqlite3 behind (the next launch retries).
// Returns the path to open: the new path on success or when there is nothing to migrate, and the
// legacy path in place when copying failed, so history never disappears.
QString migrateLegacyDatabase(const QString& target) {
  if (target.isEmpty() || QFileInfo::exists(target)) return target;
  QString legacy;
  for (const auto& candidate : legacyDatabaseCandidates()) {
    const QFileInfo info(candidate);
    if (info.isFile() && info.size() > 0 && info.absoluteFilePath() != QFileInfo(target).absoluteFilePath()) {
      legacy = candidate;
      break;
    }
  }
  if (legacy.isEmpty()) return target;
  if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
    std::cerr << "[WeakKey] Migration skipped (cannot create data directory); using the 1.x database in place.\n";
    return legacy;
  }
  QStringList copied;
  const auto rollback = [&copied] {
    for (const auto& file : copied) QFile::remove(file);
  };
  for (const QString& suffix : {QStringLiteral("-wal"), QStringLiteral("-shm")}) {
    if (!QFileInfo::exists(legacy + suffix)) continue;
    QFile::remove(target + suffix);
    if (!QFile::copy(legacy + suffix, target + suffix)) {
      rollback();
      std::cerr << "[WeakKey] Migration failed; using the 1.x database in place.\n";
      return legacy;
    }
    copied << target + suffix;
  }
  const QString staging = target + QStringLiteral(".migrating");
  QFile::remove(staging);
  if (!QFile::copy(legacy, staging) || !QFile::rename(staging, target)) {
    QFile::remove(staging);
    rollback();
    std::cerr << "[WeakKey] Migration failed; using the 1.x database in place.\n";
    return legacy;
  }
  copied << target;
  for (const auto& file : copied) {
    QFile(file).setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  }
  std::cerr << "[WeakKey] Migrated practice history from " << legacy.toStdString() << '\n';
  return target;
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
  parser.addOption(smokeOpt);
  parser.addOption(dbOpt);
  parser.addOption(importOpt);
  parser.addOption(themeOpt);
  parser.addOption(langOpt);
  parser.addOption(shotsOpt);
  parser.process(app);

  const bool exerciseViews = parser.isSet(smokeOpt) || parser.isSet(shotsOpt);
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
    dbPath = exerciseViews ? QStringLiteral(":memory:") : migrateLegacyDatabase(defaultDatabasePath());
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
        !visit(2, QStringLiteral("04_stats_letters_light.png")) ||
        !visit(3, QStringLiteral("05_stats_bigrams_light.png")) ||
        !visit(4, QStringLiteral("06_stats_errors_light.png")) ||
        !visit(5, QStringLiteral("07_stats_records_light.png"))) return 1;

    // Hot language switch round-trip on a live window (no rebuild, no session restart).
    const auto original = i18n.language();
    for (const auto lang : {weakkey::ui::Language::Chinese, weakkey::ui::Language::English}) {
      i18n.setLanguage(lang, /*persist=*/false);
      if (!visit(0, QString()) || !visit(-1, QString())) return 1;
    }
    i18n.setLanguage(original, /*persist=*/false);
    pumpUiEvents();

    if (capture) {
      if (!DetailCapture().capture(window, directory.filePath(QStringLiteral("08_detail_dialog_light.png")))) {
        std::cerr << "[WeakKey] Detail dialog capture failed or timed out.\n";
        return 1;
      }
      applyTheme(weakkey::core::ThemeMode::Dark);
      if (!visit(-1, QStringLiteral("09_practice_dark.png")) ||
          !visit(2, QStringLiteral("10_stats_letters_dark.png"))) return 1;
      // Minimum-width English toolbar must fit without clipping.
      applyTheme(weakkey::core::ThemeMode::Light);
      i18n.setLanguage(weakkey::ui::Language::English, /*persist=*/false);
      window.resize(window.minimumWidth(), 620);
      if (!visit(-1, QStringLiteral("11_practice_min_width_en.png")) ||
          !visit(0, QStringLiteral("12_stats_min_width_en.png"))) return 1;
      i18n.setLanguage(weakkey::ui::Language::Chinese, /*persist=*/false);
      if (!visit(-1, QStringLiteral("13_practice_min_width_zh.png"))) return 1;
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
