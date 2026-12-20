#include "test_support.hpp"
#include "ui/demo_data.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/records_table_model.hpp"
#include "ui/theme_manager.hpp"
#include "ui/views/stats_view.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QApplication>
#include <QFile>
#include <QListWidget>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QWheelEvent>

#include <array>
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
  auto* restart = window.findChild<QPushButton*>(QStringLiteral("tbSegLeft"));
  auto* next = window.findChild<QPushButton*>(QStringLiteral("tbSegRight"));
  require(restart && next, "toolbar buttons");
  for (const int width : {1280, 900, 1280}) {
    window.resize(width, 820);
    settle();
    require(window.width() == width, "toolbar minimum width");
    require(restart->text() == (width == 900 ? QStringLiteral("Esc") : L("Restart Esc", "重来 Esc")), "restart");
    require(next->text() == (width == 900 ? QStringLiteral("Tab") : L("Next Tab", "换组 Tab")), "next");
    for (auto* button : {restart, next}) {
      require(button->fontMetrics().horizontalAdvance(button->text()) + 16 <= button->width(), "button clipping");
    }
  }
}

void checkFilteredFocus() {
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
  QApplication app(argc, argv);
  QTemporaryDir settings;
  require(settings.isValid(), "isolated settings");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
  QApplication::setOrganizationName(QStringLiteral("WeakKeyTest"));
  checkDemo();
  MainWindow window(std::make_unique<weakkey::storage::InMemorySessionRepository>(), {});
  window.show();
  window.enterDemoMode();
  checkFilteredFocus();
  for (const auto language : {Language::English, Language::Chinese}) {
    I18n::instance().setLanguage(language, false);
    window.switchToPracticeView();
    checkToolbar(window);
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
