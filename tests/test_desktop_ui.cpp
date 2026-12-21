#include "test_support.hpp"
#include "ui/demo_data.hpp"
#include "ui/display_formatter.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/records_table_model.hpp"
#include "ui/theme_manager.hpp"
#include "ui/views/practice_view.hpp"
#include "ui/views/stats_view.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/trend_chart.hpp"
#include "ui/widgets/typing_canvas.hpp"

#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>

#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace {

using weakkey::test::require;
using namespace weakkey::ui;

void settle() {
  for (int pass = 0; pass < 6; ++pass) QApplication::processEvents();
}

template <class Widget>
Widget* visibleChild(QWidget& parent) {
  for (auto* child : parent.findChildren<Widget*>()) {
    if (child->isVisible()) return child;
  }
  throw std::runtime_error("missing visible widget");
}

void checkDemo() {
  constexpr int64_t now = 1800000000000;
  const auto sessions = buildDemoSessions(now);
  QFile file(QStringLiteral(":/demo/ui_demo.json"));
  require(file.open(QIODevice::ReadOnly), "demo resource");
  auto parsed = weakkey::storage::BackupCodec::parseBackupJson(file.readAll().toStdString());
  require(parsed.ok() && parsed.sessions.size() == 26 && sessions.size() == 26, "26 demo rounds");
  const auto offset = sessions.back().startedAtMs - parsed.sessions.back().startedAtMs;
  for (auto& session : parsed.sessions) session.startedAtMs += offset;
  require(sessions == parsed.sessions, "demo content and relative timestamps");
  const auto duration = weakkey::core::MetricsEngine::computeSummary(sessions.back()).durationMs;
  require(sessions.back().startedAtMs + duration == now - 25 * 60000, "demo end time");
}

void checkToolbar(MainWindow& window) {
  auto* bar = window.findChild<QFrame*>(QStringLiteral("topToolbar"));
  auto* nav = window.findChild<QFrame*>(QStringLiteral("navSeg"));
  auto* restart = window.findChild<QPushButton*>(QStringLiteral("tbSegLeft"));
  auto* next = window.findChild<QPushButton*>(QStringLiteral("tbSegRight"));
  require(bar && nav && restart && next, "toolbar buttons");
  for (const int width : {1280, 1080, 1079, 900, 1280}) {
    window.resize(width, 820);
    settle();
    require(window.width() == width, "toolbar minimum width");
    require(bar->height() == 50 && tokens::kControlHeight == 30, "toolbar dimensions");
    auto checkControl = [bar, width](QWidget* control) {
      require(control && control->height() == tokens::kControlHeight, "toolbar control height");
      const QRect bounds(control->mapTo(bar, QPoint()), control->size());
      if (!(bar->rect().contains(bounds) && std::abs(bounds.center().y() - bar->rect().center().y()) <= 1)) {
        std::fprintf(stderr, "toolbar misalignment: winW=%d ctrl=%s bounds=(%d,%d %dx%d) bar=(%d,%d %dx%d)\n",
                     width, control->objectName().toUtf8().constData(),
                     bounds.x(), bounds.y(), bounds.width(), bounds.height(),
                     bar->rect().x(), bar->rect().y(), bar->rect().width(), bar->rect().height());
        require(false, "toolbar alignment");
      }
    };
    for (auto* combo : bar->findChildren<QComboBox*>()) checkControl(combo);
    checkControl(bar->findChild<QSpinBox*>());
    checkControl(nav);
    checkControl(restart->parentWidget());
    for (auto* button : bar->findChildren<QPushButton*>()) {
      if (!button->property("navSegBtn").toBool()) checkControl(button);
    }
    const auto segments = nav->findChildren<QPushButton*>();
    require(segments.size() == 2 && segments.first()->width() == segments.last()->width(), "equal navigation");
    require(restart->text() == (width < 1080 ? QStringLiteral("Esc") : L("Restart Esc", "重来 Esc")), "restart");
    require(next->text() == (width < 1080 ? QStringLiteral("Tab") : L("Next Tab", "换组 Tab")), "next");
    for (auto* button : {restart, next}) {
      require(button->sizeHint().width() <= button->width(), "keycap clipping");
      const QString key = button == restart ? QStringLiteral("Esc") : QStringLiteral("Tab");
      const QString label = button->text().chopped(key.size()).trimmed();
      const QFontMetrics km(ThemeManager::monoFont(11, QFont::Medium), button);
      const int need = km.horizontalAdvance(key) + 8 + 12 +
                       (label.isEmpty() ? 0 : button->fontMetrics().horizontalAdvance(label) + 5);
      require(need <= button->width(), "button clipping");
    }
  }
}

void checkMistakes(MainWindow& window, weakkey::storage::ISessionRepository& repo) {
  I18n::instance().setLanguage(Language::English, false);
  settle();
  auto* practice = visibleChild<PracticeView>(window);
  auto* canvas = visibleChild<TypingCanvasWidget>(*practice);
  const auto key = [practice](int code, const QString& text = {}) {
    QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, text);
    QApplication::sendEvent(practice, &press);
  };
  key(Qt::Key_Slash, QStringLiteral("/"));
  require(canvas->wrongCharHint() == QStringLiteral("/"), "printable mistake");
  key(Qt::Key_Space, QStringLiteral(" "));
  require(canvas->wrongCharHint() == QStringLiteral("␣"), "latest mistake is a visible space");
  auto* display = window.findChild<QPushButton*>(QStringLiteral("displayBtn"));
  require(display, "display button");
  display->click();
  settle();
  auto* card = window.findChild<QFrame*>(QStringLiteral("displayPopoverCard"));
  require(card && card->isVisible(), "display popover");
  auto* toggle = card->findChild<QAbstractButton*>(QStringLiteral("wrongCharHint"));
  require(toggle && toggle->isChecked(), "typed mistake switch defaults on");
  for (auto lang : {Language::English, Language::Chinese}) {
    I18n::instance().setLanguage(lang, false);
    settle();
    QStringList labels;
    for (auto* label : card->findChildren<QLabel*>()) labels << label->text();
    require(toggle->isVisible() && labels.contains(L("Show typed mistake", "显示错打字符")) &&
            labels.contains(L("Show the wrong key pressed above the current character",
                              "按错时在字符上方显示实际按下的键")), "live switch translation");
  }
  toggle->click();
  require(!repo.loadSettings().wrongCharHint && canvas->wrongCharHint().isEmpty(), "hide and save mid-round");
  toggle->click();
  require(repo.loadSettings().wrongCharHint && canvas->wrongCharHint() == QStringLiteral("␣"),
          "restore current mistake without restarting");
  card->window()->close();
  settle();
  key(Qt::Key_Backspace);
  require(canvas->wrongCharHint().isEmpty(), "backspace dismisses mistake");
  for (auto code : {Qt::Key_Escape, Qt::Key_Tab}) {
    key(Qt::Key_Slash, QStringLiteral("/"));
    require(!canvas->wrongCharHint().isEmpty(), "mistake before restart or next");
    key(code);
    require(canvas->wrongCharHint().isEmpty(), "restart and next clear mistake");
  }
  auto custom = repo.loadSettings();
  custom.mode = weakkey::core::Mode::Custom;
  practice->setCustomTextRequest({"abcdefghijkl"});
  practice->refreshSettings(custom);
  key(Qt::Key_X, QStringLiteral("x"));
  require(canvas->wrongCharHint() == QStringLiteral("x"), "custom text mistake");
  key(Qt::Key_A, QStringLiteral("a"));
  require(canvas->wrongCharHint().isEmpty(), "correct retry clears mistake");
  for (const auto ch : QStringLiteral("bcdefghijk")) key(ch.toUpper().unicode(), QString(ch));
  key(Qt::Key_X, QStringLiteral("x"));
  require(canvas->wrongCharHint() == QStringLiteral("x"), "last target mistake");
  key(Qt::Key_L, QStringLiteral("l"));
  require(canvas->wrongCharHint().isEmpty(), "last correct retry clears mistake on completion");
  practice->refreshSettings(repo.loadSettings());
}

void checkHintPainting() {
  TypingCanvasWidget canvas([] { return 0.0; }, nullptr);
  QFont typingFont = ThemeManager::monoFont(26, QFont::Normal);
  typingFont.setLetterSpacing(QFont::PercentageSpacing, 101.0);
  const QFontMetricsF fm(typingFont);
  const double lineHeight = 48.0;
  const double baselineOff = (lineHeight + fm.ascent() - fm.descent()) / 2.0;
  const double boxTop = baselineOff - fm.ascent();
  const double boxBottom = baselineOff + fm.descent();
  const double cellWidth = std::max(1.0, fm.horizontalAdvance(QLatin1Char('M')));
  // Size the canvas to 22 columns regardless of platform font advance so an 18-char word fits on
  // line 0 and the second 18-char word wraps cleanly to line 1 (pos == 19).
  canvas.resize(static_cast<int>(std::ceil(cellWidth * 22.0)), canvas.sizeHint().height());
  const std::string word(18, 'g');
  canvas.setSessionData(word + " " + word, {}, weakkey::core::Mode::Letter, {}, false);
  for (const int pos : {0, 19}) {
    const auto render = [&](const QString& hint) {
      canvas.updateProgress(pos, {}, true, hint, false, true);
      return canvas.grab().toImage();
    };
    const auto off = render({});
    const auto on = render(QStringLiteral("j"));
    const double lineTop = 10.0 + (pos == 0 ? 0.0 : lineHeight);
    const double safeTop = pos == 0 ? 6.0 : (10.0 + boxBottom);
    const double safeBottom = lineTop + boxTop;
    const auto dpr = on.devicePixelRatio();
    int changed = 0;
    for (int y = 0; y < on.height(); ++y) {
      for (int x = 0; x < on.width(); ++x) {
        if (off.pixel(x, y) == on.pixel(x, y)) continue;
        require(y >= (safeTop - 1.0) * dpr && y <= (safeBottom + 1.0) * dpr && x < (cellWidth + 8.0) * dpr,
                "hint fits above target, clear of previous descenders");
        if (qRed(on.pixel(x, y)) > qGreen(on.pixel(x, y))) ++changed;
      }
    }
    require(changed > 3, "superscript paints visible red ink");
  }
}

void checkFilteredFocus() {
  // No local records: the badge must still represent the unfiltered history.
  DetailDialog::FocusMap global;
  global["th"].status = weakkey::core::FocusState::Rest;
  DetailDialog detail(false, QStringLiteral("th"), {}, {}, {}, {}, {}, global);
  const auto badge = fmt::focusState(weakkey::core::FocusState::Rest);
  bool found = false;
  for (auto* label : detail.findChildren<QLabel*>()) {
    if (label->text().contains(badge) && label->text().contains(QStringLiteral(">th<"))) found = true;
  }
  require(found, "detail uses global focus state independently of filtered metrics");
  ScatterPlotWidget chart;
  chart.resize(680, 320);
  ScatterDatum point;
  point.key = QStringLiteral("e");
  point.isAutoRecommended = true;
  point.xMs = 10;
  point.yErrPct = 1;
  for (bool pinnedOutsideFilter : {false, true}) {
    chart.setData({point}, {}, pinnedOutsideFilter);
    const auto image = chart.grab().toImage();
    const auto orange = ThemeManager::instance().palette().accent.rgb();
    int pixels = 0;
    for (int row = image.height() / 8; row < image.height(); ++row) {
      for (int column = 0; column < image.width(); ++column) {
        if (image.pixel(column, row) == orange) ++pixels;
      }
    }
    require(pinnedOutsideFilter ? pixels == 0 : pixels > 60, "filtered manual focus overrides automatic dots");
  }
}

void checkFocus(MainWindow& window, int tab) {
  window.switchToStatsTab(tab);
  settle();
  auto* plot = visibleChild<ScatterPlotWidget>(window);
  auto* table = visibleChild<QTableWidget>(window);
  auto* scroll = visibleChild<QScrollArea>(window)->verticalScrollBar();
  scroll->setValue(36);
  settle();
  const auto position = [&] {
    return std::array{plot->mapTo(&window, QPoint()).y(), table->mapTo(&window, QPoint()).y(), scroll->value()};
  };
  const auto before = position();
  require(scroll->value() > 0, "focus test needs a scrolled page");
  require(table->columnCount() == 9 && table->rowCount() >= 5, "focus table");
  for (const int row : {0, 0, 0, 1, 2, 3, 4}) {
    table->cellClicked(row, 8);
    settle();
    require(position() == before, "focus toggle moved plot or table");
  }
  require(table->item(0, 8)->text() == L("+ Pin", "+ 专练"), "oldest pin evicted");
  require(table->item(4, 8)->text() == L("Pinned ×", "已选 ×"), "newest pin selected");
  for (auto* button : plot->parentWidget()->findChildren<QPushButton*>()) {
    if (button->isVisible() && button->text() == L("Clear", "清空")) {
      button->click();
      settle();
      require(position() == before, "clear moved plot or table");
      require(table->item(4, 8)->text() == L("+ Pin", "+ 专练"), "clear failed");
      return;
    }
  }
  throw std::runtime_error("missing clear button");
}

void checkDetailClick(QWidget* viewport, const QPoint& pos, const QString& expected) {
  const auto send = [&](QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent event(type, pos, viewport->mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(viewport, &event);
  };
  send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
  require(viewport->cursor().shape() == Qt::PointingHandCursor, "expected letter link cursor");
  QString title;
  bool timedOut = false;
  QElapsedTimer elapsed;
  elapsed.start();
  QTimer closer;
  closer.setInterval(10);
  QObject::connect(&closer, &QTimer::timeout, [&] {
    if (auto* dialog = qobject_cast<DetailDialog*>(QApplication::activeModalWidget())) {
      title = dialog->windowTitle();
      closer.stop();
      dialog->reject();
    } else if (elapsed.elapsed() > 3000) {
      timedOut = true;
      closer.stop();
      if (auto* modal = QApplication::activeModalWidget()) modal->close();
    }
  });
  closer.start();
  send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
  send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
  closer.stop();
  require(!timedOut, "detail dialog timeout");
  require(title == L("Letter · %1", "字母详情 · %1").arg(expected), "opens expected letter detail");
}

void checkErrors(MainWindow& window) {
  window.switchToStatsTab(4);
  settle();
  auto* stats = visibleChild<StatsView>(window);
  auto* range = stats->findChild<QComboBox*>(QStringLiteral("statsRange"));
  auto* count = stats->findChild<QLabel*>(QStringLiteral("filterCount"));
  require(range && count && count->text() == L("26 sessions", "26 组"), "full count");
  const auto setRange = [range](weakkey::core::StatsRange value) {
    const int idx = range->findData(static_cast<int>(value));
    require(idx >= 0, "missing stats range item");
    range->setCurrentIndex(idx);
    settle();
  };
  setRange(weakkey::core::StatsRange::Last10Sessions);
  require(count->text() == L("10 / 26 sessions", "10 / 26 组"), "filtered count");
  auto* matrix = stats->findChild<QTableWidget*>(QStringLiteral("confusionMatrix"));
  auto* pairs = stats->findChild<QTableWidget*>(QStringLiteral("confusionPairs"));
  require(matrix && pairs && matrix->isVisible() && pairs->isVisible(), "errors tables");
  for (auto* table : {matrix, pairs}) {
    int row = 0;
    QString key;
    for (; row < table->rowCount(); ++row) {
      const auto* item = table == matrix ? table->verticalHeaderItem(row) : table->item(row, 0);
      require(item != nullptr, "missing error item");
      key = item->text().section(QStringLiteral(" → "), 0, 0);
      if (key.size() == 1 && key.front().isLetter()) break;
    }
    require(row < table->rowCount(), "demo includes expected letters");
    if (table == matrix) {
      auto* header = table->verticalHeader();
      const int y = header->sectionViewportPosition(row) + header->sectionSize(row) / 2;
      checkDetailClick(header->viewport(), QPoint(header->width() / 2, y), key);
    } else {
      auto* cell = table->item(row, 1);
      require(cell != nullptr, "missing pair cell");
      table->scrollToItem(cell);
      settle();
      checkDetailClick(table->viewport(), table->visualItemRect(cell).center(), key);
    }
    require(stats->currentTab() == 4 && count->text() == L("10 / 26 sessions", "10 / 26 组"),
            "detail preserves errors tab and filters");
  }
  setRange(weakkey::core::StatsRange::Last30Sessions);
  require(count->text() == L("26 sessions", "26 组"), "filter covering all sessions keeps simple count");
  setRange(weakkey::core::StatsRange::All);
}

void checkTrend(MainWindow& window) {
  window.switchToStatsTab(1);
  settle();
  auto* chart = visibleChild<TrendChartWidget>(window);
  const QPointF center = chart->rect().center();
  const auto wheel = [&](QPoint pixels, QPoint angle, Qt::ScrollPhase phase) {
    QWheelEvent event(center, chart->mapToGlobal(center), pixels, angle, Qt::NoButton, Qt::NoModifier, phase, false);
    QApplication::sendEvent(chart, &event);
  };
  const auto gesture = [&](Qt::NativeGestureType type, double value) {
    QNativeGestureEvent event(type, QPointingDevice::primaryPointingDevice(), 2, center, center,
                              chart->mapToGlobal(center), value, {});
    QApplication::sendEvent(chart, &event);
  };
  wheel({0, 1}, {}, Qt::ScrollBegin);
  require(chart->isZoomed(), "single pixel zoom");
  wheel({}, {}, Qt::ScrollEnd);
  chart->resetZoom();
  gesture(Qt::BeginNativeGesture, 0);
  gesture(Qt::ZoomNativeGesture, 0.5);
  require(chart->isZoomed(), "native pinch");
  wheel({0, -500}, {}, Qt::NoScrollPhase);
  require(chart->isZoomed(), "duplicate wheel during pinch");
  gesture(Qt::EndNativeGesture, 0);
  wheel({100, 0}, {}, Qt::ScrollBegin);
  wheel({1, -500}, {}, Qt::ScrollUpdate);
  require(chart->isZoomed(), "horizontal pan axis lock");
  wheel({}, {}, Qt::ScrollEnd);
  wheel({0, -500}, {}, Qt::NoScrollPhase);
  require(!chart->isZoomed(), "scroll out");
  wheel({}, {0, 120}, Qt::NoScrollPhase);
  require(chart->isZoomed(), "mouse wheel");
}

void checkRecords(MainWindow& window) {
  window.switchToStatsTab(5);
  settle();
  auto* view = visibleChild<QTableView>(window);
  auto* stats = visibleChild<StatsView>(window);
  require(view->model()->rowCount() == 26 && view->rowHeight(0) == 32, "continuous records");
  const auto id = view->model()->index(13, 0).data(Qt::UserRole).toString();
  stats->jumpToRecord(id);
  settle();
  require(view->currentIndex().row() == 13, "jump to record");
  auto* scroll = view->verticalScrollBar();
  scroll->setValue(75);
  stats->deleteSessionRequested(id);
  settle();
  require(view->model()->rowCount() == 25 && scroll->value() == 75, "scroll after delete");
  require(view->currentIndex().row() == 13, "adjacent selection after delete");
  RecordsTableModel model;
  std::vector<weakkey::core::SessionRecord> history(10000);
  history.front().id = "oldest";
  model.setSessions(history, {});
  require(model.rowCount() == 10000 && model.rowForId(QStringLiteral("oldest")) == 9999, "large history");
}

void checkWideStatsLayout(MainWindow& window) {
  window.resize(1920, 900);
  window.switchToStatsTab(2);
  settle();
  auto* brand = window.findChild<QPushButton*>(QStringLiteral("brandBtn"));
  auto* nav = window.findChild<QListWidget*>(QStringLiteral("statsNav"));
  auto* plot = visibleChild<ScatterPlotWidget>(window);
  require(brand && nav && plot, "wide stats widgets");
  const int brandX = brand->mapTo(&window, QPoint(0, 0)).x();
  const int navX = nav->mapTo(&window, QPoint(0, 0)).x();
  require(std::abs(navX - brandX) <= 6, "stats sidebar stays flush-left aligned with brand on wide windows");
  require(plot->width() > 1400, "stats content expands fluidly beyond 1280px");
}

}

int main(int argc, char** argv) try {
  QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
  QApplication app(argc, argv);
  QTemporaryDir settings;
  require(settings.isValid(), "isolated settings");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
  QApplication::setOrganizationName(QStringLiteral("WeakKeyTest"));
  I18n::instance().setLanguage(Language::English, false);
  I18n::applyPlatformFont();
  app.setWindowIcon(appIcon());
  checkDemo();
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  MainWindow window(std::move(repo), {});
  window.show();
  checkMistakes(window, storage);
  checkHintPainting();
  window.enterDemoMode();
  checkFilteredFocus();
  for (const auto language : {Language::English, Language::Chinese}) {
    I18n::instance().setLanguage(language, false);
    window.switchToPracticeView();
    checkToolbar(window);
    checkErrors(window);
    for (const int width : {900, 1280}) {
      window.resize(width, 820);
      checkFocus(window, 2);
      checkFocus(window, 3);
    }
  }
  checkTrend(window);
  checkWideStatsLayout(window);
  checkRecords(window);
  window.exitDemoMode();
  require(!window.hasHistory(), "demo isolation");
  return 0;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
