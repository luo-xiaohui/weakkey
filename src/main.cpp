#include "core/types.hpp"
#include "storage/sqlite_repository.hpp"
#include "ui/automation.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"

#include <QApplication>
#include <QColorSpace>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QSurfaceFormat>
#include <QTemporaryDir>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#elif defined(Q_OS_MACOS)
#include <stdio.h>
#else
#include <unistd.h>
#endif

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

  if (parser.isSet(v3SamplesOpt)) return weakkey::ui::captureSamples(app, window, parser.value(v3SamplesOpt));
  if (exerciseViews) {
    return weakkey::ui::exerciseViews(app, window,
                                      parser.isSet(shotsOpt) ? std::optional(parser.value(shotsOpt)) : std::nullopt);
  }

  window.show();
  return app.exec();
} catch (const std::exception& error) {
  std::cerr << "[WeakKey] " << error.what() << '\n';
  return 1;
}
