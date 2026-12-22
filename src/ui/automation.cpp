#include "ui/automation.hpp"

#include "core/types.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/dialogs/lexicon_manager_dialog.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_manager.hpp"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFileInfo>
#include <QObject>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <iostream>

namespace weakkey::ui {

namespace {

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
  bool capture(MainWindow& window, const QString& path, const QString& selectBankId = {}) {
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
      dialog_ = qobject_cast<LexiconManagerDialog*>(object);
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
  QPointer<MainWindow> window_;
  QPointer<LexiconManagerDialog> dialog_;
  QString path_;
  QString selectBankId_;
  bool saved_ = false;
  bool timedOut_ = false;
};

class DetailCapture final : public QObject {
 public:
  bool capture(MainWindow& window, const QString& path) {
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
      dialog_ = qobject_cast<DetailDialog*>(object);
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
  QPointer<DetailDialog> dialog_;
  QString path_;
  bool saved_ = false;
  bool timedOut_ = false;
};

}  // namespace

int captureSamples(QApplication& app, MainWindow& window, const QString& outDir) {
  auto& i18n = I18n::instance();
  if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
    std::cerr << "[WeakKey] Cannot create v3 sample directory: " << outDir.toStdString() << '\n';
    return 1;
  }
  const QDir dir(outDir);
  const auto applyTheme = [&](weakkey::core::ThemeMode mode) {
    auto& theme = ThemeManager::instance();
    theme.setThemeMode(mode);
    theme.applyToApplication(&app);
    pumpUiEvents(6);
  };

  i18n.setLanguage(Language::Chinese, /*persist=*/false);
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

int exerciseViews(QApplication& app, MainWindow& window, const std::optional<QString>& shotsDir) {
  auto& i18n = I18n::instance();
  const bool capture = shotsDir.has_value();
  const QString output = shotsDir.value_or(QString());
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
    auto& theme = ThemeManager::instance();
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
  for (const auto lang : {Language::Chinese, Language::English}) {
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
    i18n.setLanguage(Language::English, /*persist=*/false);
    window.resize(window.minimumWidth(), 620);
    if (!visit(-1, QStringLiteral("10_practice_min_width_en.png")) ||
        !visit(0, QStringLiteral("11_stats_min_width_en.png"))) return 1;
    i18n.setLanguage(Language::Chinese, /*persist=*/false);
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

}  // namespace weakkey::ui
