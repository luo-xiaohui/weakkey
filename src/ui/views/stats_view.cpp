#include "ui/views/stats_view.hpp"
#include "ui/views/stats_view_parts.hpp"

#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/calibration_bar.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/shift_diagnostics_card.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QPainterPath>
#include <QTableView>
#include <QTableWidget>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

// Shared Track 1 header: its QHoverEvent call uses a constructor deprecated in Qt 6.x.
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
#include "ui/control_metrics.hpp"
QT_WARNING_POP

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>

namespace weakkey::ui {

using namespace stats;

namespace {

const char* const kTrendMetricKey = "stats/trendMetric";
const char* const kWheelTargetProp = "wkWheelTarget";
constexpr int kNavItemH = 32;

QIcon makeNavIcon(int tabIndex, const QColor& color) {
  constexpr int kLogical = 15;
  constexpr double kDpr = 2.0;
  QPixmap pm(static_cast<int>(kLogical * kDpr), static_cast<int>(kLogical * kDpr));
  pm.setDevicePixelRatio(kDpr);
  pm.fill(Qt::transparent);

  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);

  switch (tabIndex) {
    case 0:  // Overview: 4 rounded 2x2 grid squares
      p.drawRoundedRect(QRectF(1.75, 1.75, 4.75, 4.75), 1.2, 1.2);
      p.drawRoundedRect(QRectF(8.5, 1.75, 4.75, 4.75), 1.2, 1.2);
      p.drawRoundedRect(QRectF(1.75, 8.5, 4.75, 4.75), 1.2, 1.2);
      p.drawRoundedRect(QRectF(8.5, 8.5, 4.75, 4.75), 1.2, 1.2);
      break;
    case 1: {  // Trend: rising polyline sparkline
      const QPointF pts[] = {{1.75, 11.25}, {5.25, 7.5}, {8.25, 9.5}, {13.25, 3.75}};
      p.drawPolyline(pts, 4);
      const QPointF arrow[] = {{10.25, 3.75}, {13.25, 3.75}, {13.25, 6.75}};
      p.drawPolyline(arrow, 3);
      break;
    }
    case 2: {  // Weakness: Focus Viewfinder (4 symmetric corners + center solid dot)
      auto drawCorner = [&](QPointF a, QPointF b, QPointF c) {
        QPainterPath path;
        path.moveTo(a);
        path.lineTo(b);
        path.lineTo(c);
        p.drawPath(path);
      };
      drawCorner({2.0, 5.2}, {2.0, 2.0}, {5.2, 2.0});
      drawCorner({9.8, 2.0}, {13.0, 2.0}, {13.0, 5.2});
      drawCorner({13.0, 9.8}, {13.0, 13.0}, {9.8, 13.0});
      drawCorner({5.2, 13.0}, {2.0, 13.0}, {2.0, 9.8});
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(7.5, 7.5), 1.85, 1.85);
      break;
    }
    case 3:  // Errors: subtle circle alert mark
      p.drawEllipse(QPointF(7.5, 7.5), 5.75, 5.75);
      p.drawLine(QPointF(7.5, 4.6), QPointF(7.5, 7.9));
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(7.5, 10.4), 0.9, 0.9);
      break;
    case 4:  // Records: 3-line list icon
      p.drawLine(QPointF(4.75, 3.5), QPointF(13.25, 3.5));
      p.drawLine(QPointF(4.75, 7.5), QPointF(13.25, 7.5));
      p.drawLine(QPointF(4.75, 11.5), QPointF(13.25, 11.5));
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(2.1, 3.5), 0.95, 0.95);
      p.drawEllipse(QPointF(2.1, 7.5), 0.95, 0.95);
      p.drawEllipse(QPointF(2.1, 11.5), 0.95, 0.95);
      break;
    default:
      break;
  }

  QIcon icon;
  icon.addPixmap(pm, QIcon::Normal);
  icon.addPixmap(pm, QIcon::Selected);
  return icon;
}

// Tracks whose schemes keep separate statistics.
bool hasSchemes(v3::Track tr) {
  return tr == v3::Track::ZhShuangpin || tr == v3::Track::Code || tr == v3::Track::Keys;
}

bool sessionMatchesSchemeFilter(v3::Track tr, const std::string& scopeScheme, const core::SessionRecord& s) {
  if (!hasSchemes(tr) || scopeScheme.empty()) return true;
  const auto sc = v3::parseSchemeId(s.schemeId);
  return sc && v3::isValidTrackScheme(tr, *sc) && v3::toString(*sc) == scopeScheme;
}

std::string tabIndexToName(int idx) {
  switch (idx) {
    case 0: return "overview";
    case 1: return "trend";
    case 2: return "weakness";
    case 3: return "errors";
    case 4: return "records";
    default: return "overview";
  }
}

// Laid-out header height when available (minimumSizeHint() can overshoot by a line).
int headerHeightOf(const QHeaderView* hh) {
  if (hh == nullptr || hh->isHidden()) return 0;
  if (hh->isVisible() && hh->height() > 0) return hh->height();
  return std::max(hh->minimumHeight(), hh->sizeHint().height());
}

}  // namespace

StatsView::StatsView(QWidget* parent) : QWidget(parent) {
  tabDirty_.fill(true);
  setupUi();
  // Theme switches only restyle colour-bearing rich text from cached results; charts repaint
  // themselves and keep their zoom / pinned state.
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &StatsView::restyleForTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &StatsView::retranslateUi);
  retranslateUi();
  restyleForTheme();
}

void StatsView::setDemoMode(bool demo) {
  if (demoMode_ != demo) resetRecordScroll_ = true;
  demoMode_ = demo;
}

void StatsView::setWordBanks(const std::vector<core::WordBankRecord>& banks) {
  wordBanks_ = banks;
  syncScopeCombos();
}

void StatsView::retranslateUi() {
  const core::StatsRange ranges[] = {core::StatsRange::All, core::StatsRange::Today, core::StatsRange::Last7Days,
                                     core::StatsRange::Last30Days, core::StatsRange::Last10Sessions,
                                     core::StatsRange::Last30Sessions};
  for (int i = 0; i < rangeCombo_->count() && i < 6; ++i) rangeCombo_->setItemText(i, fmt::statsRange(ranges[i]));
  rangeCombo_->setItemText(0, L("All time", "全部时间"));
  rangeCombo_->setToolTip(L("Time range", "时间范围"));
  syncScopeCombos();
  syncSourceCombos();
  if (sandboxBadge_) {
    sandboxBadge_->setText(T("sandbox.view"));
    sandboxBadge_->setToolTip(L("Viewing an isolated sandbox deck", "当前正在查看沙盒隔离词库的统计"));
  }
  resetFilterBtn_->setText(L("Reset", "重置"));
  resetFilterBtn_->setToolTip(L("Reset all scope filters", "恢复默认统计范围"));
  filterCountLabel_->setToolTip(L("Rounds matching the filters", "符合筛选条件的组数"));

  const char* tabKeys[] = {"stats.tab.overview", "stats.tab.trend", "stats.tab.weakness",
                           "stats.tab.errors", "stats.tab.records"};
  for (int i = 0; i < statsNav_->count() && i < kTabCount; ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      item->setText(T(tabKeys[i]));
      item->setToolTip(QStringLiteral("%1  (Ctrl+Shift+%2)").arg(T(tabKeys[i])).arg(i + 1));
    }
  }
  updateNavHint();
  syncNavFonts();
  updateWeaknessSubTabs();
  if (weaknessLimitedBadge_) {
    weaknessLimitedBadge_->setText(T("stats.limited_coverage"));
    weaknessLimitedBadge_->setToolTip(L("Current deck has limited coverage for some focus units",
                                        "当前词库样本覆盖受限，部分弱点维度可能缺少例词"));
  }
  if (crossTrackTitle_) crossTrackTitle_->setText(L("Cross-track summary", "跨轨道汇总"));
  if (zhPhoneticTitle_) zhPhoneticTitle_->setText(L("Chinese Phonetic Confusions", "中文音系混淆诊断"));
  if (spTransferTitle_) spTransferTitle_->setText(L("Shuangpin Cross-Scheme Transfer", "双拼跨方案迁移干扰"));

  trendMetricGroup_->button(0)->setText(QStringLiteral("WPM"));
  trendMetricGroup_->button(0)->setToolTip(
      L("Words per minute (5 chars = 1 word)", "每分钟词数（5 个字符 = 1 词）"));
  trendMetricGroup_->button(1)->setText(L("Accuracy", "准确率"));
  trendMetricGroup_->button(1)->setToolTip(
      L("First-try correct keystroke rate", "首次即按对的击键比例"));
  trendMetricGroup_->button(2)->setText(L("Rhythm", "节奏"));
  trendMetricGroup_->button(2)->setToolTip(
      L("Keystroke interval spread (IQR); lower is steadier", "击键间隔离散度（IQR），越低越稳"));
  trendMetricGroup_->button(3)->setText(L("First letter", "首字母"));
  trendMetricGroup_->button(3)->setToolTip(
      L("Extra pause before each word's or group's first letter (ms)", "每个词（串）的首字母比其余字母多停顿的时间（ms）"));
  trendBasisGroup_->button(0)->setText(L("Full", "全组"));
  trendBasisGroup_->button(1)->setText(L("Probe", "随机词"));
  trendBasisGroup_->button(0)->parentWidget()->setToolTip(L("Full Session: every character of the round.\nProbe Only: just the random common words mixed "
                                 "into focused rounds — a fairer view of real progress (WPM / accuracy only).",
                                 "整组：整组所有字符\n随机词：只算重点组里随机常用词部分，更能反映真实进步（仅影响 WPM / 准确率）"));
  trendResetZoomBtn_->setText(L("Reset zoom", "重置缩放"));
  updateTrendHint();

  letterMapTitle_->setText(L("Letter map", "字母分布"));
  letterTableTitle_->setText(L("All letters", "全部字母"));
  bigramMapTitle_->setText(L("Bigram map", "组合分布"));
  bigramMapTitle_->setToolTip(L("Top 40 by impact and pinned bigrams", "按影响取前 40 项及手动专练组合"));
  bigramTableTitle_->setText(L("Bigram details", "组合明细"));
  minBigramLabel_->setText(L("Samples ≥", "样本 ≥"));
  minBigramNSpin_->setSuffix(I18n::instance().isChinese() ? QStringLiteral(" 次") : QStringLiteral("×"));
  minBigramNSpin_->setToolTip(L("Only bigrams typed at least this many times", "只显示样本数不少于此值的组合"));
  if (v3HideLowSampleCheck_) {
    v3HideLowSampleCheck_->setText(L("Hide low samples (<5)", "隐藏样本不足 (<5)"));
    v3HideLowSampleCheck_->setToolTip(L("Hide items with fewer than 5 samples", "隐藏样本数少于 5 次的诊断项"));
  }
  if (v3ShiftNoticeLabel_) {
    v3ShiftNoticeLabel_->setText(
        L("Shift diagnostics show left/right and same-hand posture only — click a frequent symbol below to focus.",
          "移位诊断仅用于观察左右手与同手 Shift 手法，请点击下方高频符号加入专练"));
  }

  errorKindsTitle_->setText(L("Error types", "错误类型"));
  matrixTitle_->setText(L("Confusion matrix (rows = expected top 12 · columns = typed top 10 + other)",
                          "错键矩阵（行 = 应打 Top 12 · 列 = 实打 Top 10 + 其他）"));
  matrixCornerLabel_->setText(L("typed →\nexpected ↓", "实打 →\n应打 ↓"));
  matrixCornerLabel_->setToolTip(L("Rows = key you meant · columns = key you hit", "行 = 应该打的键，列 = 实际按下的键"));
  pairsTitle_->setText(L("Most common confusions", "最常见混淆对"));
  recordReplayBtn_->setText(L("Replay", "回放"));
  recordDrillBtn_->setText(L("Drill misses", "纠错短训"));
  recordDeleteBtn_->setText(L("Delete…", "删除…"));
  recordDeleteBtn_->setToolTip(L("Delete the selected round (Delete)", "删除选中的记录（Delete）"));
  recordsHint_->setText(L("Double-click to replay · right-click for more", "双击回放 · 右键更多操作"));

  progressTitle_->setText(L("Progress", "进步对比"));
  focusTitle_->setText(L("Focus progress", "专练进度"));
  bnLetterTitle_->setText(L("Letters to work on", "最该练的字母"));
  bnBigramTitle_->setText(L("Bigrams to work on", "最该练的组合"));
  errMixTitle_->setText(L("Error mix", "最近错误分布"));

  firstRunStartBtn_->setText(L("Start practicing", "开始练习"));
  firstRunDemoBtn_->setText(T("demo.try_sample"));
  firstRunDemoBtn_->setToolTip(L("Loads a synthetic two-week history in memory only — nothing is written to your data.",
                                 "在内存中载入两周的合成示例记录，不会写入你的本地数据。"));
  refitFilterControls();
  updateNavWidth();
  // Re-render every data-driven view from the cached snapshot (no recomputation of the filter).
  repopulateViews();
}

void StatsView::setCurrentTab(int index) {
  if (statsNav_ && index >= 0 && index < kTabCount) {
    selectTab(index, /*silent=*/false);
  }
}

int StatsView::currentTab() const {
  return statsNav_ ? std::max(0, statsNav_->currentRow()) : 0;
}

void StatsView::selectTab(int index, bool silent) {
  index = std::clamp(index, 0, kTabCount - 1);
  if (silent) {
    const QSignalBlocker block(statsNav_);
    statsNav_->setCurrentRow(index);
    pages_->setCurrentIndex(index);
    syncNavFonts();
    return;
  }
  // Non-silent: currentRowChanged switches the page, refreshes it lazily and persists the tab.
  if (statsNav_->currentRow() != index) {
    statsNav_->setCurrentRow(index);
  } else {
    pages_->setCurrentIndex(index);
    refreshTabIfDirty(index);
  }
}

// The weakness page offers one layout at a time, so entering or leaving it changes the choices.
void StatsView::syncTabLayout(int index) {
  if (oneLayoutPage_ == (index == kWeaknessTab)) return;
  const auto before = scopeLayout_;
  syncScopeCombos();
  if (scopeLayout_ != before) rebuildFilteredViews();
}

void StatsView::syncNavFonts() {
  for (int i = 0; i < statsNav_->count(); ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      QFont f = statsNav_->font();
      f.setBold(i == statsNav_->currentRow());
      item->setFont(f);
    }
  }
  refreshNavIcons();
}

void StatsView::emitFilterChanges() {
  emit filterSettingsChanged(settings_.statsRange, QString::fromStdString(settings_.statsMode),
                             QString::fromStdString(settings_.statsTab), settings_.minBigramN);
  emit settingsChanged(settings_);
}

void StatsView::setupUi() {
  auto* outer = new QHBoxLayout(this);
  outer->setContentsMargins(14, 12, 16, 16);
  outer->setSpacing(0);

  rootStack_ = new QStackedWidget(this);
  outer->addWidget(rootStack_, 1);

  auto* pageHost = new QWidget(rootStack_);
  auto* body = new QHBoxLayout(pageHost);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(16);
  rootStack_->addWidget(pageHost);

  // Unified first-run page: no history at all -> no empty tabs, one clear next step.
  {
    auto* firstRun = new QWidget(rootStack_);
    auto* fl = new QVBoxLayout(firstRun);
    fl->setContentsMargins(40, 40, 40, 40);
    fl->setSpacing(12);
    fl->addStretch(2);
    firstRunTitle_ = new QLabel(firstRun);
    firstRunTitle_->setAlignment(Qt::AlignCenter);
    firstRunTitle_->setProperty("role", QStringLiteral("headline"));
    firstRunProgress_ = new QLabel(firstRun);
    firstRunProgress_->setAlignment(Qt::AlignCenter);
    firstRunProgress_->setTextFormat(Qt::PlainText);
    firstRunProgress_->setProperty("role", QStringLiteral("muted"));
    auto* firstRunBar = new CalibrationBarWidget(firstRun, 120);
    firstRunBar->setObjectName(QStringLiteral("firstRunCalibrationBar"));
    firstRunBar->setProperty("done", 0);
    firstRunBar->setProperty("total", core::kColdSessions);
    firstRunBody_ = new QLabel(firstRun);
    firstRunBody_->setAlignment(Qt::AlignCenter);
    firstRunBody_->setWordWrap(true);
    firstRunBody_->setFixedWidth(500);
    firstRunBody_->setProperty("role", QStringLiteral("muted"));
    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(12);
    firstRunStartBtn_ = new QPushButton(firstRun);
    firstRunStartBtn_->setProperty("variant", QStringLiteral("primary"));
    firstRunStartBtn_->setCursor(Qt::PointingHandCursor);
    firstRunDemoBtn_ = new QPushButton(firstRun);
    firstRunDemoBtn_->setCursor(Qt::PointingHandCursor);
    btnRow->addStretch(1);
    btnRow->addWidget(firstRunStartBtn_);
    btnRow->addWidget(firstRunDemoBtn_);
    btnRow->addStretch(1);
    for (QWidget* w : {static_cast<QWidget*>(firstRunTitle_), static_cast<QWidget*>(firstRunProgress_),
                       static_cast<QWidget*>(firstRunBody_),
                       static_cast<QWidget*>(firstRunStartBtn_), static_cast<QWidget*>(firstRunDemoBtn_)}) {
      repolishWidget(w);
    }
    fl->addWidget(firstRunTitle_);
    fl->addWidget(firstRunBar, 0, Qt::AlignHCenter);
    fl->addWidget(firstRunProgress_);
    fl->addWidget(firstRunBody_, 0, Qt::AlignHCenter);
    fl->addSpacing(6);
    fl->addLayout(btnRow);
    fl->addStretch(3);
    rootStack_->addWidget(firstRun);
    connect(firstRunStartBtn_, &QPushButton::clicked, this, &StatsView::startPracticeRequested);
    connect(firstRunDemoBtn_, &QPushButton::clicked, this, &StatsView::exploreDemoRequested);
  }

  // ---- Left: 6-item vertical navigation + faint Esc hint ----
  auto* navCol = new QVBoxLayout();
  navCol->setContentsMargins(0, 0, 0, 0);
  navCol->setSpacing(0);
  statsNav_ = new QListWidget(pageHost);
  statsNav_->setObjectName(QStringLiteral("statsNav"));
  statsNav_->setFrameShape(QFrame::NoFrame);
  statsNav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  statsNav_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  statsNav_->setSelectionMode(QAbstractItemView::SingleSelection);
  statsNav_->setUniformItemSizes(true);
  statsNav_->setIconSize(QSize(15, 15));
  statsNav_->setCursor(Qt::PointingHandCursor);
  for (int i = 0; i < kTabCount; ++i) {
    auto* item = new QListWidgetItem(statsNav_);
    item->setSizeHint(QSize(0, kNavItemH));
  }
  statsNav_->setFixedHeight(kTabCount * (kNavItemH + 2) + 4);
  navCol->addWidget(statsNav_);
  navCol->addStretch(1);
  navHint_ = new QWidget(pageHost);
  auto* nhLy = new QHBoxLayout(navHint_);
  nhLy->setContentsMargins(10, 0, 4, 2);
  nhLy->setSpacing(6);
  navHintKey_ = new QLabel(QStringLiteral("Esc"), navHint_);
  navHintKey_->setObjectName(QStringLiteral("navHintEscBadge"));
  navHintKey_->setAlignment(Qt::AlignCenter);
  navHintText_ = new QLabel(navHint_);
  navHintText_->setTextFormat(Qt::PlainText);
  nhLy->addWidget(navHintKey_);
  nhLy->addWidget(navHintText_, 1);
  navCol->addWidget(navHint_);
  body->addLayout(navCol);

  // ---- Right: one-line filter bar + page stack ----
  auto* right = new QVBoxLayout();
  right->setContentsMargins(0, 0, 0, 0);
  right->setSpacing(8);
  body->addLayout(right, 1);

  auto* filterBar = new QWidget(pageHost);
  filterBar->setFixedHeight(kFilterBarH);
  auto* filterRow = new QHBoxLayout(filterBar);
  filterRow->setContentsMargins(0, 0, kPageGutter, 0);
  filterRow->setSpacing(8);
  trackCombo_ = new QComboBox(filterBar);
  trackCombo_->setObjectName(QStringLiteral("statsTrack"));
  trackCombo_->hide();  // shown only when >= 2 tracks have history
  filterRow->addWidget(trackCombo_);
  schemeCombo_ = new QComboBox(filterBar);
  schemeCombo_->setObjectName(QStringLiteral("statsScheme"));
  schemeCombo_->hide();  // shown dynamically for zh-shuangpin / code when >= 2 schemes
  filterRow->addWidget(schemeCombo_);
  layoutCombo_ = new QComboBox(filterBar);
  layoutCombo_->setObjectName(QStringLiteral("statsLayout"));
  filterRow->addWidget(layoutCombo_);
  bankCombo_ = new QComboBox(filterBar);
  bankCombo_->setObjectName(QStringLiteral("statsBank"));
  filterRow->addWidget(bankCombo_);
  sandboxBadge_ = new QLabel(filterBar);
  sandboxBadge_->setObjectName(QStringLiteral("statsSandboxBadge"));
  sandboxBadge_->hide();
  filterRow->addWidget(sandboxBadge_);
  rangeCombo_ = new QComboBox(filterBar);
  rangeCombo_->setObjectName(QStringLiteral("statsRange"));
  for (auto r : {core::StatsRange::All, core::StatsRange::Today, core::StatsRange::Last7Days,
                 core::StatsRange::Last30Days, core::StatsRange::Last10Sessions, core::StatsRange::Last30Sessions}) {
    rangeCombo_->addItem(QString(), static_cast<int>(r));
  }
  filterRow->addWidget(rangeCombo_);
  filterRow->addStretch(1);
  filterCountLabel_ = new QLabel(filterBar);
  filterCountLabel_->setObjectName(QStringLiteral("filterCount"));
  filterCountLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(filterCountLabel_);
  filterRow->addWidget(filterCountLabel_);
  resetFilterBtn_ = new QPushButton(filterBar);
  resetFilterBtn_->setProperty("variant", QStringLiteral("ghost"));
  resetFilterBtn_->setCursor(Qt::PointingHandCursor);
  resetFilterBtn_->setMaximumHeight(kFilterBarH);
  resetFilterBtn_->setVisible(false);
  repolishWidget(resetFilterBtn_);
  filterRow->addWidget(resetFilterBtn_);
  right->addWidget(filterBar);

  pages_ = new QStackedWidget(pageHost);
  right->addWidget(pages_, 1);
  pages_->addWidget(buildOverviewPage());
  pages_->addWidget(buildTrendPage());
  pages_->addWidget(buildWeaknessPage());
  pages_->addWidget(buildErrorsPage());
  pages_->addWidget(buildRecordsPage());
  statsNav_->setCurrentRow(0);

  // ---- Signal connections ----
  connect(trackCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeTrack_ = trackCombo_->itemData(idx).toString().toStdString();
    scopeScheme_.clear();
    weaknessSubIdx_ = 0;
    syncScopeCombos();
    syncSourceCombos();
    updateWeaknessSubTabs();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(schemeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeScheme_ = schemeCombo_->itemData(idx).toString().toStdString();
    syncScopeCombos();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(layoutCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeLayout_ = layoutCombo_->itemData(idx).toString().toStdString();
    pickedLayout_ = false;
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(bankCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeBank_ = bankCombo_->itemData(idx).toString().toStdString();
    if (scopeBank_ != "default") {
      const auto& [base,partition]=bankScopes_.at(scopeBank_);
      bool hasCurrentTrack = false;
      std::string fallbackTrack;
      for (const auto& s : allSessions_) {
        if (core::bankKey(s)==base && core::trainingScope(s).partitionId==partition) {
          const std::string t = s.track.empty() ? std::string("en") : s.track;
          if (t == scopeTrack_) {
            hasCurrentTrack = true;
            break;
          }
          fallbackTrack = t;
        }
      }
      if (!hasCurrentTrack && !fallbackTrack.empty()) {
        scopeTrack_ = fallbackTrack;
      }
    }
    syncScopeCombos();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(rangeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.statsRange = static_cast<core::StatsRange>(rangeCombo_->itemData(idx).toInt());
    resetRecordScroll_ = true;
    emitFilterChanges();
    rebuildFilteredViews();
  });
  auto onSourceChanged = [this](const QString& modeData) {
    settings_.statsMode = modeData.toStdString();
    syncSourceCombos();
    resetRecordScroll_ = true;
    emitFilterChanges();
    rebuildFilteredViews();
  };
  connect(trendSourceCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, onSourceChanged](int idx) {
            if (idx >= 0) onSourceChanged(trendSourceCombo_->itemData(idx).toString());
          });
  connect(recordsSourceCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, onSourceChanged](int idx) {
            if (idx >= 0) onSourceChanged(recordsSourceCombo_->itemData(idx).toString());
          });
  connect(resetFilterBtn_, &QPushButton::clicked, this, [this]() {
    settings_.statsRange = core::StatsRange::All;
    settings_.statsMode = "all";
    scopeTrack_ = settings_.track.empty() ? "en" : settings_.track;
    scopeScheme_.clear();
    scopeLayout_ = "all";
    scopeBank_ = "default";
    resetRecordScroll_ = true;
    {
      const QSignalBlocker b1(rangeCombo_);
      const int rIdx = rangeCombo_->findData(static_cast<int>(core::StatsRange::All));
      if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);
    }
    syncScopeCombos();
    syncSourceCombos();
    updateWeaknessSubTabs();
    emitFilterChanges();
    rebuildFilteredViews();
  });
  connect(statsNav_, &QListWidget::currentRowChanged, this, [this](int idx) {
    if (idx < 0) return;
    pages_->setCurrentIndex(idx);
    syncNavFonts();
    syncTabLayout(idx);
    refreshTabIfDirty(idx);
    settings_.statsTab = tabIndexToName(idx);
    emitFilterChanges();
  });

  {
    const int savedMetric = QSettings().value(QString::fromLatin1(kTrendMetricKey), 0).toInt();
    if (auto* button = trendMetricGroup_->button(savedMetric)) button->setChecked(true);
  }
  connect(trendMetricGroup_, &QButtonGroup::idClicked, this, [this](int metric) {
    if (I18n::instance().isPersistEnabled()) {
      QSettings().setValue(QString::fromLatin1(kTrendMetricKey), metric);
    }
    populateTrendTab(cachedFiltered_);
  });
  connect(trendBasisGroup_, &QButtonGroup::idClicked, this, [this](int idx) {
    const QString basis = idx == 1 ? QStringLiteral("probe") : QStringLiteral("all");
    settings_.basis = basis.toStdString();
    trendChart_->setProbeBasis(basis == QStringLiteral("probe"));
    emit basisChanged(basis);
  });
  updateTrendHint();

  connect(emptyActionBtn_, &QPushButton::clicked, this, [this]() {
    if (!allSessions_.empty() && cachedScopeTotal_ > 0) {
      resetFilterBtn_->click();
    } else {
      emit startPracticeRequested();
    }
  });

  connect(recordsTable_->selectionModel(), &QItemSelectionModel::selectionChanged, this, &StatsView::updateRecordActions);
  connect(recordsTable_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
    const QString id = index.data(Qt::UserRole).toString();
    if (!id.isEmpty()) emit replaySessionRequested(id);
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
              trendRangeLabel_->setText(rangeLabel.section(QStringLiteral(" ("), 0, 0).section(QStringLiteral("（"), 0, 0));
              trendRangeLabel_->setToolTip(rangeLabel);
            }
            if (trendResetZoomBtn_) {
              trendResetZoomBtn_->setVisible(zoomed);
            }
          });
  connect(trendResetZoomBtn_, &QPushButton::clicked, trendChart_, &TrendChartWidget::resetZoom);

  connect(letterScatter_, &ScatterPlotWidget::itemToggledFocus, this,
          [this](const QString& key) { emit toggleManualFocusRequested(true, key, currentStatsScope()); });
  connect(letterScatter_, &ScatterPlotWidget::itemClicked, this,
          [this](const QString& key, const QStringList& nearby) {
            emit openDetailRequested(true, key, nearby);
          });
  connect(letterTable_, &QTableWidget::cellClicked, this, [this](int row, int column) {
    if (auto* item = letterTable_->item(row, 0)) {
      const QString key = item->data(kKeyIdRole).toString();
      if (!key.isEmpty()) {
        if (column == kFocusColumn) emit toggleManualFocusRequested(true, key, currentStatsScope());
        else emit openDetailRequested(true, key, {});
      }
    }
  });

  connect(minBigramNSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    settings_.minBigramN = val;
    bigramShowAll_ = false;
    emitFilterChanges();
    populateBigramsTab(cachedAgg_, cachedImp_);
    tabDirty_[2] = false;
  });
  connect(bigramScatter_, &ScatterPlotWidget::itemToggledFocus, this,
          [this](const QString& key) { emit toggleManualFocusRequested(false, key, currentStatsScope()); });
  connect(bigramScatter_, &ScatterPlotWidget::itemClicked, this,
          [this](const QString& key, const QStringList& nearby) {
            emit openDetailRequested(false, key, nearby);
          });
  connect(bigramTable_, &QTableWidget::cellClicked, this, [this](int row, int column) {
    if (auto* item = bigramTable_->item(row, 0)) {
      const QString key = item->data(kKeyIdRole).toString();
      if (!key.isEmpty()) {
        if (column == kFocusColumn) emit toggleManualFocusRequested(false, key, currentStatsScope());
        else emit openDetailRequested(false, key, {});
      }
    }
  });
  connect(bigramShowAllBtn_, &QPushButton::clicked, this, [this]() {
    bigramShowAll_ = !bigramShowAll_;
    applyBigramRowLimit();
  });
}

void StatsView::refreshData(
    const core::AppSettings& settings,
    const std::vector<core::SessionRecord>& allSessions,
    const std::unordered_map<std::string, core::SessionSummary>& summaries,
    const core::AggregateStats& globalAgg,
    const core::ImpactModel& globalImpact) {
  if (settings_.statsRange != settings.statsRange || settings_.statsMode != settings.statsMode) resetRecordScroll_ = true;
  const std::string incomingTrack = settings.track.empty() ? "en" : settings.track;
  if (scopeTrack_.empty() || incomingTrack != lastSettingsTrack_) {
    scopeTrack_ = incomingTrack;
    lastSettingsTrack_ = incomingTrack;
    scopeScheme_.clear();
    weaknessSubIdx_ = 0;
  }
  if (settings.schemeId != lastSettingsScheme_) {
    lastSettingsScheme_ = settings.schemeId;
    const v3::Track curTr = v3::parseTrack(scopeTrack_).value_or(v3::Track::En);
    if (auto sc = v3::parseSchemeId(settings.schemeId); sc && v3::isValidTrackScheme(curTr, *sc)) {
      scopeScheme_ = std::string(v3::toString(*sc));
    }
  }
  settings_ = settings;
  allSessions_ = allSessions;
  summaries_ = summaries;
  globalAgg_ = globalAgg;
  globalImpact_ = globalImpact;
  viewCache_.reset();

  {
    const QSignalBlocker b1(rangeCombo_);
    const int rIdx = rangeCombo_->findData(static_cast<int>(settings_.statsRange));
    if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);

    const QSignalBlocker b3(minBigramNSpin_);
    minBigramNSpin_->setValue(std::clamp(settings_.minBigramN, 1, 200));

    selectTab(tabNameToIndex(settings_.statsTab), /*silent=*/true);

    trendBasisGroup_->button(settings_.basis == "probe" ? 1 : 0)->setChecked(true);
    trendChart_->setProbeBasis(settings_.basis == "probe");
  }
  syncScopeCombos();
  syncSourceCombos();
  updateWeaknessSubTabs();

  rebuildFilteredViews();
}

void StatsView::syncScopeCombos() {
  if (!trackCombo_ || !layoutCombo_ || !bankCombo_) return;
  std::set<std::string> tracks;
  std::set<core::KeyboardLayoutId> layouts;
  std::map<std::string, std::pair<QString, bool>> banks;  // bankId -> (name, isSandbox)
  bankScopes_.clear();
  auto addBank=[&](const std::string& base,const QString& label,const std::string& partition) {
    std::string id=base;
    if(bankScopes_.contains(base) && bankScopes_.at(base).second!=partition)
      id=base+"|partition:"+partition;
    bankScopes_[id]={base,partition};
    banks[id]={label,!partition.empty()};
  };
  for(const auto& b:wordBanks_)addBank(core::bankKey(b),QString::fromStdString(b.name.empty()?b.id:b.name),
                                      b.sandbox?(b.hash.empty()?b.id:b.hash):"");
  for(const auto& s:allSessions_) {
    tracks.insert(s.track.empty()?"en":s.track);
    layouts.insert(s.layout);
    if(s.bankId && !s.bankId->empty()) {
      const auto base=core::bankKey(s);
      addBank(base,banks.contains(base)?banks.at(base).first:QString::fromStdString(*s.bankId),
              core::trainingScope(s).partitionId);
    }
  }

  // Track combo: independent track selector (En / Quanpin / Shuangpin / Code), never mixing WPM & CPM.
  {
    const QSignalBlocker blk(trackCombo_);
    trackCombo_->clear();
    for (v3::Track tr : v3::kAllTracks) {
      const QString id = QString::fromUtf8(v3::toString(tr).data(), static_cast<qsizetype>(v3::toString(tr).size()));
      trackCombo_->addItem(trackLabel(tr), id);
    }
    if (scopeTrack_.empty() || scopeTrack_ == "all") {
      scopeTrack_ = settings_.track.empty() ? "en" : settings_.track;
    }
    int idx = trackCombo_->findData(QString::fromStdString(scopeTrack_));
    if (idx < 0) {
      scopeTrack_ = "en";
      idx = 0;
    }
    trackCombo_->setCurrentIndex(idx);
    trackCombo_->setVisible(true);
  }

  // Bank combo: resolve bank partition first so scheme & layout lock to this scope accurately.
  bool viewingSandbox = false;
  {
    const QSignalBlocker blk(bankCombo_);
    bankCombo_->clear();
    bankCombo_->addItem(L("Standard decks", "常规词库"), QStringLiteral("default"));
    for (const auto& [bid, info] : banks) {
      const QString label = info.second ? QStringLiteral("%1 (%2)").arg(info.first, T("sandbox.badge")) : info.first;
      bankCombo_->addItem(label, QString::fromStdString(bid));
    }
    if (scopeTrack_ == "keys") scopeBank_ = "default";  // Letter groups never use a lexicon.
    int idx = bankCombo_->findData(QString::fromStdString(scopeBank_));
    if (idx < 0) {
      scopeBank_ = "default";
      idx = 0;
    }
    bankBase_.clear();
    bankPartition_.clear();
    if(bankScopes_.contains(scopeBank_))std::tie(bankBase_,bankPartition_)=bankScopes_.at(scopeBank_);
    bankCombo_->setCurrentIndex(idx);
    bankCombo_->setVisible(!banks.empty() && scopeTrack_ != "keys");
    if (scopeBank_ != "default") {
      if (auto it = banks.find(scopeBank_); it != banks.end() && it->second.second) {
        viewingSandbox = true;
      }
    }
  }
  if (sandboxBadge_) {
    sandboxBadge_->setVisible(viewingSandbox);
  }

  const v3::Track curTrack = effectiveStatsTrack();
  const auto matchesBank = [this](const core::SessionRecord& s) {
    if (scopeBank_ == "default") return s.source != "sandbox";
    return s.bankId && core::bankKey(s) == bankBase_ && core::trainingScope(s).partitionId == bankPartition_;
  };

  // Dynamic Scheme / Pack combo: shown only for zh-shuangpin / code when >= 2 valid schemes exist;
  // never offers "All schemes" so every ScopeKey remains single and valid.
  if (schemeCombo_) {
    const QSignalBlocker blk(schemeCombo_);
    schemeCombo_->clear();
    if (hasSchemes(curTrack)) {
      std::set<v3::SchemeId> historySchemes;
      std::optional<v3::SchemeId> latestHistoryScheme;
      for (const auto& s : allSessions_) {
        const std::string st = s.track.empty() ? "en" : s.track;
        if (st != scopeTrack_ || !matchesBank(s)) continue;
        if (auto sc = v3::parseSchemeId(s.schemeId); sc && v3::isValidTrackScheme(curTrack, *sc)) {
          historySchemes.insert(*sc);
          latestHistoryScheme = *sc;
        }
      }
      std::set<v3::SchemeId> candidates = historySchemes;
      const auto cfgSc = v3::parseSchemeId(settings_.schemeId);
      const bool cfgValid = cfgSc && v3::isValidTrackScheme(curTrack, *cfgSc);
      if (cfgValid) candidates.insert(*cfgSc);

      const v3::SchemeId defaultSc =
          (cfgValid && historySchemes.count(*cfgSc) > 0) ? *cfgSc
          : latestHistoryScheme                          ? *latestHistoryScheme
          : cfgValid                                     ? *cfgSc
                                                         : v3::defaultSchemeForTrack(curTrack);

      if (candidates.size() >= 2) {
        for (v3::SchemeId sc : v3::kAllSchemeIds) {
          if (!candidates.count(sc)) continue;
          const std::string_view sv = v3::toString(sc);
          schemeCombo_->addItem(schemeLabel(sc), QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size())));
        }
        int idx = scopeScheme_.empty() ? -1 : schemeCombo_->findData(QString::fromStdString(scopeScheme_));
        if (idx < 0) {
          scopeScheme_ = std::string(v3::toString(defaultSc));
          idx = schemeCombo_->findData(QString::fromStdString(scopeScheme_));
        }
        if (idx < 0) idx = 0;
        schemeCombo_->setCurrentIndex(idx);
        scopeScheme_ = schemeCombo_->itemData(idx).toString().toStdString();
        schemeCombo_->setToolTip(curTrack == v3::Track::Code ? L("Code language pack", "编程练习包")
                                 : curTrack == v3::Track::Keys ? L("Letter group style", "字母组方式")
                                                             : L("Shuangpin scheme", "双拼方案"));
        schemeCombo_->setVisible(true);
      } else {
        scopeScheme_ = historySchemes.empty() ? std::string() : std::string(v3::toString(defaultSc));
        schemeCombo_->setVisible(false);
      }
    } else {
      scopeScheme_.clear();
      schemeCombo_->setVisible(false);
    }
  }

  // Weak keys belong to a layout, so other tracks and the English weakness page show one at a time (no
  // "All layouts"). English results and trends may span several.
  {
    const QSignalBlocker blk(layoutCombo_);
    layoutCombo_->clear();
    oneLayoutPage_ = currentTab() == kWeaknessTab;
    const bool picks = curTrack == v3::Track::En && (oneLayoutPage_ || ownModel(curTrack));
    if (pickedLayout_ && !picks) scopeLayout_ = "all";
    pickedLayout_ = picks && (pickedLayout_ || scopeLayout_ == "all");
    if (ownModel(curTrack) || oneLayoutPage_) {
      const bool filterByScheme =
          hasSchemes(curTrack) && !scopeScheme_.empty();
      std::set<core::KeyboardLayoutId> trackLayouts;
      std::optional<core::KeyboardLayoutId> latestTrackLayout;
      for (const auto& s : allSessions_) {
        const std::string st = s.track.empty() ? "en" : s.track;
        if (st != scopeTrack_ || !matchesBank(s)) continue;
        if (filterByScheme && !sessionMatchesSchemeFilter(curTrack, scopeScheme_, s)) continue;
        trackLayouts.insert(s.layout);
        latestTrackLayout = s.layout;
      }
      if (trackLayouts.size() >= 2) {
        for (auto lid : trackLayouts) {
          layoutCombo_->addItem(fmt::layout(lid), QString::fromStdString(core::layoutToString(lid)));
        }
        int idx = layoutCombo_->findData(QString::fromStdString(scopeLayout_));
        if (idx < 0) {
          const core::KeyboardLayoutId defLayout =
              trackLayouts.count(settings_.layout) > 0 ? settings_.layout
              : latestTrackLayout                      ? *latestTrackLayout
                                                       : *trackLayouts.begin();
          scopeLayout_ = core::layoutToString(defLayout);
          idx = layoutCombo_->findData(QString::fromStdString(scopeLayout_));
        }
        if (idx < 0) idx = 0;
        layoutCombo_->setCurrentIndex(idx);
        scopeLayout_ = layoutCombo_->itemData(idx).toString().toStdString();
        layoutCombo_->setVisible(true);
      } else {
        scopeLayout_ = "all";
        layoutCombo_->setVisible(false);
      }
    } else {
      layoutCombo_->addItem(L("All layouts", "全部布局"), QStringLiteral("all"));
      for (auto lid : layouts) {
        layoutCombo_->addItem(fmt::layout(lid), QString::fromStdString(core::layoutToString(lid)));
      }
      int idx = layoutCombo_->findData(QString::fromStdString(scopeLayout_));
      if (idx < 0) {
        scopeLayout_ = "all";
        idx = 0;
      }
      layoutCombo_->setCurrentIndex(idx);
      layoutCombo_->setVisible(layouts.size() >= 2);
    }
  }
  refitFilterControls();
}

void StatsView::syncSourceCombos() {
  const v3::Track tr = effectiveStatsTrack();
  auto fill = [this, tr](QComboBox* combo) {
    if (!combo) return;
    const QSignalBlocker blk(combo);
    combo->clear();
    combo->addItem(L("All sources", "全部来源"), QStringLiteral("all"));
    for (const core::Mode m : core::kModeOrder)
      if (core::modeAllowed(v3::toString(tr), m)) combo->addItem(fmt::modeForTrack(m, tr), QString::fromStdString(core::modeToString(m)));
    combo->setToolTip(L("Training source", "训练来源"));
    const int idx = combo->findData(QString::fromStdString(settings_.statsMode));
    combo->setCurrentIndex(std::max(0, idx));
  };
  fill(trendSourceCombo_);
  fill(recordsSourceCombo_);
}

v3::Track StatsView::effectiveStatsTrack() const {
  if (scopeTrack_ != "all") {
    return v3::parseTrack(scopeTrack_).value_or(v3::Track::En);
  }
  // If only one track exists in history, use it; otherwise fall back to active settings track.
  std::set<std::string> tracks;
  for (const auto& s : allSessions_) tracks.insert(s.track.empty() ? "en" : s.track);
  if (tracks.size() == 1) {
    return v3::parseTrack(*tracks.begin()).value_or(v3::Track::En);
  }
  return v3::parseTrack(settings_.track).value_or(v3::Track::En);
}

v3::SchemeId StatsView::effectiveStatsScheme() const {
  const v3::Track tr = effectiveStatsTrack();
  if (tr == v3::Track::En) return v3::SchemeId::None;
  if (tr == v3::Track::ZhQuanpin) return v3::SchemeId::Quanpin;
  if (!scopeScheme_.empty()) {
    if (auto sc = v3::parseSchemeId(scopeScheme_); sc && v3::isValidTrackScheme(tr, *sc)) {
      return *sc;
    }
  }
  for (auto it = cachedFiltered_.rbegin(); it != cachedFiltered_.rend(); ++it) {
    const v3::SchemeId sc = v3::parseSchemeId(it->schemeId).value_or(v3::SchemeId::None);
    if (v3::isValidTrackScheme(tr,sc)) return sc;
  }
  const v3::SchemeId cfg = v3::parseSchemeId(settings_.schemeId).value_or(v3::SchemeId::None);
  return v3::isValidTrackScheme(tr,cfg) ? cfg : v3::defaultSchemeForTrack(tr);
}

core::ScopeKey StatsView::effectiveV3ScopeKey(v3::Track tr, v3::SchemeId sc) const {
  core::KeyboardLayoutId layout = settings_.layout;
  if (scopeLayout_ != "all") {
    layout = core::tryParseLayout(scopeLayout_).value_or(settings_.layout);
  } else if (!cachedFiltered_.empty()) {
    std::set<core::KeyboardLayoutId> layouts;
    for (const auto& s : cachedFiltered_) layouts.insert(s.layout);
    if (!layouts.contains(layout)) layout = cachedFiltered_.back().layout;
  }

  if(scopeLayout_=="all" && ownModel(tr)) {
    for(auto it=cachedFiltered_.rbegin();it!=cachedFiltered_.rend();++it)
      if(it->schemeId==v3::toString(sc)) {layout=it->layout;break;}
  }
  return core::ScopeKey{layout, std::string(v3::toString(tr)), std::string(v3::toString(sc)), bankPartition_};
}

core::ScopeKey StatsView::currentStatsScope() const {
  return effectiveV3ScopeKey(effectiveStatsTrack(), effectiveStatsScheme());
}

std::vector<core::SessionRecord> StatsView::applyStatsModeFilter(const std::vector<core::SessionRecord>& in) const {
  const auto wanted = core::tryParseMode(settings_.statsMode);
  if (!wanted || !core::modeAllowed(v3::toString(effectiveStatsTrack()), *wanted)) return in;
  std::vector<core::SessionRecord> out;
  out.reserve(in.size());
  for (const auto& s : in) {
    if (core::modeToString(s.mode) == settings_.statsMode) out.push_back(s);
  }
  return out;
}

std::vector<core::SessionRecord> StatsView::activeFilteredSessions() const {
  return filterSessions();
}

std::vector<core::SessionRecord> StatsView::filterSessionsForScope(bool applyRange) const {
  const v3::Track curTrack = effectiveStatsTrack();
  const bool filterByScheme =
      scopeTrack_ != "all" && hasSchemes(curTrack) && !scopeScheme_.empty();
  std::vector<core::SessionRecord> scoped;
  scoped.reserve(allSessions_.size());
  for (const auto& s : allSessions_) {
    const std::string sTrack = s.track.empty() ? "en" : s.track;
    if (scopeTrack_ != "all" && sTrack != scopeTrack_) continue;
    if (filterByScheme && !sessionMatchesSchemeFilter(curTrack, scopeScheme_, s)) continue;
    if (scopeLayout_ != "all" && core::layoutToString(s.layout) != scopeLayout_) continue;
    if (scopeBank_ == "default") {
      if (s.source == "sandbox") continue;
    } else {
      if (!s.bankId || core::bankKey(s)!=bankBase_ || core::trainingScope(s).partitionId!=bankPartition_) continue;
    }
    scoped.push_back(s);
  }
  if (!applyRange) return scoped;
  const auto lastN = [&scoped](std::size_t n) -> std::vector<core::SessionRecord> {
    if (scoped.size() <= n) return scoped;
    return {scoped.end() - static_cast<std::ptrdiff_t>(n), scoped.end()};
  };
  const auto since = [&scoped](int64_t cutoff) {
    std::vector<core::SessionRecord> out;
    for (const auto& s : scoped) {
      if (s.startedAtMs >= cutoff) out.push_back(s);
    }
    return out;
  };
  const QDateTime now = QDateTime::currentDateTime();
  switch (settings_.statsRange) {
    case core::StatsRange::All: return scoped;
    case core::StatsRange::Today: return since(QDateTime(now.date(), QTime(0, 0)).toMSecsSinceEpoch());
    case core::StatsRange::Last7Days: return since(now.toMSecsSinceEpoch() - 7LL * 86400000LL);
    case core::StatsRange::Last30Days: return since(now.toMSecsSinceEpoch() - 30LL * 86400000LL);
    case core::StatsRange::Last10Sessions: return lastN(10);
    case core::StatsRange::Last30Sessions: return lastN(30);
  }
  return scoped;
}

std::vector<core::SessionRecord> StatsView::filterSessions() const {
  return filterSessionsForScope(true);
}

void StatsView::rebuildFilteredViews() {
  const auto scopeAll = filterSessionsForScope(false);
  cachedScopeTotal_ = scopeAll.size();
  auto filtered = filterSessionsForScope(true);
  const bool isUnfiltered = (filtered.size() == allSessions_.size());
  const auto shown = effectiveStatsTrack();
  cachedAgg_ = shown == v3::Track::Keys || (shown == v3::Track::En && ownModel(shown)) ? core::MetricsEngine::aggregate(core::asPlainRounds(filtered))
               : isUnfiltered ? globalAgg_ : core::MetricsEngine::aggregate(filtered);
  cachedEngine_.reset();
  cachedFullEngine_.reset();
  cachedFiltered_ = std::move(filtered);
  const auto layout = currentStatsScope().layout;
  cachedImp_ = isUnfiltered && layout == settings_.layout ? globalImpact_
                                                          : core::MetricsEngine::computeImpact(cachedFiltered_, layout);
  bigramShowAll_ = false;
  repopulateViews();
}

void StatsView::repopulateViews() {
  // No history at all: one unified first-run page instead of empty tabs.
  if (allSessions_.empty()) {
    rootStack_->setCurrentIndex(1);
    firstRunTitle_->setText(L("Your stats will appear here", "这里会显示你的统计"));
    firstRunProgress_->setText(L("0 of %1 calibration rounds", "已完成 0 / %1 组校准").arg(core::kColdSessions));
    firstRunBody_->setText(L("Type three short calibration rounds and WeakKey will reveal the keys, combinations and "
                             "error patterns that cost you the most time.",
                             "先完成 3 组简短的校准练习，WeakKey 就会揭示最耗时间的键位、组合与错误模式。"));
    // Reserve the wrapped height explicitly (stylesheet fonts arrive after the cached size hint).
    firstRunBody_->ensurePolished();
    firstRunBody_->setMinimumHeight(
        QFontMetrics(firstRunBody_->font())
            .boundingRect(QRect(0, 0, firstRunBody_->width(), 10000), Qt::TextWordWrap | Qt::AlignCenter,
                          firstRunBody_->text())
            .height() + 4);
    return;
  }
  rootStack_->setCurrentIndex(0);
  if (filterCountLabel_) {
    const auto count = static_cast<long long>(cachedFiltered_.size());
    const auto total = static_cast<long long>(cachedScopeTotal_);
    filterCountLabel_->setText(count < total
        ? L("%1 / %2 sessions", "%1 / %2 组").arg(groupedNumber(count), groupedNumber(total))
        : sessionsText(count));
  }
  if (resetFilterBtn_) {
    const std::string defaultTrack = settings_.track.empty() ? "en" : settings_.track;
    const bool schemeModified = schemeCombo_ && !schemeCombo_->isHidden() && !settings_.schemeId.empty() &&
                                scopeScheme_ != settings_.schemeId;
    const bool layoutModified = layoutCombo_ && !layoutCombo_->isHidden() &&
                                scopeLayout_ != (layoutCombo_->findData(QStringLiteral("all")) >= 0
                                                     ? std::string("all") : core::layoutToString(settings_.layout));
    resetFilterBtn_->setVisible(settings_.statsRange != core::StatsRange::All ||
                                settings_.statsMode != "all" ||
                                scopeTrack_ != defaultTrack ||
                                schemeModified ||
                                layoutModified ||
                                scopeBank_ != "default");
  }
  // Only the visible page is rebuilt now; the others refresh when they are first shown.
  markAllTabsDirty();
  refreshTabIfDirty(currentTab());
}

void StatsView::markAllTabsDirty() {
  tabDirty_.fill(true);
}

void StatsView::refreshTabIfDirty(int index) {
  if (index < 0 || index >= kTabCount || !tabDirty_[static_cast<size_t>(index)]) {
    return;
  }
  if (allSessions_.empty()) {
    return;  // first-run page is showing; nothing to populate yet
  }
  tabDirty_[static_cast<size_t>(index)] = false;
  populateTab(index);
}

void StatsView::populateTab(int index) {
  switch (index) {
    case 0: populateOverviewTab(cachedFiltered_, cachedAgg_, cachedImp_); break;
    case 1: populateTrendTab(cachedFiltered_); break;
    case 2: populateWeaknessTab(cachedAgg_, cachedImp_); break;
    case 3: populateErrorsTab(cachedAgg_); break;
    case 4: populateRecordsTab(cachedFiltered_); break;
    default: break;
  }
}

void StatsView::restyleForTheme() {
  const auto& pal = ThemeManager::instance().palette();
  confusionMatrixTable_->verticalHeader()->setStyleSheet(
      QStringLiteral("QHeaderView { border-radius: 0px; } QHeaderView::section:first { border-top-left-radius: 0px; } "
                     "QHeaderView::section:hover { background: %1; color: %2; }")
          .arg(ThemeManager::blendOver(pal.accentSoft, pal.surface).name(), pal.text.name()));
  if (statsNav_) {
    statsNav_->setStyleSheet(
        QStringLiteral("QListWidget#statsNav { background: transparent; border: none; padding: 0px; }"
                       "QListWidget#statsNav::item { height: %1px; padding: 0px 10px; margin: 0px 0px 2px 0px;"
                       "  border: none; border-radius: 8px; color: %2; background: transparent; }"
                       "QListWidget#statsNav::item:hover { background: %3; color: %4; }"
                       "QListWidget#statsNav::item:selected { background: %5; color: %4; }")
            .arg(kNavItemH)
            .arg(pal.textMuted.name(), pal.surfaceAlt.name(), pal.text.name(), pal.pill.name()));
  }
  refreshNavIcons();
  updateNavHint();
  refitFilterControls();
  // Static chrome is styled before the empty-history return: on a cold start nothing else would
  // style it until the user switches themes.
  if (sandboxBadge_) {
    sandboxBadge_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; padding:2px 8px; border-radius:9px; font-size:11px; font-weight:600;")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.focus.name()));
  }
  if (weaknessSegFrame_) {
    weaknessSegFrame_->setStyleSheet(
        QStringLiteral("QFrame#weaknessNavSeg { background: %1; border-radius: 8px; } "
                       "QFrame#weaknessNavSeg QPushButton { background: transparent; border: none; "
                       "border-radius: 6px; color: %2; font-size: 12px; font-weight: 500; padding: 0 12px; min-height: 0px; } "
                       "QFrame#weaknessNavSeg QPushButton:hover { color: %4; } "
                       "QFrame#weaknessNavSeg QPushButton:checked { background: %3; color: %4; font-weight: 600; }")
            .arg(pal.pill.name(), pal.text2.name(), pal.navSelected.name(), pal.text.name()));
  }
  if (weaknessSummaryLabel_) {
    weaknessSummaryLabel_->setStyleSheet(
        QStringLiteral("QLabel#weaknessSummaryLabel { color: %1; font-size: 12px; background: transparent; }")
            .arg(pal.textMuted.name()));
  }
  if (weaknessLimitedBadge_) {
    weaknessLimitedBadge_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; padding:2px 8px; border-radius:9px; font-size:11px; font-weight:600;")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.focus.name()));
  }
  if (v3ShiftNoticeLabel_) {
    v3ShiftNoticeLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; background: transparent; padding: 2px 0;")
            .arg(pal.textMuted.name()));
  }
  if (v3ShiftCard_) {
    v3ShiftCard_->restyleForTheme();
  }
  if (allSessions_.empty()) {
    repopulateViews();
    return;
  }
  // Only views that bake palette colours into rich text / item brushes need a re-render; they are
  // rebuilt from the cached filtered snapshot (no aggregation or impact recomputation), the
  // visible one now and the others on first show.
  for (int idx : {0, 2, 3, 4}) tabDirty_[static_cast<size_t>(idx)] = true;
  refreshTabIfDirty(currentTab());
  positionMatrixCorner();
}

bool StatsView::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::MouseMove && confusionMatrixTable_ && confusionPairsTable_) {
    auto* header = confusionMatrixTable_->verticalHeader();
    const bool onHeader = watched == header->viewport();
    if (onHeader || watched == confusionPairsTable_->viewport()) {
      const int y = static_cast<QMouseEvent*>(event)->position().toPoint().y();
      const auto* item = onHeader ? confusionMatrixTable_->verticalHeaderItem(header->logicalIndexAt(y))
                                  : confusionPairsTable_->item(confusionPairsTable_->rowAt(y), 0);
      const bool clickable = item && item->data(kKeyIdRole).isValid();
      static_cast<QWidget*>(watched)->setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
  }
  // Expanded tables inside a scroll page: vertical wheel scrolls the page, not the table.
  if (event->type() == QEvent::Wheel) {
    if (QVariant target = watched->property(kWheelTargetProp); target.isValid()) {
      auto* we = static_cast<QWheelEvent*>(event);
      const QPoint d = we->pixelDelta().isNull() ? we->angleDelta() : we->pixelDelta();
      if (std::abs(d.y()) >= std::abs(d.x())) {
        if (auto* bar = qobject_cast<QScrollBar*>(target.value<QObject*>())) {
          QCoreApplication::sendEvent(bar, event);
          return true;
        }
      }
    }
  }
  if (event->type() == QEvent::Resize) {
    if ((lettersScroll_ && watched == lettersScroll_->viewport()) ||
        (bigramsScroll_ && watched == bigramsScroll_->viewport()) ||
        (v3WeaknessScroll_ && watched == v3WeaknessScroll_->viewport())) {
      updateScatterHeights();
    } else if (errorsScroll_ && watched == errorsScroll_->viewport()) {
      updateErrorsLayoutDirection();
    } else if (auto* tbl = qobject_cast<QTableWidget*>(watched); tbl && tbl->property("wkExpanded").toBool()) {
      if (tbl == letterTable_ || tbl == bigramTable_) fitFocusColumns(tbl, tbl == letterTable_);
      else if (tbl == v3WeaknessTable_) fitV3WeaknessColumns(tbl, effectiveStatsTrack() == v3::Track::Code && weaknessSubIdx_ == 2);
      fitTableHeight(tbl);
    }
  }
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
    QAction* replayAct = menu.addAction(L("Replay this round", "回放这一组"));
    QAction* drillAct = menu.addAction(L("Drill misses", "纠错短训"));
    drillAct->setEnabled(recordDrillBtn_->isEnabled());
    menu.addSeparator();
    QAction* delAct = menu.addAction(L("Delete round…", "删除记录…"));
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

const core::TrainingEngineV3& StatsView::filteredEngine(const core::ScopeKey& scope) {
  if(!cachedEngine_ || cachedEngine_->metrics.scope()!=scope) {
    cachedEngine_=std::make_shared<core::TrainingEngineV3>(scope);
    for(const auto& s:cachedFiltered_)cachedEngine_->append(s);
    if(syncClock)syncClock(*cachedEngine_);
  }
  return *cachedEngine_;
}

std::pair<const core::ImpactModel&, core::HistoryCache*> StatsView::englishModel() {
  const auto layout = currentStatsScope().layout;
  if (historyCache_ && layout == settings_.layout) return {globalImpact_, historyCache_};
  if (!viewCache_ || viewCache_->layout() != layout) {
    viewCache_ = std::make_unique<core::HistoryCache>(layout);
    viewCache_->sync(allSessions_);
    viewImpact_ = viewCache_->impact();
  }
  return {viewImpact_, viewCache_.get()};
}

const core::TrainingEngineV3& StatsView::fullHistoryEngine(const core::ScopeKey& scope) {
  if (!cachedFullEngine_ || cachedFullEngine_->metrics.scope() != scope) {
    cachedFullEngine_ = std::make_shared<core::TrainingEngineV3>(scope);
    for (const auto& s : filterSessionsForScope(false)) cachedFullEngine_->append(s);
    if (syncClock) syncClock(*cachedFullEngine_);
  }
  return *cachedFullEngine_;
}

// ---------------------------------------------------------------------------------------------
// Layout helpers
// ---------------------------------------------------------------------------------------------

// Filter combos are sized to their longest item and re-fitted on language / theme change.
void StatsView::refitFilterControls() {
  if (trackCombo_) fitComboBoxWidth(trackCombo_, kFilterBarH);
  if (schemeCombo_) fitComboBoxWidth(schemeCombo_, kFilterBarH);
  if (layoutCombo_) fitComboBoxWidth(layoutCombo_, kFilterBarH);
  if (bankCombo_) fitComboBoxWidth(bankCombo_, kFilterBarH);
  fitComboBoxWidth(rangeCombo_, kFilterBarH);
  if (trendSourceCombo_) fitComboBoxWidth(trendSourceCombo_, kFilterBarH);
  if (recordsSourceCombo_) fitComboBoxWidth(recordsSourceCombo_, kFilterBarH);
  fitSpinBoxWidth(minBigramNSpin_, QStringLiteral("200"), 28);
}

void StatsView::updateNavWidth() {
  if (!statsNav_) return;
  QFont bold = statsNav_->font();
  bold.setBold(true);
  const QFontMetrics fm(bold);
  int maxW = 0;
  for (int i = 0; i < statsNav_->count(); ++i) {
    if (const QListWidgetItem* item = statsNav_->item(i)) maxW = std::max(maxW, fm.horizontalAdvance(item->text()));
  }
  const int w = std::clamp(std::max(tokens::kStatsNavWidth, maxW + 52), 136, 164);
  statsNav_->setFixedWidth(w);
  navHint_->setFixedWidth(w);
}

void StatsView::updateNavHint() {
  if (!navHint_ || !navHintKey_ || !navHintText_) return;
  const auto& pal = ThemeManager::instance().palette();
  navHintKey_->setStyleSheet(
      QStringLiteral("QLabel#navHintEscBadge { background: %1; border: 1px solid %2; border-radius: 4px; "
                     "padding: 1px 5px; color: %3; font-size: 10px; font-weight: 600; }")
          .arg(pal.surfaceAlt.name(), pal.border.name(), pal.text2.name()));
  navHintText_->setText(L("to practice", "返回练习"));
  navHintText_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 11px; background: transparent; }")
          .arg(pal.textMuted.name()));
}

void StatsView::refreshNavIcons() {
  if (!statsNav_) return;
  const auto& pal = ThemeManager::instance().palette();
  const int cur = statsNav_->currentRow();
  for (int i = 0; i < statsNav_->count() && i < kTabCount; ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      item->setIcon(makeNavIcon(i, i == cur ? pal.text : pal.textMuted));
    }
  }
}

// Expanded tables report their whole content height (header + visible rows [+ h-scrollbar]).
void StatsView::fitTableHeight(QTableWidget* table) {
  if (!table) return;
  QHeaderView* hh = table->horizontalHeader();
  QHeaderView* vh = table->verticalHeader();
  int h = 2 * table->frameWidth() + headerHeightOf(hh) + vh->length();
  // Room for the horizontal scroll bar only while columns really overflow (range > 0);
  // rangeChanged re-runs this fit.
  if (table->horizontalScrollBar()->maximum() > 0) {
    h += table->horizontalScrollBar()->sizeHint().height();
  }
  if (table->rowCount() == 0) {
    h += vh->defaultSectionSize();  // keep a one-row placeholder instead of collapsing to the header
  }
  if (table->minimumHeight() != h || table->maximumHeight() != h) {
    table->setFixedHeight(h);
  }
  if (!table->property("wkFitQueued").toBool()) {
    table->setProperty("wkFitQueued", true);
    QTimer::singleShot(0, table, [table]() {
      table->setProperty("wkFitQueued", false);
      QHeaderView* header = table->horizontalHeader();
      // Re-apply the stretch after content-sized columns / sorting so the last column fills the row.
      if (header->stretchLastSection()) {
        header->setStretchLastSection(false);
        header->setStretchLastSection(true);
      }
      QHeaderView* hh2 = table->horizontalHeader();
      QHeaderView* vh2 = table->verticalHeader();
      int h2 = 2 * table->frameWidth() + vh2->length() + headerHeightOf(hh2);
      if (table->horizontalScrollBar()->maximum() > 0) h2 += table->horizontalScrollBar()->sizeHint().height();
      if (table->rowCount() == 0) h2 += vh2->defaultSectionSize();
      if (table->minimumHeight() != h2 || table->maximumHeight() != h2) table->setFixedHeight(h2);
    });
  }
}

void StatsView::applyV3RowLimit() {
  if (!v3WeaknessTable_) return;
  const int rows = v3WeaknessTable_->rowCount();
  for (int r = 0; r < rows; ++r) {
    v3WeaknessTable_->setRowHidden(r, !v3ShowAll_ && r >= kV3RowLimit);
  }
  if (v3ShowAllBtn_) {
    v3ShowAllBtn_->setVisible(rows > kV3RowLimit);
    v3ShowAllBtn_->setText(v3ShowAll_ ? L("Collapse (top %1)", "收起（仅看前 %1 项）").arg(kV3RowLimit)
                                      : L("Show all %1", "显示全部 %1 项").arg(rows));
  }
  fitTableHeight(v3WeaknessTable_);
}

void StatsView::forwardWheelToOuterScroll(QTableWidget* table, QScrollArea* outer) {
  if (!table || !outer) return;
  table->setProperty("wkExpanded", true);
  table->installEventFilter(this);
  connect(table->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this, table]() { fitTableHeight(table); });
  table->viewport()->setProperty(kWheelTargetProp, QVariant::fromValue<QObject*>(outer->verticalScrollBar()));
  table->viewport()->installEventFilter(this);
}

}  // namespace weakkey::ui
