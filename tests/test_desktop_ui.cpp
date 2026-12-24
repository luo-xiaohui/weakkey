#include "test_support.hpp"
#include "core/pinyin_tables.hpp"
#include "core/wordlist_codec.hpp"
#include "core/typing_controller.hpp"
#include <QUrl>
#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "ui/demo_data.hpp"
#include "ui/display_formatter.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/dialogs/data_dialog.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/dialogs/lexicon_import_dialog.hpp"
#include "ui/dialogs/lexicon_manager_dialog.hpp"
#include "ui/i18n.hpp"
#include "ui/main_window.hpp"
#include "ui/records_table_model.hpp"
#include "ui/text_decoding.hpp"
#include "ui/theme_manager.hpp"
#include "ui/views/practice_view.hpp"
#include "ui/views/stats_view.hpp"
#include "ui/widgets/deck_picker_popover.hpp"
#include "ui/widgets/keyboard_heatmap.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/shift_diagnostics_card.hpp"
#include "ui/widgets/mini_sparkline.hpp"
#include "ui/widgets/trend_chart.hpp"
#include "ui/widgets/typing_canvas.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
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
#include <QSlider>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTextDocument>
#include <QThread>
#include <QTemporaryDir>

#include <algorithm>
#include <QTimer>
#include <QWheelEvent>

#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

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
  for (const int width : {1280, 1080, 1079, 900, window.minimumWidth(), 1280}) {
    window.resize(width, 820);
    settle();
    require(window.width() == width, "toolbar minimum width");
    require(bar->height() == 50 && tokens::kControlHeight == 30, "toolbar dimensions");
    auto checkControl = [bar, width](QWidget* control) {
      if (!control || !control->isVisibleTo(bar)) return;
      require(control->height() == tokens::kControlHeight, "toolbar control height");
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
    // Pairwise non-overlap check across all visible top-level toolbar controls.
    std::vector<std::pair<QString, QRect>> visibleControls;
    auto collect = [&](QWidget* w) {
      if (!w || !w->isVisibleTo(bar)) return;
      visibleControls.emplace_back(w->objectName(), QRect(w->mapTo(bar, QPoint()), w->size()));
    };
    collect(bar->findChild<QPushButton*>(QStringLiteral("brandBtn")));
    collect(bar->findChild<QPushButton*>(QStringLiteral("deckPickerBtn")));
    collect(bar->findChild<QComboBox*>(QStringLiteral("modeCombo")));
    collect(bar->findChild<QSpinBox*>(QStringLiteral("lenSpin")));
    collect(bar->findChild<QComboBox*>(QStringLiteral("targetAccCombo")));
    collect(restart->parentWidget());
    collect(nav);
    collect(bar->findChild<QPushButton*>(QStringLiteral("displayBtn")));
    collect(bar->findChild<QPushButton*>(QStringLiteral("dataBtn")));
    std::sort(visibleControls.begin(), visibleControls.end(),
              [](const auto& a, const auto& b) { return a.second.left() < b.second.left(); });
    for (std::size_t i = 1; i < visibleControls.size(); ++i) {
      const auto& prev = visibleControls[i - 1];
      const auto& curr = visibleControls[i];
      if (prev.second.right() >= curr.second.left()) {
        std::fprintf(stderr, "toolbar overlap: winW=%d %s(x=%d..%d) overlaps %s(x=%d..%d)\n",
                     width, prev.first.toUtf8().constData(), prev.second.left(), prev.second.right(),
                     curr.first.toUtf8().constData(), curr.second.left(), curr.second.right());
        require(false, "toolbar non-overlap");
      }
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
  static_assert(ScatterPlotWidget::mergeDistancePx == 21.0);
  weakkey::core::AggregateStats raw;
  auto& a = raw.letters['a'];
  a.sLatN = 3;
  a.sLatSum = 963;
  DetailDialog letter(true, QStringLiteral("a"), {}, {}, raw, {}, {}, {});
  const auto browsers = letter.findChildren<QTextBrowser*>();
  require(std::any_of(browsers.begin(), browsers.end(), [](auto* b) {
    return b->toPlainText().contains(QStringLiteral("321 ms"));
  }), "three word starts are visible in letter detail");
  // No local records: the badge must still represent the unfiltered history.
  DetailDialog::FocusMap global;
  global["th"].status = weakkey::core::FocusState::Rest;
  DetailDialog detail(false, QStringLiteral("th"), {}, {}, {}, {}, {}, global);
  auto* keyBadge = detail.findChild<QLabel*>(QStringLiteral("detailKeyBadge"));
  auto* stateBadge = detail.findChild<QLabel*>(QStringLiteral("detailStateBadge"));
  require(keyBadge && keyBadge->text() == QStringLiteral("th") &&
              stateBadge && !stateBadge->isHidden() &&
              (stateBadge->text().contains(QStringLiteral("Resting")) ||
               stateBadge->text().contains(QStringLiteral("休息中"))),
          "detail uses global focus state independently of filtered metrics");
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
  // 680 px chart, 610 px plot and 44.8 ms span. A label collision at 30 px
  // must not add a count to the right-hand dot. A real merge at 18 px must.
  const auto rightHalf = [&](double gap, const QString& label) {
    ScatterDatum a, b;
    a.key = QStringLiteral("zhuang");
    b.key = label;
    a.yErrPct = b.yErrPct = 1.5;
    a.impactSec = 2;
    b.impactSec = 1;
    b.xMs = -gap * 44.8 / 610;
    chart.setData({a,b}, {}, false);
    const auto img = chart.grab().toImage();
    return img.copy(img.width() * 355 / 680, 0, img.width() / 3, img.height());
  };
  const auto separate = rightHalf(30, QStringLiteral("a"));
  require(rightHalf(30, QStringLiteral("shuang")) == separate, "a long label alone cannot increment the count");
  require(rightHalf(18, QStringLiteral("shuang")) != separate, "a close dot increments the count");
}

void checkFocus(MainWindow& window, int subTab) {
  window.switchToStatsTab(2);
  settle();
  if (auto* subBtn = window.findChild<QPushButton*>(QStringLiteral("weaknessSub%1").arg(subTab))) {
    subBtn->click();
    settle();
  }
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
  require(table->columnCount() == 8 && table->rowCount() >= 5, "focus table");
  for (const int row : {0, 0, 0, 1, 2, 3, 4}) {
    table->cellClicked(row, 7);
    settle();
    require(position() == before, "focus toggle moved plot or table");
  }
  require(table->item(0, 7)->text() == L("+ Pin", "+ 专练"), "oldest pin evicted");
  require(table->item(4, 7)->text() == L("Pinned ×", "已选 ×"), "newest pin selected");
  QPushButton* restore = nullptr;  // Replaced buttons linger until the event loop deletes them.
  for (auto* button : window.findChildren<QPushButton*>(QStringLiteral("v3RestoreAutoBtn")))
    if (button->isVisible()) restore = button;
  require(restore, "missing button to go back to automatic");
  restore->click();
  settle();
  require(position() == before, "clear moved plot or table");
  require(table->item(4, 7)->text() == L("+ Pin", "+ 专练"), "clear failed");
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
  window.switchToStatsTab(3);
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
    require(stats->currentTab() == 3 && count->text() == L("10 / 26 sessions", "10 / 26 组"),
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
  window.switchToStatsTab(4);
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

void checkV3DeckPickerAndPractice(MainWindow& window, weakkey::storage::ISessionRepository& repo) {
  I18n::instance().setLanguage(Language::Chinese, false);
  window.switchToPracticeView();
  settle();

  auto* deckBtn = window.findChild<QPushButton*>(QStringLiteral("deckPickerBtn"));
  auto* modeCombo = window.findChild<QComboBox*>(QStringLiteral("modeCombo"));
  auto* lenSpin = window.findChild<QSpinBox*>(QStringLiteral("lenSpin"));
  auto* practice = visibleChild<PracticeView>(window);
  auto* canvas = visibleChild<TypingCanvasWidget>(*practice);
  require(deckBtn && modeCombo && lenSpin && canvas, "v3 practice widgets");
  require(deckBtn->width() >= 56 && deckBtn->width() <= tokens::kDeckCapsuleMaxWidth,
          "deck capsule width clamped to [56, 210]");
  require(!deckBtn->text().contains(QChar(0x25BE)), "deck capsule avoids Unicode down-triangle");
  require(modeCombo->count() == 5, "English offers five modes");
  require(!canvas->isRubyMode(), "english track uses standard canvas");

  // Open Deck Picker popover and switch to Quanpin.
  deckBtn->click();
  settle();
  auto* pop = window.findChild<DeckPickerPopover*>();
  require(pop && pop->isVisible(), "deck picker popover opens");
  emit pop->trackSelected(weakkey::v3::Track::ZhQuanpin);
  pop->close();
  settle();

  auto s = repo.loadSettings();
  require(s.track == "zh-quanpin" && s.schemeId == "quanpin", "quanpin track and scheme persisted");
  require(lenSpin->suffix().contains(QStringLiteral("字")), "chinese track length suffix uses chars");
  require(canvas->isRubyMode(), "quanpin track activates Ruby canvas");
  require(deckBtn->text().startsWith(QStringLiteral("全拼")), "deck capsule shows quanpin prefix");

  // Switch to Shuangpin (Xiaohe).
  deckBtn->click();
  settle();
  pop = window.findChild<DeckPickerPopover*>();
  require(pop && pop->isVisible(), "deck picker reopens for shuangpin");
  emit pop->trackSelected(weakkey::v3::Track::ZhShuangpin);
  pop->close();
  settle();

  s = repo.loadSettings();
  require(s.track == "zh-shuangpin" && s.schemeId == "xiaohe", "shuangpin defaults to xiaohe");
  require(canvas->isRubyMode(), "shuangpin track activates Ruby canvas");
  require(deckBtn->text().contains(QStringLiteral("小鹤")), "deck capsule shows shuangpin scheme");

  // Switch to Code (C/C++) and verify Code DisplayPopover has shift guide switch & zero Chinese controls.
  deckBtn->click();
  settle();
  pop = window.findChild<DeckPickerPopover*>();
  require(pop && pop->isVisible(), "deck picker reopens for code");
  emit pop->schemeSelected(weakkey::v3::SchemeId::CodeCpp);
  pop->close();
  settle();

  s = repo.loadSettings();
  require(s.track == "code" && s.schemeId == "code_cpp", "code cpp track and scheme persisted");
  require(!canvas->isRubyMode(), "code track uses monospace code canvas");
  require(deckBtn->text().contains(QStringLiteral("C++")), "deck capsule shows code language");
  if (QWidget* dpop = window.openDisplayPopoverForAutomation()) {
    settle();
    auto* shiftSw = dpop->findChild<QWidget*>(QStringLiteral("codeShiftGuideSwitch"));
    require(shiftSw && shiftSw->isVisible(), "code display popover shows opposite-hand Shift guide switch");
    dpop->close();
    settle();
  }

  // Switch back to English track.
  deckBtn->click();
  settle();
  pop = window.findChild<DeckPickerPopover*>();
  require(pop && pop->isVisible(), "deck picker reopens for english");
  emit pop->trackSelected(weakkey::v3::Track::En);
  pop->close();
  settle();

  s = repo.loadSettings();
  require(s.track == "en" && s.schemeId == "none", "back to english track");
  require(!canvas->isRubyMode(), "english track restores standard canvas");
}

void checkV3FiveTabStatsAndDetail() {
  I18n::instance().setLanguage(Language::Chinese, false);
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;

  // Save a custom sandbox Chinese word bank.
  weakkey::core::WordBankRecord sb;
  sb.id = "bank-sb-1";
  sb.hash = "hash-sb-1";
  sb.name = "测试沙盒词库";
  sb.lang = "zh";
  sb.kind = "list";
  sb.sandbox = true;
  sb.entries = {{"{\"word\":\"中国\",\"pinyin\":\"zhong guo\",\"weight\":1}"},
                {"{\"word\":\"开发\",\"pinyin\":\"kai fa\",\"weight\":1}"}};
  storage.saveWordBank(sb);

  auto makeKey = [](int pos, char ch, double dt, double ts) {
    weakkey::core::KeystrokeEvent e;
    e.pos = pos;
    e.target = ch;
    e.typed = static_cast<char32_t>(ch);
    e.ok = true;
    e.firstTry = true;
    e.dtMs = dt;
    e.latMs = dt;
    e.tsMs = ts;
    return e;
  };

  // Save 1 English session + 1 Quanpin session + 1 Shuangpin sandbox session.
  weakkey::core::SessionRecord enRec;
  enRec.id = "s-en-1";
  enRec.startedAtMs = 1700000001000;
  enRec.mode = weakkey::core::Mode::Letter;
  enRec.track = "en";
  enRec.schemeId = "none";
  enRec.text = "the quick";
  enRec.events = {makeKey(0, 't', 120, 120), makeKey(1, 'h', 110, 230), makeKey(2, 'e', 100, 330)};
  storage.saveSession(enRec);

  weakkey::core::SessionRecord qpRec;
  qpRec.id = "s-qp-1";
  qpRec.startedAtMs = 1700000002000;
  qpRec.mode = weakkey::core::Mode::Letter;
  qpRec.track = "zh-quanpin";
  qpRec.schemeId = "quanpin";
  qpRec.text = "zhongguo";
  qpRec.displayText = "中国";
  qpRec.events = {makeKey(0, 'z', 150, 150), makeKey(1, 'h', 140, 290), makeKey(2, 'o', 130, 420)};
  storage.saveSession(qpRec);

  weakkey::core::SessionRecord spRec;
  spRec.id = "s-sp-1";
  spRec.startedAtMs = 1700000003000;
  spRec.mode = weakkey::core::Mode::Letter;
  spRec.track = "zh-shuangpin";
  spRec.schemeId = "xiaohe";
  spRec.source = "sandbox";
  spRec.bankId = "bank-sb-1";
  spRec.bankHash = "hash-sb-1";
  spRec.text = "vsgc";
  spRec.displayText = "中国";
  spRec.events = {makeKey(0, 'v', 160, 160), makeKey(1, 's', 150, 310)};
  storage.saveSession(spRec);

  MainWindow win(std::move(repo), {});
  win.resize(1280, 820);
  win.show();
  win.switchToStatsTab(0);
  settle();

  auto* nav = win.findChild<QListWidget*>(QStringLiteral("statsNav"));
  require(nav && nav->count() == 5, "5-tab stable stats IA");

  auto* trackCombo = win.findChild<QComboBox*>(QStringLiteral("statsTrack"));
  auto* bankCombo = win.findChild<QComboBox*>(QStringLiteral("statsBank"));
  auto* sandboxBadge = win.findChild<QLabel*>(QStringLiteral("statsSandboxBadge"));
  require(trackCombo && trackCombo->isVisible(), "track selector visible when >= 2 tracks");
  require(bankCombo && bankCombo->isVisible(), "bank selector visible with custom bank");
  require(sandboxBadge && !sandboxBadge->isVisible(), "sandbox badge hidden by default");

  // Switch to Quanpin track -> Weakness shows 3 Quanpin sub-tabs.
  win.switchToStatsTab(2);
  settle();
  const int qpIdx = trackCombo->findData(QStringLiteral("zh-quanpin"));
  require(qpIdx >= 0, "quanpin option in statsTrack");
  trackCombo->setCurrentIndex(qpIdx);
  settle();
  auto* sub0 = win.findChild<QPushButton*>(QStringLiteral("weaknessSub0"));
  auto* sub1 = win.findChild<QPushButton*>(QStringLiteral("weaknessSub1"));
  auto* sub2 = win.findChild<QPushButton*>(QStringLiteral("weaknessSub2"));
  require(sub0 && sub1 && sub2 && sub0->isVisible() && sub1->isVisible() && sub2->isVisible(),
          "quanpin weakness has 3 sub-tabs");

  // Errors tab under Chinese track shows zhPhoneticCard.
  win.switchToStatsTab(3);
  settle();
  auto* zhCard = win.findChild<QFrame*>(QStringLiteral("zhPhoneticCard"));
  require(zhCard && zhCard->isVisible(), "chinese phonetic confusion card visible");

  // Selecting sandbox bank lights up sandboxBadge.
  const int sbIdx = bankCombo->findData(QString::fromStdString(weakkey::core::bankKey(spRec)));
  require(sbIdx >= 0, "sandbox bank in statsBank");
  bankCombo->setCurrentIndex(sbIdx);
  settle();
  require(sandboxBadge->isVisible(), "sandbox badge lights up when viewing sandbox bank");

  // DetailDialog v3 context & reset Shuangpin fade signal.
  DetailDialog::V3Context ctx;
  ctx.track = weakkey::v3::Track::ZhShuangpin;
  ctx.scheme = weakkey::v3::SchemeId::Xiaohe;
  ctx.displayLabel = QStringLiteral("双拼码位 · V (zh)");
  weakkey::core::FocusCapsuleVM cap;
  cap.phase = weakkey::core::Phase::PendingVerify;
  ctx.capsule = cap;
  weakkey::core::CausalReasonVM causal;
  causal.latencyDeltaMs = 45.0;
  causal.errorCostMs = 30.0;
  causal.attempts = 20;
  causal.errors = 2;
  ctx.causal = causal;

  ctx.shuangpinFadeLevel = 2;
  ctx.shuangpinSlotKey = QStringLiteral("sp:initial:zh");

  DetailDialog dlg(true, QStringLiteral("sp:initial:zh"), {}, {}, {}, {}, {}, {});
  dlg.setV3Context(ctx);
  QString resetSlot;
  QObject::connect(&dlg, &DetailDialog::resetShuangpinFadeRequested,
                   [&resetSlot](const QString& slot) { resetSlot = slot; });
  auto* resetBtn = dlg.findChild<QPushButton*>(QStringLiteral("resetShuangpinFadeBtn"));
  require(resetBtn && !resetBtn->isHidden(), "shuangpin fade reset button present");
  resetBtn->click();
  require(resetSlot == QStringLiteral("sp:initial:zh"), "reset fade emits slot key");

  // Backup v3 import/export preserves custom word_banks in MainWindow + repository.
  enRec.parts = std::string(enRec.text.size(), 'p');
  enRec.displayText = enRec.text;
  spRec.parts = std::string(spRec.text.size(), 'p');
  QTemporaryDir tmpDir;
  require(tmpDir.isValid(), "backup temp dir");
  weakkey::storage::BackupExtras expExtras;
  expExtras.wordBanks.push_back(sb);
  expExtras.clockWatermarks.push_back({"en", "{\"maxTs\":1700000009000}"});
  const std::string v3Payload = weakkey::storage::BackupCodec::exportBackupJson(
      {enRec, spRec}, {}, expExtras);
  const QString bkPath = tmpDir.filePath(QStringLiteral("v3-roundtrip.json"));
  QFile bkFile(bkPath);
  require(bkFile.open(QIODevice::WriteOnly), "write backup fixture");
  bkFile.write(v3Payload.data(), static_cast<qsizetype>(v3Payload.size()));
  bkFile.close();

  auto freshRepo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& freshStorage = *freshRepo;
  MainWindow freshWin(std::move(freshRepo), {});
  QString importMsg;
  if (!freshWin.importBackupFile(bkPath, &importMsg)) {
    std::fprintf(stderr, "importBackupFile failed: %s\n", importMsg.toUtf8().constData());
    require(false, "import v3 backup with word_banks");
  }
  const auto loadedExtras = freshStorage.loadBackupExtras();
  require(loadedExtras.wordBanks.size() == 1 && loadedExtras.wordBanks[0].id == "bank-sb-1",
          "imported v3 backup restores word_banks");
  const std::string reExported = weakkey::storage::BackupCodec::exportBackupJson(
      freshStorage.loadAllSessions(), {}, loadedExtras);
  const auto reparsed = weakkey::storage::BackupCodec::parseBackupJson(reExported);
  require(reparsed.ok() && reparsed.wordBanks.size() == 1 && reparsed.wordBanks[0].id == "bank-sb-1",
          "re-exported v3 backup preserves word_banks");
}

// A history beyond one file's event budget exports volumes that restore together. Half a million
// keystrokes take a while, so CTest runs this on its own (--volumes).
void checkBackupVolumes() {
  std::vector<weakkey::core::SessionRecord> history;
  for (int i = 0; i < 21; ++i) {
    weakkey::core::SessionRecord rec;
    rec.id = "vol-" + std::to_string(i);
    rec.startedAtMs = 1700000000000 + i * 60000;
    rec.text = "a";
    rec.displayText = "a";
    rec.parts = "p";
    rec.pos = 1;
    for (int j = 0; j < 24990; ++j) {
      weakkey::core::KeystrokeEvent e;
      e.target = U'a';
      e.typed = 'a';
      e.ok = true;
      e.firstTry = j == 0;
      e.tsMs = j;
      rec.events.push_back(e);
    }
    history.push_back(std::move(rec));
  }
  weakkey::core::AppSettings prefs;
  prefs.highlightFocus = prefs.lookahead = prefs.wrongCharHint = false;
  prefs.paceCaret = prefs.keyboardDimmed = true;
  prefs.paceLock = 85;
  prefs.focusStrength = "max";
  prefs.theme = weakkey::core::ThemeMode::Dark;
  DataDialog dataDlg(prefs, {});
  dataDlg.refreshSessions(history, {}, {}, {}, {});
  QTemporaryDir tmpDir;
  require(tmpDir.isValid(), "volume temp dir");
  const QDir dir(tmpDir.path());
  require(dataDlg.exportBackupTo(dir.filePath(QStringLiteral("big.json"))), "split export succeeds");
  require(dir.entryList({QStringLiteral("*.json")}) ==
              QStringList({QStringLiteral("big-1of2.json"), QStringLiteral("big-2of2.json")}), "volume names");
  require(!dataDlg.exportBackupTo(dir.filePath(QStringLiteral("big.json"))) &&
              dir.entryList({QStringLiteral("*.json")}).size() == 2, "existing volumes are kept");

  const auto themeBefore = ThemeManager::instance().themeMode();
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  MainWindow win(std::move(repo), {});
  const QString first = dir.filePath(QStringLiteral("big-1of2.json")), second = dir.filePath(QStringLiteral("big-2of2.json"));
  const QString broken = dir.filePath(QStringLiteral("broken.json"));
  QFile bad(broken);
  require(bad.open(QIODevice::WriteOnly) && bad.write("{") == 1, "write damaged volume");
  bad.close();
  QString msg;
  require(!win.importBackupFiles({first, broken}, &msg) && msg.contains(QStringLiteral("broken.json")) &&
              storage.loadAllSessions().empty(), "a damaged volume imports nothing");
  require(win.importBackupFiles({second, first}, &msg), "volumes import in any order");
  require(storage.loadAllSessions().size() == 21, "every volume restored");
  const auto restored = storage.loadSettings();
  require(!restored.highlightFocus && !restored.lookahead && !restored.wrongCharHint && restored.paceCaret &&
              restored.paceLock == 85 && restored.focusStrength == "max" && restored.theme == weakkey::core::ThemeMode::Dark, "display preferences restored");
  require(restored.backupTsMs == history.back().startedAtMs, "all imported volumes count as backed up");
  require(QSettings().value(QStringLiteral("ui/keyboardDim")).toBool(), "dimmed keyboard restored");
  QSettings().remove(QStringLiteral("ui/keyboardDim"));
  ThemeManager::instance().setThemeMode(themeBefore);
  ThemeManager::instance().applyToApplication(qApp);
}

void checkWave2Regressions() {
  I18n::instance().setLanguage(Language::English, false);
  settle();

  // 1. Sandbox Chinese word bank + non-current layout (Dvorak while settings is QWERTY)
  //    must populate non-empty V3 weakness rows.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    weakkey::core::WordBankRecord sb;
    sb.id = "bank-sb-zh";
    sb.hash = "hash-sb-zh";
    sb.name = "Sandbox ZH";
    sb.lang = "zh";
    sb.kind = "list";
    sb.revision = 1;
    sb.createdAt = 1700000000000;
    sb.tokenCount = 2;
    sb.sandbox = true;
    sb.entries = {{"{\"word\":\"中国\",\"pinyin\":\"zhong guo\",\"weight\":1}"},
                  {"{\"word\":\"开发\",\"pinyin\":\"kai fa\",\"weight\":1}"}};
    storage.saveWordBank(sb);

    auto makeKey = [](int pos, char ch, double dt, double ts) {
      weakkey::core::KeystrokeEvent e;
      e.pos = pos;
      e.target = ch;
      e.typed = static_cast<char32_t>(ch);
      e.ok = true;
      e.firstTry = true;
      e.dtMs = dt;
      e.latMs = dt;
      e.tsMs = ts;
      return e;
    };

    weakkey::core::SessionRecord spRec;
    spRec.id = "s-sp-dvorak-sb";
    spRec.startedAtMs = 1700000010000;
    spRec.mode = weakkey::core::Mode::Letter;
    spRec.layout = weakkey::core::KeyboardLayoutId::Dvorak;
    spRec.track = "zh-shuangpin";
    spRec.schemeId = "xiaohe";
    spRec.source = "sandbox";
    spRec.bankId = "bank-sb-zh";
    spRec.bankHash = "hash-sb-zh";
    spRec.text = "vsgc kdfa";
    spRec.displayText = "中国 开发";
    spRec.parts = "pppp pppp";
    spRec.units = {
        {"{\"displayText\":\"中\",\"targetKeys\":\"vs\",\"syllable\":\"zhong\",\"word\":0,\"start\":0,\"end\":2}"},
        {"{\"displayText\":\"国\",\"targetKeys\":\"gc\",\"syllable\":\"guo\",\"word\":0,\"start\":2,\"end\":4}"},
        {"{\"displayText\":\"开\",\"targetKeys\":\"kd\",\"syllable\":\"kai\",\"word\":1,\"start\":5,\"end\":7}"},
        {"{\"displayText\":\"发\",\"targetKeys\":\"fa\",\"syllable\":\"fa\",\"word\":1,\"start\":7,\"end\":9}"},
    };
    spRec.events = {
        makeKey(0, 'v', 140, 140), makeKey(1, 's', 190, 330),
        makeKey(2, 'g', 130, 460), makeKey(3, 'c', 210, 670),
        makeKey(4, ' ', 110, 780),
        makeKey(5, 'k', 120, 900), makeKey(6, 'd', 180, 1080),
        makeKey(7, 'f', 125, 1205), makeKey(8, 'a', 175, 1380),
    };
    storage.saveSession(spRec);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(2);
    settle();

    auto* bankCombo = win.findChild<QComboBox*>(QStringLiteral("statsBank"));
    require(bankCombo != nullptr, "statsBank combo exists");
    const int sbIdx = bankCombo->findData(QString::fromStdString(weakkey::core::bankKey(spRec)));
    require(sbIdx >= 0, "sandbox zh bank present in statsBank");
    bankCombo->setCurrentIndex(sbIdx);
    settle();

    auto* v3Table = win.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
    require(v3Table && v3Table->isVisible() && v3Table->rowCount() > 0,
            "v3 weakness table non-empty for sandbox zh bank on non-current layout");
  }

  // 2. 0-session bank-only v3 backup: DataDialog enables full backup export and importBackupFile succeeds.
  {
    weakkey::core::WordBankRecord onlyBank;
    onlyBank.id = "bank-only-1";
    onlyBank.hash = "hash-only-1";
    onlyBank.name = "Only Bank";
    onlyBank.lang = "en";
    onlyBank.kind = "list";
    onlyBank.revision = 1;
    onlyBank.createdAt = 1700000000000;
    onlyBank.tokenCount = 1;
    onlyBank.entries = {{"{\"word\":\"alpha\",\"weight\":1}"}};

    weakkey::storage::BackupExtras bankOnlyExtras;
    bankOnlyExtras.wordBanks.push_back(onlyBank);

    DataDialog dataDlg(weakkey::core::AppSettings{}, {});
    dataDlg.refreshSessions({}, {}, {}, {}, {}, bankOnlyExtras);
    QPushButton* exportFullBtn = nullptr;
    for (auto* btn : dataDlg.findChildren<QPushButton*>()) {
      if (btn->text().contains(QStringLiteral("Export full backup"))) {
        exportFullBtn = btn;
        break;
      }
    }
    require(exportFullBtn && exportFullBtn->isEnabled(),
            "DataDialog enables full backup export with 0 sessions and >= 1 word bank");

    QTemporaryDir tmpDir;
    require(tmpDir.isValid(), "bank-only temp dir");
    const std::string payload = weakkey::storage::BackupCodec::exportBackupJson({}, {}, bankOnlyExtras);
    const QString bkPath = tmpDir.filePath(QStringLiteral("bank-only.json"));
    QFile f(bkPath);
    require(f.open(QIODevice::WriteOnly), "write bank-only backup");
    f.write(payload.data(), static_cast<qsizetype>(payload.size()));
    f.close();

    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    MainWindow win(std::move(repo), {});
    QString msg;
    require(win.importBackupFile(bkPath, &msg), "0-session bank-only backup import succeeds");
    const auto loaded = storage.loadBackupExtras();
    require(loaded.wordBanks.size() == 1 && loaded.wordBanks[0].id == "bank-only-1",
            "0-session bank-only backup restores word bank");
  }

  // 2c. Word lists decode the encodings spreadsheets produce and refuse the rest.
  {
    const QString china = QStringLiteral("中国");
    require(decodeTextFile(QByteArray("\xef\xbb\xbf") + china.toUtf8()) == china, "UTF-8 with BOM");
    require(decodeTextFile(QByteArray("\xff\xfe\x2d\x4e\xfd\x56", 6)) == china, "UTF-16");
    require(decodeTextFile(QByteArray("\xd6\xd0\xb9\xfa", 4)) == china, "GBK");
    require(!decodeTextFile(QByteArray("\xff\xff\x00", 3)), "unknown bytes are refused");
  }

  // 2d. Tab asks twice only while a code round is running.
  {
    MainWindow win(std::make_unique<weakkey::storage::InMemorySessionRepository>(), {});
    win.show();
    win.selectSchemeForAutomation(weakkey::v3::SchemeId::CodeCpp);
    settle();
    auto* view = win.findChild<PracticeView*>();
    auto* canvas = win.findChild<TypingCanvasWidget*>();
    require(view && canvas, "practice view exists");
    const auto press = [&](int key, const QString& text) {
      QKeyEvent ev(QEvent::KeyPress, key, Qt::NoModifier, text);
      QApplication::sendEvent(view, &ev);
    };
    std::string round = view->currentRoundId();
    press(Qt::Key_Tab, QStringLiteral("\t"));
    require(view->currentRoundId() != round, "ready round changes at once");
    round = view->currentRoundId();
    press(Qt::Key_Z, QStringLiteral("z"));
    press(Qt::Key_Tab, QStringLiteral("\t"));
    require(view->currentRoundId() == round, "running code round waits");
    press(Qt::Key_Z, QStringLiteral("z"));
    press(Qt::Key_Tab, QStringLiteral("\t"));
    require(view->currentRoundId() == round, "typing disarms the second press");
    press(Qt::Key_Tab, QStringLiteral("\t"));
    require(view->currentRoundId() != round, "second press changes the round");
  }

  // 2e. Caps Lock used as an input-source switch reports on, then off: no flash. The warning
  //     waits until the lock blocks a key.
  {
    MainWindow win(std::make_unique<weakkey::storage::InMemorySessionRepository>(), {});
    win.show();
    settle();
    auto* view = win.findChild<PracticeView*>();
    auto* canvas = win.findChild<TypingCanvasWidget*>();
    require(view && canvas, "practice view exists");
    const auto send = [&](QEvent::Type type, int key, const QString& text = {}) {
      QKeyEvent ev(type, key, Qt::NoModifier, text);
      QApplication::sendEvent(view, &ev);
    };
    send(QEvent::KeyPress, Qt::Key_CapsLock);
    require(!canvas->capsLockWarning(), "switching input source does not flash the warning");
    send(QEvent::KeyRelease, Qt::Key_CapsLock);
    require(!canvas->capsLockWarning(), "no warning after the switch");
#ifndef Q_OS_WIN  // Windows reads the real toggle state, which synthetic events do not change.
    send(QEvent::KeyPress, Qt::Key_T, QStringLiteral("t"));  // Space is ignored until the round starts.
    send(QEvent::KeyPress, Qt::Key_CapsLock);
    send(QEvent::KeyPress, Qt::Key_Space, QStringLiteral(" "));
    require(canvas->capsLockWarning(), "a blocked space warns");
    send(QEvent::KeyRelease, Qt::Key_CapsLock);
    require(!canvas->capsLockWarning(), "turning the lock off clears the warning");
    send(QEvent::KeyPress, Qt::Key_T, QStringLiteral("T"));
    require(canvas->capsLockWarning(), "a blocked letter warns");
    send(QEvent::KeyPress, Qt::Key_T, QStringLiteral("t"));
    require(!canvas->capsLockWarning(), "a normal letter clears the warning");
#endif
  }

  // 3. Empty DB importing golden_v3_backup.json (zh-shuangpin + English activeBankId "mine")
  //    does not crash and clears incompatible activeBankId.
  {
    QString goldenPath = QStringLiteral("tests/fixtures/golden_v3_backup.json");
    if (!QFile::exists(goldenPath)) {
      goldenPath = QStringLiteral("../../tests/fixtures/golden_v3_backup.json");
    }
    require(QFile::exists(goldenPath), "golden_v3_backup.json fixture exists");

    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    MainWindow win(std::move(repo), {});
    win.show();
    settle();
    QString msg;
    require(win.importBackupFile(goldenPath, &msg), "golden_v3_backup.json import succeeds");
    const auto restored = storage.loadSettings();
    require(restored.track == "zh-shuangpin", "golden backup restores zh-shuangpin track");
    require(restored.activeBankId.empty(),
            "golden backup clears cross-track incompatible English activeBankId");
  }

  // 4. Demo mode isolates wordBanks_ and track/scheme/activeBankId, and exitDemoMode restores them.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    weakkey::core::WordBankRecord zhBank;
    zhBank.id = "bank-demo-iso";
    zhBank.hash = "hash-demo-iso";
    zhBank.name = "My ZH Deck";
    zhBank.lang = "zh";
    zhBank.kind = "list";
    zhBank.revision = 1;
    zhBank.createdAt = 1700000000000;
    zhBank.tokenCount = 2;
    zhBank.entries = {{"{\"word\":\"中国\",\"pinyin\":\"zhong guo\",\"weight\":1}"},
                      {"{\"word\":\"测试\",\"pinyin\":\"ce shi\",\"weight\":1}"}};
    storage.saveWordBank(zhBank);
    weakkey::core::AppSettings s = storage.loadSettings();
    s.track = "zh-shuangpin";
    s.schemeId = "xiaohe";
    s.activeBankId = "bank-demo-iso";
    s.activeBankHash = zhBank.hash;
    storage.saveSettings(s);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    settle();

    auto* deckBtn = win.findChild<QPushButton*>(QStringLiteral("deckPickerBtn"));
    require(deckBtn && deckBtn->text().contains(QStringLiteral("My ZH Deck")),
            "custom zh deck active before demo mode");

    win.enterDemoMode();
    settle();
    require(!deckBtn->text().contains(QStringLiteral("My ZH Deck")),
            "demo mode isolates custom deck from capsule");
    require(deckBtn->text().contains(QStringLiteral("English")) || deckBtn->text().contains(QStringLiteral("英文")),
            "demo mode switches track to EN");

    win.exitDemoMode();
    settle();
    require(deckBtn->text().contains(QStringLiteral("My ZH Deck")),
            "exitDemoMode restores custom zh deck");
  }
}

void checkWaveB2QtPolishRegressions() {
  I18n::instance().setLanguage(Language::Chinese, false);
  settle();

  // 1. RecordsTableModel: mixed-track header "速度" and track-native units.
  {
    weakkey::core::SessionRecord enRec;
    enRec.id = "r-en";
    enRec.track = "en";
    enRec.mode = weakkey::core::Mode::Letter;
    enRec.startedAtMs = 1700000001000;
    weakkey::core::SessionRecord zhRec;
    zhRec.id = "r-zh";
    zhRec.track = "zh-quanpin";
    zhRec.mode = weakkey::core::Mode::Letter;
    zhRec.startedAtMs = 1700000002000;
    weakkey::core::SessionRecord codeRec;
    codeRec.id = "r-code";
    codeRec.track = "code";
    codeRec.mode = weakkey::core::Mode::Letter;
    codeRec.startedAtMs = 1700000003000;

    weakkey::core::SessionSummary sEn; sEn.speed = 72.0; sEn.wpm = 72.0; sEn.acc = 0.98;
    weakkey::core::SessionSummary sZh; sZh.speed = 56.0; sZh.acc = 0.96;
    weakkey::core::SessionSummary sCode; sCode.speed = 148.0; sCode.acc = 0.95;

    std::unordered_map<std::string, weakkey::core::SessionSummary> sums{
        {"r-en", sEn}, {"r-zh", sZh}, {"r-code", sCode}};
    RecordsTableModel model;
    model.setSessions({enRec, zhRec, codeRec}, sums);
    require(model.headerData(3, Qt::Horizontal, Qt::DisplayRole).toString() == QStringLiteral("速度"),
            "records table speed header is track-neutral 速度");
    require(model.data(model.index(0, 3), Qt::DisplayRole).toString().contains(QStringLiteral("字符/分")),
            "code record displays 字符/分");
    require(model.data(model.index(1, 3), Qt::DisplayRole).toString().contains(QStringLiteral("字/分")),
            "zh record displays 字/分");
    require(model.data(model.index(2, 3), Qt::DisplayRole).toString().contains(QStringLiteral("WPM")),
            "en record displays WPM");
  }

  // 2. DetailDialog: no L0-L3 jargon in Shuangpin fade hint.
  {
    DetailDialog::V3Context ctx;
    ctx.track = weakkey::v3::Track::ZhShuangpin;
    ctx.scheme = weakkey::v3::SchemeId::Xiaohe;
    ctx.displayLabel = QStringLiteral("双拼码位 · V (zh)");
    ctx.shuangpinFadeLevel = 2;
    ctx.shuangpinSlotKey = QStringLiteral("sp:initial:zh");
    DetailDialog dlg(true, QStringLiteral("sp:initial:zh"), {}, {}, {}, {}, {}, {});
    dlg.setV3Context(ctx);
    bool hasHumanFade = false;
    bool hasRawL2 = false;
    for (auto* lbl : dlg.findChildren<QLabel*>()) {
      if (lbl->text().contains(QStringLiteral("延迟 0.8 秒"))) hasHumanFade = true;
      if (lbl->text().contains(QStringLiteral("L2"))) hasRawL2 = true;
    }
    require(hasHumanFade && !hasRawL2, "DetailDialog uses human-readable fade hint instead of L2");
  }

  // 3. LexiconImportDialog: no invalid opacity QSS and has language override combo.
  {
    LexiconImportDialog dlg;
    require(!dlg.styleSheet().contains(QStringLiteral("opacity:")),
            "LexiconImportDialog QSS contains no invalid opacity property");
    auto* combos = dlg.findChild<QComboBox*>();
    require(combos != nullptr, "LexiconImportDialog has language override combo");
  }

  // 4. AboutDialog has Copy path & Reveal buttons; DataDialog has Clear Local Data button.
  {
    AboutDialog about(QStringLiteral("/tmp/weakkey-test.db"));
    bool hasCopy = false;
    bool hasReveal = false;
    for (auto* btn : about.findChildren<QPushButton*>()) {
      if (btn->text().contains(QStringLiteral("复制路径"))) hasCopy = true;
      if (btn->text().contains(QStringLiteral("访达")) || btn->text().contains(QStringLiteral("文件夹"))) hasReveal = true;
    }
    require(hasCopy && hasReveal, "AboutDialog exposes Copy path and Reveal buttons");

    DataDialog data({}, QStringLiteral("/tmp/weakkey-test.db"));
    bool hasClear = false;
    for (auto* btn : data.findChildren<QPushButton*>()) {
      if (btn->text().contains(QStringLiteral("清空本地数据"))) hasClear = true;
    }
    require(hasClear, "DataDialog exposes Clear local data button");
  }
}

void checkWaveCFixQtRegressions() {
  I18n::instance().setLanguage(Language::English, false);
  settle();

  // 1. P0-1: Code shift_missed / shift_extra must be counted in StatsView Errors tab.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;

    weakkey::core::SessionRecord rec;
    rec.id = "s-code-shift-err";
    rec.startedAtMs = 1700000100000;
    rec.mode = weakkey::core::Mode::Letter;
    rec.layout = weakkey::core::KeyboardLayoutId::QwertyUs;
    rec.track = "code";
    rec.schemeId = "cpp";
    rec.text = "f(9)+";
    rec.parts = "ccccc";
    auto ev = [](int pos, char target, char32_t typed, bool ok, double dt, double ts) {
      weakkey::core::KeystrokeEvent e;
      e.pos = pos;
      e.target = target;
      e.typed = typed;
      e.ok = ok;
      e.firstTry = true;
      e.dtMs = dt;
      e.latMs = dt;
      e.tsMs = ts;
      return e;
    };
    rec.events = {
        ev(0, 'f', 'f', true, 120, 120),
        ev(1, '(', '9', false, 150, 270),  // shift_missed
        ev(2, '9', '(', false, 160, 430),  // shift_extra
        ev(3, ')', ')', true, 130, 560),
        ev(4, '+', '+', true, 140, 700),
    };
    storage.saveSession(rec);
    weakkey::core::AppSettings codeSettings;
    codeSettings.track = "code";
    codeSettings.schemeId = "cpp";
    storage.saveSettings(codeSettings);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(3);
    settle();

    bool hasMissingShift = false;
    bool hasExtraShift = false;
    for (auto* lbl : win.findChildren<QLabel*>()) {
      const QString txt = lbl->text();
      if (txt.contains(QStringLiteral("Missing Shift"))) hasMissingShift = true;
      if (txt.contains(QStringLiteral("Extra Shift"))) hasExtraShift = true;
    }
    require(hasMissingShift && hasExtraShift,
            "P0-1: StatsView code error analysis counts shift_missed and shift_extra");
  }

  // 2. P0-2: Quanpin single-key weakness table (subTab 0) must be non-empty.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;

    weakkey::core::SessionRecord qpRec;
    qpRec.id = "s-qp-keys";
    qpRec.startedAtMs = 1700000200000;
    qpRec.mode = weakkey::core::Mode::Letter;
    qpRec.layout = weakkey::core::KeyboardLayoutId::QwertyUs;
    qpRec.track = "zh-quanpin";
    qpRec.schemeId = "quanpin";
    qpRec.text = "zhong guo kai fa";
    qpRec.displayText = "中国 开发";
    qpRec.parts = "ppppp ppp ppp pp";
    qpRec.units = {
        {"{\"displayText\":\"中\",\"targetKeys\":\"zhong\",\"syllable\":\"zhong\",\"word\":0,\"start\":0,\"end\":5}"},
        {"{\"displayText\":\"国\",\"targetKeys\":\"guo\",\"syllable\":\"guo\",\"word\":0,\"start\":6,\"end\":9}"},
        {"{\"displayText\":\"开\",\"targetKeys\":\"kai\",\"syllable\":\"kai\",\"word\":1,\"start\":10,\"end\":13}"},
        {"{\"displayText\":\"发\",\"targetKeys\":\"fa\",\"syllable\":\"fa\",\"word\":1,\"start\":14,\"end\":16}"},
    };
    double ts = 0.0;
    for (int i = 0; i < static_cast<int>(qpRec.text.size()); ++i) {
      weakkey::core::KeystrokeEvent e;
      e.pos = i;
      e.target = qpRec.text[static_cast<std::size_t>(i)];
      e.typed = static_cast<char32_t>(e.target);
      e.ok = true;
      e.firstTry = true;
      e.dtMs = 150.0;
      e.latMs = 150.0;
      ts += 150.0;
      e.tsMs = ts;
      qpRec.events.push_back(e);
    }
    storage.saveSession(qpRec);
    weakkey::core::AppSettings qpSettings;
    qpSettings.track = "zh-quanpin";
    qpSettings.schemeId = "quanpin";
    storage.saveSettings(qpSettings);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(2);
    settle();

    auto* v3Table = win.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
    require(v3Table && v3Table->isVisible() && v3Table->rowCount() > 0,
            "P0-2: Quanpin single-key weakness table is non-empty");
  }

  // 3. P1-6: Shift detail dialog hides unfocusable "Pin for practice" button, while sym:+ keeps it.
  {
    DetailDialog::V3Context shiftCtx;
    shiftCtx.scope = {weakkey::core::KeyboardLayoutId::QwertyUs, "code", "cpp", ""};
    DetailDialog shiftDlg(false, QStringLiteral("shift:L"), {}, {}, {}, {}, {}, {});
    shiftDlg.setV3Context(shiftCtx);
    bool shiftHasPinBtn = false;
    for (auto* btn : shiftDlg.findChildren<QPushButton*>()) {
      if ((btn->text().contains(QStringLiteral("Pin")) || btn->text().contains(QStringLiteral("专练"))) &&
          !btn->isHidden()) {
        shiftHasPinBtn = true;
      }
    }
    require(!shiftHasPinBtn, "P1-6: DetailDialog hides focus button for shift:* unit");

    DetailDialog::V3Context symCtx;
    symCtx.scope = {weakkey::core::KeyboardLayoutId::QwertyUs, "code", "cpp", ""};
    DetailDialog symDlg(true, QStringLiteral("sym:+"), {}, {}, {}, {}, {}, {});
    symDlg.setV3Context(symCtx);
    bool symHasPinBtn = false;
    for (auto* btn : symDlg.findChildren<QPushButton*>()) {
      if ((btn->text().contains(QStringLiteral("Pin")) || btn->text().contains(QStringLiteral("专练"))) &&
          !btn->isHidden()) {
        symHasPinBtn = true;
      }
    }
    require(symHasPinBtn, "P1-6: DetailDialog keeps focus button visible for sym:+ unit");
  }

  // 4. P1-9: Shuangpin keycap hint mode (spKeycapHintMode) is decoupled from text ruby hintMode.
  {
    weakkey::core::AppSettings s;
    s.track = "zh-shuangpin";
    s.schemeId = "xiaohe";
    s.hintMode = "always";
    s.trackPrefs["zh"].spHintMode = "always";
    s.trackPrefs["zh"].spKeycapHintMode = "error_only";

    PracticeView pv;
    pv.refreshSettings(s);
    pv.resize(1200, 760);
    pv.show();
    settle();

    auto* kb = pv.findChild<KeyboardHeatmapWidget*>();
    require(kb != nullptr, "P1-9: PracticeView has KeyboardHeatmapWidget");
    require(kb->shuangpinFadeLevel() == ShuangpinFadeLevel::L3_Hidden,
            "P1-9: Shuangpin keyboard reads spKeycapHintMode (error_only -> L3_Hidden) independently of hintMode=always");

    // Flipping text ruby hintMode to error_only while spKeycapHintMode is always must keep keyboard L0_Always.
    s.hintMode = "error_only";
    s.trackPrefs["zh"].spKeycapHintMode = "always";
    pv.refreshSettings(s);
    settle();
    require(kb->shuangpinFadeLevel() == ShuangpinFadeLevel::L0_Always,
            "P1-9: Changing text hintMode does not override spKeycapHintMode on keyboard");
  }
}

}

// v3.0 UI polish: every check runs on a cold start, without ever switching themes.
void checkUiPolishRegressions() {
  using weakkey::core::Mode;
  I18n::instance().setLanguage(Language::Chinese, false);
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  const auto sessions = buildDemoSessions(QDateTime::currentMSecsSinceEpoch());
  for (const auto& s : sessions) storage.saveSession(s);
  MainWindow win(std::move(repo), {});
  win.resize(1026, 820);
  win.show();
  settle();

  // Practice card: 4 lines at the minimum window size, more when there is room.
  auto* canvas = win.findChild<TypingCanvasWidget*>();
  auto* keyboard = win.findChild<KeyboardHeatmapWidget*>();
  require(canvas && keyboard, "practice widgets");
  require(canvas->visibleLines() >= 5, "1026x820 shows at least 5 lines");
  require(canvas->height() == canvas->sizeHint().height(), "canvas keeps whole lines, not squeezed or stretched");
  require(keyboard->height() >= 268, "extra text lines take at most 24px from the keyboard");
  win.resize(900, 620);
  settle();
  require(canvas->visibleLines() == 4 && keyboard->isVisible(), "900x620 keeps 4 lines and the keyboard");
  win.resize(1200, 1300);
  settle();
  require(canvas->visibleLines() == 7, "tall windows cap at 7 lines");
  win.resize(1026, 820);
  settle();

  // Weakness page: styled segments and a summary that agrees with the overview's focus status.
  win.switchToStatsTab(2);
  settle();
  auto* seg = win.findChild<QFrame*>(QStringLiteral("weaknessNavSeg"));
  auto* sub0 = win.findChild<QPushButton*>(QStringLiteral("weaknessSub0"));
  auto* summary = win.findChild<QLabel*>(QStringLiteral("weaknessSummaryLabel"));
  require(seg && sub0 && summary, "weakness bar widgets");
  require(!seg->styleSheet().isEmpty() && !summary->styleSheet().isEmpty(), "weakness bar styled on cold start");
  require(sub0->height() == seg->height() - 6, "segment buttons fill the 32px frame");
  const auto impact = weakkey::core::MetricsEngine::computeImpact(sessions);
  for (const int sub : {0, 1}) {
    win.findChild<QPushButton*>(QStringLiteral("weaknessSub%1").arg(sub))->click();
    settle();
    const auto status = weakkey::core::AdaptiveEngine::computeFocusStatus(sub == 0 ? Mode::Letter : Mode::Bigram,
                                                                          sessions, impact);
    QStringList active;
    int rest = 0;
    for (const auto& [key, info] : status) {
      if (info.status == weakkey::core::FocusState::Active) active << QString::fromStdString(key);
      if (info.status == weakkey::core::FocusState::Rest) ++rest;
    }
    require(!active.isEmpty(), "demo history has active units");
    QString expected = QStringLiteral("正在练 ") + active.mid(0, 3).join(QStringLiteral("、"));
    if (active.size() > 3) expected += QStringLiteral(" 等 %1 项").arg(active.size());
    if (rest > 0) expected += QStringLiteral(" · %1 项休息中").arg(rest);
    require(summary->text() == expected, "weakness summary matches the overview focus status");
  }

  // Default scope: nothing to reset. Changing the track offers it.
  auto* track = win.findChild<QComboBox*>(QStringLiteral("statsTrack"));
  QPushButton* reset = nullptr;
  for (auto* b : win.findChildren<QPushButton*>()) {
    if (b->text() == QStringLiteral("重置")) reset = b;
  }
  require(track && reset && reset->isHidden(), "reset hidden in the default scope");
  track->setCurrentIndex(track->findData(QStringLiteral("code")));
  settle();
  require(!reset->isHidden(), "reset offered after switching track");
  reset->click();
  settle();
  require(reset->isHidden() && track->currentData().toString() == QStringLiteral("en"), "reset restores the default track");

  // Trend: the zoom reset only exists while zoomed.
  win.switchToStatsTab(1);
  settle();
  auto* zoomReset = win.findChild<QPushButton*>(QStringLiteral("trendResetZoom"));
  auto* chart = visibleChild<TrendChartWidget>(win);
  require(zoomReset && zoomReset->isHidden() && zoomReset->text() == QStringLiteral("重置缩放"), "zoom reset hidden");
  const QPointF center = chart->rect().center();
  QWheelEvent wheel(center, chart->mapToGlobal(center), {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                    false);
  QApplication::sendEvent(chart, &wheel);
  require(chart->isZoomed() && !zoomReset->isHidden(), "zoom reset offered while zoomed");
  zoomReset->click();
  require(!chart->isZoomed() && zoomReset->isHidden(), "zoom reset hides again");

  // Confusion matrix columns fill the viewport.
  win.switchToStatsTab(3);
  settle();
  auto* matrix = win.findChild<QTableWidget*>(QStringLiteral("confusionMatrix"));
  require(matrix && matrix->horizontalHeader()->length() == matrix->viewport()->width(), "matrix fills its width");

  // All five pages end their cards at the same x.
  int right = -1;
  for (int tab = 0; tab < 5; ++tab) {
    win.switchToStatsTab(tab);
    settle();
    int tabRight = 0;
    for (auto* frame : win.findChildren<QFrame*>()) {
      if (!frame->isVisible() || !frame->property("card").toBool()) continue;
      tabRight = std::max(tabRight, frame->mapTo(&win, QPoint(frame->width(), 0)).x());
    }
    require(tabRight > 0 && (right < 0 || tabRight == right), "stats cards share one right edge");
    right = tabRight;
  }

  // Code track: no pacer in the header, before or while typing.
  win.switchToPracticeView();
  win.selectTrackForAutomation(weakkey::v3::Track::Code);
  settle();
  auto* practice = visibleChild<PracticeView>(win);
  const auto mentionsPacer = [&] {
    for (auto* label : practice->findChildren<QLabel*>()) {
      if (label->isVisible() && (label->text().contains(QStringLiteral("领跑")) ||
                                 label->text().contains(QStringLiteral("领先")) ||
                                 label->text().contains(QStringLiteral("落后")))) return true;
    }
    return false;
  };
  require(!mentionsPacer(), "code header has no pacer when ready");
  QKeyEvent press(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
  for (int i = 0; i < 4; ++i) QApplication::sendEvent(practice, &press);
  settle();
  require(!mentionsPacer(), "code header has no pacer while typing");

  // Deck picker chips are 26px high.
  for (const auto tr : {weakkey::v3::Track::Code, weakkey::v3::Track::ZhQuanpin}) {
    win.selectTrackForAutomation(tr);
    auto* popover = win.openDeckPickerForAutomation();
    settle();
    int chips = 0;
    for (auto* chip : popover->findChildren<QPushButton*>()) {
      if (!chip->isVisible() || !chip->styleSheet().contains(QStringLiteral("max-height: 24px"))) continue;
      require(chip->height() == 26, "deck chip height");
      ++chips;
    }
    require(chips >= 5, "deck chips found");
    popover->close();
    settle();
  }

  // Lexicon manager: the code corpus is listed, active on the code track and read-only.
  LexiconManagerDialog manager;
  manager.setWordBanks({}, QStringLiteral("builtin:code"));
  manager.show();
  settle();
  auto* list = manager.findChild<QListWidget*>(QStringLiteral("lexiconBankList"));
  require(list && list->currentItem() && list->currentItem()->text() == QStringLiteral("编程语料"), "code corpus row");
  for (auto* b : manager.findChildren<QPushButton*>()) {
    require(!b->isVisible() || (b->text() != QStringLiteral("设为当前词库") && b->text() != QStringLiteral("导出模板")),
            "code corpus is read-only");
  }
  I18n::instance().setLanguage(Language::English, false);
}

// Letter groups are a mode of their own: random keys, own settings, own statistics.
void checkLetterGroups() {
  using weakkey::core::Mode;
  I18n::instance().setLanguage(Language::Chinese, false);
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  MainWindow win(std::move(repo), {});
  win.resize(1240, 820);
  win.show();
  settle();
  const auto dir = qEnvironmentVariable("WEAKKEY_TEST_SHOTS");
  const auto shot = [&](const char* name) {
    settle();
    if (!dir.isEmpty()) win.grab().save(dir + QStringLiteral("/keys_%1.png").arg(QLatin1String(name)));
  };
  auto* modes = win.findChild<QComboBox*>(QStringLiteral("modeCombo"));
  auto* length = win.findChild<QSpinBox*>(QStringLiteral("lenSpin"));
  require(modes && length, "toolbar");
  modes->setCurrentIndex(modes->findData(static_cast<int>(Mode::Bigram)));
  emit modes->activated(modes->currentIndex());
  settle();
  require(storage.loadSettings().mode == Mode::Bigram, "English starts from pairs");
  auto* popover = win.openDeckPickerForAutomation();
  settle();
  QPushButton* entry = nullptr;
  for (auto* b : popover->findChildren<QPushButton*>()) if (b->isVisible() && b->text() == QStringLiteral("字母组")) entry = b;
  require(entry, "letter groups are listed next to the other modes");
  entry->click();
  settle();
  if (!dir.isEmpty()) popover->grab().save(dir + QStringLiteral("/keys_picker.png"));
  for (auto* b : popover->findChildren<QPushButton*>())
    require(!b->isVisible() || !b->text().contains(QStringLiteral("词库")), "letter groups have no lexicon");
  popover->close();
  settle();
  const auto saved = storage.loadSettings();
  require(saved.track == "keys" && saved.schemeId == "keys_random" && saved.mode == Mode::Letter && saved.len == 30,
          "letter groups open with their own defaults");
  require(modes->count() == 2 && modes->itemText(0) == QStringLiteral("单键练习") && length->suffix().contains(QStringLiteral("串")),
          "only single keys and the timed test are offered");
  auto* practice = visibleChild<PracticeView>(win);
  shot("practice");
  for (int round = 0; round < 4; ++round) {
    const std::string text = practice->currentRoundText();
    require(std::count(text.begin(), text.end(), ' ') == 29, "a round has 30 groups");
    int i = 0;
    for (const char c : text) {
      const auto type = [&](char k) {
        QKeyEvent press(QEvent::KeyPress, k == ' ' ? int(Qt::Key_Space) : std::toupper(k), Qt::NoModifier, QString(QLatin1Char(k)));
        QApplication::sendEvent(practice, &press);
      };
      if (++i % 19 == 0 || c == 'q' || c == 'p') {
        type(c == 'x' ? 'z' : 'x');
        QThread::msleep(25);  // The cost of a mistake is the time it takes to correct it.
      }
      type(c);
    }
    settle();
    QStringList keys;
    for (auto* b : win.findChildren<QPushButton*>(QStringLiteral("revealKey"))) if (b->isVisible()) keys << b->text();
    require(keys.isEmpty() == (round != 2), "the first weak keys are shown once, after calibration");
    if (round == 2) {
      require((keys.contains(QStringLiteral("q")) || keys.contains(QStringLiteral("p"))) && keys.size() <= 3,
              ("missed keys are named: " + keys.join(QLatin1Char(',')).toStdString()).c_str());
      shot("reveal");
      win.resize(1240, 820);
      settle();
      auto* kb = win.findChild<KeyboardHeatmapWidget*>();
      auto* page = win.findChild<QScrollArea*>(QStringLiteral("resultScroll"));
      require(kb && kb->isVisible() && kb->height() >= 190 && page && page->verticalScrollBar()->maximum() == 0,
              "calibration fits with the keyboard");
    }
    if (round == 3) shot("result");
    QKeyEvent next(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
    QApplication::sendEvent(practice, &next);
    settle();
  }
  const auto rounds = storage.loadAllSessions();
  require(rounds.size() == 4 && std::all_of(rounds.begin(), rounds.end(), [](const auto& s) {
    return s.track == "keys" && s.schemeId == "keys_random" && s.mode == Mode::Letter;
  }), "rounds are stored under their own track");
  for (int tab = 0; tab < 5; ++tab) {
    win.switchToStatsTab(tab);
    shot(("stats" + std::to_string(tab)).c_str());
    for (auto* label : win.findChildren<QLabel*>())
      require(!label->isVisible() || !label->text().contains(QStringLiteral("符号")), "no code wording");
  }
  win.switchToPracticeView();
  win.selectTrackForAutomation(weakkey::v3::Track::En);
  settle();
  require(storage.loadSettings().mode == Mode::Bigram && modes->count() == 5, "English keeps its own mode");
  I18n::instance().setLanguage(Language::English, false);
}

// Affixes: an English exercise that is stored but kept out of the weak-key model.
// Rounds, settings and statistics belong to one track, scheme, layout and deck.
void checkScopes() {
  using namespace weakkey::core;
  I18n::instance().setLanguage(Language::Chinese, false);
  const auto typed = [](const GeneratedSession& gen, const std::string& id, char slow, char missed = 0) {
    TypingController::Clock::time_point now{};
    TypingController controller([&] { return now; });
    controller.startNewSession(gen, std::nullopt);
    for (const char c : gen.text) {
      now += std::chrono::milliseconds(c == slow ? 420 : 150);
      if (c == missed) controller.handlePrintableKey(c == 'x' ? 'z' : 'x');
      controller.handlePrintableKey(static_cast<unsigned char>(c));
    }
    auto rec = controller.finalizeRecord();
    rec.id = id;
    rec.startedAtMs = QDateTime::currentMSecsSinceEpoch() - 1000000 + static_cast<qint64>(id.back()) * 1000;
    return rec;
  };
  AppSettings settings;
  settings.len = 20;
  std::vector<SessionRecord> history;
  std::mt19937 rng(5);
  for (const auto layout : {KeyboardLayoutId::QwertyUs, KeyboardLayoutId::Dvorak}) {
    settings.layout = layout;
    for (int i = 0; i < 4; ++i) {
      auto gen = createSessionGenerator(Mode::Letter)->generate({settings, {}, {}, {}, rng});
      history.push_back(typed(gen, layoutToString(layout) + std::to_string(i), layout == KeyboardLayoutId::Dvorak ? 't' : 'e', 'a'));
    }
  }
  settings.layout = KeyboardLayoutId::QwertyUs;
  std::unordered_map<std::string, SessionSummary> summaries;
  for (const auto& s : history) summaries[s.id] = MetricsEngine::computeSummary(s);
  const auto impact = MetricsEngine::computeImpact(history, settings.layout);

  PracticeView view;
  view.resize(1000, 760);
  view.show();
  view.refreshSettings(settings);
  view.refreshHistoryContext(history, summaries, {}, impact);
  settle();
  auto id = view.currentRoundId();
  const auto unchanged = [&](const char* message) {
    view.refreshSettings(settings);
    require(view.currentRoundId() == id, message);
  };
  settings.manualFor({KeyboardLayoutId::QwertyUs, "keys", "keys_random"}, Mode::Letter) = {"q"};
  settings.manualFor({KeyboardLayoutId::Dvorak, "en", "none"}, Mode::Letter) = {"q"};
  unchanged("pins of other scopes leave the round alone");
  settings.manualLetter = {"z"};
  view.refreshSettings(settings);
  require(view.currentRoundId() != id, "a pin reaches a round that has not started");
  view.startDrillForRecord(history.back(), summaries.at(history.back().id));
  id = view.currentRoundId();
  auto* keyboard = view.findChild<KeyboardHeatmapWidget*>();
  settings.manualLetter = {"k"};
  settings.paceLock = 66;
  settings.focusStrength = "max";
  unchanged("a drill keeps the words it was made for");
  require(keyboard && keyboard->layoutId() == KeyboardLayoutId::Dvorak, "and its keyboard");
  auto affix = history.front();
  affix.mode = Mode::Affix;
  view.startDrillForRecord(affix, summaries.at(affix.id));
  require(view.currentRoundId() == id, "affix rounds have no drill");

  // The goal and the pacer belong to the round.
  settings.targetAcc = 99;
  settings.len = 12;
  view.refreshSettings(settings);
  const auto press = [&](char c) {
    QKeyEvent ev(QEvent::KeyPress, c == ' ' ? int(Qt::Key_Space) : std::toupper(c), Qt::NoModifier, QString(QLatin1Char(c)));
    QApplication::sendEvent(&view, &ev);
  };
  SessionRecord completed;
  QObject::connect(&view, &PracticeView::sessionCompleted, &view, [&](const SessionRecord& r) { completed = r; });
  const auto text = view.currentRoundText();
  press(text[0]);
  press(text[1] == 'x' ? 'z' : 'x');
  settings.targetAcc = 90;
  settings.paceLock.reset();
  settings.paceOn = false;
  view.refreshSettings(settings);
  auto* pending = view.findChild<QWidget*>(QStringLiteral("pendingHintBar"));
  require(pending && !pending->isHidden(), "a new pacer waits for the next round");
  const auto labels = view.findChildren<QLabel*>();
  require(std::any_of(labels.begin(), labels.end(), [](auto* label) {
    return label->isVisible() && label->text().contains(QStringLiteral("66 WPM（锁定）"));
  }), "the live lock label belongs to the running round");
  for (std::size_t i = 1; i < text.size(); ++i) press(text[i]);
  settle();
  const auto shows = [&](const QString& part) {
    for (auto* label : view.findChildren<QLabel*>()) if (label->isVisible() && label->text().contains(part)) return true;
    return false;
  };
  require(shows(QStringLiteral("目标 99%")), "the goal of the round");
  require(completed.id == view.currentRoundId(), "replay the just-finished round");
  view.replayHistoricalSession(completed);
  settle();
  require(shows(QStringLiteral("目标 90%")), "history uses the current track goal even for the latest ID");
  auto keysReplay = completed;
  keysReplay.track = "keys";
  keysReplay.schemeId = "keys_random";
  keysReplay.mode = Mode::Letter;
  view.replayHistoricalSession(keysReplay);
  settle();
  require(shows(QStringLiteral("单键练习")), "replay names the recorded track's mode");
  auto codeReplay = completed;
  codeReplay.track = "code";
  codeReplay.schemeId = "code_cpp";
  codeReplay.mode = Mode::Letter;
  codeReplay.pace = 60;
  settings.paceOn = true;
  view.refreshSettings(settings);
  view.replayHistoricalSession(codeReplay);
  settle();
  require(shows(QStringLiteral("符号练习")) && !shows(QStringLiteral("领跑")), "code results omit the hidden pacer");
  settings.paceOn = false;
  view.refreshSettings(settings);
  view.startFreshSession(false);

  auto* hint = view.findChild<QLabel*>(QStringLiteral("heatmapHintLabel"));
  settings.track = "keys";
  settings.schemeId = "keys_random";
  view.refreshSettings(settings);
  settle();
  require(hint && hint->isHidden(), "no heatmap, no hint");
  settings.heatMode = HeatmapMode::Latency;
  view.refreshSettings(settings);
  require(!hint->isHidden(), "an empty heatmap says so at once");

  settings.track = "code";
  settings.schemeId = "code_cpp";
  settings.mode = Mode::Custom;
  view.setCustomTexts({{"code|code_cpp", {"if (a) {\n    b = 1;\n}"}}, {"en|none", {"a passage of prose"}}});
  view.refreshSettings(settings);
  const auto code = view.currentRoundText();
  require(code.starts_with("if (a) {"), "pasted code");
  settings.prefs("code").codeAutoSkipIndent = !settings.prefs("code").codeAutoSkipIndent;
  view.refreshSettings(settings);
  require(view.currentRoundText() != code && view.currentRoundText().starts_with("if (a) {"), "pasted code follows the indent setting");
  settings.track = "en";
  settings.schemeId = "none";
  view.refreshSettings(settings);
  require(view.currentRoundText() == "a passage of prose", "each track keeps its own text");

  {
    PracticeView paste;
    AppSettings cfg;
    cfg.track = "code";
    cfg.schemeId = "code_cpp";
    cfg.mode = Mode::Custom;
    cfg.prefs("code").codeAutoSkipIndent = false;
    paste.setCustomTexts({{cfg.customKey(), {"        x;"}}});
    paste.refreshSettings(cfg);
    paste.refreshHistoryContext(history, summaries, {}, impact);
    paste.startDrillForRecord(history.back(), summaries.at(history.back().id));
    const auto drillId = paste.currentRoundId();
    cfg.prefs("code").codeAutoSkipIndent = true;
    cfg.mode = Mode::Letter;
    paste.refreshSettings(cfg);
    require(paste.currentRoundId() == drillId, "indent fallback keeps the drill");
  }
  // Statistics: weak keys belong to one layout.
  settings.mode = Mode::Letter;
  settings.manualLetter.clear();
  settings.manualFocusByScope.clear();
  HistoryCache cache(settings.layout);
  cache.sync(history);
  StatsView stats;
  auto absent = settings;
  absent.layout = KeyboardLayoutId::Colemak;
  stats.refreshData(absent, history, summaries, MetricsEngine::aggregate(history), {});
  require(stats.currentStatsScope().layout == history.back().layout, "fallback to latest layout in view");
  stats.setHistoryCache(&cache);
  stats.resize(1200, 900);
  stats.show();
  stats.refreshData(settings, history, summaries, MetricsEngine::aggregate(history), impact);
  auto* layouts = stats.findChild<QComboBox*>(QStringLiteral("statsLayout"));
  require(layouts && layouts->findData(QStringLiteral("all")) >= 0, "results may span layouts");
  stats.setCurrentTab(2);
  settle();
  require(layouts->findData(QStringLiteral("all")) < 0 && layouts->count() == 2 && layouts->currentData() == QStringLiteral("qwerty"),
          "the weakness page starts with the layout being practised");
  const auto recommends = [&](const QString& key) {
    for (auto* chip : stats.findChildren<QPushButton*>())
      if (chip->isVisible() && chip->property("variant") == QStringLiteral("chip") && chip->text() == key) return true;
    return false;
  };
  require(recommends(QStringLiteral("e")), "QWERTY has its own weak key");
  layouts->setCurrentIndex(layouts->findData(QStringLiteral("dvorak")));
  settle();
  require(recommends(QStringLiteral("t")), "Dvorak has another");
  stats.setCurrentTab(0);
  settle();
  require(layouts->findData(QStringLiteral("all")) >= 0 && layouts->currentData() == QStringLiteral("dvorak"), "a chosen layout stays");
  layouts->setCurrentIndex(layouts->findData(QStringLiteral("all")));
  stats.setCurrentTab(2);
  settle();
  stats.setCurrentTab(0);
  settle();
  require(layouts->currentData() == QStringLiteral("all"), "the weakness page does not narrow the other pages");

  auto timed = summaries;
  for (auto& [_, summary] : timed) summary.durationMs = 0;
  timed[history.back().id].durationMs = 45000;
  stats.refreshData(settings, history, timed, MetricsEngine::aggregate(history), impact);
  stats.setCurrentTab(0);
  settle();
  const auto shown = stats.findChildren<QLabel*>();
  require(std::any_of(shown.begin(), shown.end(), [](auto* label) {
    return label->isVisible() && label->text().contains(L("45 s", "45 秒"));
  }), "sub-minute duration stays in seconds");

  timed[history.back().id].durationMs = 45800;
  stats.refreshData(settings, history, timed, MetricsEngine::aggregate(history), impact);
  stats.setCurrentTab(0);
  settle();
  const auto rounded = stats.findChildren<QLabel*>();
  require(std::any_of(rounded.begin(), rounded.end(), [](auto* label) {
    return label->isVisible() && label->text().contains(L("46 s", "46 秒"));
  }), "round sub-minute time to the nearest second as on the web");

  auto quickStarts = MetricsEngine::aggregate(history);
  quickStarts.startLat = 100;
  quickStarts.meanLat = 150;
  stats.refreshData(settings, history, timed, quickStarts, impact);
  stats.setCurrentTab(0);
  settle();
  const auto gapLabels = stats.findChildren<QLabel*>();
  require(std::none_of(gapLabels.begin(), gapLabels.end(), [](auto* label) {
    return label->isVisible() && label->text().contains(L("first key", "首键多停"));
  }), "a faster first key adds no pause");

  auto small = impact;
  small.letters.at('e').impact = 4.8;
  StatsView cost;
  auto onlyQwerty = history;
  std::erase_if(onlyQwerty, [](const auto& rec) { return rec.layout != KeyboardLayoutId::QwertyUs; });
  cost.refreshData(settings, onlyQwerty, summaries, MetricsEngine::aggregate(onlyQwerty), small);
  cost.setCurrentTab(2);
  auto* breakdown = cost.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
  bool tiny = false;
  for (int i = 0; i < breakdown->rowCount(); ++i)
    if (breakdown->item(i, 0)->text() == QStringLiteral("e")) tiny = breakdown->item(i, 5)->text() == QStringLiteral("<0.1 s");
  require(tiny, "positive fractions below five milliseconds keep the less-than sign");

  // An isolated English deck has its own model.
  weakkey::core::ParseOptions options;
  options.sandbox = true;
  options.bankId = "sb";
  const auto bank = parseWordlistPreview("apple\nbanana\npeople\ncandle\nmarble", options).wordBankRecord;
  TrainingEngineV3 engine({KeyboardLayoutId::QwertyUs, "en", "none", bank.hash});
  std::vector<SessionRecord> isolated;
  for (int i = 0; i < 5; ++i) {
    GenerationV3 req;
    req.scope = engine.metrics.scope();
    req.seed = static_cast<std::uint32_t>(i + 1);
    req.focus = {"a"};
    auto gen = generateV3(req, bank);
    gen.mode = Mode::Letter;
    auto rec = typed(gen, "sb" + std::to_string(i), 'a', 'p');
    require(engine.append(rec), "isolated round");
    isolated.push_back(rec);
  }
  view.replayHistoricalSession(isolated.back());
  settle();
  auto* details = view.findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"));
  require(details && details->toPlainText().contains(QStringLiteral("p → x")), "missed keys of an isolated round are listed");
  settings.activeBankId = bank.id;
  settings.activeBankHash = bank.hash;
  StatsView own;
  own.resize(1200, 900);
  own.show();
  own.setWordBanks({bank});
  own.refreshData(settings, isolated, {}, {}, {});
  auto* banks = own.findChild<QComboBox*>(QStringLiteral("statsBank"));
  require(banks, "deck filter");
  banks->setCurrentIndex(banks->count() - 1);
  own.setCurrentTab(2);
  settle();
  auto* table = own.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
  require(table && table->isVisible() && table->rowCount() > 5, "an isolated deck lists its keys");
  banks->setCurrentIndex(0);
  own.showCalibrationWeakness(isolated.back(), QStringLiteral("ap"));
  settle();
  require(own.currentStatsScope() == engine.metrics.scope() &&
          own.findChild<QPushButton*>(QStringLiteral("weaknessSub1"))->isChecked(),
          "the calibration link selects the isolated deck and pair tab");
  own.showCalibrationWeakness(isolated.back(), QStringLiteral("a"));
  settle();
  DetailDialog::V3Context ctx;
  ctx.track = weakkey::v3::Track::En;
  ctx.scope = engine.metrics.scope();
  ctx.causal = engine.metrics.impact().units.at("a");
  DetailDialog dialog(true, QStringLiteral("a"), {}, isolated, {}, {}, settings, {});
  dialog.setV3Context(ctx);
  const auto graphs = dialog.findChildren<MiniSparklineWidget*>();
  require(graphs.size() == 2 && !graphs.front()->isHidden(), "isolated letter has scoped history");
  const auto body = dialog.findChild<QTextBrowser*>()->toPlainText();
  require(body.contains(L("Weakness attribution", "弱点归因与状态")), "isolated English uses its own detail");
  own.setCurrentTab(0);
  settle();

  // The strip that lists every other track wraps instead of widening the page.
  I18n::instance().setLanguage(Language::English, false);
  settings.clearBank();
  auto tracks = history;
  auto totals = summaries;
  for (const char* track : {"keys", "zh-quanpin", "zh-shuangpin", "code"}) {
    auto rec = history.back();
    rec.id = track;
    rec.track = track;
    totals[rec.id] = summaries.at(history.back().id);
    tracks.push_back(rec);
  }
  StatsView narrow;
  narrow.resize(880, 560);
  narrow.show();
  narrow.refreshData(settings, tracks, totals, MetricsEngine::aggregate(history), impact);
  narrow.setCurrentTab(0);
  settle();
  auto* strip = narrow.findChild<QFrame*>(QStringLiteral("crossTrackStrip"));
  require(strip && strip->isVisible() && strip->findChildren<QPushButton*>().size() == 4, "four other tracks are listed");
  require(strip->minimumSizeHint().width() < 400 && strip->height() > 40, "the other tracks wrap in a narrow window");
}

void checkAffixRounds() {
  using weakkey::core::Mode;
  I18n::instance().setLanguage(Language::Chinese, false);
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  MainWindow win(std::move(repo), {});
  win.resize(1240, 820);
  win.show();
  settle();
  const auto dir = qEnvironmentVariable("WEAKKEY_TEST_SHOTS");
  const auto shot = [&](const char* name) {
    settle();
    if (!dir.isEmpty()) win.grab().save(dir + QStringLiteral("/affix_%1.png").arg(QLatin1String(name)));
  };
  auto* modes = win.findChild<QComboBox*>(QStringLiteral("modeCombo"));
  modes->setCurrentIndex(modes->findData(static_cast<int>(Mode::Affix)));
  emit modes->activated(modes->currentIndex());
  settle();
  auto* practice = visibleChild<PracticeView>(win);
  shot("practice");
  std::set<std::string> seen;
  for (int round = 0; round < 3; ++round) {
    const std::string text = practice->currentRoundText();
    int i = 0;
    for (const char c : text) {
      const auto type = [&](char k) {
        QKeyEvent press(QEvent::KeyPress, k == ' ' ? int(Qt::Key_Space) : std::toupper(k), Qt::NoModifier, QString(QLatin1Char(k)));
        QApplication::sendEvent(practice, &press);
      };
      if (++i % 23 == 0) type(c == 'x' ? 'z' : 'x');
      type(c);
    }
    settle();
    auto* details = win.findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"));
    require(details && details->toPlainText().contains(QStringLiteral("本组词缀")), "the result lists the affixes");
    if (round == 2) shot("result");
    QKeyEvent next(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
    QApplication::sendEvent(practice, &next);
    settle();
  }
  const auto rounds = storage.loadAllSessions();
  require(rounds.size() == 3, "affix rounds are stored");
  for (const auto& s : rounds) {
    require(s.mode == Mode::Affix && s.track == "en" && s.focus.size() == 4, "affix record");
    for (const auto& id : s.focus) require(seen.insert(id).second, "an affix rests for two rounds");
  }
  require(weakkey::core::MetricsEngine::aggregate(rounds).letters.empty(), "affixes stay out of the weak-key model");
  win.switchToStatsTab(4);
  shot("records");
  I18n::instance().setLanguage(Language::English, false);
}

// An open keystroke replay fits on the result page: no scrolling, no empty box, and the keyboard gives
// only what is missing.
void checkReplayLayout() {
  I18n::instance().setLanguage(Language::Chinese, false);
  MainWindow win(std::make_unique<weakkey::storage::InMemorySessionRepository>(), {});
  win.show();
  settle();
  auto* practice = visibleChild<PracticeView>(win);
  auto* keyboard = win.findChild<KeyboardHeatmapWidget*>();
  auto* replay = win.findChild<QTextBrowser*>(QStringLiteral("replayBrowser"));
  auto* details = win.findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"));
  auto* toggle = win.findChild<QPushButton*>(QStringLiteral("replayToggleBtn"));
  auto* area = win.findChild<QScrollArea*>(QStringLiteral("resultScroll"));
  require(practice && keyboard && replay && details && area && toggle, "result page widgets");
  auto sessions = buildDemoSessions(QDateTime::currentMSecsSinceEpoch());
  const auto add = [&](const char* track, const char* scheme, const std::string& text) -> auto& {
    weakkey::core::SessionRecord rec;
    rec.id = std::string("replay-") + track;
    rec.track = track;
    rec.schemeId = scheme;
    rec.mode = weakkey::core::Mode::Letter;
    rec.text = text;
    rec.pos = static_cast<int>(text.size());
    double ts = 0;
    for (int i = 0; i < rec.pos; ++i) {
      const char c = text[static_cast<std::size_t>(i)];
      const double lat = 180 + i % 7 * 20;
      const auto key = [&](char32_t typed, bool firstTry) {
        weakkey::core::KeystrokeEvent e;
        e.pos = i;
        e.target = c;
        e.typed = typed;
        e.ok = typed == static_cast<char32_t>(c);
        e.firstTry = firstTry;
        e.tsMs = ts += lat;
        e.dtMs = lat;
        e.latMs = lat;
        rec.events.push_back(e);
      };
      const bool slip = i % 11 == 5;
      if (slip) key(U'~', true);
      key(static_cast<char32_t>(c), !slip);
    }
    sessions.push_back(std::move(rec));
    return sessions.back();
  };
  add("code", "code_cpp", "for (int i = 0; i < n; ++i) {\nif (a[i] != b[i]) {\nreturn false;\n}\n}\nstd::vector<int> out(n);\nout[0] = x;");
  std::string pinyin;
  std::vector<weakkey::core::TextUnit> units;
  for (int word = 0; word < 30; ++word) {
    for (const std::string syllable : {"xue", "xi"}) {
      units.push_back({"{\"word\":" + std::to_string(word) + ",\"start\":" + std::to_string(pinyin.size()) +
                       ",\"length\":" + std::to_string(syllable.size()) + ",\"syllable\":\"" + syllable + "\"}"});
      pinyin += syllable;
    }
  }
  auto& zh = add("zh-quanpin", "quanpin", pinyin);
  for (int word = 0; word < 30; ++word) zh.displayText += "学习";
  zh.units = std::move(units);
  const auto dir = qEnvironmentVariable("WEAKKEY_TEST_SHOTS");
  const auto keyboardHeight = [&] { return keyboard->isVisible() ? keyboard->height() : 0; };
  for (const std::string track : {"en", "zh-quanpin", "code"}) {
    // The round with the most mistakes has the fullest detail table.
    const weakkey::core::SessionRecord* record = nullptr;
    std::ptrdiff_t most = -1;
    for (const auto& s : sessions) {
      if (s.track != track) continue;
      const auto wrong = std::count_if(s.events.begin(), s.events.end(), [](const auto& e) { return !e.ok; });
      if (wrong > most) most = wrong, record = &s;
    }
    require(record, "demo round exists");
    win.resize(1026, 820);
    practice->replayHistoricalSession(*record);
    settle();
    require(replay->isVisible(), "history opens with the replay");
    toggle->click();
    settle();
    for (const QSize size : {QSize(1026, 820), QSize(1240, 780), QSize(1000, 712), QSize(900, 560), QSize(1240, 920),
                             QSize(1440, 1100), QSize(908, 816), QSize(1338, 806), QSize(981, 767), QSize(1111, 777)}) {
      win.resize(size);
      settle();
      const int before = keyboardHeight();
      const int table = details->height();
      // Whatever is laid out when the click returns is what gets painted first.
      const auto place = [&] {
        return std::array{area->height(), area->verticalScrollBar()->value(), keyboardHeight(),
                          keyboard->mapTo(&win, QPoint()).y()};
      };
      const auto still = [&](const auto& first, const char* what) {
        auto last = place();
        for (int pass = 0; pass < 6 && first == last; ++pass) {  // every step on the way could be painted
          QApplication::processEvents();
          last = place();
        }
        if (first == last) return;
        std::string text = track + " " + std::to_string(size.width()) + "x" + std::to_string(size.height()) + ": " + what;
        for (std::size_t i = 0; i < last.size(); ++i) text += " " + std::to_string(first[i]) + "->" + std::to_string(last[i]);
        throw std::runtime_error(text);
      };
      toggle->click();
      const auto opened = place();
      still(opened, "the page moves after the replay opens (area, scroll, keyboard height, keyboard y)");
      for (auto* slider : win.findChildren<QSlider*>()) {
        if (slider->isVisible() && slider->maximum() > 50) slider->setValue(slider->maximum());
      }
      settle();
      const int now = keyboardHeight();
      if (!dir.isEmpty()) {
        win.grab().save(dir + QStringLiteral("/%1_%2x%3.png").arg(QString::fromStdString(track)).arg(size.width()).arg(size.height()));
        std::cerr << track << ' ' << win.width() << 'x' << win.height() << " keyboard " << before << " -> " << now
                  << ", replay " << replay->height() << '/' << replay->document()->size().height() << ", scroll " << area->verticalScrollBar()->maximum()
                  << ", table " << table << (details->isVisible() ? " kept" : " folded") << '\n';
      }
      require(win.size() == size, "the replay does not grow the window");
      require(area->verticalScrollBar()->maximum() == 0, "an open replay needs no scrolling");
      require(now >= std::min(before, 170) && (before == 0) == (now == 0), "the keyboard is not flattened");
      require(!replay->toPlainText().contains(QStringLiteral("进度")), "no progress line under the replay");
      require(replay->height() <= replay->document()->size().height() + 24, "the replay box fits its text");
      auto* follow = replay->verticalScrollBar();
      require(follow->value() == follow->maximum(), "a shortened replay box shows the newest key");
      for (auto* b : replay->parentWidget()->findChildren<QPushButton*>()) {
        // The layout may trim one pixel of the style's outer margin.
        if (b->isVisible()) require(b->height() >= b->sizeHint().height() - 1, "replay buttons are not cut off");
      }
      toggle->click();
      const auto closed = place();
      still(closed, "the page moves after the replay closes (area, scroll, keyboard height, keyboard y)");
      require(details->isVisible() && details->height() == table && keyboardHeight() == before,
              "closing the replay restores the page");
    }
  }
  I18n::instance().setLanguage(Language::English, false);
}

void checkOverviewSchemeFilterAndScopeCount() {
  using namespace weakkey::core;
  I18n::instance().setLanguage(Language::English, false);
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();

  // Seed 4 EN sessions + 2 ZH-Quanpin sessions + 2 Shuangpin schemes (xiaohe, ziranma).
  for (int i = 0; i < 4; ++i) {
    SessionRecord rec;
    rec.id = "en_" + std::to_string(i);
    rec.startedAtMs = now - (10 - i) * 60000;
    rec.track = "en";
    rec.schemeId = "";
    rec.mode = Mode::Letter;
    rec.text = "the and";
    rec.pos = 7;
    storage.saveSession(rec);
  }
  for (int i = 0; i < 2; ++i) {
    SessionRecord rec;
    rec.id = "qp_" + std::to_string(i);
    rec.startedAtMs = now - (5 - i) * 60000;
    rec.track = "zh-quanpin";
    rec.schemeId = "quanpin";
    rec.mode = Mode::Letter;
    rec.text = "zhongguo";
    rec.displayText = "中国";
    rec.pos = 8;
    storage.saveSession(rec);
  }
  for (const auto& [id, scheme] : std::vector<std::pair<std::string, std::string>>{
           {"sp_xh", "xiaohe"}, {"sp_zr", "ziranma"}}) {
    SessionRecord rec;
    rec.id = id;
    rec.startedAtMs = now - 30000;
    rec.track = "zh-shuangpin";
    rec.schemeId = scheme;
    rec.mode = Mode::Letter;
    rec.text = "vsgo";
    rec.displayText = "中国";
    rec.pos = 4;
    storage.saveSession(rec);
  }

  AppSettings st;
  st.track = "zh-quanpin";
  st.schemeId = "quanpin";
  storage.saveSettings(st);

  MainWindow win(std::move(repo), {});
  win.resize(1280, 820);
  win.show();
  win.switchToStatsTab(0);
  settle();

  auto* filterCount = win.findChild<QLabel*>(QStringLiteral("filterCount"));
  auto* trackCombo = win.findChild<QComboBox*>(QStringLiteral("statsTrack"));
  auto* schemeCombo = win.findChild<QComboBox*>(QStringLiteral("statsScheme"));
  require(filterCount && trackCombo && schemeCombo, "overview filter controls exist");
  require(filterCount->text() == QStringLiteral("2 sessions"),
          "overview filterCount uses current scope total instead of cross-track denominator");
  require(schemeCombo->isHidden(), "statsScheme hidden on zh-quanpin");

  // Switch to zh-shuangpin: schemeCombo appears with 2 canonical schemes, no 'All' option.
  trackCombo->setCurrentIndex(trackCombo->findData(QStringLiteral("zh-shuangpin")));
  settle();
  require(!schemeCombo->isHidden() && schemeCombo->count() == 2,
          "statsScheme shows 2 locked canonical schemes for multi-scheme shuangpin");
  require(!schemeCombo->currentData().toString().isEmpty(),
          "statsScheme has no empty 'All schemes' option");
  require(filterCount->text() == QStringLiteral("1 session"),
          "statsScheme filters sessions to single locked scheme");
}

void checkV3WeaknessWorkbench() {
  using namespace weakkey::core;
  I18n::instance().setLanguage(Language::Chinese, false);
  settle();

  // 1 & 3. Chinese Quanpin: Keys / Sounds / Syllables show v3Scatter_, matching non-empty summary,
  //        Col 7 pin toggles without losing scroll position on focusOnly, no raw dim:/syl:,
  //        no "0.0 s" wall, and >30 syllables collapse with "Show all" expansion.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    const std::vector<std::string> syllables = {
        "zhong", "guo", "kai", "fa", "shi", "jian", "xue", "xi", "cheng", "xu",
        "she", "ji", "suan", "fa", "shu", "ju", "jie", "gou", "wang", "luo",
        "xi", "tong", "cao", "zuo", "nei", "cun", "jin", "cheng", "xian", "ban",
        "ben", "ce", "shi", "dai", "ma", "wen", "dang", "tu", "biao", "fen",
        "xi", "gong", "ju", "kuang", "jia", "mo", "kuai", "jie", "kou", "fu",
        "wu", "qi", "ke", "hu", "duan", "shu", "ru", "shu", "chu", "pan"};

    // Build 2 Quanpin sessions covering >35 unique syllables + active focus units
    for (int sIdx = 0; sIdx < 2; ++sIdx) {
      SessionRecord rec;
      rec.id = "qp_wb_" + std::to_string(sIdx);
      rec.startedAtMs = now - (2 - sIdx) * 60000;
      rec.mode = (sIdx == 0) ? Mode::Letter : Mode::Bigram;
      rec.layout = KeyboardLayoutId::QwertyUs;
      rec.track = "zh-quanpin";
      rec.schemeId = "quanpin";
      if (sIdx == 0) {
        rec.focus = {"z", "dim:0"};
      } else {
        rec.focus = {"syl:zhong"};
      }

      std::string text;
      double ts = 0.0;
      for (std::size_t uIdx = 0; uIdx < syllables.size(); ++uIdx) {
        if (!text.empty()) {
          const int spPos = static_cast<int>(text.size());
          text.push_back(' ');
          KeystrokeEvent sp;
          sp.pos = spPos;
          sp.target = ' ';
          sp.typed = ' ';
          sp.ok = true;
          sp.firstTry = true;
          sp.dtMs = 110.0;
          sp.latMs = 110.0;
          ts += 110.0;
          sp.tsMs = ts;
          rec.events.push_back(sp);
        }
        const int start = static_cast<int>(text.size());
        const auto& syl = syllables[uIdx];
        text += syl;
        rec.units.push_back({"{\"displayText\":\"字\",\"targetKeys\":\"" + syl + "\",\"syllable\":\"" + syl +
                             "\",\"word\":" + std::to_string(uIdx) + ",\"start\":" + std::to_string(start) +
                             ",\"length\":" + std::to_string(syl.size()) + "}"});
        for (std::size_t j = 0; j < syl.size(); ++j) {
          const int pos = start + static_cast<int>(j);
          const double dt = (syl[j] == 'z' || uIdx % 7 == 0) ? 260.0 : 130.0;
          const bool makeErr = (uIdx % 9 == 0 && j == 0);
          if (makeErr) {
            KeystrokeEvent err;
            err.pos = pos;
            err.target = syl[j];
            err.typed = 'x';
            err.ok = false;
            err.firstTry = true;
            err.dtMs = dt;
            ts += dt;
            err.tsMs = ts;
            rec.events.push_back(err);
          }
          KeystrokeEvent ok;
          ok.pos = pos;
          ok.target = syl[j];
          ok.typed = static_cast<char32_t>(syl[j]);
          ok.ok = true;
          ok.firstTry = !makeErr;
          ok.dtMs = dt;
          ok.latMs = dt;
          ts += dt;
          ok.tsMs = ts;
          rec.events.push_back(ok);
        }
      }
      rec.text = text;
      rec.parts = std::string(text.size(), 'p');
      rec.displayText = "测试中文弱点工作台";
      rec.pos = static_cast<int>(text.size());
      storage.saveSession(rec);
    }

    AppSettings st;
    st.track = "zh-quanpin";
    st.schemeId = "quanpin";
    storage.saveSettings(st);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 760);
    win.show();
    win.switchToStatsTab(2);
    settle();

    auto* scatter = win.findChild<ScatterPlotWidget*>(QStringLiteral("v3ScatterPlot"));
    auto* shiftCard = dynamic_cast<ShiftDiagnosticsCard*>(
        win.findChild<QWidget*>(QStringLiteral("v3ShiftDiagnosticsCard")));
    auto* table = win.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
    auto* summary = win.findChild<QLabel*>(QStringLiteral("weaknessSummaryLabel"));
    auto* showAllBtn = win.findChild<QPushButton*>(QStringLiteral("v3ShowAllBtn"));
    require(scatter && shiftCard && table && summary && showAllBtn, "v3 weakness workbench widgets exist");

    for (const int sub : {0, 1, 2}) {
      auto* subBtn = win.findChild<QPushButton*>(QStringLiteral("weaknessSub%1").arg(sub));
      require(subBtn != nullptr, "weakness sub button");
      subBtn->click();
      settle();

      require(scatter->isVisible() && !shiftCard->isVisible(),
              "quanpin sub-tabs show v3ScatterPlot and hide ShiftDiagnosticsCard");
      require(table->columnCount() == 8 && !table->isColumnHidden(7),
              "quanpin weakness table has 8 columns with visible Focus column");
      require(table->rowCount() > 0, "quanpin weakness table is non-empty");
      require(summary->isVisible() && !summary->text().trimmed().isEmpty(),
              "quanpin top summary matches active capsules with no blank");
      require(!summary->text().contains(QStringLiteral("dim:")) && !summary->text().contains(QStringLiteral("syl:")),
              "quanpin summary contains no raw dim:/syl: prefix");

      for (int r = 0; r < table->rowCount(); ++r) {
        const QString dimTxt = table->item(r, 0) ? table->item(r, 0)->text() : QString();
        const QString impTxt = table->item(r, 5) ? table->item(r, 5)->text() : QString();
        require(!dimTxt.contains(QStringLiteral("dim:")) && !dimTxt.contains(QStringLiteral("syl:")),
                "v3 table unit column has no raw dim:/syl:");
        require(impTxt != QStringLiteral("0.0 s"), "v3 table impact column eliminates 0.0 s");
      }

      if (sub == 0) {
        auto* scroll = visibleChild<QScrollArea>(win)->verticalScrollBar();
        scroll->setValue(64);
        settle();
        const int beforeScroll = scroll->value();
        require(beforeScroll > 0, "quanpin weakness page is scrollable");
        require(table->item(0, 7) && table->item(0, 7)->text() == QStringLiteral("+ 专练"),
                "initial col 7 is + 专练");
        emit table->cellClicked(0, 7);
        settle();
        require(table->item(0, 7)->text() == QStringLiteral("已选 ×"),
                "clicking col 7 pins unit");
        require(scroll->value() == beforeScroll,
                "focusOnly refresh preserves scroll position after pinning");
        auto* restoreBtn = win.findChild<QPushButton*>(QStringLiteral("v3RestoreAutoBtn"));
        require(restoreBtn && restoreBtn->isVisible(), "manual focus bar shows Restore Auto button");
        restoreBtn->click();
        settle();
        require(table->item(0, 7)->text() == QStringLiteral("+ 专练"),
                "Restore Auto clears manual focus");
        require(scroll->value() == beforeScroll,
                "focusOnly refresh preserves scroll position after Restore Auto");
      }

      if (sub == 2) {
        require(table->rowCount() > 30, "syllables sub-tab has > 30 items");
        require(!table->isRowHidden(0) && !table->isRowHidden(29) && table->isRowHidden(30),
                "v3 table collapses rows > 30 by default");
        require(showAllBtn->isVisible(), "Show all button visible when rows > 30");
        showAllBtn->click();
        settle();
        require(!table->isRowHidden(30) && !table->isRowHidden(table->rowCount() - 1),
                "clicking Show all expands full v3 table");
      }
    }
  }

  // 2. Code Shift sub-tab: hides v3Scatter_, shows ShiftDiagnosticsCard, hides Col 7,
  //    and renders the error rate of shift:same_hand.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    SessionRecord codeRec;
    codeRec.id = "code_shift_wb";
    codeRec.startedAtMs = now - 30000;
    codeRec.mode = Mode::Letter;
    codeRec.layout = KeyboardLayoutId::QwertyUs;
    codeRec.track = "code";
    codeRec.schemeId = "code_cpp";
    codeRec.text = "a!b@c#d$e%";
    codeRec.parts = std::string(codeRec.text.size(), 'p');
    codeRec.pos = static_cast<int>(codeRec.text.size());

    double ts = 0.0;
    for (int i = 0; i < static_cast<int>(codeRec.text.size()); ++i) {
      const char ch = codeRec.text[static_cast<std::size_t>(i)];
      KeystrokeEvent e;
      e.pos = i;
      e.target = ch;
      e.typed = static_cast<char32_t>(ch);
      e.ok = true;
      e.firstTry = true;
      e.dtMs = 160.0;
      e.latMs = 160.0;
      ts += 160.0;
      e.tsMs = ts;
      if (ch == '!' || ch == '@' || ch == '#') {
        e.shift = ShiftSide::L;  // Left-hand symbol with Left Shift -> same-hand Shift!
      } else if (ch == '$' || ch == '%') {
        e.shift = ShiftSide::R;  // Left-hand symbol with Right Shift -> opposite-hand Shift
      }
      codeRec.events.push_back(e);
    }
    storage.saveSession(codeRec);

    AppSettings st;
    st.track = "code";
    st.schemeId = "code_cpp";
    storage.saveSettings(st);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(2);
    settle();

    auto* sub2 = win.findChild<QPushButton*>(QStringLiteral("weaknessSub2"));
    require(sub2 != nullptr, "code Shift sub-tab button");
    sub2->click();
    settle();

    auto* scatter = win.findChild<ScatterPlotWidget*>(QStringLiteral("v3ScatterPlot"));
    auto* shiftCard = dynamic_cast<ShiftDiagnosticsCard*>(
        win.findChild<QWidget*>(QStringLiteral("v3ShiftDiagnosticsCard")));
    auto* shiftNotice = win.findChild<QLabel*>(QStringLiteral("v3ShiftNoticeLabel"));
    auto* focusHost = win.findChild<QWidget*>(QStringLiteral("v3FocusChipsHost"));
    auto* table = win.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
    require(scatter && shiftCard && shiftNotice && focusHost && table, "code Shift widgets exist");
    require(!scatter->isVisible() && shiftCard->isVisible(),
            "Code Shift sub-tab hides v3ScatterPlot and shows ShiftDiagnosticsCard");
    require(shiftNotice->isVisible() && !focusHost->isVisible(),
            "Code Shift sub-tab hides focus chip bar and shows posture notice");
    require(table->isColumnHidden(7), "Code Shift sub-tab hides Focus column 7");

    bool foundSameHand = false;
    for (int r = 0; r < table->rowCount(); ++r) {
      if (auto* item = table->item(r, 0);
          item && item->data(Qt::UserRole + 13).toString() == QStringLiteral("shift:same_hand")) {
        foundSameHand = true;
        require(table->item(r, 4)->text().endsWith(QLatin1Char('%')), "same-hand Shift shows its error rate");
      }
    }
    require(foundSameHand, "Code Shift table contains shift:same_hand row");
  }

  I18n::instance().setLanguage(Language::English, false);
}

void checkWave3ABlindAuditRegressions() {
  using namespace weakkey::core;
  I18n::instance().setLanguage(Language::Chinese, false);
  settle();

  // P1-01: First import of two shuangpin schemes from empty history (when schemeCombo_->isVisible() is false
  // because rootStack_ is still on the first-run page) must filter activeFilteredSessions() to a single scheme,
  // while preserving legacy non-canonical single-scheme sessions (e.g. "cpp").
  {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    StatsView stats;
    AppSettings st;
    st.track = "zh-shuangpin";
    st.schemeId = "xiaohe";
    stats.refreshData(st, {}, {}, {}, {});

    std::vector<SessionRecord> twoSchemes;
    for (const auto& [id, scheme] : std::vector<std::pair<std::string, std::string>>{
             {"p101_xh", "xiaohe"}, {"p101_zr", "ziranma"}}) {
      SessionRecord rec;
      rec.id = id;
      rec.startedAtMs = now - 60000;
      rec.track = "zh-shuangpin";
      rec.schemeId = scheme;
      rec.mode = Mode::Letter;
      rec.layout = KeyboardLayoutId::QwertyUs;
      rec.text = "vsgo";
      rec.displayText = "中国";
      rec.pos = 4;
      twoSchemes.push_back(std::move(rec));
    }
    stats.refreshData(st, twoSchemes, {}, {}, {});
    const auto filtered = stats.activeFilteredSessions();
    require(filtered.size() == 1 && filtered[0].schemeId == "xiaohe",
            "P1-01: first import from empty history filters to single scheme without depending on isVisible()");

    // Legacy non-canonical single scheme (e.g. "cpp") remains visible and un-dropped.
    AppSettings legacySt;
    legacySt.track = "code";
    legacySt.schemeId = "code_cpp";
    SessionRecord legacyRec;
    legacyRec.id = "p101_legacy_cpp";
    legacyRec.startedAtMs = now - 30000;
    legacyRec.track = "code";
    legacyRec.schemeId = "cpp";
    legacyRec.mode = Mode::Letter;
    legacyRec.layout = KeyboardLayoutId::QwertyUs;
    legacyRec.text = "int x;";
    legacyRec.pos = 6;
    stats.refreshData(legacySt, {legacyRec}, {}, {}, {});
    require(stats.activeFilteredSessions().size() == 1 &&
                stats.activeFilteredSessions()[0].id == "p101_legacy_cpp",
            "P1-01: legacy non-canonical single scheme (cpp) is preserved");
  }

  // P1-02: Switching scheme refreshes layout candidates so a scheme with a different layout never lands on an empty view.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    auto makeSp = [&](const std::string& id, const std::string& scheme, KeyboardLayoutId lid, int minsAgo) {
      SessionRecord rec;
      rec.id = id;
      rec.startedAtMs = now - minsAgo * 60000;
      rec.track = "zh-shuangpin";
      rec.schemeId = scheme;
      rec.mode = Mode::Letter;
      rec.layout = lid;
      rec.text = "vsgo";
      rec.displayText = "中国";
      rec.pos = 4;
      storage.saveSession(rec);
    };
    makeSp("p102_xh_qw", "xiaohe", KeyboardLayoutId::QwertyUs, 3);
    makeSp("p102_xh_dv", "xiaohe", KeyboardLayoutId::Dvorak, 2);
    makeSp("p102_zr_qw", "ziranma", KeyboardLayoutId::QwertyUs, 1);

    AppSettings st;
    st.track = "zh-shuangpin";
    st.schemeId = "xiaohe";
    st.layout = KeyboardLayoutId::QwertyUs;
    storage.saveSettings(st);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(0);
    settle();

    auto* stats = win.findChild<StatsView*>();
    auto* schemeCombo = win.findChild<QComboBox*>(QStringLiteral("statsScheme"));
    auto* layoutCombo = win.findChild<QComboBox*>(QStringLiteral("statsLayout"));
    require(stats && schemeCombo && layoutCombo, "P1-02: stats scope combos exist");
    require(!layoutCombo->isHidden() && layoutCombo->count() == 2, "P1-02: xiaohe has 2 layouts");

    const int dvIdx = layoutCombo->findData(QStringLiteral("dvorak"));
    require(dvIdx >= 0, "P1-02: dvorak layout option exists for xiaohe");
    layoutCombo->setCurrentIndex(dvIdx);
    settle();
    require(stats->activeFilteredSessions().size() == 1 &&
                stats->activeFilteredSessions()[0].layout == KeyboardLayoutId::Dvorak,
            "P1-02: xiaohe + dvorak filters to 1 session");

    const int zrIdx = schemeCombo->findData(QStringLiteral("ziranma"));
    require(zrIdx >= 0, "P1-02: ziranma scheme option exists");
    schemeCombo->setCurrentIndex(zrIdx);
    settle();
    require(layoutCombo->isHidden(), "P1-02: single-layout ziranma hides layout combo");
    require(stats->activeFilteredSessions().size() == 1 &&
                stats->activeFilteredSessions()[0].schemeId == "ziranma" &&
                stats->activeFilteredSessions()[0].layout == KeyboardLayoutId::QwertyUs,
            "P1-02: switching to ziranma re-syncs layout and never lands on empty page");
  }

  // Helper to construct a realistic zh-quanpin session with controllable syllables, focus, latency, and timestamp.
  auto makeQpSession = [](const std::string& id, qint64 startedAtMs, const std::vector<std::string>& focus,
                          const std::vector<std::string>& words, double zLatMs, double baseLatMs,
                          char partTag = 'p', bool holdoutVerify = false) {
    SessionRecord rec;
    rec.id = id;
    rec.startedAtMs = startedAtMs;
    rec.mode = Mode::Letter;
    rec.layout = KeyboardLayoutId::QwertyUs;
    rec.track = "zh-quanpin";
    rec.schemeId = "quanpin";
    rec.focus = focus;
    std::string text;
    double ts = 0.0;
    for (std::size_t wIdx = 0; wIdx < words.size(); ++wIdx) {
      if (!text.empty()) {
        const int spPos = static_cast<int>(text.size());
        text.push_back(' ');
        KeystrokeEvent sp;
        sp.pos = spPos;
        sp.target = ' ';
        sp.typed = ' ';
        sp.ok = true;
        sp.firstTry = true;
        sp.dtMs = baseLatMs;
        sp.latMs = baseLatMs;
        ts += baseLatMs;
        sp.tsMs = ts;
        rec.events.push_back(sp);
      }
      const int start = static_cast<int>(text.size());
      const auto& syl = words[wIdx];
      text += syl;
      const int end = static_cast<int>(text.size());
      if (holdoutVerify && syl.find('z') != std::string::npos) {
        rec.probePlan.push_back({"{\"start\":" + std::to_string(start) + ",\"end\":" + std::to_string(end) +
                                 ",\"holdout\":true,\"availableWords\":3,\"verifyKey\":\"z\"}"});
      }
      rec.units.push_back({"{\"displayText\":\"字\",\"targetKeys\":\"" + syl + "\",\"syllable\":\"" + syl +
                           "\",\"word\":" + std::to_string(wIdx) + ",\"start\":" + std::to_string(start) +
                           ",\"length\":" + std::to_string(syl.size()) + "}"});
      for (std::size_t j = 0; j < syl.size(); ++j) {
        const int pos = start + static_cast<int>(j);
        const double dt = (syl[j] == 'z') ? zLatMs : baseLatMs;
        KeystrokeEvent ok;
        ok.pos = pos;
        ok.target = syl[j];
        ok.typed = static_cast<char32_t>(syl[j]);
        ok.ok = true;
        ok.firstTry = true;
        ok.dtMs = dt;
        ok.latMs = dt;
        ts += dt;
        ok.tsMs = ts;
        rec.events.push_back(ok);
      }
    }
    rec.text = text;
    rec.parts = std::string(text.size(), partTag);
    rec.displayText = "测试";
    rec.pos = static_cast<int>(text.size());
    return rec;
  };

  // P1-06: Switching time range to "Today" must still preserve full-history mastered (Phase::Done) status in DetailDialog.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 dayMs = 86400000LL;
    const std::vector<std::string> words = {
        "zhong", "guo", "zhe", "li", "zai", "na", "zhong", "zhe", "zai", "kai", "fa", "shi"};

    // Day -6: enough steady practice -> PendingVerify. Days -5 and -4: held-out words -> Done, due on day -3.
    // Days -3 and -2: the review passes -> Done until day +1, so still Done today.
    for (int i = 0; i < 4; ++i)
      storage.saveSession(makeQpSession("p106_a" + std::to_string(i), now - 6 * dayMs + i, {"z"}, words, 120.0, 122.0, 't', false));
    for (int day = 5; day >= 2; --day)
      storage.saveSession(makeQpSession("p106_v" + std::to_string(day), now - day * dayMs, {}, words, 120.0, 122.0, 'p', true));
    // Today: one regular session containing "z" (by itself in filteredEngine it would NOT be Done).
    storage.saveSession(makeQpSession("p106_today", now - 60000, {}, words, 125.0, 140.0, 'p', false));

    AppSettings st;
    st.track = "zh-quanpin";
    st.schemeId = "quanpin";
    st.statsRange = StatsRange::Today;
    storage.saveSettings(st);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(2);
    settle();

    auto* stats = win.findChild<StatsView*>();
    auto* table = win.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
    require(stats && table, "P1-06: stats and weakness table exist");

    int zRow = -1;
    for (int r = 0; r < table->rowCount(); ++r) {
      if (auto* item = table->item(r, 0);
          item && item->data(Qt::UserRole + 13).toString() == QStringLiteral("z")) {
        zRow = r;
        break;
      }
    }
    require(zRow >= 0, "P1-06: unit 'z' present in Today weakness table");
    require(table->item(zRow, 6) && table->item(zRow, 6)->text().contains(QStringLiteral("已练好")),
            "P1-06: weakness table shows full-history Mastered status under Today range");

    bool captured = false;
    DetailDialog::V3Context capturedCtx;
    QString dialogBadgeText;
    bool dialogBadgeVisible = false;
    bool timedOut = false;
    QObject::connect(stats, &StatsView::openV3DetailRequested, stats,
                     [&](const QString& key, const DetailDialog::V3Context& ctx) {
                       if (key == QStringLiteral("z")) {
                         captured = true;
                         capturedCtx = ctx;
                       }
                     });
    QElapsedTimer elapsed;
    elapsed.start();
    QTimer closer;
    closer.setInterval(10);
    QObject::connect(&closer, &QTimer::timeout, [&]() {
      if (auto* dlg = qobject_cast<DetailDialog*>(QApplication::activeModalWidget())) {
        if (auto* badge = dlg->findChild<QLabel*>(QStringLiteral("detailStateBadge"))) {
          dialogBadgeVisible = !badge->isHidden();
          dialogBadgeText = badge->text();
        }
        closer.stop();
        dlg->reject();
      } else if (elapsed.elapsed() > 3000) {
        timedOut = true;
        closer.stop();
        if (auto* modal = QApplication::activeModalWidget()) modal->close();
      }
    });
    closer.start();
    emit table->cellClicked(zRow, 0);
    closer.stop();
    settle();
    require(!timedOut, "P1-06: DetailDialog modal timeout");
    require(captured && capturedCtx.capsule && capturedCtx.capsule->phase == Phase::Done,
            "P1-06: openScopedDetail under Today range preserves full-history Phase::Done capsule");
    require(dialogBadgeVisible && dialogBadgeText == QStringLiteral("已练好"),
            "P1-06: DetailDialog displays Mastered badge under Today range");
  }

  // P1-07: Active + resting capsule displays "休息中" consistently across Overview, Weakness table, and DetailDialog.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const std::vector<std::string> words = {"zhong", "guo", "zhe", "li", "zai", "na"};

    // 8 consecutive focused rounds on "z" that stay slow (320ms vs 130ms) -> Phase::Active + flags.resting == true.
    for (int i = 0; i < 8; ++i) {
      storage.saveSession(makeQpSession("p107_" + std::to_string(i), now - (10 - i) * 60000,
                                        {"z"}, words, 320.0, 130.0, 't'));
    }

    AppSettings st;
    st.track = "zh-quanpin";
    st.schemeId = "quanpin";
    storage.saveSettings(st);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(0);
    settle();

    // Overview focus progress should show "休息中" (Rest), not "练习中".
    bool overviewHasRetest = false;
    for (auto* lbl : win.findChildren<QLabel*>()) {
      if (lbl->isVisible() && lbl->text().contains(QStringLiteral("休息中"))) {
        overviewHasRetest = true;
        break;
      }
    }
    require(overviewHasRetest, "P1-07: Overview shows 休息中 for Active + resting capsule");

    win.switchToStatsTab(2);
    settle();
    auto* stats = win.findChild<StatsView*>();
    auto* summary = win.findChild<QLabel*>(QStringLiteral("weaknessSummaryLabel"));
    auto* table = win.findChild<QTableWidget*>(QStringLiteral("v3WeaknessTable"));
    require(stats && summary && table, "P1-07: weakness widgets exist");
    require(summary->isVisible() && summary->text().contains(QStringLiteral("休息中")),
            "P1-07: Weakness summary shows 休息中 for Active + resting capsule");

    int zRow = -1;
    for (int r = 0; r < table->rowCount(); ++r) {
      if (auto* item = table->item(r, 0);
          item && item->data(Qt::UserRole + 13).toString() == QStringLiteral("z")) {
        zRow = r;
        break;
      }
    }
    require(zRow >= 0 && table->item(zRow, 6) && table->item(zRow, 6)->text() == QStringLiteral("休息中"),
            "P1-07: Weakness table Col 6 shows 休息中 for Active + resting capsule");

    bool captured = false;
    DetailDialog::V3Context capturedCtx;
    QString dialogBadgeText;
    bool dialogBadgeVisible = false;
    bool timedOut = false;
    QObject::connect(stats, &StatsView::openV3DetailRequested, stats,
                     [&](const QString& key, const DetailDialog::V3Context& ctx) {
                       if (key == QStringLiteral("z")) {
                         captured = true;
                         capturedCtx = ctx;
                       }
                     });
    QElapsedTimer elapsed;
    elapsed.start();
    QTimer closer;
    closer.setInterval(10);
    QObject::connect(&closer, &QTimer::timeout, [&]() {
      if (auto* dlg = qobject_cast<DetailDialog*>(QApplication::activeModalWidget())) {
        if (auto* badge = dlg->findChild<QLabel*>(QStringLiteral("detailStateBadge"))) {
          dialogBadgeVisible = !badge->isHidden();
          dialogBadgeText = badge->text();
        }
        closer.stop();
        dlg->reject();
      } else if (elapsed.elapsed() > 3000) {
        timedOut = true;
        closer.stop();
        if (auto* modal = QApplication::activeModalWidget()) modal->close();
      }
    });
    closer.start();
    emit table->cellClicked(zRow, 0);
    closer.stop();
    settle();
    require(!timedOut, "P1-07: DetailDialog modal timeout");
    require(captured && capturedCtx.capsule && capturedCtx.capsule->phase == Phase::Active &&
                capturedCtx.capsule->flags.resting,
            "P1-07: Detail context carries Active + resting capsule");
    require(dialogBadgeVisible && dialogBadgeText == QStringLiteral("休息中"),
            "P1-07: DetailDialog displays 休息中 badge for Active + resting capsule");
  }

  // P1-08: Dvorak history viewed while active practice layout is QWERTY classifies confusion pairs using Dvorak.
  {
    auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
    auto& storage = *repo;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    // On Dvorak, 'a' and 'o' are Adjacent (left home row). On QWERTY, 'a' and 'o' are CrossHand!
    SessionRecord rec;
    rec.id = "p108_dvorak";
    rec.startedAtMs = now - 60000;
    rec.track = "en";
    rec.schemeId = "";
    rec.mode = Mode::Letter;
    rec.layout = KeyboardLayoutId::Dvorak;
    rec.text = "aoao";
    rec.parts = "pppp";
    rec.pos = 4;
    rec.events = {
        {0, 'a', 'o', false, true, false, 150.0, 0.0, 150.0},
        {0, 'a', 'a', true, false, false, 120.0, 120.0, 270.0},
        {1, 'o', 'o', true, true, false, 120.0, 120.0, 390.0},
        {2, 'a', 'o', false, true, false, 150.0, 0.0, 540.0},
        {2, 'a', 'a', true, false, false, 120.0, 120.0, 660.0},
        {3, 'o', 'o', true, true, false, 120.0, 120.0, 780.0},
    };
    storage.saveSession(rec);

    AppSettings st;
    st.track = "en";
    st.layout = KeyboardLayoutId::QwertyUs;  // Practice setting is QWERTY!
    storage.saveSettings(st);

    MainWindow win(std::move(repo), {});
    win.resize(1280, 820);
    win.show();
    win.switchToStatsTab(3);
    settle();

    auto* pairsTable = win.findChild<QTableWidget*>(QStringLiteral("confusionPairs"));
    require(pairsTable && pairsTable->rowCount() >= 1, "P1-08: confusionPairsTable populated");
    const QString expectedRel = fmt::relation(KeyboardLayout::relation('a', 'o', KeyboardLayoutId::Dvorak));
    const QString qwertyRel = fmt::relation(KeyboardLayout::relation('a', 'o', KeyboardLayoutId::QwertyUs));
    require(expectedRel != qwertyRel, "P1-08: sanity check that Dvorak and QWERTY disagree on a->o");
    const QString actualRel = pairsTable->item(0, 2) ? pairsTable->item(0, 2)->text() : QString();
    require(actualRel.contains(expectedRel) && !actualRel.contains(qwertyRel),
            "P1-08: Errors tab classifies Dvorak history using Dvorak layout even when settings.layout is QWERTY");
  }

  I18n::instance().setLanguage(Language::English, false);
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
  if (app.arguments().contains(QStringLiteral("--keys"))) {
    checkScopes();
    checkAffixRounds();
    checkLetterGroups();
    return 0;
  }
  if (app.arguments().contains(QStringLiteral("--replay"))) {
    checkReplayLayout();
    return 0;
  }
  if (app.arguments().contains(QStringLiteral("--volumes"))) {
    checkBackupVolumes();
    return 0;
  }
  for(std::size_t i=0;i<58;++i) {
    using namespace weakkey::v3;
    const auto name=fmt::v3UnitLabel("dim:"+std::to_string(i));
    const auto expected=i==23?T("zh.diag.zero_initial"):
        (i<23?T("zh.diag.initial"):T("zh.diag.final"))+QStringLiteral(" ")+
        QString::fromLatin1((i<23?kInitials23[i]:kFinals34[i-24]).data());
    require(name==expected,"canonical phonetic label");
  }
  for(const auto* id:{"sym::","sym:#","sym:?","cpair:::","dim:11","sym:%","sym:&","sym:/"}) {
    const auto key=QString::fromLatin1(id);
    QUrl url(fmt::detailHref(true,key));
    auto result=fmt::parseDetailPath(url.path());
    require(result && result->second==key,"lossless unit URL");
  }
  {
    using namespace weakkey::core;
    SessionRecord rec;
    rec.track="zh-quanpin";rec.schemeId="quanpin";rec.mode=Mode::Letter;
    rec.text="lv";rec.pos=2;rec.displayText="绿";
    rec.units={{R"({"word":0,"start":0,"length":2,"syllable":"lv"})"}};
    rec.events={{0,'l','l',true,true,false,0,{},0},{1,'v','v',true,true,false,133,133,133}};
    DetailDialog::V3Context ctx;
    ctx.scope={rec.layout,rec.track,rec.schemeId};
    ctx.track=weakkey::v3::Track::ZhQuanpin;
    ctx.scheme=weakkey::v3::SchemeId::Quanpin;
    EngineV3 eng(ctx.scope);
    eng.append(rec);
    ctx.causal=eng.impact().units.at("v");
    ctx.displayLabel=fmt::v3UnitLabel("v",ctx.track);
    DetailDialog dialog(true,QStringLiteral("v"),{},{rec},{},{},{},{});
    dialog.setV3Context(ctx);
    auto sparks=dialog.findChildren<MiniSparklineWidget*>();
    require(sparks.size()==2 && !sparks[0]->isHidden() && !sparks[1]->isHidden(),"pooled key detail trend");
    const auto labels=dialog.findChildren<QLabel*>();
    require(std::any_of(labels.begin(),labels.end(),[](auto* l){return l->text().contains(QStringLiteral("133 ms"));}),
            "observed physical key latency");
  }
  checkDemo();
  auto repo = std::make_unique<weakkey::storage::InMemorySessionRepository>();
  auto& storage = *repo;
  MainWindow window(std::move(repo), {});
  window.show();
  checkMistakes(window, storage);
  checkHintPainting();
  checkV3DeckPickerAndPractice(window, storage);
  window.enterDemoMode();
  checkFilteredFocus();
  for (const auto language : {Language::English, Language::Chinese}) {
    I18n::instance().setLanguage(language, false);
    window.switchToPracticeView();
    checkToolbar(window);
    checkErrors(window);
    for (const int width : {900, 1280}) {
      window.resize(width, 820);
      checkFocus(window, 0);
      checkFocus(window, 1);
    }
  }
  checkTrend(window);
  checkWideStatsLayout(window);
  checkRecords(window);
  window.exitDemoMode();
  require(!window.hasHistory(), "demo isolation");
  checkV3FiveTabStatsAndDetail();
  checkWave2Regressions();
  checkWaveB2QtPolishRegressions();
  checkWaveCFixQtRegressions();
  // --keys, --replay and --volumes run on their own, so slow machines stay within the time limit.
  checkUiPolishRegressions();
  checkOverviewSchemeFilterAndScopeCount();
  checkV3WeaknessWorkbench();
  checkWave3ABlindAuditRegressions();
  return 0;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
