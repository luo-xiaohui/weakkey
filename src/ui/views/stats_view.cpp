#include "ui/views/stats_view.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/metric_tile.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <unordered_set>

namespace weakkey::ui {

namespace {

constexpr int kSortValueRole = Qt::UserRole + 10;
constexpr int kSortNullRole = Qt::UserRole + 11;
constexpr int kSortTextRole = Qt::UserRole + 12;
constexpr int kKeyIdRole = Qt::UserRole + 13;
constexpr int kMatrixBgRole = Qt::UserRole + 20;
constexpr int kRecordIdRole = Qt::UserRole + 21;
constexpr int kRecordHasDrillRole = Qt::UserRole + 22;
const char* const kTrendMetricKey = "stats/trendMetric";

void bindSplitterState(QSplitter* split, const QString& key) {
  const QByteArray saved = QSettings().value(key).toByteArray();
  if (!saved.isEmpty()) {
    split->restoreState(saved);
  }
  QObject::connect(split, &QSplitter::splitterMoved, split,
                   [split, key]() { QSettings().setValue(key, split->saveState()); });
}

void repolishWidget(QWidget* w) {
  if (w && w->style()) {
    w->style()->unpolish(w);
    w->style()->polish(w);
  }
}

class MatrixCellDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const auto& pal = ThemeManager::instance().palette();
    const QVariant bgVar = index.data(kMatrixBgRole);
    if (bgVar.isValid() && bgVar.canConvert<QColor>()) {
      const QColor bg = qvariant_cast<QColor>(bgVar);
      if (bg.isValid()) {
        painter->save();
        painter->fillRect(option.rect, bg);
        painter->setPen(pal.text);
        painter->setFont(option.font);
        painter->drawText(option.rect, Qt::AlignCenter, index.data(Qt::DisplayRole).toString());
        if (option.state & QStyle::State_Selected) {
          painter->setRenderHint(QPainter::Antialiasing, true);
          painter->setPen(QPen(pal.accent, 1.5));
          painter->setBrush(Qt::NoBrush);
          painter->drawRect(QRectF(option.rect).adjusted(1.0, 1.0, -1.0, -1.0));
        }
        painter->restore();
        return;
      }
    }
    QStyledItemDelegate::paint(painter, option, index);
    if (option.state & QStyle::State_Selected) {
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing, true);
      painter->setPen(QPen(pal.accent, 1.5));
      painter->setBrush(Qt::NoBrush);
      painter->drawRect(QRectF(option.rect).adjusted(1.0, 1.0, -1.0, -1.0));
      painter->restore();
    }
  }
};

class NumericTableItem final : public QTableWidgetItem {
 public:
  NumericTableItem(const QString& displayText, double sortVal, bool isNull = false)
      : QTableWidgetItem(displayText) {
    setData(kSortValueRole, sortVal);
    setData(kSortNullRole, isNull);
    setData(kSortTextRole, false);
  }

  static NumericTableItem* makeText(const QString& displayText, const QString& sortKey = {}) {
    auto* item = new NumericTableItem(displayText, 0.0, false);
    item->setData(kSortValueRole, sortKey.isEmpty() ? displayText : sortKey);
    item->setData(kSortTextRole, true);
    return item;
  }

  bool operator<(const QTableWidgetItem& other) const override {
    const bool desc = tableWidget() && tableWidget()->horizontalHeader() &&
                      tableWidget()->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder;
    const bool myNull = data(kSortNullRole).toBool();
    const bool otherNull = other.data(kSortNullRole).toBool();
    if (myNull && otherNull) {
      return false;
    }
    if (myNull) {
      return desc;
    }
    if (otherNull) {
      return !desc;
    }
    if (data(kSortTextRole).toBool()) {
      return data(kSortValueRole).toString() < other.data(kSortValueRole).toString();
    }
    return data(kSortValueRole).toDouble() < other.data(kSortValueRole).toDouble();
  }
};

QString htmlEsc(const QString& s) {
  return s.toHtmlEscaped();
}

QString fmtPct(double r) {
  return QStringLiteral("%1%").arg(r * 100.0, 0, 'f', 1);
}

QString fmtSignedMs(double ms) {
  const double r = std::round(ms);
  return QStringLiteral("%1%2 ms").arg(r >= 0.0 ? QStringLiteral("+") : QStringLiteral("−"))
      .arg(static_cast<int>(std::abs(r)));
}

QString fmtDuration(int64_t totalMs) {
  const int mins = static_cast<int>(std::round(static_cast<double>(totalMs) / 60000.0));
  if (mins >= 60) {
    return QStringLiteral("%1 小时 %2 分").arg(mins / 60).arg(mins % 60);
  }
  if (mins >= 1) {
    return QStringLiteral("%1 分钟").arg(mins);
  }
  return QStringLiteral("%1 秒").arg(std::round(static_cast<double>(totalMs) / 1000.0), 0, 'f', 0);
}

QString fmtTimestamp(int64_t epochMs) {
  return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("MM/dd HH:mm"));
}

QString focusStateName(core::FocusState st) {
  switch (st) {
    case core::FocusState::Active:
      return QStringLiteral("正在攻");
    case core::FocusState::Done:
      return QStringLiteral("已攻破");
    case core::FocusState::Rest:
      return QStringLiteral("休息中");
    case core::FocusState::Past:
      return QStringLiteral("以前练过");
  }
  return {};
}

QString focusStatePillHtml(core::FocusState st, const ThemePalette& pal) {
  QColor bg = pal.surfaceAlt;
  QColor fg = pal.textMuted;
  switch (st) {
    case core::FocusState::Active:
      bg = ThemeManager::blendOver(pal.accentSoft, pal.surface);
      fg = pal.accent;
      break;
    case core::FocusState::Done:
      bg = ThemeManager::blendOver(pal.okSoft, pal.surface);
      fg = pal.ok;
      break;
    case core::FocusState::Rest:
      bg = ThemeManager::blendOver(pal.focusSoft, pal.surface);
      fg = pal.focus;
      break;
    case core::FocusState::Past:
      break;
  }
  return QStringLiteral("<span style='background:%1;color:%2;padding:1px 6px;border-radius:9px;font-size:11px;'>%3</span>")
      .arg(bg.name(), fg.name(), focusStateName(st));
}

int tabNameToIndex(const std::string& name) {
  if (name == "overview") return 0;
  if (name == "trend") return 1;
  if (name == "letters") return 2;
  if (name == "bigrams") return 3;
  if (name == "errors") return 4;
  if (name == "records") return 5;
  return 0;
}

std::string tabIndexToName(int idx) {
  switch (idx) {
    case 0: return "overview";
    case 1: return "trend";
    case 2: return "letters";
    case 3: return "bigrams";
    case 4: return "errors";
    case 5: return "records";
    default: return "overview";
  }
}

std::map<std::string, QString> computeTrendMap(const std::vector<core::SessionRecord>& filtered,
                                               bool isLetter) {
  std::map<std::string, QString> out;
  if (filtered.size() < 8) {
    return out;
  }
  std::vector<core::SessionRecord> earlier(filtered.begin(), filtered.end() - 5);
  std::vector<core::SessionRecord> recent(filtered.end() - 5, filtered.end());
  const auto aggA = core::MetricsEngine::aggregate(earlier);
  const auto aggB = core::MetricsEngine::aggregate(recent);

  if (isLetter) {
    for (const auto& [ch, y] : aggB.letters) {
      auto it = aggA.letters.find(ch);
      if (it == aggA.letters.end()) continue;
      const auto& x = it->second;
      if (x.latN < 8 || y.latN < 5) continue;
      const double meanA = x.latSum / x.latN;
      const double meanB = y.latSum / y.latN;
      if (!(meanA > 0.0) || !std::isfinite(meanA) || !std::isfinite(meanB)) continue;
      const double d = meanB / meanA - 1.0;
      if (!std::isfinite(d)) continue;
      if (std::abs(d) >= 0.05) {
        out[std::string(1, ch)] = QStringLiteral("%1 %2%")
                                      .arg(d < 0.0 ? QStringLiteral("快了") : QStringLiteral("慢了"))
                                      .arg(std::round(std::abs(d) * 100.0), 0, 'f', 0);
      }
    }
  } else {
    for (const auto& [bk, y] : aggB.bigrams) {
      auto it = aggA.bigrams.find(bk);
      if (it == aggA.bigrams.end()) continue;
      const auto& x = it->second;
      if (x.latN < 8 || y.latN < 5) continue;
      const double meanA = x.latSum / x.latN;
      const double meanB = y.latSum / y.latN;
      if (!(meanA > 0.0) || !std::isfinite(meanA) || !std::isfinite(meanB)) continue;
      const double d = meanB / meanA - 1.0;
      if (!std::isfinite(d)) continue;
      if (std::abs(d) >= 0.05) {
        out[bk] = QStringLiteral("%1 %2%")
                      .arg(d < 0.0 ? QStringLiteral("快了") : QStringLiteral("慢了"))
                      .arg(std::round(std::abs(d) * 100.0), 0, 'f', 0);
      }
    }
  }
  return out;
}

void configureDataTable(QTableWidget* tbl) {
  tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
  tbl->setSelectionBehavior(QAbstractItemView::SelectRows);
  tbl->setSelectionMode(QAbstractItemView::SingleSelection);
  tbl->setAlternatingRowColors(true);
  tbl->verticalHeader()->setVisible(false);
  tbl->horizontalHeader()->setStretchLastSection(true);
  tbl->horizontalHeader()->setHighlightSections(false);
  tbl->setShowGrid(false);
}

} // namespace

StatsView::StatsView(QWidget* parent) : QWidget(parent) {
  setupUi();
  // Theme switches only restyle colour-bearing rich text from cached results; charts repaint
  // themselves and keep their zoom / pinned state.
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &StatsView::restyleForTheme);
}

void StatsView::setCurrentTab(int index) {
  if (tabs_ && index >= 0 && index < tabs_->count()) {
    tabs_->setCurrentIndex(index);
  }
}

int StatsView::currentTab() const {
  return tabs_ ? tabs_->currentIndex() : 0;
}

void StatsView::setupUi() {
  auto* outer = new QHBoxLayout(this);
  outer->setContentsMargins(20, 12, 20, 16);
  outer->setSpacing(0);

  auto* col = new QWidget(this);
  col->setMaximumWidth(1120);
  col->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  auto* root = new QVBoxLayout(col);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(12);

  outer->addStretch(1);
  outer->addWidget(col, 100);
  outer->addStretch(1);

  // Top filter bar
  auto* filterRow = new QHBoxLayout();
  filterRow->setSpacing(10);

  filterRow->addWidget(new QLabel(QStringLiteral("范围"), col));
  rangeCombo_ = new QComboBox(col);
  rangeCombo_->addItem(QStringLiteral("全部"), QStringLiteral("all"));
  rangeCombo_->addItem(QStringLiteral("近10组"), QStringLiteral("10"));
  rangeCombo_->addItem(QStringLiteral("近30组"), QStringLiteral("30"));
  rangeCombo_->addItem(QStringLiteral("近7天"), QStringLiteral("7d"));
  filterRow->addWidget(rangeCombo_);

  filterRow->addSpacing(8);
  filterRow->addWidget(new QLabel(QStringLiteral("模式"), col));
  modeCombo_ = new QComboBox(col);
  modeCombo_->addItem(QStringLiteral("全部"), QStringLiteral("all"));
  modeCombo_->addItem(QStringLiteral("字母练习"), QStringLiteral("letter"));
  modeCombo_->addItem(QStringLiteral("组合练习"), QStringLiteral("bigram"));
  modeCombo_->addItem(QStringLiteral("标准测试"), QStringLiteral("test"));
  filterRow->addWidget(modeCombo_);

  filterRow->addStretch(1);

  filterCountLabel_ = new QLabel(QStringLiteral("共 0 组"), col);
  filterCountLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(filterCountLabel_);
  filterRow->addWidget(filterCountLabel_);

  resetFilterBtn_ = new QPushButton(QStringLiteral("重置筛选"), col);
  resetFilterBtn_->setProperty("variant", QStringLiteral("ghost"));
  resetFilterBtn_->setCursor(Qt::PointingHandCursor);
  resetFilterBtn_->setVisible(false);
  repolishWidget(resetFilterBtn_);
  filterRow->addWidget(resetFilterBtn_);

  root->addLayout(filterRow);

  // 6-Tab QTabWidget
  tabs_ = new QTabWidget(col);
  root->addWidget(tabs_, 1);

  // Tab 0: 总览
  auto* overviewTab = new QWidget(tabs_);
  auto* ovOuter = new QVBoxLayout(overviewTab);
  ovOuter->setContentsMargins(12, 12, 12, 12);
  overviewStack_ = new QStackedWidget(overviewTab);
  ovOuter->addWidget(overviewStack_);

  auto* ovPage = new QWidget(overviewStack_);
  auto* ovLayout = new QVBoxLayout(ovPage);
  ovLayout->setContentsMargins(0, 0, 0, 0);
  ovLayout->setSpacing(8);
  auto* tileRow = new QHBoxLayout();
  tileRow->setSpacing(8);
  for (const QString& title : {QStringLiteral("平均 WPM"), QStringLiteral("平均准确率"), QStringLiteral("练习组数"),
                               QStringLiteral("稳健波动"), QStringLiteral("词内均值 · 词首停顿")}) {
    auto* tile = new MetricTile(title, ovPage);
    tileRow->addWidget(tile, 1);
    overviewTiles_.push_back(tile);
  }
  ovLayout->addLayout(tileRow);
  overviewBrowser_ = new QTextBrowser(ovPage);
  overviewBrowser_->setOpenLinks(false);
  overviewBrowser_->setFrameShape(QFrame::NoFrame);
  overviewBrowser_->setProperty("borderless", true);
  repolishWidget(overviewBrowser_);
  ovLayout->addWidget(overviewBrowser_, 1);
  overviewStack_->addWidget(ovPage);

  // First-run / empty-filter guidance
  auto* emptyPage = new QWidget(overviewStack_);
  auto* emptyLay = new QVBoxLayout(emptyPage);
  emptyLay->setContentsMargins(24, 24, 24, 24);
  emptyLay->setSpacing(10);
  emptyLay->addStretch(1);
  emptyTitle_ = new QLabel(emptyPage);
  emptyTitle_->setAlignment(Qt::AlignCenter);
  emptyTitle_->setProperty("role", QStringLiteral("title"));
  emptyBody_ = new QLabel(emptyPage);
  emptyBody_->setAlignment(Qt::AlignCenter);
  emptyBody_->setWordWrap(true);
  emptyBody_->setProperty("role", QStringLiteral("muted"));
  emptyActionBtn_ = new QPushButton(emptyPage);
  emptyActionBtn_->setProperty("variant", QStringLiteral("primary"));
  emptyActionBtn_->setCursor(Qt::PointingHandCursor);
  repolishWidget(emptyTitle_);
  repolishWidget(emptyBody_);
  repolishWidget(emptyActionBtn_);
  emptyLay->addWidget(emptyTitle_);
  emptyLay->addWidget(emptyBody_);
  emptyLay->addWidget(emptyActionBtn_, 0, Qt::AlignHCenter);
  emptyLay->addStretch(2);
  overviewStack_->addWidget(emptyPage);
  tabs_->addTab(overviewTab, QStringLiteral("总览"));

  // Tab 1: 趋势
  auto* trendTab = new QWidget(tabs_);
  auto* trLayout = new QVBoxLayout(trendTab);
  trLayout->setContentsMargins(12, 12, 12, 12);
  trLayout->setSpacing(10);

  auto* trTop = new QHBoxLayout();
  trTop->setSpacing(8);
  trTop->addWidget(new QLabel(QStringLiteral("指标"), trendTab));
  trendMetricCombo_ = new QComboBox(trendTab);
  trendMetricCombo_->addItem(QStringLiteral("WPM"), static_cast<int>(TrendChartWidget::Metric::Wpm));
  trendMetricCombo_->addItem(QStringLiteral("准确率"), static_cast<int>(TrendChartWidget::Metric::Accuracy));
  trendMetricCombo_->addItem(QStringLiteral("节奏波动"), static_cast<int>(TrendChartWidget::Metric::RhythmIqr));
  trTop->addWidget(trendMetricCombo_);
  trTop->addSpacing(6);
  trTop->addWidget(new QLabel(QStringLiteral("口径"), trendTab));
  trendBasisCombo_ = new QComboBox(trendTab);
  trendBasisCombo_->addItem(QStringLiteral("整组"), QStringLiteral("all"));
  trendBasisCombo_->addItem(QStringLiteral("探针"), QStringLiteral("probe"));
  trendBasisCombo_->setToolTip(QStringLiteral("整组：整组所有字符\n探针：只算重点组里随机常用词部分，更能反映真实进步（仅影响 WPM / 准确率）"));
  trTop->addWidget(trendBasisCombo_);
  trTop->addSpacing(6);
  trendHintLabel_ = new QLabel(trendTab);
  trendHintLabel_->setProperty("role", QStringLiteral("muted"));
  trendHintLabel_->setMinimumWidth(40);
  trendHintLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  repolishWidget(trendHintLabel_);
  trTop->addWidget(trendHintLabel_, 1);

  trendRangeLabel_ = new QLabel(trendTab);
  trendRangeLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(trendRangeLabel_);
  trTop->addWidget(trendRangeLabel_);

  trendResetZoomBtn_ = new QPushButton(QStringLiteral("重置视图"), trendTab);
  trendResetZoomBtn_->setProperty("variant", QStringLiteral("ghost"));
  trendResetZoomBtn_->setCursor(Qt::PointingHandCursor);
  trendResetZoomBtn_->setVisible(false);
  trendResetZoomBtn_->setEnabled(false);
  repolishWidget(trendResetZoomBtn_);
  trTop->addWidget(trendResetZoomBtn_);

  trLayout->addLayout(trTop);

  trendChart_ = new TrendChartWidget(trendTab);
  trendChart_->setMinimumHeight(300);
  trLayout->addWidget(trendChart_, 1);
  tabs_->addTab(trendTab, QStringLiteral("趋势"));

  // Tab 2: 字母
  auto* lettersTab = new QWidget(tabs_);
  auto* ltLayout = new QVBoxLayout(lettersTab);
  ltLayout->setContentsMargins(12, 12, 12, 12);
  ltLayout->setSpacing(8);

  auto* ltSplit = new QSplitter(Qt::Vertical, lettersTab);
  lettersSplit_ = ltSplit;
  letterScatter_ = new ScatterPlotWidget(ltSplit);
  letterScatter_->setMinimumHeight(250);
  letterTable_ = new QTableWidget(ltSplit);
  configureDataTable(letterTable_);
  letterTable_->setProperty("clickableRows", true);
  repolishWidget(letterTable_);
  letterTable_->viewport()->setCursor(Qt::PointingHandCursor);
  letterTable_->setProperty("savedSortCol", 6);
  letterTable_->setProperty("savedSortOrder", static_cast<int>(Qt::DescendingOrder));
  connect(letterTable_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
          [this](int col, Qt::SortOrder order) {
            if (col >= 0) {
              letterTable_->setProperty("savedSortCol", col);
              letterTable_->setProperty("savedSortOrder", static_cast<int>(order));
            }
          });
  ltSplit->addWidget(letterScatter_);
  ltSplit->addWidget(letterTable_);
  ltSplit->setStretchFactor(0, 5);
  ltSplit->setStretchFactor(1, 5);
  ltLayout->addWidget(ltSplit, 1);
  tabs_->addTab(lettersTab, QStringLiteral("字母"));

  // Tab 3: 组合
  auto* bigramsTab = new QWidget(tabs_);
  auto* bgLayout = new QVBoxLayout(bigramsTab);
  bgLayout->setContentsMargins(12, 12, 12, 12);
  bgLayout->setSpacing(8);

  auto* bgTop = new QHBoxLayout();
  bgTop->addWidget(new QLabel(QStringLiteral("样本数下限"), bigramsTab));
  minBigramNSpin_ = new QSpinBox(bigramsTab);
  minBigramNSpin_->setRange(1, 200);
  minBigramNSpin_->setValue(10);
  minBigramNSpin_->setSuffix(QStringLiteral(" 次"));
  minBigramNSpin_->setMinimumWidth(92);
  bgTop->addWidget(minBigramNSpin_);
  bgTop->addStretch(1);
  bgLayout->addLayout(bgTop);

  auto* bgSplit = new QSplitter(Qt::Vertical, bigramsTab);
  bigramsSplit_ = bgSplit;
  bigramScatter_ = new ScatterPlotWidget(bgSplit);
  bigramScatter_->setMinimumHeight(250);
  bigramTable_ = new QTableWidget(bgSplit);
  configureDataTable(bigramTable_);
  bigramTable_->setProperty("clickableRows", true);
  repolishWidget(bigramTable_);
  bigramTable_->viewport()->setCursor(Qt::PointingHandCursor);
  bigramTable_->setProperty("savedSortCol", 6);
  bigramTable_->setProperty("savedSortOrder", static_cast<int>(Qt::DescendingOrder));
  connect(bigramTable_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
          [this](int col, Qt::SortOrder order) {
            if (col >= 0) {
              bigramTable_->setProperty("savedSortCol", col);
              bigramTable_->setProperty("savedSortOrder", static_cast<int>(order));
            }
          });
  bgSplit->addWidget(bigramScatter_);
  bgSplit->addWidget(bigramTable_);
  bgSplit->setStretchFactor(0, 5);
  bgSplit->setStretchFactor(1, 5);
  bgLayout->addWidget(bgSplit, 1);
  tabs_->addTab(bigramsTab, QStringLiteral("组合"));

  // Tab 4: 错误
  auto* errorsTab = new QWidget(tabs_);
  auto* erLayout = new QVBoxLayout(errorsTab);
  erLayout->setContentsMargins(12, 12, 12, 12);
  erLayout->setSpacing(10);

  auto* erTopSplit = new QSplitter(Qt::Vertical, errorsTab);
  errorsSplit_ = erTopSplit;
  erTopSplit->setHandleWidth(12);
  errorsSummaryBrowser_ = new QTextBrowser(erTopSplit);
  errorsSummaryBrowser_->setOpenLinks(false);
  errorsSummaryBrowser_->setFrameShape(QFrame::NoFrame);
  errorsSummaryBrowser_->setProperty("borderless", true);
  repolishWidget(errorsSummaryBrowser_);
  errorsSummaryBrowser_->setMinimumHeight(180);

  auto* erBottomSplit = new QSplitter(Qt::Horizontal, erTopSplit);
  errorsBottomSplit_ = erBottomSplit;
  erBottomSplit->setHandleWidth(12);
  auto* mxBox = new QWidget(erBottomSplit);
  auto* mxLayout = new QVBoxLayout(mxBox);
  mxLayout->setContentsMargins(0, 4, 0, 0);
  mxLayout->setSpacing(6);
  auto* mxTitle = new QLabel(QStringLiteral("错键矩阵（行 = 应打 Top 12 · 列 = 实打 Top 10 + 其他）"), mxBox);
  mxTitle->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px; padding-left: 2px;"));
  mxLayout->addWidget(mxTitle);
  confusionMatrixTable_ = new QTableWidget(mxBox);
  configureDataTable(confusionMatrixTable_);
  confusionMatrixTable_->setShowGrid(true);
  confusionMatrixTable_->setItemDelegate(new MatrixCellDelegate(confusionMatrixTable_));
  confusionMatrixTable_->verticalHeader()->setMinimumWidth(48);
  confusionMatrixTable_->horizontalHeader()->setMinimumHeight(36);
  confusionMatrixTable_->installEventFilter(this);
  matrixCornerLabel_ = new QLabel(QStringLiteral("实打 →\n应打 ↓"), confusionMatrixTable_);
  matrixCornerLabel_->setAlignment(Qt::AlignCenter);
  matrixCornerLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
  matrixCornerLabel_->setToolTip(QStringLiteral("行 = 应该打的键，列 = 实际按下的键"));
  mxLayout->addWidget(confusionMatrixTable_, 1);

  auto* pairBox = new QWidget(erBottomSplit);
  auto* pairLayout = new QVBoxLayout(pairBox);
  pairLayout->setContentsMargins(0, 4, 0, 0);
  pairLayout->setSpacing(6);
  auto* pairTitle = new QLabel(QStringLiteral("最常见混淆对"), pairBox);
  pairTitle->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px; padding-left: 2px;"));
  pairLayout->addWidget(pairTitle);
  confusionPairsTable_ = new QTableWidget(pairBox);
  configureDataTable(confusionPairsTable_);
  pairLayout->addWidget(confusionPairsTable_, 1);

  erBottomSplit->addWidget(mxBox);
  erBottomSplit->addWidget(pairBox);
  erBottomSplit->setStretchFactor(0, 6);
  erBottomSplit->setStretchFactor(1, 4);

  erTopSplit->addWidget(errorsSummaryBrowser_);
  erTopSplit->addWidget(erBottomSplit);
  erTopSplit->setStretchFactor(0, 4);
  erTopSplit->setStretchFactor(1, 6);
  erLayout->addWidget(erTopSplit, 1);
  tabs_->addTab(errorsTab, QStringLiteral("错误"));

  // Tab 5: 记录
  auto* recordsTab = new QWidget(tabs_);
  auto* recLayout = new QVBoxLayout(recordsTab);
  recLayout->setContentsMargins(12, 12, 12, 12);
  recLayout->setSpacing(8);

  recordsTable_ = new QTableWidget(recordsTab);
  configureDataTable(recordsTable_);
  recordsTable_->setProperty("clickableRows", true);
  repolishWidget(recordsTable_);
  recordsTable_->setContextMenuPolicy(Qt::DefaultContextMenu);
  recordsTable_->installEventFilter(this);
  recordsTable_->viewport()->installEventFilter(this);
  recLayout->addWidget(recordsTable_, 1);

  auto* pagerRow = new QHBoxLayout();
  pagerRow->setSpacing(6);
  recordReplayBtn_ = new QPushButton(QStringLiteral("回放"), recordsTab);
  recordDrillBtn_ = new QPushButton(QStringLiteral("错词短训"), recordsTab);
  recordDeleteBtn_ = new QPushButton(QStringLiteral("删除…"), recordsTab);
  for (QPushButton* b : {recordReplayBtn_, recordDrillBtn_, recordDeleteBtn_}) {
    b->setProperty("variant", QStringLiteral("ghost"));
    b->setCursor(Qt::PointingHandCursor);
    b->setEnabled(false);
    repolishWidget(b);
    pagerRow->addWidget(b);
  }
  recordDeleteBtn_->setToolTip(QStringLiteral("删除选中的记录（Delete）"));
  auto* recHint = new QLabel(QStringLiteral("双击回放 · 右键更多操作"), recordsTab);
  recHint->setProperty("role", QStringLiteral("muted"));
  repolishWidget(recHint);
  pagerRow->addSpacing(6);
  pagerRow->addWidget(recHint);
  pagerRow->addStretch(1);
  recordsPrevBtn_ = new QPushButton(QStringLiteral("上一页"), recordsTab);
  recordsPageLabel_ = new QLabel(QStringLiteral("第 1 / 1 页"), recordsTab);
  recordsNextBtn_ = new QPushButton(QStringLiteral("下一页"), recordsTab);
  pagerRow->addWidget(recordsPrevBtn_);
  pagerRow->addWidget(recordsPageLabel_);
  pagerRow->addWidget(recordsNextBtn_);
  pagerRow->addStretch(1);
  recLayout->addLayout(pagerRow);
  tabs_->addTab(recordsTab, QStringLiteral("记录"));

  auto emitFilterChanges = [this]() {
    emit filterSettingsChanged(QString::fromStdString(settings_.range),
                               QString::fromStdString(settings_.statsMode),
                               QString::fromStdString(settings_.statsTab),
                               settings_.minBigramN);
    emit settingsChanged(settings_);
  };

  // Signal connections
  connect(rangeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, emitFilterChanges](int idx) {
            settings_.range = rangeCombo_->itemData(idx).toString().toStdString();
            recordsPage_ = 0;
            emitFilterChanges();
            rebuildFilteredViews();
          });

  connect(modeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, emitFilterChanges](int idx) {
            settings_.statsMode = modeCombo_->itemData(idx).toString().toStdString();
            recordsPage_ = 0;
            emitFilterChanges();
            rebuildFilteredViews();
          });

  connect(resetFilterBtn_, &QPushButton::clicked, this, [this, emitFilterChanges]() {
    settings_.range = "all";
    settings_.statsMode = "all";
    recordsPage_ = 0;
    {
      const QSignalBlocker b1(rangeCombo_);
      const int rIdx = rangeCombo_->findData(QStringLiteral("all"));
      if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);
      const QSignalBlocker b2(modeCombo_);
      const int mIdx = modeCombo_->findData(QStringLiteral("all"));
      if (mIdx >= 0) modeCombo_->setCurrentIndex(mIdx);
    }
    emitFilterChanges();
    rebuildFilteredViews();
  });

  connect(tabs_, &QTabWidget::currentChanged, this, [this, emitFilterChanges](int idx) {
    settings_.statsTab = tabIndexToName(idx);
    emitFilterChanges();
  });

  connect(overviewBrowser_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
    const QString scheme = url.scheme();
    const QString path = url.path();
    if (scheme == QStringLiteral("detail")) {
      const auto parts = path.split(QLatin1Char(':'));
      if (parts.size() == 2) {
        emit openDetailRequested(parts[0] == QStringLiteral("letter"), parts[1], {});
      }
    } else if (scheme == QStringLiteral("tab")) {
      tabs_->setCurrentIndex(tabNameToIndex(path.toStdString()));
    }
  });

  {
    const int savedMetric = QSettings().value(QString::fromLatin1(kTrendMetricKey), 0).toInt();
    const int idx = trendMetricCombo_->findData(savedMetric);
    if (idx >= 0) {
      trendMetricCombo_->setCurrentIndex(idx);
    }
  }
  connect(trendMetricCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
    QSettings().setValue(QString::fromLatin1(kTrendMetricKey), trendMetricCombo_->currentData().toInt());
    populateTrendTab(cachedFiltered_);
  });
  connect(trendBasisCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    const QString basis = trendBasisCombo_->itemData(idx).toString();
    settings_.basis = basis.toStdString();
    trendChart_->setProbeBasis(basis == QStringLiteral("probe"));
    emit basisChanged(basis);
  });
  updateTrendHint();

  bindSplitterState(lettersSplit_, QStringLiteral("stats/split/letters"));
  bindSplitterState(bigramsSplit_, QStringLiteral("stats/split/bigrams"));
  bindSplitterState(errorsSplit_, QStringLiteral("stats/split/errors"));
  bindSplitterState(errorsBottomSplit_, QStringLiteral("stats/split/errorsBottom"));

  connect(emptyActionBtn_, &QPushButton::clicked, this, [this]() {
    if (!allSessions_.empty()) {
      resetFilterBtn_->click();
    } else {
      emit startPracticeRequested();
    }
  });

  connect(recordsTable_, &QTableWidget::itemSelectionChanged, this, &StatsView::updateRecordActions);
  connect(recordsTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int /*col*/) {
    if (auto* item = recordsTable_->item(row, 0)) {
      const QString id = item->data(kRecordIdRole).toString();
      if (!id.isEmpty()) {
        emit replaySessionRequested(id);
      }
    }
  });
  connect(recordReplayBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = selectedRecordId();
    if (!id.isEmpty()) {
      emit replaySessionRequested(id);
    }
  });
  connect(recordDrillBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = selectedRecordId();
    if (!id.isEmpty()) {
      emit startDrillRequested(id);
    }
  });
  connect(recordDeleteBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = selectedRecordId();
    if (!id.isEmpty()) {
      confirmDeleteRecord(id);
    }
  });

  connect(trendChart_, &TrendChartWidget::zoomChanged, this,
          [this](bool zoomed, const QString& rangeLabel) {
            if (trendRangeLabel_) {
              trendRangeLabel_->setText(rangeLabel);
            }
            if (trendResetZoomBtn_) {
              trendResetZoomBtn_->setVisible(zoomed);
              trendResetZoomBtn_->setEnabled(zoomed);
            }
          });
  connect(trendResetZoomBtn_, &QPushButton::clicked, trendChart_, &TrendChartWidget::resetZoom);

  connect(letterScatter_, &ScatterPlotWidget::itemToggledFocus, this,
          [this](const QString& key) { emit toggleManualFocusRequested(true, key); });
  connect(letterScatter_, &ScatterPlotWidget::itemClicked, this,
          [this](const QString& key, const QStringList& nearby) {
            emit openDetailRequested(true, key, nearby);
          });

  connect(letterTable_, &QTableWidget::cellClicked, this, [this](int row, int /*col*/) {
    if (auto* item = letterTable_->item(row, 0)) {
      const QString key = item->data(kKeyIdRole).toString();
      if (!key.isEmpty()) {
        emit openDetailRequested(true, key, {});
      }
    }
  });

  connect(minBigramNSpin_, qOverload<int>(&QSpinBox::valueChanged), this,
          [this, emitFilterChanges](int val) {
            settings_.minBigramN = val;
            emitFilterChanges();
            populateBigramsTab(cachedAgg_, cachedImp_);
          });

  connect(bigramScatter_, &ScatterPlotWidget::itemToggledFocus, this,
          [this](const QString& key) { emit toggleManualFocusRequested(false, key); });
  connect(bigramScatter_, &ScatterPlotWidget::itemClicked, this,
          [this](const QString& key, const QStringList& nearby) {
            emit openDetailRequested(false, key, nearby);
          });

  connect(bigramTable_, &QTableWidget::cellClicked, this, [this](int row, int /*col*/) {
    if (auto* item = bigramTable_->item(row, 0)) {
      const QString key = item->data(kKeyIdRole).toString();
      if (!key.isEmpty()) {
        emit openDetailRequested(false, key, {});
      }
    }
  });

  connect(recordsPrevBtn_, &QPushButton::clicked, this, [this]() {
    if (recordsPage_ > 0) {
      --recordsPage_;
      populateRecordsTab(cachedFiltered_);
    }
  });
  connect(recordsNextBtn_, &QPushButton::clicked, this, [this]() {
    ++recordsPage_;
    populateRecordsTab(cachedFiltered_);
  });
}

void StatsView::refreshData(
    const core::AppSettings& settings,
    const std::vector<core::SessionRecord>& allSessions,
    const std::unordered_map<std::string, core::SessionSummary>& summaries,
    const core::AggregateStats& globalAgg,
    const core::ImpactModel& globalImpact) {
  settings_ = settings;
  allSessions_ = allSessions;
  summaries_ = summaries;
  globalAgg_ = globalAgg;
  globalImpact_ = globalImpact;

  {
    const QSignalBlocker b1(rangeCombo_);
    const int rIdx = rangeCombo_->findData(QString::fromStdString(settings_.range));
    if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);

    const QSignalBlocker b2(modeCombo_);
    const int mIdx = modeCombo_->findData(QString::fromStdString(settings_.statsMode));
    if (mIdx >= 0) modeCombo_->setCurrentIndex(mIdx);

    const QSignalBlocker b3(minBigramNSpin_);
    minBigramNSpin_->setValue(std::clamp(settings_.minBigramN, 1, 200));

    const QSignalBlocker b4(tabs_);
    tabs_->setCurrentIndex(tabNameToIndex(settings_.statsTab));

    const QSignalBlocker b5(trendBasisCombo_);
    const int bIdx = trendBasisCombo_->findData(QString::fromStdString(settings_.basis));
    trendBasisCombo_->setCurrentIndex(bIdx >= 0 ? bIdx : 0);
    trendChart_->setProbeBasis(settings_.basis == "probe");
  }

  rebuildFilteredViews();
}

void StatsView::jumpToRecord(const QString& sessionId) {
  highlightedSessionId_ = sessionId;
  const auto filtered = filterSessions();
  const int total = static_cast<int>(filtered.size());
  // Records are displayed newest-first
  for (int i = 0; i < total; ++i) {
    const auto& rec = filtered[static_cast<size_t>(total - 1 - i)];
    if (QString::fromStdString(rec.id) == sessionId) {
      recordsPage_ = i / kRecordsPerPage;
      break;
    }
  }
  tabs_->setCurrentIndex(5);
  populateRecordsTab(filtered);
}

std::vector<core::SessionRecord> StatsView::activeFilteredSessions() const {
  return filterSessions();
}

std::vector<core::SessionRecord> StatsView::filterSessions() const {
  std::vector<core::SessionRecord> modeMatched;
  modeMatched.reserve(allSessions_.size());
  for (const auto& s : allSessions_) {
    if (settings_.statsMode == "all" || core::modeToString(s.mode) == settings_.statsMode) {
      modeMatched.push_back(s);
    }
  }

  if (settings_.range == "all") {
    return modeMatched;
  }
  if (settings_.range == "10") {
    if (modeMatched.size() <= 10) return modeMatched;
    return {modeMatched.end() - 10, modeMatched.end()};
  }
  if (settings_.range == "30") {
    if (modeMatched.size() <= 30) return modeMatched;
    return {modeMatched.end() - 30, modeMatched.end()};
  }
  if (settings_.range == "7d") {
    const int64_t cutoff = QDateTime::currentMSecsSinceEpoch() - 7LL * 86400000LL;
    std::vector<core::SessionRecord> out;
    for (const auto& s : modeMatched) {
      if (s.startedAtMs >= cutoff) {
        out.push_back(s);
      }
    }
    return out;
  }
  return modeMatched;
}

void StatsView::rebuildFilteredViews() {
  const auto filtered = filterSessions();
  if (filterCountLabel_) {
    filterCountLabel_->setText(QStringLiteral("共 %1 组").arg(filtered.size()));
  }
  if (resetFilterBtn_) {
    resetFilterBtn_->setVisible(settings_.range != "all" || settings_.statsMode != "all");
  }
  const bool isUnfiltered = (filtered.size() == allSessions_.size());
  cachedAgg_ = isUnfiltered ? globalAgg_ : core::MetricsEngine::aggregate(filtered);
  cachedImp_ = isUnfiltered ? globalImpact_ : core::MetricsEngine::computeImpact(filtered);
  cachedFiltered_ = filtered;

  populateOverviewTab(cachedFiltered_, cachedAgg_, cachedImp_);
  populateTrendTab(cachedFiltered_);
  populateLettersTab(cachedAgg_, cachedImp_);
  populateBigramsTab(cachedAgg_, cachedImp_);
  populateErrorsTab(cachedAgg_);
  populateRecordsTab(cachedFiltered_);
}

void StatsView::restyleForTheme() {
  // Only views that bake palette colours into rich text / item brushes are re-rendered,
  // from the cached filtered snapshot. No aggregation or impact model is recomputed.
  populateOverviewTab(cachedFiltered_, cachedAgg_, cachedImp_);
  populateErrorsTab(cachedAgg_);
  populateRecordsTab(cachedFiltered_);
  positionMatrixCorner();
}

void StatsView::updateTrendHint() {
  if (trendHintLabel_) {
    const QString hint = TrendChartWidget::interactionHint();
    trendHintLabel_->setText(hint);
    trendHintLabel_->setToolTip(hint);
  }
}

void StatsView::positionMatrixCorner() {
  if (!confusionMatrixTable_ || !matrixCornerLabel_) {
    return;
  }
  const int fw = confusionMatrixTable_->frameWidth();
  const int w = confusionMatrixTable_->verticalHeader()->isVisible() ? confusionMatrixTable_->verticalHeader()->width() : 0;
  const int h = confusionMatrixTable_->horizontalHeader()->height();
  const auto& pal = ThemeManager::instance().palette();
  matrixCornerLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; font-size: 10px; border-top-left-radius: 7px;"
                     " border-bottom: 1px solid %3; }")
          .arg(pal.surfaceAlt.name(), pal.textMuted.name(), pal.border.name()));
  matrixCornerLabel_->setGeometry(fw, fw, std::max(0, w), std::max(0, h));
  matrixCornerLabel_->setVisible(w > 0 && h > 0 && confusionMatrixTable_->rowCount() > 0);
  matrixCornerLabel_->raise();
}

bool StatsView::eventFilter(QObject* watched, QEvent* event) {
  if (watched == confusionMatrixTable_ &&
      (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show)) {
    QTimer::singleShot(0, this, &StatsView::positionMatrixCorner);
  } else if (recordsTable_ && watched == recordsTable_ && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    const QString id = selectedRecordId();
    if (!id.isEmpty() && (ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace)) {
      confirmDeleteRecord(id);
      return true;
    }
    if (!id.isEmpty() && (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
      emit replaySessionRequested(id);
      return true;
    }
  } else if (recordsTable_ && watched == recordsTable_->viewport() && event->type() == QEvent::ContextMenu) {
    auto* ce = static_cast<QContextMenuEvent*>(event);
    const int row = recordsTable_->rowAt(ce->pos().y());
    if (row < 0) {
      return false;
    }
    recordsTable_->selectRow(row);
    const QString id = selectedRecordId();
    if (id.isEmpty()) {
      return false;
    }
    QMenu menu(this);
    QAction* replayAct = menu.addAction(QStringLiteral("回放这一组"));
    QAction* drillAct = menu.addAction(QStringLiteral("错词短训"));
    drillAct->setEnabled(recordDrillBtn_->isEnabled());
    menu.addSeparator();
    QAction* delAct = menu.addAction(QStringLiteral("删除记录…"));
    QAction* chosen = menu.exec(ce->globalPos());
    if (chosen == replayAct) {
      emit replaySessionRequested(id);
    } else if (chosen == drillAct) {
      emit startDrillRequested(id);
    } else if (chosen == delAct) {
      confirmDeleteRecord(id);
    }
    return true;
  }
  return QWidget::eventFilter(watched, event);
}

QString StatsView::selectedRecordId() const {
  if (!recordsTable_) {
    return {};
  }
  const auto rows = recordsTable_->selectionModel() ? recordsTable_->selectionModel()->selectedRows()
                                                    : QModelIndexList{};
  if (rows.isEmpty()) {
    return {};
  }
  if (auto* item = recordsTable_->item(rows.front().row(), 0)) {
    return item->data(kRecordIdRole).toString();
  }
  return {};
}

void StatsView::updateRecordActions() {
  const QString id = selectedRecordId();
  bool hasDrill = false;
  if (!id.isEmpty()) {
    if (auto* item = recordsTable_->item(recordsTable_->currentRow(), 0)) {
      hasDrill = item->data(kRecordHasDrillRole).toBool();
    }
  }
  recordReplayBtn_->setEnabled(!id.isEmpty());
  recordDrillBtn_->setEnabled(!id.isEmpty() && hasDrill);
  recordDrillBtn_->setToolTip(!id.isEmpty() && !hasDrill ? QStringLiteral("本组无明显错慢词") : QString());
  recordDeleteBtn_->setEnabled(!id.isEmpty());
}

void StatsView::confirmDeleteRecord(const QString& recId) {
  const std::string idStd = recId.toStdString();
  const core::SessionRecord* rec = nullptr;
  for (const auto& s : allSessions_) {
    if (s.id == idStd) {
      rec = &s;
      break;
    }
  }
  if (rec == nullptr) {
    return;
  }
  core::SessionSummary m;
  if (auto it = summaries_.find(rec->id); it != summaries_.end()) {
    m = it->second;
  }
  QMessageBox box(this);
  box.setIcon(QMessageBox::Warning);
  box.setWindowTitle(QStringLiteral("删除练习记录"));
  box.setText(QStringLiteral("确定删除这组练习记录吗？"));
  box.setInformativeText(
      QStringLiteral("%1 · %2 · %3 WPM · 准确率 %4\n删除后无法恢复。")
          .arg(QDateTime::fromMSecsSinceEpoch(rec->startedAtMs).toString(QStringLiteral("yyyy-MM-dd HH:mm")),
               QString::fromStdString(core::modeDisplayName(rec->mode)), QString::number(m.wpm, 'f', 1),
               fmtPct(m.acc)));
  QPushButton* cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
  QPushButton* confirmBtn = box.addButton(QStringLiteral("确认删除"), QMessageBox::DestructiveRole);
  confirmBtn->setProperty("variant", QStringLiteral("danger"));
  repolishWidget(confirmBtn);
  box.setDefaultButton(cancelBtn);
  box.setEscapeButton(cancelBtn);
  box.exec();
  if (box.clickedButton() == confirmBtn) {
    if (highlightedSessionId_ == recId) {
      highlightedSessionId_.clear();
    }
    emit deleteSessionRequested(recId);
  }
}

void StatsView::populateOverviewTab(const std::vector<core::SessionRecord>& filtered,
                                    const core::AggregateStats& agg,
                                    const core::ImpactModel& imp) {
  const auto& pal = ThemeManager::instance().palette();
  if (filtered.empty()) {
    if (allSessions_.empty()) {
      emptyTitle_->setText(QStringLiteral("还没有练习记录"));
      emptyBody_->setText(QStringLiteral("先打几组字母练习：前 3 组用常用词收集你的数据，之后这里会显示最拖慢你的字母、组合和错误类型。"));
      emptyActionBtn_->setText(QStringLiteral("开始练习"));
    } else {
      emptyTitle_->setText(QStringLiteral("这个范围内没有记录"));
      emptyBody_->setText(QStringLiteral("当前的时间范围和模式筛选下没有练习记录，可以放宽筛选再看。"));
      emptyActionBtn_->setText(QStringLiteral("重置筛选"));
    }
    overviewStack_->setCurrentIndex(1);
    return;
  }
  overviewStack_->setCurrentIndex(0);

  double sumWpm = 0.0;
  double bestWpm = 0.0;
  int64_t totalDurMs = 0;
  int totalKeys = 0;
  int totalOk = 0;
  double sumRhy = 0.0;
  double sumHes = 0.0;
  int count = 0;

  for (const auto& s : filtered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    const auto& m = it->second;
    sumWpm += m.wpm;
    bestWpm = std::max(bestWpm, m.wpm);
    totalDurMs += m.durationMs;
    totalKeys += m.keys;
    totalOk += m.ok;
    sumRhy += m.rhythmIqr;
    sumHes += static_cast<double>(m.hesitations);
    ++count;
  }

  const double avgWpm = count > 0 ? sumWpm / count : 0.0;
  const double avgAcc = totalKeys > 0 ? static_cast<double>(totalOk) / totalKeys : 0.0;
  const double avgRhy = count > 0 ? sumRhy / count : 0.0;
  const double avgHes = count > 0 ? sumHes / count : 0.0;
  const QString startGapStr = (agg.startLat > 0.0 && agg.meanLat > 0.0)
                                  ? QStringLiteral("+%1 ms").arg(std::round(agg.startLat - agg.meanLat), 0, 'f', 0)
                                  : QStringLiteral("—");

  // Focus status across all history
  const auto fsl = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, allSessions_, globalImpact_);
  const auto fsb = core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, allSessions_, globalImpact_);

  auto renderFocusGroup = [&pal](const QString& label, const QString& typeStr,
                                 const std::map<std::string, core::FocusItemStatus>& fs) {
    QStringList rows;
    const core::FocusState order[] = {
        core::FocusState::Active, core::FocusState::Done, core::FocusState::Rest, core::FocusState::Past};
    for (auto st : order) {
      QStringList chips;
      for (const auto& [k, info] : fs) {
        if (info.status != st) continue;
        const QString kq = QString::fromStdString(k);
        const QString exTxt = info.startExcess
                                  ? QStringLiteral("%1→%2 ms")
                                        .arg(std::round(*info.startExcess), 0, 'f', 0)
                                        .arg(std::round(info.excess), 0, 'f', 0)
                                  : QStringLiteral("%1 ms").arg(std::round(info.excess), 0, 'f', 0);
        chips.push_back(
            QStringLiteral("<a href='detail:%1:%2' style='text-decoration:none;color:%3;'>"
                           "<span style=\"font-family:%7;font-weight:700;background:%4;padding:1px 6px;border-radius:6px;\">%2</span>"
                           " <span style='font-size:11px;color:%5;'>%6</span></a>")
                .arg(typeStr, htmlEsc(kq), pal.text.name(), pal.surfaceAlt.name(), pal.textMuted.name(), exTxt,
                     ThemeManager::monoCss()));
      }
      if (!chips.isEmpty()) {
        rows.push_back(QStringLiteral("<tr><td width='76' valign='top'>%1</td><td>%2</td></tr>")
                           .arg(focusStatePillHtml(st, pal), chips.join(QStringLiteral("&nbsp;&nbsp;"))));
      }
    }
    if (rows.isEmpty()) {
      return QStringLiteral("<div><b>%1</b><div class='muted'>还没有练过这个模式的重点</div></div>").arg(label);
    }
    return QStringLiteral("<div><b>%1</b><table class='mini'>%2</table></div>").arg(label, rows.join(QString()));
  };

  // Top bottlenecks
  const auto topLetters = core::AdaptiveEngine::rankImpact(core::Mode::Letter, imp);
  const auto topBigrams = core::AdaptiveEngine::rankImpact(core::Mode::Bigram, imp);

  auto renderBottlenecks = [&pal](const QString& typeStr, const std::vector<core::RankedImpact>& items,
                                  const std::map<std::string, core::FocusItemStatus>& fs) {
    if (items.empty()) {
      return QStringLiteral("<div class='muted'>数据还不够</div>");
    }
    QString html = QStringLiteral("<table class='mini'>");
    const size_t n = std::min<size_t>(5, items.size());
    for (size_t i = 0; i < n; ++i) {
      const auto& it = items[i];
      const QString kq = QString::fromStdString(it.key);
      QString pill;
      if (auto fit = fs.find(it.key); fit != fs.end() && fit->second.status != core::FocusState::Past) {
        pill = QStringLiteral(" ") + focusStatePillHtml(fit->second.status, pal);
      }
      html += QStringLiteral(
                  "<tr><td><a href='detail:%1:%2' style=\"font-family:%7;font-weight:700;color:%3;text-decoration:none;\">%2</a>%4</td>"
                  "<td align='right'>综合多 %5 ms · 每千词 %6 s</td></tr>")
                  .arg(typeStr, htmlEsc(kq), pal.accent.name(), pill)
                  .arg(std::round(it.excess), 0, 'f', 0)
                  .arg(it.impact / 1000.0, 0, 'f', 1)
                  .arg(ThemeManager::monoCss());
    }
    html += QStringLiteral("</table>");
    return html;
  };

  // Recent error distribution
  std::vector<std::pair<core::ErrorKind, int>> kinds(agg.errorKinds.begin(), agg.errorKinds.end());
  std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  int totalErrs = 0;
  for (const auto& [k, c] : kinds) totalErrs += c;
  QString errHtml;
  if (kinds.empty() || totalErrs == 0) {
    errHtml = QStringLiteral("<div class='muted'>没有错误记录</div>");
  } else {
    errHtml = QStringLiteral("<table class='mini'>");
    const size_t n = std::min<size_t>(5, kinds.size());
    for (size_t i = 0; i < n; ++i) {
      errHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2 次 · %3%</td></tr>")
                     .arg(htmlEsc(QString::fromStdString(core::errorKindDisplayName(kinds[i].first))))
                     .arg(kinds[i].second)
                     .arg(std::round(100.0 * kinds[i].second / totalErrs), 0, 'f', 0);
    }
    errHtml += QStringLiteral("</table>");
  }

  overviewTiles_[0]->setValue(QString::number(avgWpm, 'f', 1));
  overviewTiles_[0]->setSubtitle(QStringLiteral("最好一组 %1").arg(std::round(bestWpm), 0, 'f', 0));
  overviewTiles_[1]->setValue(fmtPct(avgAcc),
                              core::isAccOk(avgAcc, settings_.targetAcc) ? MetricTile::Tone::Ok : MetricTile::Tone::Normal);
  overviewTiles_[1]->setSubtitle(QStringLiteral("目标 %1%").arg(settings_.targetAcc));
  overviewTiles_[2]->setValue(QString::number(filtered.size()));
  overviewTiles_[2]->setSubtitle(fmtDuration(totalDurMs));
  overviewTiles_[3]->setValue(QStringLiteral("%1%").arg(std::round(avgRhy * 100.0), 0, 'f', 0));
  overviewTiles_[3]->setSubtitle(QStringLiteral("平均卡顿 %1 处/组").arg(avgHes, 0, 'f', 1));
  overviewTiles_[4]->setValue(agg.meanLat > 0.0 ? QStringLiteral("%1 ms").arg(std::round(agg.meanLat), 0, 'f', 0)
                                                : QStringLiteral("—"));
  overviewTiles_[4]->setSubtitle(QStringLiteral("词首多停 %1").arg(startGapStr));

  const QString html = QStringLiteral(
      "<style>"
      "body { color:%1; font-size:13px; margin:0; }"
      "h3 { margin:0 0 6px 0; font-size:14px; color:%1; }"
      ".card { background:%2; border:1px solid %3; padding:12px 14px; }"
      ".muted { color:%4; font-size:12px; }"
      "table.mini { width:100%; border-collapse:collapse; margin-top:4px; }"
      "table.mini td { padding:5px 2px; border-top:1px solid %3; font-size:12px; }"
      "a.lnk { color:%5; text-decoration:none; font-size:12px; }"
      "</style>"
      "<table width='100%' cellspacing='8' cellpadding='0'><tr>"
      "<td class='card'><h3>攻破进度</h3>"
      "<table width='100%' cellspacing='10' cellpadding='0'><tr>"
      "<td width='50%' valign='top'>%6</td><td width='50%' valign='top'>%7</td>"
      "</tr></table></td></tr></table>"
      "<table width='100%' cellspacing='8' cellpadding='0'><tr>"
      "<td width='34%' valign='top' class='card'><h3>最该练的字母</h3>%8<div style='margin-top:8px;'><a class='lnk' href='tab:letters'>看全部字母 →</a></div></td>"
      "<td width='34%' valign='top' class='card'><h3>最该练的组合</h3>%9<div style='margin-top:8px;'><a class='lnk' href='tab:bigrams'>看全部组合 →</a></div></td>"
      "<td width='32%' valign='top' class='card'><h3>最近错误分布</h3>%10<div style='margin-top:8px;'><a class='lnk' href='tab:errors'>看错误类型 →</a></div></td>"
      "</tr></table>")
      .arg(pal.text.name(), pal.surface.name(), pal.border.name(), pal.textMuted.name(), pal.accent.name())
      .arg(renderFocusGroup(QStringLiteral("字母练习"), QStringLiteral("letter"), fsl))
      .arg(renderFocusGroup(QStringLiteral("组合练习"), QStringLiteral("bigram"), fsb))
      .arg(renderBottlenecks(QStringLiteral("letter"), topLetters, fsl))
      .arg(renderBottlenecks(QStringLiteral("bigram"), topBigrams, fsb))
      .arg(errHtml);

  overviewBrowser_->setHtml(html);
}

void StatsView::populateTrendTab(const std::vector<core::SessionRecord>& filtered) {
  std::vector<TrendPoint> pts;
  pts.reserve(filtered.size());
  for (const auto& s : filtered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    TrendPoint tp;
    tp.sessionId = QString::fromStdString(s.id);
    tp.startedAtMs = s.startedAtMs;
    tp.wpm = it->second.wpm;
    tp.accPct = it->second.acc * 100.0;
    tp.rhythmIqrPct = it->second.rhythmIqr * 100.0;
    tp.probeWpm = it->second.probeWpm;
    if (it->second.probeAcc) {
      tp.probeAccPct = *it->second.probeAcc * 100.0;
    }
    tp.hesitations = it->second.hesitations;
    tp.keys = it->second.keys;
    tp.errors = it->second.errors;
    if (!s.focus.empty()) {
      QStringList focusList;
      focusList.reserve(static_cast<qsizetype>(s.focus.size()));
      for (const auto& f : s.focus) {
        focusList.push_back(QString::fromStdString(f));
      }
      tp.focusSummary = focusList.join(QLatin1Char(' '));
    }
    tp.paceWpm = s.pace;
    tp.modeLabel = QString::fromStdString(core::modeDisplayName(s.mode));
    tp.drill = s.drill;
    pts.push_back(std::move(tp));
  }

  const auto metric = static_cast<TrendChartWidget::Metric>(trendMetricCombo_->currentData().toInt());
  trendChart_->setMetric(metric);
  if (metric == TrendChartWidget::Metric::Accuracy) {
    trendChart_->setTargetLine(static_cast<double>(settings_.targetAcc),
                               QStringLiteral("目标 %1%").arg(settings_.targetAcc));
  } else {
    trendChart_->setTargetLine(std::nullopt);
  }
  trendChart_->setPoints(pts);
}

void StatsView::populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp) {
  const auto& filtered = cachedFiltered_;
  const auto trends = computeTrendMap(filtered, true);
  const auto autoFocus = core::AdaptiveEngine::selectAutoFocus(core::Mode::Letter, filtered, imp);
  std::unordered_set<std::string> hotSet(autoFocus.begin(), autoFocus.end());
  const std::unordered_set<std::string> manualSet(settings_.manualLetter.begin(), settings_.manualLetter.end());
  for (const auto& mk : manualSet) {
    hotSet.insert(mk);
  }

  std::vector<ScatterDatum> scatterData;
  struct RowData {
    char key;
    int n;
    std::optional<double> lat;
    std::optional<double> exLat;
    double err;
    std::optional<double> sLat;
    double impSec;
    QString trend;
    bool manual;
  };
  std::vector<RowData> rows;

  for (const auto& [ch, st] : agg.letters) {
    if (!core::isLowerLetter(ch) || st.n < 10) continue;
    const std::string ks(1, ch);
    RowData rd;
    rd.key = ch;
    rd.n = st.n;
    rd.lat = st.meanLat();
    rd.err = st.errRate();
    rd.sLat = (st.sLatN >= 3) ? st.wordInitialLat() : std::nullopt;
    rd.manual = manualSet.count(ks) > 0;
    if (auto it = trends.find(ks); it != trends.end()) rd.trend = it->second;

    double exErr = 0.0;
    if (auto it = imp.letters.find(ch); it != imp.letters.end()) {
      rd.exLat = it->second.exLatSigned;
      rd.impSec = it->second.impact / 1000.0;
      exErr = it->second.exErr;
    } else {
      rd.impSec = 0.0;
    }
    rows.push_back(rd);

    if (rd.exLat) {
      ScatterDatum sd;
      sd.key = QString(QChar(ch));
      sd.xMs = *rd.exLat;
      sd.yErrPct = rd.err * 100.0;
      sd.impactSec = rd.impSec;
      sd.sampleN = rd.n;
      sd.isFocus = hotSet.count(ks) > 0;
      sd.isManual = rd.manual;
      sd.categoryLabel = QString::fromStdString(core::KeyboardLayout::fingerName(ch));
      sd.detailHint = QStringLiteral("%1 次 · 出错 %2%3 · 每千词可省 %4 s")
                          .arg(rd.n)
                          .arg(fmtPct(rd.err))
                          .arg(exErr >= 2.0 ? QStringLiteral(" (+%1ms)").arg(std::round(exErr), 0, 'f', 0) : QString())
                          .arg(rd.impSec, 0, 'f', 1);
      scatterData.push_back(std::move(sd));
    }
  }

  letterScatter_->setData(scatterData,
                          QStringLiteral("字母：比同类慢多少 (ms，平滑) × 出错率 · 单击切换专练 · 长按查看详情"));

  const int sortCol = letterTable_->property("savedSortCol").isValid()
                          ? letterTable_->property("savedSortCol").toInt()
                          : 6;
  const auto sortOrd = letterTable_->property("savedSortOrder").isValid()
                           ? static_cast<Qt::SortOrder>(letterTable_->property("savedSortOrder").toInt())
                           : Qt::DescendingOrder;

  {
    const QSignalBlocker hdrBlock(letterTable_->horizontalHeader());
    letterTable_->setSortingEnabled(false);
    letterTable_->clear();
    letterTable_->setColumnCount(9);
    letterTable_->setHorizontalHeaderLabels(
        {QStringLiteral("字母"), QStringLiteral("次数"), QStringLiteral("词内耗时"),
         QStringLiteral("比同类耗时"), QStringLiteral("出错率"), QStringLiteral("词首耗时"),
         QStringLiteral("每千词可省"), QStringLiteral("趋势"), QStringLiteral("状态")});
    letterTable_->setRowCount(static_cast<int>(rows.size()));

    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
      const auto& rd = rows[static_cast<size_t>(r)];
      const QString kq(QChar(rd.key));
      auto* kItem = NumericTableItem::makeText(kq, kq);
      kItem->setData(kKeyIdRole, kq);
      kItem->setFont(ThemeManager::monoFont(13, QFont::Bold));

      letterTable_->setItem(r, 0, kItem);
      letterTable_->setItem(r, 1, new NumericTableItem(QString::number(rd.n), static_cast<double>(rd.n)));
      letterTable_->setItem(
          r, 2,
          new NumericTableItem(rd.lat ? QStringLiteral("%1 ms").arg(std::round(*rd.lat), 0, 'f', 0) : QStringLiteral("—"),
                               rd.lat.value_or(0.0), !rd.lat.has_value()));
      letterTable_->setItem(
          r, 3,
          new NumericTableItem(rd.exLat ? fmtSignedMs(*rd.exLat) : QStringLiteral("—"),
                               rd.exLat.value_or(0.0), !rd.exLat.has_value()));
      letterTable_->setItem(r, 4, new NumericTableItem(fmtPct(rd.err), rd.err));
      letterTable_->setItem(
          r, 5,
          new NumericTableItem(rd.sLat ? QStringLiteral("%1 ms").arg(std::round(*rd.sLat), 0, 'f', 0) : QStringLiteral("—"),
                               rd.sLat.value_or(0.0), !rd.sLat.has_value()));
      letterTable_->setItem(
          r, 6, new NumericTableItem(QStringLiteral("%1 s").arg(rd.impSec, 0, 'f', 1), rd.impSec));
      letterTable_->setItem(r, 7, NumericTableItem::makeText(rd.trend.isEmpty() ? QStringLiteral("—") : rd.trend));
      letterTable_->setItem(
          r, 8, NumericTableItem::makeText(rd.manual ? QStringLiteral("已专练") : QString()));
    }

    letterTable_->setSortingEnabled(true);
    letterTable_->sortByColumn(sortCol, sortOrd);
  }
  letterTable_->resizeColumnsToContents();
}

void StatsView::populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp) {
  const int minN = minBigramNSpin_->value();
  const auto& filtered = cachedFiltered_;
  const auto trends = computeTrendMap(filtered, false);
  const auto autoFocus = core::AdaptiveEngine::selectAutoFocus(core::Mode::Bigram, filtered, imp);
  std::unordered_set<std::string> hotSet(autoFocus.begin(), autoFocus.end());
  const std::unordered_set<std::string> manualSet(settings_.manualBigram.begin(), settings_.manualBigram.end());
  for (const auto& mk : manualSet) {
    hotSet.insert(mk);
  }

  struct RowData {
    std::string key;
    core::BigramCategory cat;
    int n;
    std::optional<double> lat;
    std::optional<double> exLat;
    double exErr;
    double err;
    double impSec;
    QString trend;
    bool manual;
  };
  std::vector<RowData> rows;

  for (const auto& [bk, st] : agg.bigrams) {
    if (st.n < minN || bk.size() < 2) continue;
    RowData rd;
    rd.key = bk;
    rd.cat = core::KeyboardLayout::bigramCategory(bk[0], bk[1]);
    rd.n = st.n;
    rd.lat = st.meanLat();
    rd.err = st.errRate();
    rd.manual = manualSet.count(bk) > 0;
    rd.exErr = 0.0;
    rd.impSec = 0.0;
    if (auto it = trends.find(bk); it != trends.end()) rd.trend = it->second;
    if (auto it = imp.bigrams.find(bk); it != imp.bigrams.end()) {
      if (it->second.latN > 0.0) {
        rd.exLat = it->second.exLatSigned;
      }
      rd.exErr = it->second.exErr;
      rd.impSec = it->second.impact / 1000.0;
    }
    rows.push_back(std::move(rd));
  }

  // Pick top 40 by impact + manual items for scatter
  std::vector<size_t> order(rows.size());
  for (size_t i = 0; i < rows.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&rows](size_t a, size_t b) {
    return rows[a].impSec > rows[b].impSec;
  });
  std::unordered_set<std::string> topPlot;
  for (size_t i = 0; i < std::min<size_t>(40, order.size()); ++i) {
    topPlot.insert(rows[order[i]].key);
  }
  for (const auto& mk : manualSet) topPlot.insert(mk);

  std::vector<ScatterDatum> scatterData;
  for (const auto& rd : rows) {
    if (!rd.exLat || !topPlot.count(rd.key)) continue;
    ScatterDatum sd;
    sd.key = QString::fromStdString(rd.key);
    sd.xMs = *rd.exLat;
    sd.yErrPct = rd.err * 100.0;
    sd.impactSec = rd.impSec;
    sd.sampleN = rd.n;
    sd.isFocus = hotSet.count(rd.key) > 0;
    sd.isManual = rd.manual;
    sd.categoryLabel = QString::fromStdString(core::categoryDisplayName(rd.cat));
    sd.detailHint = QStringLiteral("%1 次 · 出错 %2%3 · 每千词可省 %4 s")
                        .arg(rd.n)
                        .arg(fmtPct(rd.err))
                        .arg(rd.exErr >= 2.0 ? QStringLiteral(" (+%1ms)").arg(std::round(rd.exErr), 0, 'f', 0) : QString())
                        .arg(rd.impSec, 0, 'f', 1);
    scatterData.push_back(std::move(sd));
  }

  bigramScatter_->setData(scatterData,
                          QStringLiteral("组合：影响前 40 项（样本 ≥ %1 次）· 单击切换专练 · 长按查看详情").arg(minN));

  const int sortCol = bigramTable_->property("savedSortCol").isValid()
                          ? bigramTable_->property("savedSortCol").toInt()
                          : 6;
  const auto sortOrd = bigramTable_->property("savedSortOrder").isValid()
                           ? static_cast<Qt::SortOrder>(bigramTable_->property("savedSortOrder").toInt())
                           : Qt::DescendingOrder;

  {
    const QSignalBlocker hdrBlock(bigramTable_->horizontalHeader());
    bigramTable_->setSortingEnabled(false);
    bigramTable_->clear();
    bigramTable_->setColumnCount(9);
    bigramTable_->setHorizontalHeaderLabels(
        {QStringLiteral("组合"), QStringLiteral("类型"), QStringLiteral("次数"),
         QStringLiteral("耗时"), QStringLiteral("比同类耗时"), QStringLiteral("出错率"),
         QStringLiteral("每千词可省"), QStringLiteral("趋势"), QStringLiteral("状态")});
    bigramTable_->setRowCount(static_cast<int>(rows.size()));

    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
      const auto& rd = rows[static_cast<size_t>(r)];
      const QString kq = QString::fromStdString(rd.key);
      auto* kItem = NumericTableItem::makeText(kq, kq);
      kItem->setData(kKeyIdRole, kq);
      kItem->setFont(ThemeManager::monoFont(13, QFont::Bold));

      bigramTable_->setItem(r, 0, kItem);
      bigramTable_->setItem(
          r, 1, NumericTableItem::makeText(QString::fromStdString(core::categoryDisplayName(rd.cat))));
      bigramTable_->setItem(r, 2, new NumericTableItem(QString::number(rd.n), static_cast<double>(rd.n)));
      bigramTable_->setItem(
          r, 3,
          new NumericTableItem(rd.lat ? QStringLiteral("%1 ms").arg(std::round(*rd.lat), 0, 'f', 0) : QStringLiteral("—"),
                               rd.lat.value_or(0.0), !rd.lat.has_value()));
      bigramTable_->setItem(
          r, 4,
          new NumericTableItem(rd.exLat ? fmtSignedMs(*rd.exLat) : QStringLiteral("—"),
                               rd.exLat.value_or(0.0), !rd.exLat.has_value()));
      bigramTable_->setItem(r, 5, new NumericTableItem(fmtPct(rd.err), rd.err));
      bigramTable_->setItem(
          r, 6, new NumericTableItem(QStringLiteral("%1 s").arg(rd.impSec, 0, 'f', 1), rd.impSec));
      bigramTable_->setItem(r, 7, NumericTableItem::makeText(rd.trend.isEmpty() ? QStringLiteral("—") : rd.trend));
      bigramTable_->setItem(
          r, 8, NumericTableItem::makeText(rd.manual ? QStringLiteral("已专练") : QString()));
    }

    bigramTable_->setSortingEnabled(true);
    bigramTable_->sortByColumn(sortCol, sortOrd);
  }
  bigramTable_->resizeColumnsToContents();
}

void StatsView::populateErrorsTab(const core::AggregateStats& agg) {
  const auto& pal = ThemeManager::instance().palette();

  // 1. Error kinds summary
  std::vector<std::pair<core::ErrorKind, int>> kinds(agg.errorKinds.begin(), agg.errorKinds.end());
  std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  int totalErr = 0;
  for (const auto& [k, c] : kinds) totalErr += c;

  QString summaryHtml = QStringLiteral(
                            "<style>body{color:%1;font-size:13px;margin:0;}"
                            "table{width:100%;border-collapse:collapse;}"
                            "td{padding:7px 10px;border-top:1px solid %2;vertical-align:top;}"
                            ".cnt{white-space:nowrap;text-align:right;padding-right:16px;}"
                            ".muted{color:%3;font-size:12px;line-height:1.45;}"
                            ".ex{color:%3;font-size:11px;margin-top:3px;font-family:%5;}</style>"
                            "<div class='muted' style='margin-bottom:6px;'>共 %4 次首次出错，按打错键与前后字母关系自动分类</div>")
                            .arg(pal.text.name(), pal.border.name(), pal.textMuted.name())
                            .arg(totalErr)
                            .arg(ThemeManager::monoCss());

  if (kinds.empty() || totalErr == 0) {
    summaryHtml += QStringLiteral("<div class='muted'>当前筛选范围内没有错误记录。</div>");
  } else {
    summaryHtml += QStringLiteral("<table>");
    for (const auto& [kind, cnt] : kinds) {
      QStringList exList;
      if (auto it = agg.errorExamples.find(kind); it != agg.errorExamples.end()) {
        for (const auto& ex : it->second) exList.push_back(htmlEsc(QString::fromStdString(ex)));
      }
      const QString exDiv = exList.isEmpty()
                                ? QString()
                                : QStringLiteral("<div class='ex'>例：%1</div>")
                                      .arg(exList.join(QStringLiteral("，")));
      summaryHtml += QStringLiteral(
                         "<tr><td width='135'><b>%1</b></td>"
                         "<td width='105' class='cnt'>%2 次 · %3%</td>"
                         "<td class='muted'>%4%5</td></tr>")
                         .arg(htmlEsc(QString::fromStdString(core::errorKindDisplayName(kind))))
                         .arg(cnt)
                         .arg(std::round(100.0 * cnt / totalErr), 0, 'f', 0)
                         .arg(htmlEsc(QString::fromStdString(core::errorKindTip(kind))))
                         .arg(exDiv);
    }
    summaryHtml += QStringLiteral("</table>");
  }
  errorsSummaryBrowser_->setHtml(summaryHtml);

  // 2. Confusion matrix (Top 12 targets x Top 10 typed + "其他")
  struct ConfEntry {
    char target;
    char typed;
    int count;
    std::optional<core::ConfusionMeta> meta;
  };
  std::vector<ConfEntry> confList;
  std::map<char, int> byTarget;
  int maxCell = 1;

  for (const auto& [k, cnt] : agg.confusions) {
    const auto sep = k.find('>');
    if (sep == std::string::npos || sep == 0 || sep + 1 >= k.size()) continue;
    ConfEntry ce;
    ce.target = k[0];
    ce.typed = k[sep + 1];
    ce.count = cnt;
    if (auto mit = agg.confMeta.find(k); mit != agg.confMeta.end()) ce.meta = mit->second;
    confList.push_back(ce);
    byTarget[ce.target] += cnt;
    maxCell = std::max(maxCell, cnt);
  }

  std::vector<std::pair<char, int>> targetVec(byTarget.begin(), byTarget.end());
  std::sort(targetVec.begin(), targetVec.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  if (targetVec.size() > 12) targetVec.resize(12);

  std::set<char> topTargetSet;
  for (const auto& [ch, _] : targetVec) topTargetSet.insert(ch);

  std::map<char, int> byTyped;
  for (const auto& ce : confList) {
    if (topTargetSet.count(ce.target)) {
      byTyped[ce.typed] += ce.count;
    }
  }
  std::vector<std::pair<char, int>> typedVec(byTyped.begin(), byTyped.end());
  std::sort(typedVec.begin(), typedVec.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

  std::vector<char> topCols;
  std::set<char> extraCols;
  for (size_t i = 0; i < typedVec.size(); ++i) {
    if (i < 10) {
      topCols.push_back(typedVec[i].first);
    } else {
      extraCols.insert(typedVec[i].first);
    }
  }
  std::sort(topCols.begin(), topCols.end());
  const bool hasOther = !extraCols.empty();

  confusionMatrixTable_->clear();
  confusionMatrixTable_->setRowCount(static_cast<int>(targetVec.size()));
  confusionMatrixTable_->setColumnCount(static_cast<int>(topCols.size()) + (hasOther ? 1 : 0));

  QStringList rowHeaders;
  for (const auto& [ch, _] : targetVec) {
    rowHeaders.push_back(ch == ' ' ? QStringLiteral("␣") : QString(QChar(ch)));
  }
  QStringList colHeaders;
  for (char ch : topCols) {
    colHeaders.push_back(ch == ' ' ? QStringLiteral("␣") : QString(QChar(ch)));
  }
  if (hasOther) colHeaders.push_back(QStringLiteral("其他"));

  confusionMatrixTable_->verticalHeader()->setVisible(true);
  confusionMatrixTable_->setVerticalHeaderLabels(rowHeaders);
  confusionMatrixTable_->setHorizontalHeaderLabels(colHeaders);

  for (int r = 0; r < static_cast<int>(targetVec.size()); ++r) {
    const char targetCh = targetVec[static_cast<size_t>(r)].first;
    for (int c = 0; c < static_cast<int>(topCols.size()); ++c) {
      const char typedCh = topCols[static_cast<size_t>(c)];
      const auto it = std::find_if(confList.begin(), confList.end(), [&](const ConfEntry& ce) {
        return ce.target == targetCh && ce.typed == typedCh;
      });
      auto* item = new QTableWidgetItem();
      item->setTextAlignment(Qt::AlignCenter);
      if (it != confList.end()) {
        item->setText(QString::number(it->count));
        const double ratio = static_cast<double>(it->count) / maxCell;
        QColor fg = pal.err;
        fg.setAlphaF(static_cast<float>(pal.dark ? (0.12 + ratio * 0.34) : (0.14 + ratio * 0.45)));
        const QColor blended = ThemeManager::blendOver(fg, pal.surface);
        item->setBackground(blended);
        item->setData(kMatrixBgRole, blended);
        const QString rel = QString::fromStdString(
            core::KeyboardLayout::relationDescription(targetCh, typedCh, it->meta));
        item->setToolTip(
            QStringLiteral("应打 %1 → 实打 %2：%3 次%4")
                .arg(QString::fromStdString(core::KeyboardLayout::visibleChar(targetCh)),
                     QString::fromStdString(core::KeyboardLayout::visibleChar(typedCh)))
                .arg(it->count)
                .arg(rel.isEmpty() ? QString() : QStringLiteral("（%1）").arg(rel)));
      }
      confusionMatrixTable_->setItem(r, c, item);
    }

    if (hasOther) {
      int otherSum = 0;
      QStringList details;
      for (const auto& ce : confList) {
        if (ce.target == targetCh && extraCols.count(ce.typed)) {
          otherSum += ce.count;
          details.push_back(QStringLiteral("%1(%2)")
                                .arg(QString::fromStdString(core::KeyboardLayout::visibleChar(ce.typed)))
                                .arg(ce.count));
        }
      }
      auto* item = new QTableWidgetItem();
      item->setTextAlignment(Qt::AlignCenter);
      if (otherSum > 0) {
        item->setText(QString::number(otherSum));
        const double ratio = std::min(1.0, static_cast<double>(otherSum) / maxCell);
        QColor fg = pal.err;
        fg.setAlphaF(static_cast<float>(pal.dark ? (0.12 + ratio * 0.34) : (0.12 + ratio * 0.35)));
        const QColor blended = ThemeManager::blendOver(fg, pal.surface);
        item->setBackground(blended);
        item->setData(kMatrixBgRole, blended);
        item->setToolTip(QStringLiteral("其他误按共 %1 次：%2").arg(otherSum).arg(details.join(QStringLiteral("、"))));
      }
      confusionMatrixTable_->setItem(r, static_cast<int>(topCols.size()), item);
    }
  }
  confusionMatrixTable_->resizeColumnsToContents();
  positionMatrixCorner();

  // 3. Top confusion pairs table
  std::sort(confList.begin(), confList.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
  const int pairCount = std::min<int>(12, static_cast<int>(confList.size()));

  confusionPairsTable_->clear();
  confusionPairsTable_->setColumnCount(3);
  confusionPairsTable_->setHorizontalHeaderLabels(
      {QStringLiteral("应打 → 实际"), QStringLiteral("次数"), QStringLiteral("关系")});
  confusionPairsTable_->setRowCount(pairCount);

  for (int i = 0; i < pairCount; ++i) {
    const auto& ce = confList[static_cast<size_t>(i)];
    const QString pairTxt = QStringLiteral("%1 → %2")
                                .arg(QString::fromStdString(core::KeyboardLayout::visibleChar(ce.target)),
                                     QString::fromStdString(core::KeyboardLayout::visibleChar(ce.typed)));
    const QString rel = QString::fromStdString(
        core::KeyboardLayout::relationDescription(ce.target, ce.typed, ce.meta));
    confusionPairsTable_->setItem(i, 0, new QTableWidgetItem(pairTxt));
    confusionPairsTable_->setItem(i, 1, new QTableWidgetItem(QString::number(ce.count)));
    confusionPairsTable_->setItem(i, 2, new QTableWidgetItem(rel));
  }
  confusionPairsTable_->resizeColumnsToContents();
}

void StatsView::populateRecordsTab(const std::vector<core::SessionRecord>& filtered) {
  const auto& pal = ThemeManager::instance().palette();
  const int total = static_cast<int>(filtered.size());
  const int totalPages = std::max(1, (total + kRecordsPerPage - 1) / kRecordsPerPage);
  recordsPage_ = std::clamp(recordsPage_, 0, totalPages - 1);

  const int startIdx = recordsPage_ * kRecordsPerPage;
  const int endIdx = std::min(total, startIdx + kRecordsPerPage);
  const int pageRows = std::max(0, endIdx - startIdx);

  const QString keepSelected = highlightedSessionId_.isEmpty() ? selectedRecordId() : highlightedSessionId_;

  const QSignalBlocker selBlock(recordsTable_);
  recordsTable_->clear();
  recordsTable_->setColumnCount(7);
  recordsTable_->setHorizontalHeaderLabels(
      {QStringLiteral("模式"), QStringLiteral("时间"), QStringLiteral("重点"),
       QStringLiteral("WPM"), QStringLiteral("准确率"), QStringLiteral("节奏波动 / 卡顿"),
       QStringLiteral("标签")});
  recordsTable_->setRowCount(pageRows);

  int highlightedRow = -1;
  int selectedRow = -1;
  const QColor highlightBg = ThemeManager::blendOver(pal.accentSoft, pal.surface);

  for (int r = 0; r < pageRows; ++r) {
    // Newest first
    const auto& rec = filtered[static_cast<size_t>(total - 1 - (startIdx + r))];
    const QString recId = QString::fromStdString(rec.id);

    core::SessionSummary m;
    if (auto it = summaries_.find(rec.id); it != summaries_.end()) {
      m = it->second;
    }

    QStringList focusList;
    for (const auto& f : rec.focus) focusList.push_back(QString::fromStdString(f));

    QString tag;
    if (rec.drill) tag = QStringLiteral("错词短训");
    else if (rec.cold) tag = QStringLiteral("冷启动");
    else if (rec.manual) tag = QStringLiteral("手动重点");

    auto* modeItem = new QTableWidgetItem(QString::fromStdString(core::modeDisplayName(rec.mode)));
    modeItem->setData(kRecordIdRole, recId);
    modeItem->setData(kRecordHasDrillRole, !core::MetricsEngine::extractDrillWords(rec, m).empty());
    recordsTable_->setItem(r, 0, modeItem);
    recordsTable_->setItem(r, 1, new QTableWidgetItem(fmtTimestamp(rec.startedAtMs)));
    auto* focusItem = new QTableWidgetItem(focusList.isEmpty() ? QStringLiteral("—") : focusList.join(QLatin1Char(' ')));
    if (!focusList.isEmpty()) {
      focusItem->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
    }
    recordsTable_->setItem(r, 2, focusItem);
    recordsTable_->setItem(r, 3, new QTableWidgetItem(QString::number(m.wpm, 'f', 1)));
    recordsTable_->setItem(r, 4, new QTableWidgetItem(fmtPct(m.acc)));
    recordsTable_->setItem(
        r, 5,
        new QTableWidgetItem(QStringLiteral("%1% · %2 处")
                                 .arg(std::round(m.rhythmIqr * 100.0), 0, 'f', 0)
                                 .arg(m.hesitations)));
    recordsTable_->setItem(r, 6, new QTableWidgetItem(tag));
    for (int c = 0; c < 7; ++c) {
      if (auto* item = recordsTable_->item(r, c)) {
        item->setToolTip(QStringLiteral("双击回放 · 右键：回放 / 错词短训 / 删除"));
      }
    }
    recordsTable_->setRowHeight(r, 32);

    if (!highlightedSessionId_.isEmpty() && recId == highlightedSessionId_) {
      highlightedRow = r;
      for (int c = 0; c < 7; ++c) {
        if (auto* item = recordsTable_->item(r, c)) {
          item->setBackground(highlightBg);
        }
      }
    }
    if (!keepSelected.isEmpty() && recId == keepSelected) {
      selectedRow = r;
    }
  }

  recordsTable_->resizeColumnsToContents();

  if (highlightedRow >= 0) {
    recordsTable_->selectRow(highlightedRow);
    recordsTable_->scrollToItem(recordsTable_->item(highlightedRow, 0), QAbstractItemView::PositionAtCenter);
  } else if (selectedRow >= 0) {
    recordsTable_->selectRow(selectedRow);
  }

  recordsPageLabel_->setText(
      QStringLiteral("第 %1 / %2 页（共 %3 组）").arg(recordsPage_ + 1).arg(totalPages).arg(total));
  recordsPrevBtn_->setEnabled(recordsPage_ > 0);
  recordsNextBtn_->setEnabled(recordsPage_ + 1 < totalPages);
  updateRecordActions();
}

} // namespace weakkey::ui
