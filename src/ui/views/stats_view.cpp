#include "ui/views/stats_view.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/metric_tile.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QAbstractItemView>
#include <QBoxLayout>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtGlobal>

// Shared Track 1 header: its QHoverEvent call uses a constructor deprecated in Qt 6.x.
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
#include "ui/control_metrics.hpp"
QT_WARNING_POP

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
const char* const kWheelTargetProp = "wkWheelTarget";
constexpr int kFilterBarH = 32;
constexpr int kNavItemH = 32;
constexpr int kErrorsSideBySideMinW = 860;

// --pill token (not part of ThemePalette): selected nav item background.
QColor pillColor(const ThemePalette& pal) {
  return pal.dark ? QColor("#2f3034") : QColor("#ebebe8");
}

QFrame* makeCard(QWidget* parent, QVBoxLayout** layoutOut) {
  auto* card = new QFrame(parent);
  card->setProperty("card", true);
  auto* lay = new QVBoxLayout(card);
  lay->setContentsMargins(14, 12, 14, 12);
  lay->setSpacing(8);
  if (layoutOut) *layoutOut = lay;
  return card;
}

QLabel* makeCardTitle(QWidget* parent) {
  auto* title = new QLabel(parent);
  title->setStyleSheet(QStringLiteral("font-size: 14px; font-weight: 600; background: transparent;"));
  title->setMinimumWidth(40);
  title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  return title;
}

QLabel* makeRichLabel(QWidget* parent) {
  auto* label = new QLabel(parent);
  label->setTextFormat(Qt::RichText);
  label->setWordWrap(true);
  label->setOpenExternalLinks(false);
  label->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
  label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  label->setMinimumWidth(40);
  return label;
}

// Natural vertical scroll page: one outer scroll area per tab, no nested scroll bars.
QScrollArea* makeScrollPage(QWidget* parent, QWidget** contentOut, QVBoxLayout** layoutOut) {
  auto* scroll = new QScrollArea(parent);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* content = new QWidget(scroll);
  auto* lay = new QVBoxLayout(content);
  lay->setContentsMargins(0, 0, 8, 8);
  lay->setSpacing(12);
  scroll->setWidget(content);
  if (contentOut) *contentOut = content;
  if (layoutOut) *layoutOut = lay;
  return scroll;
}

// Thin horizontal share bar for the error-type distribution.
class KindBar final : public QWidget {
 public:
  explicit KindBar(double fraction, QWidget* parent = nullptr) : QWidget(parent), fraction_(std::clamp(fraction, 0.0, 1.0)) {
    setFixedHeight(8);
    setMinimumWidth(60);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    const QRectF r(0.0, 0.0, width(), height());
    p.setBrush(pal.surfaceAlt);
    p.drawRoundedRect(r, height() / 2.0, height() / 2.0);
    if (fraction_ > 0.0) {
      p.setBrush(pal.err);
      p.drawRoundedRect(QRectF(0.0, 0.0, std::max<double>(height(), width() * fraction_), height()), height() / 2.0,
                        height() / 2.0);
    }
  }

 private:
  double fraction_ = 0.0;
};

// Single-line label that elides instead of clipping (full text belongs in the tooltip).
class ElidedLabel final : public QLabel {
 public:
  using QLabel::QLabel;
  QSize minimumSizeHint() const override { return {16, QLabel::minimumSizeHint().height()}; }
  QSize sizeHint() const override {
    const QSize s = QLabel::sizeHint();
    return {std::min(s.width(), 420), s.height()};
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter p(this);
    const QRect r = contentsRect();
    p.setPen(palette().color(foregroundRole()));
    p.setFont(font());
    p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(text(), Qt::ElideRight, r.width()));
  }
};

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
    return L("%1 h %2 min", "%1 小时 %2 分").arg(mins / 60).arg(mins % 60);
  }
  if (mins >= 1) {
    return L("%1 min", "%1 分钟").arg(mins);
  }
  return L("%1 s", "%1 秒").arg(std::round(static_cast<double>(totalMs) / 1000.0), 0, 'f', 0);
}

QString fmtTimestamp(int64_t epochMs) {
  return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("MM/dd HH:mm"));
}

QString focusStatePillHtml(core::FocusState st, const ThemePalette& pal) {
  QColor bg = pal.surfaceAlt;
  QColor fg = pal.textMuted;
  switch (st) {
    case core::FocusState::Active:
      bg = ThemeManager::blendOver(pal.accentSoft, pal.surface);
      fg = pal.accentText;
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
      .arg(bg.name(), fg.name(), fmt::focusState(st));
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
        out[std::string(1, ch)] = (d < 0.0 ? L("%1% faster", "快了 %1%") : L("%1% slower", "慢了 %1%"))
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
        out[bk] = (d < 0.0 ? L("%1% faster", "快了 %1%") : L("%1% slower", "慢了 %1%"))
                      .arg(std::round(std::abs(d) * 100.0), 0, 'f', 0);
      }
    }
  }
  return out;
}

// Automatic focus the next round would use (empty during cold start or with no candidates).
std::unordered_set<std::string> nextRoundAutoFocus(core::Mode mode, const std::vector<core::SessionRecord>& sessions,
                                                   const core::ImpactModel& impact, core::HistoryCache* cache) {
  const auto normal = std::count_if(sessions.begin(), sessions.end(),
                                    [](const auto& s) { return core::trainingPolicy(s).contributesColdStart; });
  if (normal < core::kColdSessions) return {};
  const auto picked = core::AdaptiveEngine::selectAutoFocus(mode, sessions, impact, cache);
  return {picked.begin(), picked.end()};
}

// Flags the `n` highest-impact points (impact > 0) so the plot can label them.
void markTopImpact(std::vector<ScatterDatum>& data, std::size_t n) {
  std::vector<std::size_t> order(data.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&data](std::size_t a, std::size_t b) { return data[a].impactSec > data[b].impactSec; });
  for (std::size_t i = 0; i < std::min(n, order.size()); ++i) {
    if (data[order[i]].impactSec > 0.0) data[order[i]].isTopImpact = true;
  }
}

// Laid-out header height when available (minimumSizeHint() can overshoot by a line).
int headerHeightOf(const QHeaderView* hh) {
  if (hh == nullptr || hh->isHidden()) return 0;
  if (hh->isVisible() && hh->height() > 0) return hh->height();
  return std::max(hh->minimumHeight(), hh->sizeHint().height());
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

// Tables inside a scroll page expand to their full content height: no inner vertical scroll bar.
void configureExpandedTable(QTableWidget* tbl) {
  tbl->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  tbl->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  tbl->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  tbl->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
}

} // namespace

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
  demoMode_ = demo;
}

void StatsView::retranslateUi() {
  const core::StatsRange ranges[] = {core::StatsRange::All, core::StatsRange::Today, core::StatsRange::Last7Days,
                                     core::StatsRange::Last30Days, core::StatsRange::Last10Sessions,
                                     core::StatsRange::Last30Sessions};
  for (int i = 0; i < rangeCombo_->count() && i < 6; ++i) rangeCombo_->setItemText(i, fmt::statsRange(ranges[i]));
  // First items explain themselves, so the bar needs no "Range / Mode" captions.
  rangeCombo_->setItemText(0, L("All time", "全部时间"));
  rangeCombo_->setToolTip(L("Time range", "时间范围"));
  modeCombo_->setItemText(0, L("All modes", "全部模式"));
  modeCombo_->setItemText(1, fmt::mode(core::Mode::Letter));
  modeCombo_->setItemText(2, fmt::mode(core::Mode::Bigram));
  modeCombo_->setItemText(3, fmt::mode(core::Mode::Test));
  modeCombo_->setItemText(4, fmt::mode(core::Mode::Custom));
  modeCombo_->setToolTip(L("Practice mode", "练习模式"));
  resetFilterBtn_->setText(L("Reset", "重置"));
  resetFilterBtn_->setToolTip(L("Back to all time · all modes", "恢复为全部时间 · 全部模式"));
  filterCountLabel_->setToolTip(L("Rounds matching the filters", "符合筛选条件的组数"));

  const char* tabKeys[] = {"stats.tab.overview", "stats.tab.trend", "stats.tab.letters",
                           "stats.tab.bigrams", "stats.tab.errors", "stats.tab.records"};
  for (int i = 0; i < statsNav_->count() && i < kTabCount; ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      item->setText(T(tabKeys[i]));
      item->setToolTip(QStringLiteral("%1  (Ctrl+Shift+%2)").arg(T(tabKeys[i])).arg(i + 1));
    }
  }
  navHint_->setText(L("Esc to practice", "Esc 返回练习"));
  syncNavFonts();

  trendMetricCombo_->setItemText(0, QStringLiteral("WPM"));
  trendMetricCombo_->setItemText(1, L("Accuracy", "准确率"));
  trendMetricCombo_->setItemText(2, T("metric.rhythm_iqr"));
  trendMetricCombo_->setItemText(3, T("metric.word_initial"));
  trendMetricCombo_->setToolTip(L("Metric", "指标"));
  trendBasisCombo_->setItemText(0, L("Basis: %1", "口径：%1").arg(T("metric.full_session")));
  trendBasisCombo_->setItemText(1, L("Basis: %1", "口径：%1").arg(T("metric.probe")));
  trendBasisCombo_->setToolTip(L("Full Session: every character of the round.\nProbe Only: just the random common words mixed "
                                 "into focused rounds — a fairer view of real progress (WPM / accuracy only).",
                                 "整组：整组所有字符\n探针：只算重点组里随机常用词部分，更能反映真实进步（仅影响 WPM / 准确率）"));
  trendHelpIcon_->setToolTip(
      L("<b>WPM</b> — words per minute (5 characters = 1 word).<br><b>Accuracy</b> — first-try correct keystrokes."
        "<br><b>Rhythm IQR</b> — spread of your keystroke intervals; lower is steadier.<br><b>Word-Initial</b> — "
        "extra pause before the first letter of each word compared with letters inside words.",
        "<b>WPM</b>：每分钟词数（5 个字符 = 1 词）。<br><b>准确率</b>：首次即按对的比例。<br><b>节奏波动</b>：击键间隔的离散程度，越低越稳。"
        "<br><b>词首停顿</b>：每个词第一个字母比词内字母多停顿的时间。"));
  trendResetZoomBtn_->setText(L("Reset view", "重置视图"));
  updateTrendHint();

  letterMapTitle_->setText(L("Letter map", "字母分布"));
  letterTableTitle_->setText(L("All letters", "全部字母"));
  bigramMapTitle_->setText(L("Bigram map · top 40 by impact", "组合分布 · 影响前 40 项"));
  bigramTableTitle_->setText(L("Bigram details", "组合明细"));
  minBigramLabel_->setText(L("Samples ≥", "样本 ≥"));
  minBigramNSpin_->setSuffix(I18n::instance().isChinese() ? QStringLiteral(" 次") : QStringLiteral("×"));
  minBigramNSpin_->setToolTip(L("Only bigrams typed at least this many times", "只显示样本数不少于此值的组合"));

  errorKindsTitle_->setText(L("Error types", "错误类型"));
  matrixTitle_->setText(L("Confusion matrix (rows = expected top 12 · columns = typed top 10 + other)",
                          "错键矩阵（行 = 应打 Top 12 · 列 = 实打 Top 10 + 其他）"));
  matrixCornerLabel_->setText(L("typed →\nexpected ↓", "实打 →\n应打 ↓"));
  matrixCornerLabel_->setToolTip(L("Rows = key you meant · columns = key you hit", "行 = 应该打的键，列 = 实际按下的键"));
  pairsTitle_->setText(L("Most common confusions", "最常见混淆对"));
  recordReplayBtn_->setText(L("Replay", "回放"));
  recordDrillBtn_->setText(L("Drill misses", "错词短训"));
  recordDeleteBtn_->setText(L("Delete…", "删除…"));
  recordDeleteBtn_->setToolTip(L("Delete the selected round (Delete)", "删除选中的记录（Delete）"));
  recordsHint_->setText(L("Double-click to replay · right-click for more", "双击回放 · 右键更多操作"));
  recordsPrevBtn_->setText(L("Previous", "上一页"));
  recordsNextBtn_->setText(L("Next", "下一页"));

  progressTitle_->setText(L("Progress", "进步对比"));
  focusTitle_->setText(L("Focus progress", "攻破进度"));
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

void StatsView::syncNavFonts() {
  for (int i = 0; i < statsNav_->count(); ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      QFont f = statsNav_->font();
      f.setBold(i == statsNav_->currentRow());
      item->setFont(f);
    }
  }
}

void StatsView::emitFilterChanges() {
  emit filterSettingsChanged(settings_.statsRange, QString::fromStdString(settings_.statsMode),
                             QString::fromStdString(settings_.statsTab), settings_.minBigramN);
  emit settingsChanged(settings_);
}

void StatsView::setupUi() {
  auto* outer = new QHBoxLayout(this);
  outer->setContentsMargins(20, 12, 20, 16);
  outer->setSpacing(0);

  rootStack_ = new QStackedWidget(this);
  outer->addWidget(rootStack_, 1);

  auto* pageHost = new QWidget(rootStack_);
  auto* pageOuter = new QHBoxLayout(pageHost);
  pageOuter->setContentsMargins(0, 0, 0, 0);
  auto* col = new QWidget(pageHost);
  col->setMaximumWidth(1280);
  col->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  auto* body = new QHBoxLayout(col);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(16);
  pageOuter->addStretch(1);
  pageOuter->addWidget(col, 100);
  pageOuter->addStretch(1);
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
    firstRunProgress_->setTextFormat(Qt::RichText);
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
    for (QWidget* w : {static_cast<QWidget*>(firstRunTitle_), static_cast<QWidget*>(firstRunBody_),
                       static_cast<QWidget*>(firstRunStartBtn_), static_cast<QWidget*>(firstRunDemoBtn_)}) {
      repolishWidget(w);
    }
    fl->addWidget(firstRunTitle_);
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
  statsNav_ = new QListWidget(col);
  statsNav_->setObjectName(QStringLiteral("statsNav"));
  statsNav_->setFrameShape(QFrame::NoFrame);
  statsNav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  statsNav_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  statsNav_->setSelectionMode(QAbstractItemView::SingleSelection);
  statsNav_->setUniformItemSizes(true);
  statsNav_->setCursor(Qt::PointingHandCursor);
  for (int i = 0; i < kTabCount; ++i) {
    auto* item = new QListWidgetItem(statsNav_);
    item->setSizeHint(QSize(0, kNavItemH));
  }
  statsNav_->setFixedHeight(kTabCount * (kNavItemH + 2) + 4);
  navCol->addWidget(statsNav_);
  navCol->addStretch(1);
  navHint_ = new QLabel(col);
  navHint_->setProperty("role", QStringLiteral("faint"));
  navHint_->setWordWrap(true);
  navHint_->setContentsMargins(12, 0, 0, 2);
  repolishWidget(navHint_);
  navCol->addWidget(navHint_);
  body->addLayout(navCol);

  // ---- Right: one-line filter bar + page stack ----
  auto* right = new QVBoxLayout();
  right->setContentsMargins(0, 0, 0, 0);
  right->setSpacing(8);
  body->addLayout(right, 1);

  auto* filterBar = new QWidget(col);
  filterBar->setFixedHeight(kFilterBarH);
  auto* filterRow = new QHBoxLayout(filterBar);
  filterRow->setContentsMargins(0, 0, 0, 0);
  filterRow->setSpacing(8);
  rangeCombo_ = new QComboBox(filterBar);
  for (auto r : {core::StatsRange::All, core::StatsRange::Today, core::StatsRange::Last7Days,
                 core::StatsRange::Last30Days, core::StatsRange::Last10Sessions, core::StatsRange::Last30Sessions}) {
    rangeCombo_->addItem(QString(), static_cast<int>(r));
  }
  filterRow->addWidget(rangeCombo_);
  modeCombo_ = new QComboBox(filterBar);
  for (const char* m : {"all", "letter", "bigram", "test", "custom"}) {
    modeCombo_->addItem(QString(), QString::fromLatin1(m));
  }
  filterRow->addWidget(modeCombo_);
  filterRow->addStretch(1);
  filterCountLabel_ = new QLabel(filterBar);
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

  pages_ = new QStackedWidget(col);
  right->addWidget(pages_, 1);
  pages_->addWidget(buildOverviewPage());
  pages_->addWidget(buildTrendPage());
  pages_->addWidget(buildLettersPage());
  pages_->addWidget(buildBigramsPage());
  pages_->addWidget(buildErrorsPage());
  pages_->addWidget(buildRecordsPage());
  statsNav_->setCurrentRow(0);

  // ---- Signal connections ----
  connect(rangeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.statsRange = static_cast<core::StatsRange>(rangeCombo_->itemData(idx).toInt());
    recordsPage_ = 0;
    emitFilterChanges();
    rebuildFilteredViews();
  });
  connect(modeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.statsMode = modeCombo_->itemData(idx).toString().toStdString();
    recordsPage_ = 0;
    emitFilterChanges();
    rebuildFilteredViews();
  });
  connect(resetFilterBtn_, &QPushButton::clicked, this, [this]() {
    settings_.statsRange = core::StatsRange::All;
    settings_.statsMode = "all";
    recordsPage_ = 0;
    {
      const QSignalBlocker b1(rangeCombo_);
      const int rIdx = rangeCombo_->findData(static_cast<int>(core::StatsRange::All));
      if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);
      const QSignalBlocker b2(modeCombo_);
      const int mIdx = modeCombo_->findData(QStringLiteral("all"));
      if (mIdx >= 0) modeCombo_->setCurrentIndex(mIdx);
    }
    emitFilterChanges();
    rebuildFilteredViews();
  });
  connect(statsNav_, &QListWidget::currentRowChanged, this, [this](int idx) {
    if (idx < 0) return;
    pages_->setCurrentIndex(idx);
    syncNavFonts();
    refreshTabIfDirty(idx);
    settings_.statsTab = tabIndexToName(idx);
    emitFilterChanges();
  });

  {
    const int savedMetric = QSettings().value(QString::fromLatin1(kTrendMetricKey), 0).toInt();
    const int idx = trendMetricCombo_->findData(savedMetric);
    if (idx >= 0) {
      trendMetricCombo_->setCurrentIndex(idx);
    }
  }
  connect(trendMetricCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
    if (I18n::instance().isPersistEnabled()) {
      QSettings().setValue(QString::fromLatin1(kTrendMetricKey), trendMetricCombo_->currentData().toInt());
    }
    populateTrendTab(cachedFiltered_);
  });
  connect(trendBasisCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    const QString basis = trendBasisCombo_->itemData(idx).toString();
    settings_.basis = basis.toStdString();
    trendChart_->setProbeBasis(basis == QStringLiteral("probe"));
    emit basisChanged(basis);
  });
  updateTrendHint();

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

  connect(minBigramNSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    settings_.minBigramN = val;
    bigramShowAll_ = false;
    emitFilterChanges();
    populateBigramsTab(cachedAgg_, cachedImp_);
    tabDirty_[3] = false;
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
  connect(bigramShowAllBtn_, &QPushButton::clicked, this, [this]() {
    bigramShowAll_ = !bigramShowAll_;
    applyBigramRowLimit();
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

// Tab 0 · Overview: one natural scroll page (tiles + native rounded cards).
QWidget* StatsView::buildOverviewPage() {
  overviewStack_ = new QStackedWidget(pages_);

  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  auto* scroll = makeScrollPage(overviewStack_, &content, &lay);

  auto* tileRow = new QHBoxLayout();
  tileRow->setSpacing(8);
  for (int i = 0; i < 5; ++i) {
    auto* tile = new MetricTile(QString(), content);
    tileRow->addWidget(tile, 1);
    overviewTiles_.push_back(tile);
  }
  lay->addLayout(tileRow);

  auto onLink = [this](const QString& link) { handleOverviewLink(link); };

  QVBoxLayout* cl = nullptr;
  progressCard_ = makeCard(content, &cl);
  progressTitle_ = makeCardTitle(progressCard_);
  progressBody_ = makeRichLabel(progressCard_);
  progressNote_ = new QLabel(progressCard_);
  progressNote_->setProperty("role", QStringLiteral("muted"));
  progressNote_->setWordWrap(true);
  repolishWidget(progressNote_);
  cl->addWidget(progressTitle_);
  cl->addWidget(progressBody_);
  cl->addWidget(progressNote_);
  lay->addWidget(progressCard_);

  auto* focusCard = makeCard(content, &cl);
  focusTitle_ = makeCardTitle(focusCard);
  cl->addWidget(focusTitle_);
  auto* focusRow = new QHBoxLayout();
  focusRow->setSpacing(20);
  focusLetterBody_ = makeRichLabel(focusCard);
  focusBigramBody_ = makeRichLabel(focusCard);
  focusRow->addWidget(focusLetterBody_, 1);
  focusRow->addWidget(focusBigramBody_, 1);
  cl->addLayout(focusRow);
  lay->addWidget(focusCard);

  auto* bnRow = new QHBoxLayout();
  bnRow->setSpacing(12);
  auto makeBnCard = [&](QLabel** title, QLabel** bodyLabel, QLabel** link) {
    QVBoxLayout* bl = nullptr;
    auto* card = makeCard(content, &bl);
    *title = makeCardTitle(card);
    *bodyLabel = makeRichLabel(card);
    *link = makeRichLabel(card);
    bl->addWidget(*title);
    bl->addWidget(*bodyLabel);
    bl->addStretch(1);
    bl->addWidget(*link);
    bnRow->addWidget(card, 1);
  };
  makeBnCard(&bnLetterTitle_, &bnLetterBody_, &bnLetterLink_);
  makeBnCard(&bnBigramTitle_, &bnBigramBody_, &bnBigramLink_);
  makeBnCard(&errMixTitle_, &errMixBody_, &errMixLink_);
  lay->addLayout(bnRow);
  lay->addStretch(1);

  for (QLabel* l : {progressBody_, focusLetterBody_, focusBigramBody_, bnLetterBody_, bnLetterLink_, bnBigramBody_,
                    bnBigramLink_, errMixBody_, errMixLink_}) {
    connect(l, &QLabel::linkActivated, this, onLink);
  }
  overviewStack_->addWidget(scroll);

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
  return overviewStack_;
}

// Tab 1 · Trend: fills the whole viewport (no outer scroll) so wheel zoom / swipe / pan / pin
// never fight a scroll area.
QWidget* StatsView::buildTrendPage() {
  auto* trendTab = new QWidget(pages_);
  auto* trLayout = new QVBoxLayout(trendTab);
  trLayout->setContentsMargins(0, 0, 0, 0);
  trLayout->setSpacing(8);

  auto* trTop = new QHBoxLayout();
  trTop->setSpacing(8);
  trendMetricCombo_ = new QComboBox(trendTab);
  trendMetricCombo_->addItem(QString(), static_cast<int>(TrendChartWidget::Metric::Wpm));
  trendMetricCombo_->addItem(QString(), static_cast<int>(TrendChartWidget::Metric::Accuracy));
  trendMetricCombo_->addItem(QString(), static_cast<int>(TrendChartWidget::Metric::RhythmIqr));
  trendMetricCombo_->addItem(QString(), static_cast<int>(TrendChartWidget::Metric::WordInitial));
  trTop->addWidget(trendMetricCombo_);
  trendHelpIcon_ = new QLabel(QStringLiteral("?"), trendTab);
  trendHelpIcon_->setObjectName(QStringLiteral("trendHelpIcon"));
  trendHelpIcon_->setAlignment(Qt::AlignCenter);
  trendHelpIcon_->setFixedSize(18, 18);
  trendHelpIcon_->setCursor(Qt::WhatsThisCursor);
  trTop->addWidget(trendHelpIcon_);
  trendBasisCombo_ = new QComboBox(trendTab);
  trendBasisCombo_->addItem(QString(), QStringLiteral("all"));
  trendBasisCombo_->addItem(QString(), QStringLiteral("probe"));
  trTop->addWidget(trendBasisCombo_);
  trTop->addSpacing(4);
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
  trendResetZoomBtn_ = new QPushButton(trendTab);
  trendResetZoomBtn_->setProperty("variant", QStringLiteral("ghost"));
  trendResetZoomBtn_->setCursor(Qt::PointingHandCursor);
  trendResetZoomBtn_->setMaximumHeight(kFilterBarH);
  trendResetZoomBtn_->setVisible(false);
  trendResetZoomBtn_->setEnabled(false);
  repolishWidget(trendResetZoomBtn_);
  trTop->addWidget(trendResetZoomBtn_);
  trLayout->addLayout(trTop);

  trendChart_ = new TrendChartWidget(trendTab);
  trendChart_->setMinimumHeight(260);
  trLayout->addWidget(trendChart_, 1);
  return trendTab;
}

// Tab 2 · Letters: scatter card (comfortable height) + fully expanded 26-letter table card.
QWidget* StatsView::buildLettersPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  lettersScroll_ = makeScrollPage(pages_, &content, &lay);
  lettersScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;
  auto* mapCard = makeCard(content, &cl);
  auto* head = new QHBoxLayout();
  head->setSpacing(8);
  letterMapTitle_ = makeCardTitle(mapCard);
  head->addWidget(letterMapTitle_, 1);
  letterChips_ = new QWidget(mapCard);
  auto* chipLay = new QHBoxLayout(letterChips_);
  chipLay->setContentsMargins(0, 0, 0, 0);
  chipLay->setSpacing(6);
  letterChips_->hide();
  head->addWidget(letterChips_);
  cl->addLayout(head);
  letterScatter_ = new ScatterPlotWidget(mapCard);
  letterScatter_->setFixedHeight(360);
  cl->addWidget(letterScatter_);
  lay->addWidget(mapCard);

  auto* tableCard = makeCard(content, &cl);
  letterTableTitle_ = makeCardTitle(tableCard);
  cl->addWidget(letterTableTitle_);
  letterTable_ = new QTableWidget(tableCard);
  configureDataTable(letterTable_);
  configureExpandedTable(letterTable_);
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
  forwardWheelToOuterScroll(letterTable_, lettersScroll_);
  cl->addWidget(letterTable_);
  lay->addWidget(tableCard);
  lay->addStretch(1);
  return lettersScroll_;
}

// Tab 3 · Bigrams: "Samples ≥ N" lives in the scatter card header (no extra row); the table is
// sorted on the full data but shows the first 60 rows until "Show all".
QWidget* StatsView::buildBigramsPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  bigramsScroll_ = makeScrollPage(pages_, &content, &lay);
  bigramsScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;
  auto* mapCard = makeCard(content, &cl);
  auto* head = new QHBoxLayout();
  head->setSpacing(8);
  bigramMapTitle_ = makeCardTitle(mapCard);
  head->addWidget(bigramMapTitle_, 1);
  minBigramLabel_ = new QLabel(mapCard);
  minBigramLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(minBigramLabel_);
  head->addWidget(minBigramLabel_);
  minBigramNSpin_ = new QSpinBox(mapCard);
  minBigramNSpin_->setRange(1, 200);
  minBigramNSpin_->setValue(10);
  head->addWidget(minBigramNSpin_);
  bigramChips_ = new QWidget(mapCard);
  auto* chipLay = new QHBoxLayout(bigramChips_);
  chipLay->setContentsMargins(6, 0, 0, 0);
  chipLay->setSpacing(6);
  bigramChips_->hide();
  head->addWidget(bigramChips_);
  cl->addLayout(head);
  bigramScatter_ = new ScatterPlotWidget(mapCard);
  bigramScatter_->setFixedHeight(360);
  cl->addWidget(bigramScatter_);
  lay->addWidget(mapCard);

  auto* tableCard = makeCard(content, &cl);
  bigramTableTitle_ = makeCardTitle(tableCard);
  cl->addWidget(bigramTableTitle_);
  bigramTable_ = new QTableWidget(tableCard);
  configureDataTable(bigramTable_);
  configureExpandedTable(bigramTable_);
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
  // Header sorting reorders the full row set; re-apply the 60-row window afterwards.
  connect(bigramTable_->model(), &QAbstractItemModel::layoutChanged, this, [this]() { applyBigramRowLimit(); });
  forwardWheelToOuterScroll(bigramTable_, bigramsScroll_);
  cl->addWidget(bigramTable_);
  bigramShowAllBtn_ = new QPushButton(tableCard);
  bigramShowAllBtn_->setProperty("variant", QStringLiteral("ghost"));
  bigramShowAllBtn_->setCursor(Qt::PointingHandCursor);
  bigramShowAllBtn_->hide();
  repolishWidget(bigramShowAllBtn_);
  cl->addWidget(bigramShowAllBtn_, 0, Qt::AlignHCenter);
  lay->addWidget(tableCard);
  lay->addStretch(1);
  return bigramsScroll_;
}

// Tab 4 · Errors: compact type-distribution bars, then matrix + common pairs side by side on
// wide windows (6:4) and stacked on narrow ones — no splitters.
QWidget* StatsView::buildErrorsPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  errorsScroll_ = makeScrollPage(pages_, &content, &lay);
  errorsScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;
  auto* kindsCard = makeCard(content, &cl);
  auto* head = new QHBoxLayout();
  head->setSpacing(10);
  errorKindsTitle_ = makeCardTitle(kindsCard);
  errorKindsTitle_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  head->addWidget(errorKindsTitle_);
  errorKindsNote_ = new ElidedLabel(kindsCard);
  errorKindsNote_->setProperty("role", QStringLiteral("muted"));
  errorKindsNote_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  repolishWidget(errorKindsNote_);
  head->addWidget(errorKindsNote_, 1);
  cl->addLayout(head);
  auto* kindsHost = new QWidget(kindsCard);
  errorKindsGrid_ = new QGridLayout(kindsHost);
  errorKindsGrid_->setContentsMargins(0, 0, 0, 0);
  errorKindsGrid_->setHorizontalSpacing(12);
  errorKindsGrid_->setVerticalSpacing(6);
  cl->addWidget(kindsHost);
  lay->addWidget(kindsCard);

  auto* pairCard = makeCard(content, &cl);
  auto* pairHost = new QWidget(pairCard);
  errorsPairLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, pairHost);
  errorsPairLayout_->setContentsMargins(0, 0, 0, 0);
  errorsPairLayout_->setSpacing(16);

  auto* mxBox = new QWidget(pairHost);
  auto* mxLayout = new QVBoxLayout(mxBox);
  mxLayout->setContentsMargins(0, 0, 0, 0);
  mxLayout->setSpacing(6);
  matrixTitle_ = makeCardTitle(mxBox);
  matrixTitle_->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px; background: transparent;"));
  mxLayout->addWidget(matrixTitle_);
  confusionMatrixTable_ = new QTableWidget(mxBox);
  configureDataTable(confusionMatrixTable_);
  configureExpandedTable(confusionMatrixTable_);
  confusionMatrixTable_->setShowGrid(true);
  confusionMatrixTable_->setItemDelegate(new MatrixCellDelegate(confusionMatrixTable_));
  confusionMatrixTable_->verticalHeader()->setMinimumWidth(48);
  confusionMatrixTable_->horizontalHeader()->setMinimumHeight(36);
  confusionMatrixTable_->installEventFilter(this);
  matrixCornerLabel_ = new QLabel(confusionMatrixTable_);
  matrixCornerLabel_->setAlignment(Qt::AlignCenter);
  matrixCornerLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
  forwardWheelToOuterScroll(confusionMatrixTable_, errorsScroll_);
  mxLayout->addWidget(confusionMatrixTable_);
  mxLayout->addStretch(1);

  auto* pairBox = new QWidget(pairHost);
  auto* pairLayout = new QVBoxLayout(pairBox);
  pairLayout->setContentsMargins(0, 0, 0, 0);
  pairLayout->setSpacing(6);
  pairsTitle_ = makeCardTitle(pairBox);
  pairsTitle_->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px; background: transparent;"));
  pairLayout->addWidget(pairsTitle_);
  confusionPairsTable_ = new QTableWidget(pairBox);
  configureDataTable(confusionPairsTable_);
  configureExpandedTable(confusionPairsTable_);
  confusionPairsTable_->installEventFilter(this);
  forwardWheelToOuterScroll(confusionPairsTable_, errorsScroll_);
  pairLayout->addWidget(confusionPairsTable_);
  pairLayout->addStretch(1);

  errorsPairLayout_->addWidget(mxBox, 6);
  errorsPairLayout_->addWidget(pairBox, 4);
  cl->addWidget(pairHost);
  lay->addWidget(pairCard);
  lay->addStretch(1);
  return errorsScroll_;
}

// Tab 5 · Records: full-height table (no outer scroll) + one compact action / pager row.
QWidget* StatsView::buildRecordsPage() {
  auto* recordsTab = new QWidget(pages_);
  auto* recLayout = new QVBoxLayout(recordsTab);
  recLayout->setContentsMargins(0, 0, 0, 0);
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
  recordReplayBtn_ = new QPushButton(recordsTab);
  recordDrillBtn_ = new QPushButton(recordsTab);
  recordDeleteBtn_ = new QPushButton(recordsTab);
  for (QPushButton* b : {recordReplayBtn_, recordDrillBtn_, recordDeleteBtn_}) {
    b->setProperty("variant", QStringLiteral("ghost"));
    b->setCursor(Qt::PointingHandCursor);
    b->setEnabled(false);
    repolishWidget(b);
    pagerRow->addWidget(b);
  }
  recordsHint_ = new QLabel(recordsTab);
  recordsHint_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(recordsHint_);
  pagerRow->addSpacing(6);
  pagerRow->addWidget(recordsHint_);
  pagerRow->addStretch(1);
  recordsPrevBtn_ = new QPushButton(recordsTab);
  recordsPageLabel_ = new QLabel(recordsTab);
  recordsNextBtn_ = new QPushButton(recordsTab);
  pagerRow->addWidget(recordsPrevBtn_);
  pagerRow->addWidget(recordsPageLabel_);
  pagerRow->addWidget(recordsNextBtn_);
  recLayout->addLayout(pagerRow);
  return recordsTab;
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
    const int rIdx = rangeCombo_->findData(static_cast<int>(settings_.statsRange));
    if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);

    const QSignalBlocker b2(modeCombo_);
    const int mIdx = modeCombo_->findData(QString::fromStdString(settings_.statsMode));
    if (mIdx >= 0) modeCombo_->setCurrentIndex(mIdx);

    const QSignalBlocker b3(minBigramNSpin_);
    minBigramNSpin_->setValue(std::clamp(settings_.minBigramN, 1, 200));

    selectTab(tabNameToIndex(settings_.statsTab), /*silent=*/true);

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
  selectTab(5, /*silent=*/false);
  populateRecordsTab(filtered);
  tabDirty_[5] = false;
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
  const auto lastN = [&modeMatched](std::size_t n) -> std::vector<core::SessionRecord> {
    if (modeMatched.size() <= n) return modeMatched;
    return {modeMatched.end() - static_cast<std::ptrdiff_t>(n), modeMatched.end()};
  };
  const auto since = [&modeMatched](int64_t cutoff) {
    std::vector<core::SessionRecord> out;
    for (const auto& s : modeMatched) {
      if (s.startedAtMs >= cutoff) out.push_back(s);
    }
    return out;
  };
  const QDateTime now = QDateTime::currentDateTime();
  switch (settings_.statsRange) {
    case core::StatsRange::All: return modeMatched;
    case core::StatsRange::Today: return since(QDateTime(now.date(), QTime(0, 0)).toMSecsSinceEpoch());
    case core::StatsRange::Last7Days: return since(now.toMSecsSinceEpoch() - 7LL * 86400000LL);
    case core::StatsRange::Last30Days: return since(now.toMSecsSinceEpoch() - 30LL * 86400000LL);
    case core::StatsRange::Last10Sessions: return lastN(10);
    case core::StatsRange::Last30Sessions: return lastN(30);
  }
  return modeMatched;
}

void StatsView::rebuildFilteredViews() {
  const auto filtered = filterSessions();
  const bool isUnfiltered = (filtered.size() == allSessions_.size());
  cachedAgg_ = isUnfiltered ? globalAgg_ : core::MetricsEngine::aggregate(filtered);
  cachedImp_ = isUnfiltered ? globalImpact_ : core::MetricsEngine::computeImpact(filtered);
  cachedFiltered_ = filtered;
  bigramShowAll_ = false;
  repopulateViews();
}

void StatsView::repopulateViews() {
  // No history at all: one unified first-run page instead of six empty tabs.
  if (allSessions_.empty()) {
    rootStack_->setCurrentIndex(1);
    const auto& pal = ThemeManager::instance().palette();
    firstRunTitle_->setText(L("Your stats will appear here", "这里会显示你的统计"));
    QString dots;
    for (int i = 0; i < core::kColdSessions; ++i) dots += QStringLiteral("○");
    firstRunProgress_->setText(QStringLiteral("<span style='color:%1;font-size:18px;letter-spacing:4px;'>%2</span>"
                                              "<br><span style='color:%3;font-size:12px;'>%4</span>")
                                   .arg(pal.accent.name(), dots, pal.textMuted.name(),
                                        L("0 of %1 calibration rounds", "已完成 0 / %1 组校准").arg(core::kColdSessions)));
    firstRunBody_->setText(L("Type three short calibration rounds and WeakKey will reveal the letters, bigrams and "
                             "error types that cost you the most time.",
                             "先完成 3 组简短的校准练习，WeakKey 就会揭示最耗时间的字母、组合和错误类型。"));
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
    filterCountLabel_->setText(sessionsText(static_cast<long long>(cachedFiltered_.size())));
  }
  if (resetFilterBtn_) {
    resetFilterBtn_->setVisible(settings_.statsRange != core::StatsRange::All || settings_.statsMode != "all");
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
    case 2: populateLettersTab(cachedAgg_, cachedImp_); break;
    case 3: populateBigramsTab(cachedAgg_, cachedImp_); break;
    case 4: populateErrorsTab(cachedAgg_); break;
    case 5: populateRecordsTab(cachedFiltered_); break;
    default: break;
  }
}

void StatsView::restyleForTheme() {
  const auto& pal = ThemeManager::instance().palette();
  if (trendHelpIcon_) {
    trendHelpIcon_->setStyleSheet(QStringLiteral("QLabel#trendHelpIcon { border: 1px solid %1; border-radius: 9px; color: %2;"
                                                 " font-size: 11px; font-weight: 700; background: transparent; }")
                                      .arg(pal.borderStrong.name(), pal.textMuted.name()));
  }
  if (statsNav_) {
    statsNav_->setStyleSheet(
        QStringLiteral("QListWidget#statsNav { background: transparent; border: none; padding: 0px; }"
                       "QListWidget#statsNav::item { height: %1px; padding: 0px 12px; margin: 0px 0px 2px 0px;"
                       "  border: none; border-radius: 8px; color: %2; background: transparent; }"
                       "QListWidget#statsNav::item:hover { background: %3; color: %4; }"
                       "QListWidget#statsNav::item:selected { background: %5; color: %4; }")
            .arg(kNavItemH)
            .arg(pal.textMuted.name(), pal.surfaceAlt.name(), pal.text.name(), pillColor(pal).name()));
  }
  refitFilterControls();
  if (allSessions_.empty()) {
    repopulateViews();
    return;
  }
  // Only views that bake palette colours into rich text / item brushes need a re-render; they are
  // rebuilt from the cached filtered snapshot (no aggregation or impact recomputation), the
  // visible one now and the others on first show.
  for (int idx : {0, 2, 3, 4, 5}) tabDirty_[static_cast<size_t>(idx)] = true;
  refreshTabIfDirty(currentTab());
  positionMatrixCorner();
}

void StatsView::updateTrendHint() {
  if (trendHintLabel_) {
    const QString fullHint = TrendChartWidget::interactionHint();
    const QString shortHint = L("Scroll to zoom · Drag to pan · Click to pin", "滚轮缩放 · 拖拽平移 · 点击固定");
    trendHintLabel_->setText(shortHint);
    trendHintLabel_->setToolTip(fullHint);
  }
}

void StatsView::positionMatrixCorner() {
  if (!confusionMatrixTable_ || !matrixCornerLabel_) {
    return;
  }
  const int fw = confusionMatrixTable_->frameWidth();
  // The corner caption sets the row-header width so "typed → / expected ↓" never clips.
  {
    QFont cf = matrixCornerLabel_->font();
    cf.setPixelSize(10);
    const QFontMetrics fm(cf);
    int textW = 0;
    for (const auto& line : matrixCornerLabel_->text().split(QLatin1Char('\n'))) textW = std::max(textW, fm.horizontalAdvance(line));
    confusionMatrixTable_->verticalHeader()->setMinimumWidth(std::max(48, textW + 14));
    confusionMatrixTable_->horizontalHeader()->setMinimumHeight(std::max(36, 2 * fm.height() + 8));
  }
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
  // Expanded tables inside a scroll page: vertical wheel scrolls the page, not the table.
  if (event->type() == QEvent::Wheel) {
    if (QVariant target = watched->property(kWheelTargetProp); target.isValid()) {
      auto* we = static_cast<QWheelEvent*>(event);
      const QPoint d = we->angleDelta();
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
        (bigramsScroll_ && watched == bigramsScroll_->viewport())) {
      updateScatterHeights();
    } else if (errorsScroll_ && watched == errorsScroll_->viewport()) {
      updateErrorsLayoutDirection();
    } else if (auto* tbl = qobject_cast<QTableWidget*>(watched); tbl && tbl->property("wkExpanded").toBool()) {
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
    QAction* drillAct = menu.addAction(L("Drill misses", "错词短训"));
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
  recordDrillBtn_->setToolTip(!id.isEmpty() && !hasDrill ? L("No clear missed or slow words in this round", "本组无明显错慢词")
                                                         : QString());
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
  box.setWindowTitle(L("Delete round", "删除练习记录"));
  box.setText(L("Delete this practice round?", "确定删除这组练习记录吗？"));
  box.setInformativeText(
      L("%1 · %2 · %3 WPM · accuracy %4\nThis can't be undone.", "%1 · %2 · %3 WPM · 准确率 %4\n删除后无法恢复。")
          .arg(QDateTime::fromMSecsSinceEpoch(rec->startedAtMs).toString(QStringLiteral("yyyy-MM-dd HH:mm")),
               fmt::mode(rec->mode), QString::number(m.wpm, 'f', 1), fmtPct(m.acc)));
  QPushButton* cancelBtn = box.addButton(L("Cancel", "取消"), QMessageBox::RejectRole);
  QPushButton* confirmBtn = box.addButton(L("Delete", "确认删除"), QMessageBox::DestructiveRole);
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
  overviewTiles_[0]->setTitle(L("Avg WPM", "平均 WPM"));
  overviewTiles_[1]->setTitle(L("Accuracy", "平均准确率"));
  overviewTiles_[2]->setTitle(L("Rounds", "练习组数"));
  overviewTiles_[3]->setTitle(T("metric.rhythm_iqr"), L("Spread of keystroke intervals (IQR) — lower is steadier",
                                                        "击键间隔的稳健波动（IQR），越低越稳"));
  overviewTiles_[4]->setTitle(L("In-word time", "词内均值"), L("Average time per letter inside words, and the extra pause at word starts",
                                                             "词内字母的平均耗时，以及词首额外停顿"));
  if (filtered.empty()) {
    emptyTitle_->setText(L("No rounds in this range", "这个范围内没有记录"));
    emptyBody_->setText(L("Nothing matches the current range and mode — widen the filters to see more.",
                          "当前的时间范围和模式筛选下没有练习记录，可以放宽筛选再看。"));
    emptyActionBtn_->setText(L("Reset filters", "重置筛选"));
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
  std::vector<const core::SessionSummary*> probes;  // chronological probe rounds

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
    if (core::trainingPolicy(s).contributesProbe && m.probeWpm && m.probeAcc && m.probeChars >= 20) probes.push_back(&m);
  }

  const double avgWpm = count > 0 ? sumWpm / count : 0.0;
  const double avgAcc = totalKeys > 0 ? static_cast<double>(totalOk) / totalKeys : 0.0;
  const double avgRhy = count > 0 ? sumRhy / count : 0.0;
  const double avgHes = count > 0 ? sumHes / count : 0.0;
  const QString startGapStr = (agg.startLat > 0.0 && agg.meanLat > 0.0)
                                  ? QStringLiteral("+%1 ms").arg(std::round(agg.startLat - agg.meanLat), 0, 'f', 0)
                                  : QStringLiteral("—");

  // Focus status across all history
  const auto fsl = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, allSessions_, globalImpact_, historyCache_);
  const auto fsb = core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, allSessions_, globalImpact_, historyCache_);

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
                                  ? QStringLiteral("%1→%2&nbsp;ms")
                                        .arg(std::round(*info.startExcess), 0, 'f', 0)
                                        .arg(std::round(info.excess), 0, 'f', 0)
                                  : QStringLiteral("%1&nbsp;ms").arg(std::round(info.excess), 0, 'f', 0);
        chips.push_back(
            QStringLiteral("<span style='white-space:nowrap;'><a href='detail:%1:%2' style='text-decoration:none;color:%3;'>"
                           "<span style=\"font-family:%7;font-weight:700;background:%4;padding:1px 6px;border-radius:6px;\">%2</span>"
                           "&nbsp;<span style='font-size:11px;color:%5;'>%6</span></a></span>")
                .arg(typeStr, htmlEsc(kq), pal.text.name(), pal.surfaceAlt.name(), pal.textMuted.name(), exTxt,
                     ThemeManager::monoCss()));
      }
      if (!chips.isEmpty()) {
        rows.push_back(QStringLiteral("<tr><td width='86' valign='top'>%1</td><td>%2</td></tr>")
                           .arg(focusStatePillHtml(st, pal), chips.join(QStringLiteral(" &nbsp;"))));
      }
    }
    if (rows.isEmpty()) {
      return QStringLiteral("<div><b>%1</b><div class='muted'>%2</div></div>")
          .arg(label, L("No focus practiced in this mode yet", "还没有练过这个模式的重点"));
    }
    return QStringLiteral("<div><b>%1</b><table class='mini'>%2</table></div>").arg(label, rows.join(QString()));
  };

  // Top bottlenecks
  const auto topLetters = core::AdaptiveEngine::rankImpact(core::Mode::Letter, imp);
  const auto topBigrams = core::AdaptiveEngine::rankImpact(core::Mode::Bigram, imp);

  auto renderBottlenecks = [&pal](const QString& typeStr, const std::vector<core::RankedImpact>& items,
                                  const std::map<std::string, core::FocusItemStatus>& fs) {
    if (items.empty()) {
      return QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough data yet", "数据还不够"));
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
                  "<tr><td><a href='detail:%1:%2' style=\"font-family:%6;font-weight:700;color:%3;text-decoration:none;\">%2</a>%4</td>"
                  "<td align='right'>%5</td></tr>")
                  .arg(typeStr, htmlEsc(kq), pal.accentText.name(), pill,
                       L("+%1 ms · %2", "综合多 %1 ms · %2").arg(std::round(it.excess), 0, 'f', 0)
                           .arg(fmt::secondsPerThousand(it.impact / 1000.0)),
                       ThemeManager::monoCss());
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
    errHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No misses recorded", "没有错误记录"));
  } else {
    errHtml = QStringLiteral("<table class='mini'>");
    const size_t n = std::min<size_t>(5, kinds.size());
    for (size_t i = 0; i < n; ++i) {
      errHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2 · %3%</td></tr>")
                     .arg(htmlEsc(fmt::errorKind(kinds[i].first)), timesText(kinds[i].second))
                     .arg(std::round(100.0 * kinds[i].second / totalErrs), 0, 'f', 0);
    }
    errHtml += QStringLiteral("</table>");
  }

  // Progress card: earliest vs latest probe rounds (random common words only = fair comparison).
  if (probes.size() >= 4) {
    const std::size_t k = std::min<std::size_t>(5, probes.size() / 2);
    double w0 = 0, a0 = 0, w1 = 0, a1 = 0;
    for (std::size_t i = 0; i < k; ++i) {
      w0 += *probes[i]->probeWpm;
      a0 += *probes[i]->probeAcc;
      w1 += *probes[probes.size() - 1 - i]->probeWpm;
      a1 += *probes[probes.size() - 1 - i]->probeAcc;
    }
    w0 /= static_cast<double>(k);
    w1 /= static_cast<double>(k);
    a0 /= static_cast<double>(k);
    a1 /= static_cast<double>(k);
    const auto delta = [&pal](double d, const QString& text) {
      const QColor c = d > 0.0 ? pal.ok : (d < 0.0 ? pal.err : pal.textMuted);
      return QStringLiteral("<span style='color:%1;font-weight:600;'>%2</span>").arg(c.name(), text);
    };
    const double dw = w1 - w0;
    const double da = (a1 - a0) * 100.0;
    progressBody_->setText(
        QStringLiteral("<table width='100%' cellspacing='0' cellpadding='2'><tr>"
                       "<td width='50%'><span style='font-size:20px;font-weight:700;'>%1 → %2</span> WPM &nbsp;%3</td>"
                       "<td width='50%'><span style='font-size:20px;font-weight:700;'>%4 → %5</span> &nbsp;%6</td>"
                       "</tr></table>")
            .arg(std::round(w0), 0, 'f', 0)
            .arg(std::round(w1), 0, 'f', 0)
            .arg(delta(dw, QStringLiteral("%1%2").arg(dw >= 0 ? QStringLiteral("+") : QString()).arg(dw, 0, 'f', 1)))
            .arg(fmtPct(a0), fmtPct(a1),
                 delta(da, L("%1%2 pts", "%1%2 个百分点").arg(da >= 0 ? QStringLiteral("+") : QString()).arg(da, 0, 'f', 1))));
    progressNote_->setText(L("First %1 vs latest %1 probe rounds (random common words only)",
                             "最早 %1 组 vs 最近 %1 组探针（只算随机常用词部分）").arg(k));
    progressCard_->show();
  } else {
    progressCard_->hide();
  }

  overviewTiles_[0]->setValue(QString::number(avgWpm, 'f', 1));
  overviewTiles_[0]->setSubtitle(L("best %1", "最好一组 %1").arg(std::round(bestWpm), 0, 'f', 0));
  overviewTiles_[1]->setValue(fmtPct(avgAcc),
                              core::isAccOk(avgAcc, settings_.targetAcc) ? MetricTile::Tone::Ok : MetricTile::Tone::Normal);
  overviewTiles_[1]->setSubtitle(L("target %1%", "目标 %1%").arg(settings_.targetAcc));
  overviewTiles_[2]->setValue(QString::number(filtered.size()));
  overviewTiles_[2]->setSubtitle(fmtDuration(totalDurMs));
  overviewTiles_[3]->setValue(QStringLiteral("%1%").arg(std::round(avgRhy * 100.0), 0, 'f', 0));
  overviewTiles_[3]->setSubtitle(L("%1 hesitations / round", "平均卡顿 %1 处/组").arg(avgHes, 0, 'f', 1));
  overviewTiles_[4]->setValue(agg.meanLat > 0.0 ? QStringLiteral("%1 ms").arg(std::round(agg.meanLat), 0, 'f', 0)
                                                : QStringLiteral("—"));
  overviewTiles_[4]->setSubtitle(L("word start %1", "词首多停 %1").arg(startGapStr));

  // Native rounded cards; rich text only inside them (no nested text browsers / scroll bars).
  const QString css = QStringLiteral(
                          "<style>"
                          ".muted { color:%1; font-size:12px; }"
                          "table.mini { width:100%; border-collapse:collapse; margin-top:2px; }"
                          "table.mini td { padding:4px 2px; border-top:1px solid %2; font-size:12px; }"
                          "</style>")
                          .arg(pal.textMuted.name(), pal.border.name());
  const auto linkHtml = [&pal](const QString& href, const QString& text) {
    return QStringLiteral("<a href='%1' style='color:%2;text-decoration:none;font-size:12px;'>%3</a>")
        .arg(href, pal.accentText.name(), text);
  };
  focusLetterBody_->setText(css + renderFocusGroup(fmt::mode(core::Mode::Letter), QStringLiteral("letter"), fsl));
  focusBigramBody_->setText(css + renderFocusGroup(fmt::mode(core::Mode::Bigram), QStringLiteral("bigram"), fsb));
  bnLetterBody_->setText(css + renderBottlenecks(QStringLiteral("letter"), topLetters, fsl));
  bnBigramBody_->setText(css + renderBottlenecks(QStringLiteral("bigram"), topBigrams, fsb));
  errMixBody_->setText(css + errHtml);
  bnLetterLink_->setText(linkHtml(QStringLiteral("tab:letters"), L("All letters →", "看全部字母 →")));
  bnBigramLink_->setText(linkHtml(QStringLiteral("tab:bigrams"), L("All bigrams →", "看全部组合 →")));
  errMixLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Error types →", "看错误类型 →")));
}

void StatsView::handleOverviewLink(const QString& link) {
  const QUrl url(link);
  const QString scheme = url.scheme();
  const QString path = url.path();
  if (scheme == QStringLiteral("detail")) {
    const auto parts = path.split(QLatin1Char(':'));
    if (parts.size() == 2) {
      emit openDetailRequested(parts[0] == QStringLiteral("letter"), parts[1], {});
    }
  } else if (scheme == QStringLiteral("tab")) {
    selectTab(tabNameToIndex(path.toStdString()), /*silent=*/false);
  }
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
    if (it->second.startLat && it->second.inLat && it->second.startN >= 5) {
      tp.wordInitialMs = *it->second.startLat - *it->second.inLat;
    }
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
    tp.modeLabel = fmt::mode(s.mode);
    tp.drill = s.drill;
    pts.push_back(std::move(tp));
  }

  const auto metric = static_cast<TrendChartWidget::Metric>(trendMetricCombo_->currentData().toInt());
  trendChart_->setMetric(metric);
  if (metric == TrendChartWidget::Metric::Accuracy) {
    trendChart_->setTargetLine(static_cast<double>(settings_.targetAcc),
                               L("Target %1%", "目标 %1%").arg(settings_.targetAcc));
  } else {
    trendChart_->setTargetLine(std::nullopt);
  }
  trendChart_->setPoints(pts);
}

void StatsView::populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp) {
  const auto& filtered = cachedFiltered_;
  const auto trends = computeTrendMap(filtered, true);
  // What the next Letter round will actually practise: pinned items if any, else the automatic
  // recommendation computed on the full history (exactly as the session generator does).
  const auto autoSet = nextRoundAutoFocus(core::Mode::Letter, allSessions_, globalImpact_, historyCache_);
  const std::unordered_set<std::string> manualSet(settings_.manualLetter.begin(), settings_.manualLetter.end());
  const std::unordered_set<std::string>& focusSet = manualSet.empty() ? autoSet : manualSet;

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
      sd.isAutoRecommended = autoSet.count(ks) > 0;
      sd.isManual = rd.manual;
      sd.isFocus = focusSet.count(ks) > 0;
      sd.errPenaltyMs = exErr;
      sd.categoryLabel = fmt::fingerForKey(static_cast<unsigned char>(ch), settings_.layout);
      // Samples / error rate / impact are already in the plot's own tooltip; only add the trend.
      sd.detailHint = rd.trend;
      scatterData.push_back(std::move(sd));
    }
  }
  markTopImpact(scatterData, 3);

  letterScatter_->setData(scatterData, L("Time vs. similar keys × error rate", "相对同类耗时 × 出错率"));
  rebuildFocusChips(true);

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
        {L("Letter", "字母"), L("Count", "次数"), L("In-word", "词内耗时"), L("vs similar", "比同类耗时"),
         L("Errors", "出错率"), T("metric.word_initial"), T("metric.saved_per_1k"), L("Trend", "趋势"),
         L("Status", "状态")});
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
      letterTable_->setItem(r, 8, NumericTableItem::makeText(rd.manual ? T("focus.manual") : QString()));
    }

    letterTable_->setSortingEnabled(true);
    letterTable_->sortByColumn(sortCol, sortOrd);
  }
  letterTable_->resizeColumnsToContents();
  fitTableHeight(letterTable_);
  updateScatterHeights();
}

void StatsView::populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp) {
  const int minN = minBigramNSpin_->value();
  const auto& filtered = cachedFiltered_;
  const auto trends = computeTrendMap(filtered, false);
  const auto autoSet = nextRoundAutoFocus(core::Mode::Bigram, allSessions_, globalImpact_, historyCache_);
  const std::unordered_set<std::string> manualSet(settings_.manualBigram.begin(), settings_.manualBigram.end());
  const std::unordered_set<std::string>& focusSet = manualSet.empty() ? autoSet : manualSet;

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
    rd.cat = core::KeyboardLayout::bigramCategory(bk[0], bk[1], settings_.layout);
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
      if (!it->second.categoryWeights.empty()) rd.cat = it->second.cat;  // dominant category across layouts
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
    sd.isAutoRecommended = autoSet.count(rd.key) > 0;
    sd.isManual = rd.manual;
    sd.isFocus = focusSet.count(rd.key) > 0;
    sd.errPenaltyMs = rd.exErr;
    sd.categoryLabel = fmt::category(rd.cat);
    sd.detailHint = rd.trend;
    scatterData.push_back(std::move(sd));
  }
  markTopImpact(scatterData, 4);

  bigramScatter_->setData(scatterData, L("Time vs. similar keys × error rate", "相对同类耗时 × 出错率"));
  rebuildFocusChips(false);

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
        {L("Bigram", "组合"), L("Type", "类型"), L("Count", "次数"), L("Time", "耗时"), L("vs similar", "比同类耗时"),
         L("Errors", "出错率"), T("metric.saved_per_1k"), L("Trend", "趋势"), L("Status", "状态")});
    bigramTable_->setRowCount(static_cast<int>(rows.size()));

    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
      const auto& rd = rows[static_cast<size_t>(r)];
      const QString kq = QString::fromStdString(rd.key);
      auto* kItem = NumericTableItem::makeText(kq, kq);
      kItem->setData(kKeyIdRole, kq);
      kItem->setFont(ThemeManager::monoFont(13, QFont::Bold));

      bigramTable_->setItem(r, 0, kItem);
      bigramTable_->setItem(r, 1, NumericTableItem::makeText(fmt::category(rd.cat)));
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
      bigramTable_->setItem(r, 8, NumericTableItem::makeText(rd.manual ? T("focus.manual") : QString()));
    }

    bigramTable_->setSortingEnabled(true);
    bigramTable_->sortByColumn(sortCol, sortOrd);
  }
  bigramTable_->resizeColumnsToContents();
  applyBigramRowLimit();
  updateScatterHeights();
}

void StatsView::populateErrorsTab(const core::AggregateStats& agg) {
  const auto& pal = ThemeManager::instance().palette();
  const auto layoutId = settings_.layout;

  // 1. Error kinds summary
  std::vector<std::pair<core::ErrorKind, int>> kinds(agg.errorKinds.begin(), agg.errorKinds.end());
  std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  int totalErr = 0;
  for (const auto& [k, c] : kinds) totalErr += c;

  // Compact distribution: one row per kind = name · share bar · count · tip (full tip + examples
  // in the tooltip).
  errorKindsNote_->setText(L("%1 first-try misses, classified by how the wrong key relates to its neighbours",
                             "共 %1 次首次出错，按打错键与前后字母关系自动分类").arg(totalErr));
  errorKindsNote_->setToolTip(errorKindsNote_->text());
  while (QLayoutItem* item = errorKindsGrid_->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }
  QWidget* gridHost = errorKindsGrid_->parentWidget();
  if (kinds.empty() || totalErr == 0) {
    auto* none = new QLabel(L("No misses in the current range.", "当前筛选范围内没有错误记录。"), gridHost);
    none->setProperty("role", QStringLiteral("muted"));
    repolishWidget(none);
    errorKindsGrid_->addWidget(none, 0, 0, 1, 4);
  } else {
    const int maxCnt = kinds.front().second;
    int row = 0;
    for (const auto& [kind, cnt] : kinds) {
      QStringList exList;
      if (auto it = agg.errorExamples.find(kind); it != agg.errorExamples.end()) {
        for (const auto& ex : it->second) exList.push_back(fmt::errorExample(ex));
      }
      const QString tip = fmt::errorKindTip(kind);
      const QString fullTip = exList.isEmpty() ? tip
                                               : QStringLiteral("%1\n%2 %3").arg(tip, L("e.g.", "例："), exList.join(L(", ", "，")));
      auto* name = new QLabel(fmt::errorKind(kind), gridHost);
      name->setStyleSheet(QStringLiteral("font-weight: 600; background: transparent;"));
      name->setToolTip(fullTip);
      auto* bar = new KindBar(maxCnt > 0 ? static_cast<double>(cnt) / maxCnt : 0.0, gridHost);
      bar->setFixedWidth(160);
      bar->setToolTip(fullTip);
      auto* count = new QLabel(QStringLiteral("%1 · %2%").arg(timesText(cnt)).arg(std::round(100.0 * cnt / totalErr), 0, 'f', 0),
                               gridHost);
      count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      enableTabularDigits(count);
      auto* note = new ElidedLabel(tip, gridHost);
      note->setProperty("role", QStringLiteral("muted"));
      note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      note->setToolTip(fullTip);
      repolishWidget(note);
      errorKindsGrid_->addWidget(name, row, 0);
      errorKindsGrid_->addWidget(bar, row, 1, Qt::AlignVCenter);
      errorKindsGrid_->addWidget(count, row, 2);
      errorKindsGrid_->addWidget(note, row, 3);
      ++row;
    }
    errorKindsGrid_->setColumnStretch(3, 1);
  }

  // 2. Confusion matrix (Top 12 targets x Top 10 typed + "other")
  struct ConfEntry {
    char target;
    char32_t typed;
    int count;
    std::optional<core::ConfusionMeta> meta;
  };
  std::vector<ConfEntry> confList;
  std::map<char, int> byTarget;
  int maxCell = 1;

  for (const auto& [k, cnt] : agg.confusions) {
    ConfEntry ce{k.target, k.typed, cnt, std::nullopt};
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

  std::map<char32_t, int> byTyped;
  for (const auto& ce : confList) {
    if (topTargetSet.count(ce.target)) {
      byTyped[ce.typed] += ce.count;
    }
  }
  std::vector<std::pair<char32_t, int>> typedVec(byTyped.begin(), byTyped.end());
  std::sort(typedVec.begin(), typedVec.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

  std::vector<char32_t> topCols;
  std::set<char32_t> extraCols;
  for (size_t i = 0; i < typedVec.size(); ++i) {
    if (i < 10) {
      topCols.push_back(typedVec[i].first);
    } else {
      extraCols.insert(typedVec[i].first);
    }
  }
  std::sort(topCols.begin(), topCols.end());
  const bool hasOther = !extraCols.empty();
  const auto glyph = [](char32_t c) { return c == U' ' ? QStringLiteral("␣") : fmt::visibleChar(c); };

  confusionMatrixTable_->clear();
  confusionMatrixTable_->setRowCount(static_cast<int>(targetVec.size()));
  confusionMatrixTable_->setColumnCount(static_cast<int>(topCols.size()) + (hasOther ? 1 : 0));

  QStringList rowHeaders;
  for (const auto& [ch, _] : targetVec) rowHeaders.push_back(glyph(static_cast<unsigned char>(ch)));
  QStringList colHeaders;
  for (char32_t ch : topCols) colHeaders.push_back(glyph(ch));
  if (hasOther) colHeaders.push_back(L("Other", "其他"));

  confusionMatrixTable_->verticalHeader()->setVisible(true);
  confusionMatrixTable_->setVerticalHeaderLabels(rowHeaders);
  confusionMatrixTable_->setHorizontalHeaderLabels(colHeaders);

  for (int r = 0; r < static_cast<int>(targetVec.size()); ++r) {
    const char targetCh = targetVec[static_cast<size_t>(r)].first;
    const char32_t target32 = static_cast<unsigned char>(targetCh);
    for (int c = 0; c < static_cast<int>(topCols.size()); ++c) {
      const char32_t typedCh = topCols[static_cast<size_t>(c)];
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
        const QString rel = fmt::relationForPair(target32, typedCh, layoutId, it->meta);
        item->setToolTip(L("Expected %1 → typed %2: %3%4", "应打 %1 → 实打 %2：%3%4")
                             .arg(fmt::visibleChar(target32), fmt::visibleChar(typedCh), timesText(it->count),
                                  rel.isEmpty() ? QString() : L(" (%1)", "（%1）").arg(rel)));
      }
      confusionMatrixTable_->setItem(r, c, item);
    }

    if (hasOther) {
      int otherSum = 0;
      QStringList details;
      for (const auto& ce : confList) {
        if (ce.target == targetCh && extraCols.count(ce.typed)) {
          otherSum += ce.count;
          details.push_back(QStringLiteral("%1(%2)").arg(fmt::visibleChar(ce.typed)).arg(ce.count));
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
        item->setToolTip(L("Other keys, %1 in total: %2", "其他误按共 %1 次：%2").arg(otherSum).arg(details.join(L(", ", "、"))));
      }
      confusionMatrixTable_->setItem(r, static_cast<int>(topCols.size()), item);
    }
  }
  confusionMatrixTable_->resizeColumnsToContents();
  fitTableHeight(confusionMatrixTable_);
  positionMatrixCorner();

  // 3. Top confusion pairs table
  std::sort(confList.begin(), confList.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
  const int pairCount = std::min<int>(12, static_cast<int>(confList.size()));

  confusionPairsTable_->clear();
  confusionPairsTable_->setColumnCount(3);
  confusionPairsTable_->setHorizontalHeaderLabels(
      {L("Expected → typed", "应打 → 实际"), L("Count", "次数"), L("Relation", "关系")});
  confusionPairsTable_->setRowCount(pairCount);

  for (int i = 0; i < pairCount; ++i) {
    const auto& ce = confList[static_cast<size_t>(i)];
    const char32_t target32 = static_cast<unsigned char>(ce.target);
    const QString pairTxt = QStringLiteral("%1 → %2").arg(fmt::visibleChar(target32), fmt::visibleChar(ce.typed));
    confusionPairsTable_->setItem(i, 0, new QTableWidgetItem(pairTxt));
    confusionPairsTable_->setItem(i, 1, new QTableWidgetItem(QString::number(ce.count)));
    confusionPairsTable_->setItem(i, 2, new QTableWidgetItem(fmt::relationForPair(target32, ce.typed, layoutId, ce.meta)));
  }
  confusionPairsTable_->resizeColumnsToContents();
  fitTableHeight(confusionPairsTable_);
  updateErrorsLayoutDirection();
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
      {L("Mode", "模式"), L("Time", "时间"), L("Focus", "重点"), QStringLiteral("WPM"), L("Accuracy", "准确率"),
       L("Rhythm / hesitations", "节奏波动 / 卡顿"), L("Tag", "标签")});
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
    if (rec.drill) tag = L("Drill", "错词短训");
    else if (rec.cold) tag = L("Calibration", "校准");
    else if (rec.manual) tag = T("focus.manual");
    else if (rec.mode == core::Mode::Custom) tag = L("Not in model", "不计入模型");

    auto* modeItem = new QTableWidgetItem(fmt::mode(rec.mode));
    modeItem->setData(kRecordIdRole, recId);
    modeItem->setData(kRecordHasDrillRole,
                      rec.mode != core::Mode::Custom && !core::MetricsEngine::extractDrillWords(rec, m).empty());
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
        new QTableWidgetItem(L("%1% · %2", "%1% · %2 处")
                                 .arg(std::round(m.rhythmIqr * 100.0), 0, 'f', 0)
                                 .arg(m.hesitations)));
    recordsTable_->setItem(r, 6, new QTableWidgetItem(tag));
    for (int c = 0; c < 7; ++c) {
      if (auto* item = recordsTable_->item(r, c)) {
        item->setToolTip(L("Double-click to replay · right-click: replay / drill / delete", "双击回放 · 右键：回放 / 错词短训 / 删除"));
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

  recordsPageLabel_->setText(L("Page %1 of %2 (%3)", "第 %1 / %2 页（共 %3）")
                                 .arg(recordsPage_ + 1)
                                 .arg(totalPages)
                                 .arg(sessionsText(total)));
  recordsPrevBtn_->setEnabled(recordsPage_ > 0);
  recordsNextBtn_->setEnabled(recordsPage_ + 1 < totalPages);
  updateRecordActions();
}

// ---------------------------------------------------------------------------------------------
// Layout helpers
// ---------------------------------------------------------------------------------------------

// Filter / trend combos are sized to their longest item and re-fitted on language / theme change.
void StatsView::refitFilterControls() {
  fitComboBoxWidth(rangeCombo_, kFilterBarH);
  fitComboBoxWidth(modeCombo_, kFilterBarH);
  fitComboBoxWidth(trendMetricCombo_, kFilterBarH);
  fitComboBoxWidth(trendBasisCombo_, kFilterBarH);
  fitSpinBoxWidth(minBigramNSpin_, QStringLiteral("200"), 28);
}

// Nav width follows the bold labels: clamp(widest + 32, 108, 140).
void StatsView::updateNavWidth() {
  if (!statsNav_) return;
  QFont bold = statsNav_->font();
  bold.setBold(true);
  const QFontMetrics fm(bold);
  int maxW = 0;
  for (int i = 0; i < statsNav_->count(); ++i) {
    if (const QListWidgetItem* item = statsNav_->item(i)) maxW = std::max(maxW, fm.horizontalAdvance(item->text()));
  }
  const int w = std::clamp(maxW + 32, 108, 140);
  statsNav_->setFixedWidth(w);
  navHint_->setFixedWidth(w);
}

// Scatter cards get a comfortable height from the page viewport: clamp(viewport − 140, 300, 440).
void StatsView::updateScatterHeights() {
  const auto fit = [](QScrollArea* scroll, ScatterPlotWidget* plot) {
    if (!scroll || !plot) return;
    const int h = std::clamp(scroll->viewport()->height() - 140, 300, 440);
    if (plot->height() != h || plot->minimumHeight() != h) plot->setFixedHeight(h);
  };
  fit(lettersScroll_, letterScatter_);
  fit(bigramsScroll_, bigramScatter_);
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

// Bigram details: full data stays in the table (so header sorting is global) but only the first
// kBigramRowLimit rows are shown until "Show all".
void StatsView::applyBigramRowLimit() {
  if (!bigramTable_) return;
  const int rows = bigramTable_->rowCount();
  for (int r = 0; r < rows; ++r) {
    bigramTable_->setRowHidden(r, !bigramShowAll_ && r >= kBigramRowLimit);
  }
  if (bigramShowAllBtn_) {
    bigramShowAllBtn_->setVisible(rows > kBigramRowLimit);
    bigramShowAllBtn_->setText(bigramShowAll_ ? L("Show top %1 only", "只看前 %1 项").arg(kBigramRowLimit)
                                              : L("Show all %1", "显示全部 %1 项").arg(rows));
  }
  fitTableHeight(bigramTable_);
}

// Matrix + pairs sit side by side (6:4) when the content area is at least 860 px wide.
void StatsView::updateErrorsLayoutDirection() {
  if (!errorsPairLayout_ || !errorsScroll_) return;
  const bool wide = errorsScroll_->viewport()->width() >= kErrorsSideBySideMinW;
  const auto dir = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
  if (errorsPairLayout_->direction() != dir) {
    errorsPairLayout_->setDirection(dir);
    errorsPairLayout_->setStretch(0, wide ? 6 : 0);
    errorsPairLayout_->setStretch(1, wide ? 4 : 0);
    errorsPairLayout_->setSpacing(wide ? 16 : 12);
  }
}

// Compact pinned-focus chips in the scatter card header: "Pinned N/4 [e ×] [Clear]".
void StatsView::rebuildFocusChips(bool isLetter) {
  QWidget* host = isLetter ? letterChips_ : bigramChips_;
  if (!host) return;
  auto* lay = qobject_cast<QHBoxLayout*>(host->layout());
  if (!lay) return;
  while (QLayoutItem* item = lay->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }
  const auto& manual = isLetter ? settings_.manualLetter : settings_.manualBigram;
  host->setVisible(!manual.empty());
  if (manual.empty()) return;

  constexpr int kCapacity = 4;
  auto* count = new QLabel(L("Pinned %1/%2", "专练 %1/%2").arg(manual.size()).arg(kCapacity), host);
  count->setProperty("role", QStringLiteral("muted"));
  repolishWidget(count);
  lay->addWidget(count);
  for (const auto& k : manual) {
    const QString key = QString::fromStdString(k);
    auto* chip = new QPushButton(QStringLiteral("%1 ×").arg(key), host);
    chip->setProperty("variant", QStringLiteral("chip"));
    chip->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setMaximumHeight(24);
    chip->setToolTip(L("Unpin %1", "取消专练 %1").arg(key));
    repolishWidget(chip);
    connect(chip, &QPushButton::clicked, this, [this, isLetter, key]() { emit toggleManualFocusRequested(isLetter, key); });
    lay->addWidget(chip);
  }
  auto* clear = new QPushButton(L("Clear", "清空"), host);
  clear->setProperty("variant", QStringLiteral("ghost"));
  clear->setCursor(Qt::PointingHandCursor);
  clear->setFocusPolicy(Qt::NoFocus);
  clear->setMaximumHeight(24);
  clear->setToolTip(L("Unpin all and let WeakKey pick again", "清除全部手动专练，改回自动选择重点"));
  repolishWidget(clear);
  connect(clear, &QPushButton::clicked, this, [this, isLetter]() {
    const auto keys = isLetter ? settings_.manualLetter : settings_.manualBigram;  // copy: each toggle refreshes us
    for (const auto& k : keys) emit toggleManualFocusRequested(isLetter, QString::fromStdString(k));
  });
  lay->addWidget(clear);
}

void StatsView::forwardWheelToOuterScroll(QTableWidget* table, QScrollArea* outer) {
  if (!table || !outer) return;
  table->setProperty("wkExpanded", true);
  table->installEventFilter(this);
  connect(table->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this, table]() { fitTableHeight(table); });
  table->viewport()->setProperty(kWheelTargetProp, QVariant::fromValue<QObject*>(outer->verticalScrollBar()));
  table->viewport()->installEventFilter(this);
}

} // namespace weakkey::ui
