#include "core/types.hpp"
#include "storage/sqlite_repository.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"

#include <QApplication>
#include <QColor>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QIcon>
#include <QObject>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPointF>
#include <QPointer>
#include <QRectF>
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

QString defaultDatabasePath() {
  const auto location = [](QStandardPaths::StandardLocation kind) {
    const auto directory = QStandardPaths::writableLocation(kind);
    return directory.isEmpty() ? QString{} : QDir(directory).filePath(QStringLiteral("weakkey.sqlite3"));
  };
  const auto previous = location(QStandardPaths::AppDataLocation);
#ifdef Q_OS_WIN
  const auto local = location(QStandardPaths::AppLocalDataLocation);
  const QFileInfo localFile(local);
  if (QFileInfo(previous).isFile() && (!localFile.exists() || (localFile.isFile() && localFile.size() == 0))) {
    return previous;
  }
  return local;
#else
  return previous;
#endif
}

void applyPlatformFont() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#ifdef Q_OS_WIN
  const QStringList preferred{QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI")};
#else
  const QStringList preferred{QStringLiteral("PingFang SC")};
#endif
  const auto available = QFontDatabase::families();
  for (const auto& family : preferred) {
    if (!available.contains(family)) continue;
    auto font = QApplication::font();
    font.setFamily(family);
    QApplication::setFont(font);
    break;
  }
#endif
}

QIcon buildWeakKeyIcon() {
  QIcon icon;
  for (int sz : {64, 128, 256, 512}) {
    QPixmap pm(sz, sz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const double pad = sz * 0.06;
    const double s = sz - 2.0 * pad;
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#e8892f"));
    p.drawRoundedRect(QRectF(pad, pad, s, s), s * (7.0 / 32.0), s * (7.0 / 32.0));

    QPainterPath w;
    auto pt = [&](double x, double y) { return QPointF(pad + s * (x / 32.0), pad + s * (y / 32.0)); };
    w.moveTo(pt(7, 10));
    w.lineTo(pt(11, 22));
    w.lineTo(pt(16, 13));
    w.lineTo(pt(21, 22));
    w.lineTo(pt(25, 10));
    QPen pen(Qt::white, s * (3.0 / 32.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPath(w);
    icon.addPixmap(pm);
  }
  return icon;
}

} // namespace

int main(int argc, char* argv[]) try {
  QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
  QApplication app(argc, argv);
  QApplication::setApplicationVersion(QStringLiteral(WEAKKEY_VERSION));
  applyPlatformFont();
  QApplication::setApplicationName(QStringLiteral("WeakKey"));
  QApplication::setOrganizationName(QStringLiteral("WeakKeyNative"));
  QApplication::setApplicationDisplayName(QStringLiteral("WeakKey"));
  app.setWindowIcon(buildWeakKeyIcon());

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("WeakKey Native — Adaptive Typing Trainer"));
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption smokeOpt(QStringLiteral("smoke-test"), QStringLiteral("Exercise all views and exit"));
  parser.addOption(smokeOpt);

  const QCommandLineOption dbOpt(
      QStringLiteral("db"), QStringLiteral("Custom SQLite database path"), QStringLiteral("path"));
  const QCommandLineOption importOpt(
      QStringLiteral("import"), QStringLiteral("Import a WeakKey backup JSON at startup"), QStringLiteral("json_path"));
  const QCommandLineOption themeOpt(
      QStringLiteral("theme"), QStringLiteral("Override theme (light|dark|auto)"), QStringLiteral("mode"));
  const QCommandLineOption shotsOpt(
      QStringLiteral("capture-shots"), QStringLiteral("Render and save UI screenshots into directory"), QStringLiteral("dir"));

  parser.addOption(dbOpt);
  parser.addOption(importOpt);
  parser.addOption(themeOpt);
  parser.addOption(shotsOpt);
  parser.process(app);

  const bool exerciseViews = parser.isSet(smokeOpt) || parser.isSet(shotsOpt);
  const bool automated = exerciseViews || parser.isSet(importOpt);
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
  }

  QString dbPath = parser.value(dbOpt);
  if (!parser.isSet(dbOpt)) {
    dbPath = parser.isSet(smokeOpt) && !parser.isSet(importOpt) && !parser.isSet(shotsOpt)
        ? QStringLiteral(":memory:") : defaultDatabasePath();
  }
  std::unique_ptr<weakkey::storage::ISessionRepository> repo;
  QString sqliteFallbackWarning;
  try {
    if (dbPath.isEmpty()) throw std::runtime_error("数据库路径为空");
    const QString directory = QFileInfo(dbPath).absolutePath();
    if (!QDir().mkpath(directory)) {
      throw std::runtime_error("无法创建数据库目录：" + directory.toStdString());
    }
    repo = std::make_unique<weakkey::storage::SqliteSessionRepository>(dbPath.toStdString());
  } catch (const std::exception& ex) {
    if (automated) throw;
    const QString errMsg = QString::fromUtf8(ex.what());
    std::cerr << "[WeakKey] Failed to open SQLite repository: " << ex.what()
              << " — falling back to in-memory repository.\n";
    sqliteFallbackWarning =
        QStringLiteral("无法打开本地 SQLite 数据库（%1），当前已降级为内存模式，关闭应用后数据将不会保留。")
            .arg(errMsg);
    repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  }

  weakkey::ui::MainWindow window(std::move(repo), dbPath);
  if (!sqliteFallbackWarning.isEmpty()) {
    window.setStorageWarning(sqliteFallbackWarning);
  }

  if (parser.isSet(importOpt)) {
    QString msg;
    const QString importPath = parser.value(importOpt);
    if (!window.importBackupFile(importPath, &msg)) {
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
      return window.isVisible() && (!capture || saveWidgetShot(window, directory.filePath(file)));
    };
    const auto applyTheme = [&](weakkey::core::ThemeMode mode) {
      auto& theme = weakkey::ui::ThemeManager::instance();
      theme.setThemeMode(mode);
      theme.applyToApplication(&app);
    };
    window.setWindowState(Qt::WindowNoState);
    window.resize(1280, 820);
    window.show();
    if (capture) applyTheme(weakkey::core::ThemeMode::Light);
    if (!visit(-1, QStringLiteral("01_practice_light.png")) ||
        !visit(0, QStringLiteral("02_stats_overview_light.png")) ||
        !visit(1, QStringLiteral("03_stats_trend_light.png")) ||
        !visit(2, QStringLiteral("04_stats_letters_light.png")) ||
        !visit(3, QStringLiteral("05_stats_bigrams_light.png")) ||
        !visit(4, QStringLiteral("06_stats_errors_light.png")) ||
        !visit(5, QStringLiteral("07_stats_records_light.png"))) return 1;
    if (capture) {
      if (!DetailCapture().capture(window, directory.filePath(QStringLiteral("08_detail_dialog_light.png")))) {
        std::cerr << "[WeakKey] Detail dialog capture failed or timed out.\n";
        return 1;
      }
      applyTheme(weakkey::core::ThemeMode::Dark);
      if (!visit(-1, QStringLiteral("09_practice_dark.png")) ||
          !visit(2, QStringLiteral("10_stats_letters_dark.png"))) return 1;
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
