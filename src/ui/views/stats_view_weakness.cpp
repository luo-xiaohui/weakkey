#include "ui/views/stats_view.hpp"
#include "ui/views/stats_view_parts.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_set>

namespace weakkey::ui {

using namespace stats;

namespace {

constexpr int kCompactTextRole = Qt::UserRole + 15;

class FocusTableDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    if (option->rect.width() < option->fontMetrics.horizontalAdvance(option->text) + 20) {
      const auto compact = index.data(kCompactTextRole);
      if (compact.isValid()) option->text = compact.toString();
    }
  }

  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    const QVariant fraction = index.data(kBarFractionRole);
    if (!fraction.isValid() && index.column() != kFocusColumn) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }
    QStyleOptionViewItem cell(option);
    initStyleOption(&cell, index);
    const QString text = cell.text;
    cell.text.clear();
    const auto& pal = ThemeManager::instance().palette();
    painter->save();
    const QStyle* style = cell.widget ? cell.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, cell.widget);
    painter->setClipRect(cell.rect, Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(cell.rect).adjusted(7, 0, -7, 0);
    if (index.column() == kFocusColumn) {
      const bool active = index.data(kSortValueRole).toBool();
      const QRectF chip(area.left() - 2, area.center().y() - 11, std::min(66.0, area.width() + 4), 22);
      painter->setPen(Qt::NoPen);
      painter->setBrush(active ? pal.accent : pal.pill);
      painter->drawRoundedRect(chip, tokens::kChipRadius, tokens::kChipRadius);
      cell.font.setWeight(QFont::DemiBold);
      cell.font.setPixelSize(12);
      painter->setFont(cell.font);
      painter->setPen(active ? pal.accentInk : pal.text2);
      painter->drawText(chip, Qt::AlignCenter, text);
    } else {
      painter->setFont(cell.font);
      const int textWidth = index.data(kBarTextWidthRole).toInt();
      const double barWidth = std::min<double>(kBarWidth, area.width() - textWidth - 6);
      if (barWidth >= 12) {
        drawBar(*painter, QRectF(area.left(), area.center().y() - tokens::kBarHeight / 2.0,
                                 barWidth, tokens::kBarHeight), fraction.toDouble());
      }
      painter->setPen(pal.text);
      painter->drawText(area, Qt::AlignRight | Qt::AlignVCenter, text);
    }
    painter->restore();
  }

 private:
  static constexpr int kBarWidth = 52;
};

void updateFocusCells(QTableWidget* table, const std::unordered_set<std::string>& manual) {
  const bool sorting = table->isSortingEnabled() && table->horizontalHeader()->sortIndicatorSection() == kFocusColumn;
  if (sorting) table->setSortingEnabled(false);
  for (int row = 0; row < table->rowCount(); ++row) {
    const QString key = table->item(row, 0)->data(kKeyIdRole).toString();
    const bool pinned = manual.contains(key.toStdString());
    const auto* previous = table->item(row, kFocusColumn);
    if (previous && previous->data(kSortValueRole).toBool() == pinned) continue;
    auto* item = new NumericTableItem(pinned ? L("Pinned ×", "已选 ×") : L("+ Pin", "+ 专练"), pinned ? 1.0 : 0.0);
    item->setToolTip((pinned ? L("Unpin %1", "取消专练 %1") : L("Pin %1", "专练 %1")).arg(key));
    table->setItem(row, kFocusColumn, item);
  }
  if (sorting) table->setSortingEnabled(true);
}

QString trendText(double change) {
  if (change == 0.0) return {};
  return (change < 0 ? L("%1% faster", "快了 %1%") : L("%1% slower", "慢了 %1%"))
      .arg(std::round(std::abs(change) * 100.0), 0, 'f', 0);
}

QTableWidgetItem* trendItem(const LatencyTrend& trend) {
  const double change = trend.change;
  if (change == 0.0) return new NumericTableItem(QStringLiteral("—"), 0, true);
  auto* item = new NumericTableItem(trendText(change), change);
  item->setToolTip(item->text() + QStringLiteral(" · ") + fmtSignedMs(trend.deltaMs));
  item->setData(kCompactTextRole, QStringLiteral("%1 %2%").arg(change < 0 ? QStringLiteral("↑") : QStringLiteral("↓"))
                                     .arg(std::round(std::abs(change) * 100.0), 0, 'f', 0));
  return item;
}

QTableWidgetItem* categoryItem(core::BigramCategory category) {
  auto* item = NumericTableItem::makeText(fmt::category(category));
  item->setToolTip(item->text());
  switch (category) {
    case core::BigramCategory::SameKey: item->setData(kCompactTextRole, L("Repeat", "同键")); break;
    case core::BigramCategory::SameFinger: item->setData(kCompactTextRole, L("SFB", "同指")); break;
    case core::BigramCategory::SameHand: item->setData(kCompactTextRole, L("One hand", "同手")); break;
    case core::BigramCategory::Alternate: item->setData(kCompactTextRole, L("Alt.", "交替")); break;
  }
  return item;
}

std::map<std::string, LatencyTrend> computeTrendMap(const std::vector<core::SessionRecord>& filtered,
                                                    bool isLetter) {
  std::map<std::string, LatencyTrend> out;
  const auto eligible = [](const auto& s) { return core::trainingPolicy(s).contributesImpact; };
  const auto count = std::count_if(filtered.begin(), filtered.end(), eligible);
  if (count < 8) return out;
  std::vector<core::SessionRecord> earlier, recent;
  const auto split = static_cast<size_t>(count - 5);
  earlier.reserve(split);
  recent.reserve(5);
  for (const auto& s : filtered) {
    if (eligible(s)) (earlier.size() < split ? earlier : recent).push_back(s);
  }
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
        out[std::string(1, ch)] = {d, meanB - meanA};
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
        out[bk] = {d, meanB - meanA};
      }
    }
  }
  return out;
}

// Automatic focus the next round would use (empty during cold start or with no candidates).
std::vector<std::string> nextRoundAutoFocus(core::Mode mode, const std::vector<core::SessionRecord>& sessions,
                                                   const core::ImpactModel& impact, core::HistoryCache* cache) {
  const auto normal = std::count_if(sessions.begin(), sessions.end(), [&](const auto& s) {
    return cache->covers(s) && core::trainingPolicy(s).contributesColdStart;
  });
  if (normal < core::kColdSessions) return {};
  return core::AdaptiveEngine::selectAutoFocus(mode, sessions, impact, cache);
}

QStackedWidget* makeFocusStack(QWidget* header) {
  auto* stack = new QStackedWidget(header);
  stack->setFixedHeight(tokens::kScatterHeaderHeight);
  stack->setFixedWidth(352);
  auto* autoLabel = new QLabel(stack);
  autoLabel->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
  autoLabel->setProperty("role", QStringLiteral("muted"));
  stack->addWidget(autoLabel);
  auto* pins = new QWidget(stack);
  auto* layout = new QHBoxLayout(pins);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(5);
  layout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  stack->addWidget(pins);
  return stack;
}

}  // namespace

// Tab 2 · Weakness: unified Letters + Bigrams + v3 diagnostics with equal-width navSeg bar.
QWidget* StatsView::buildWeaknessPage() {
  auto* container = new QWidget(pages_);
  auto* root = new QVBoxLayout(container);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(10);

  auto* subBar = new QHBoxLayout();
  subBar->setContentsMargins(0, 0, kPageGutter, 0);
  subBar->setSpacing(10);

  weaknessSegFrame_ = new QFrame(container);
  weaknessSegFrame_->setObjectName(QStringLiteral("weaknessNavSeg"));
  weaknessSegFrame_->setFixedHeight(kFilterBarH);
  auto* segLay = new QHBoxLayout(weaknessSegFrame_);
  segLay->setContentsMargins(3, 3, 3, 3);
  segLay->setSpacing(3);
  weaknessSubGroup_ = new QButtonGroup(weaknessSegFrame_);
  for (int i = 0; i < 3; ++i) {
    auto* btn = new QPushButton(weaknessSegFrame_);
    btn->setObjectName(QStringLiteral("weaknessSub%1").arg(i));
    btn->setCursor(Qt::PointingHandCursor);
    btn->setCheckable(true);
    btn->setChecked(i == 0);
    btn->setAutoDefault(false);
    btn->setMinimumWidth(68);
    btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    weaknessSubGroup_->addButton(btn, i);
    segLay->addWidget(btn, 1);
    weaknessSubBtns_[static_cast<std::size_t>(i)] = btn;
  }
  subBar->addWidget(weaknessSegFrame_);

  weaknessLimitedBadge_ = new QLabel(container);
  weaknessLimitedBadge_->setObjectName(QStringLiteral("weaknessLimitedBadge"));
  weaknessLimitedBadge_->hide();
  subBar->addWidget(weaknessLimitedBadge_);

  subBar->addStretch(1);

  weaknessSummaryLabel_ = new QLabel(container);
  weaknessSummaryLabel_->setObjectName(QStringLiteral("weaknessSummaryLabel"));
  weaknessSummaryLabel_->setTextFormat(Qt::PlainText);
  weaknessSummaryLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  weaknessSummaryLabel_->hide();
  subBar->addWidget(weaknessSummaryLabel_);

  root->addLayout(subBar);

  weaknessStack_ = new QStackedWidget(container);
  weaknessStack_->addWidget(buildLettersPage());
  weaknessStack_->addWidget(buildBigramsPage());
  weaknessStack_->addWidget(buildV3WeaknessPage());
  root->addWidget(weaknessStack_, 1);

  connect(weaknessSubGroup_, &QButtonGroup::idClicked, this, [this](int id) {
    weaknessSubIdx_ = id;
    v3ShowAll_ = false;
    v3ScatterShowAll_ = false;
    populateWeaknessTab(cachedAgg_, cachedImp_, false);
  });

  return container;
}

// Sub-page 0 · Letters: scatter card (comfortable height) + fully expanded 26-letter table card.
QWidget* StatsView::buildLettersPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  lettersScroll_ = makeScrollPage(pages_, &content, &lay);
  lettersScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;
  auto* mapCard = makeCard(content, &cl);
  auto* header = new QWidget(mapCard);
  header->setFixedHeight(tokens::kScatterHeaderHeight);
  auto* head = new QHBoxLayout(header);
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(8);
  letterMapTitle_ = makeCardTitle(header);
  head->addWidget(letterMapTitle_, 1);
  letterChipsStack_ = makeFocusStack(header);
  head->addWidget(letterChipsStack_);
  cl->addWidget(header);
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
  letterTable_->setItemDelegate(new FocusTableDelegate(letterTable_));
  letterTable_->verticalHeader()->setDefaultSectionSize(tokens::kRecordRowHeight);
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
  auto* header = new QWidget(mapCard);
  header->setFixedHeight(tokens::kScatterHeaderHeight);
  auto* head = new QHBoxLayout(header);
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(8);
  bigramMapTitle_ = makeCardTitle(header);
  head->addWidget(bigramMapTitle_, 1);
  minBigramLabel_ = new QLabel(mapCard);
  minBigramLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(minBigramLabel_);
  head->addWidget(minBigramLabel_);
  minBigramNSpin_ = new QSpinBox(mapCard);
  minBigramNSpin_->setRange(1, 200);
  minBigramNSpin_->setValue(10);
  head->addWidget(minBigramNSpin_);
  bigramChipsStack_ = makeFocusStack(header);
  head->addWidget(bigramChipsStack_);
  cl->addWidget(header);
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
  bigramTable_->setItemDelegate(new FocusTableDelegate(bigramTable_));
  bigramTable_->verticalHeader()->setDefaultSectionSize(tokens::kRecordRowHeight);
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

void StatsView::updateWeaknessSubTabs() {
  if (!weaknessSubGroup_) return;
  const v3::Track tr = effectiveStatsTrack();
  // Letter groups have a single page, so there is nothing to switch.
  weaknessSegFrame_->setVisible(tr != v3::Track::Keys);
  if (tr == v3::Track::Keys) {
    weaknessSubIdx_ = 0;
  } else if (tr == v3::Track::En) {
    weaknessSubBtns_[0]->setText(L("Letters", "字母"));
    weaknessSubBtns_[1]->setText(L("Bigrams", "组合"));
    weaknessSubBtns_[2]->hide();
    if (weaknessSubIdx_ > 1) weaknessSubIdx_ = 0;
  } else if (tr == v3::Track::ZhQuanpin) {
    weaknessSubBtns_[0]->setText(L("Keys", "键位"));
    weaknessSubBtns_[1]->setText(L("Sounds", "声韵"));
    weaknessSubBtns_[2]->setText(L("Syllables", "音节"));
    weaknessSubBtns_[2]->show();
  } else if (tr == v3::Track::Code) {
    weaknessSubBtns_[0]->setText(L("Symbols", "符号"));
    weaknessSubBtns_[1]->setText(L("Pairs", "组合"));
    weaknessSubBtns_[2]->setText(L("Shift", "移位"));
    weaknessSubBtns_[2]->show();
  } else {
    weaknessSubBtns_[0]->setText(L("Keys", "键位"));
    weaknessSubBtns_[1]->setText(L("In-char", "字内"));
    weaknessSubBtns_[2]->setText(L("Cross-char", "跨字"));
    weaknessSubBtns_[2]->show();
  }
  if (auto* btn = weaknessSubGroup_->button(weaknessSubIdx_)) {
    const QSignalBlocker blk(weaknessSubGroup_);
    btn->setChecked(true);
  }
}

void StatsView::refreshManualFocus(const core::AppSettings& settings) {
  settings_.manualFocusByScope=settings.manualFocusByScope;
  settings_.manualLetter = settings.manualLetter;
  settings_.manualBigram = settings.manualBigram;
  tabDirty_[2] = true;
  if (currentTab() == 2) {
    populateWeaknessTab(cachedAgg_, cachedImp_, true);
    tabDirty_[2] = false;
  }
}

void StatsView::openScopedDetail(const QString& key) {
  DetailDialog::V3Context ctx;
  ctx.scope = currentStatsScope();
  ctx.track = effectiveStatsTrack();
  ctx.scheme = effectiveStatsScheme();
  const auto id = key.toStdString();
  const auto& fullEng = fullHistoryEngine(ctx.scope);
  const auto fullSnap = fullEng.metrics.impact();
  const auto& filtEng = filteredEngine(ctx.scope);
  const auto filtSnap = filtEng.metrics.impact();
  if (auto fit = filtSnap.units.find(id); fit != filtSnap.units.end()) {
    ctx.causal = fit->second;
  } else if (auto fullIt = fullSnap.units.find(id); fullIt != fullSnap.units.end()) {
    ctx.causal = fullIt->second;
  } else {
    return;
  }
  ctx.displayLabel = fmt::v3UnitLabel(id, ctx.track);
  // Mastery / focus capsule state always comes from full history (never lost on narrow time ranges).
  if (auto cit = fullEng.capsules().find(id); cit != fullEng.capsules().end()) {
    ctx.capsule = cit->second;
  }
  if (ctx.track == v3::Track::ZhShuangpin && id.rfind("final:", 0) == 0) {
    if (auto mit = fullSnap.mastery.levels.find(id); mit != fullSnap.mastery.levels.end()) {
      ctx.shuangpinFadeLevel = mit->second;
    } else if (auto mit2 = filtSnap.mastery.levels.find(id); mit2 != filtSnap.mastery.levels.end()) {
      ctx.shuangpinFadeLevel = mit2->second;
    } else {
      ctx.shuangpinFadeLevel = 0;
    }
    ctx.shuangpinSlotKey = key;
  }
  emit openV3DetailRequested(key, ctx);
}

void StatsView::populateWeaknessTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly) {
  updateWeaknessSubTabs();
  const v3::Track tr = effectiveStatsTrack();
  const v3::SchemeId sc = effectiveStatsScheme();

  // Compute v3 TrainingEngineV3 capsules & scope health from full history (independent of time range).
  const core::ScopeKey scope = effectiveV3ScopeKey(tr, sc);
  const auto& fullEng = fullHistoryEngine(scope);
  const auto& capsules = fullEng.capsules();

  bool anyLimited = false;
  QStringList practicingUnits;
  int practicingCount = 0;
  std::map<core::FocusState, int> waiting;  // resting, to check, to review
  constexpr int kSummaryUnits = 3;
  const auto addPracticing = [&](const QString& unit) {
    if (practicingCount++ < kSummaryUnits) practicingUnits << unit;
  };
  for (const auto& [unitKey, cap] : capsules) {
    if (!core::matchesWeaknessSubTab(tr, weaknessSubIdx_, unitKey)) continue;
    if (cap.flags.limitedCoverage) anyLimited = true;
    if (!ownModel(tr)) continue;  // English status comes from computeFocusStatus below
    const core::FocusState st = fmt::focusStateOf(cap);
    if (st == core::FocusState::Active) addPracticing(fmt::v3UnitLabel(unitKey, tr));
    else ++waiting[st];
  }
  if (!ownModel(tr)) {
    // Same source as the overview's focus-progress card, so both pages always agree.
    const auto [impact, cache] = englishModel();
    const auto status = core::AdaptiveEngine::computeFocusStatus(
        weaknessSubIdx_ == 0 ? core::Mode::Letter : core::Mode::Bigram, allSessions_, impact, cache);
    for (const auto& [key, info] : status) {
      if (info.status == core::FocusState::Active) addPracticing(QString::fromStdString(key));
      else ++waiting[info.status];
    }
  }
  if (weaknessLimitedBadge_) {
    weaknessLimitedBadge_->setVisible(anyLimited);
  }
  if (weaknessSummaryLabel_) {
    QStringList parts;
    if (!practicingUnits.isEmpty()) {
      const QString names = practicingUnits.join(L(", ", "、"));
      const bool sharedPool = (tr == v3::Track::ZhQuanpin && (weaknessSubIdx_ == 0 || weaknessSubIdx_ == 1)) ||
                              (tr == v3::Track::ZhShuangpin && (weaknessSubIdx_ == 1 || weaknessSubIdx_ == 2));
      if (practicingCount > practicingUnits.size()) {
        const int countArg = I18n::instance().isChinese()
                                 ? practicingCount
                                 : practicingCount - static_cast<int>(practicingUnits.size());
        parts << (sharedPool ? L("In progress here · %1 and %2 more", "本页练习中 · %1 等 %2 项")
                             : L("Practicing %1 and %2 more", "正在练 %1 等 %2 项"))
                     .arg(names)
                     .arg(countArg);
      } else {
        parts << (sharedPool ? L("In progress here · %1", "本页练习中 · %1")
                             : L("Practicing %1", "正在练 %1"))
                     .arg(names);
      }
    }
    for (const auto st : {core::FocusState::Rest, core::FocusState::Verify, core::FocusState::Review})
      if (waiting[st] > 0) parts << L("%1 %2", "%1 项%2").arg(waiting[st]).arg(fmt::focusState(st).toLower());
    weaknessSummaryLabel_->setText(parts.join(QStringLiteral(" · ")));
    weaknessSummaryLabel_->setVisible(!parts.isEmpty());
  }

  if (!ownModel(tr)) {
    if (weaknessSubIdx_ == 0) {
      weaknessStack_->setCurrentIndex(0);
      populateLettersTab(agg, imp, focusOnly);
    } else {
      weaknessStack_->setCurrentIndex(1);
      populateBigramsTab(agg, imp, focusOnly);
    }
    return;
  }
  weaknessStack_->setCurrentIndex(2);
  populateV3WeaknessTab(tr, weaknessSubIdx_, focusOnly);
}

void StatsView::scrollWeaknessToTable() {
  if (!weaknessStack_) return;
  const int idx = weaknessStack_->currentIndex();
  QScrollArea* area = (idx == 0) ? lettersScroll_ : (idx == 1) ? bigramsScroll_ : v3WeaknessScroll_;
  QTableWidget* tbl = (idx == 0) ? letterTable_ : (idx == 1) ? bigramTable_ : v3WeaknessTable_;
  if (!area || !tbl) return;
  area->ensureWidgetVisible(tbl, 0, 24);
  if (QScrollBar* sb = area->verticalScrollBar()) {
    const int y = tbl->mapTo(area->widget(), QPoint(0, 0)).y();
    sb->setValue(std::max(0, y - 44));
  }
}

void StatsView::populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly) {
  if (!focusOnly) letterTrends_ = computeTrendMap(cachedFiltered_, true);
  const auto& trends = letterTrends_;
  // What the next Letter round will actually practise: pinned items if any, else the automatic
  // recommendation computed on the full history (exactly as the session generator does).
  const auto [model, cache] = englishModel();
  const auto recommended = nextRoundAutoFocus(core::Mode::Letter, allSessions_, model, cache);
  const std::unordered_set<std::string> autoSet(recommended.begin(), recommended.end());
  const auto& manualLetters = settings_.manualFor(currentStatsScope(), core::Mode::Letter);
  const std::unordered_set<std::string> manualSet(manualLetters.begin(), manualLetters.end());

  std::vector<ScatterDatum> scatterData;
  struct RowData {
    char key;
    int n;
    std::optional<double> lat;
    std::optional<double> exLat;
    double err;
    std::optional<double> sLat;
    double impSec;
    LatencyTrend trend;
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
      sd.errPenaltyMs = exErr;
      sd.categoryLabel = fmt::fingerForKey(static_cast<unsigned char>(ch), currentStatsScope().layout);
      // Samples / error rate / impact are already in the plot's own tooltip; only add the trend.
      sd.detailHint = trendText(rd.trend.change);
      scatterData.push_back(std::move(sd));
    }
  }
  markTopImpact(scatterData, 3);

  letterScatter_->setData(scatterData, L("Time vs. similar keys × error rate", "相对同类耗时 × 出错率"), !manualSet.empty());
  rebuildFocusChips(true, recommended);
  if (focusOnly) {
    updateFocusCells(letterTable_, manualSet);
    return;
  }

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
         L("Focus", "专练")});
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
      letterTable_->setItem(r, 7, trendItem(rd.trend));
    }

    setBarFractions(letterTable_, {2, 4, 6});
    updateFocusCells(letterTable_, manualSet);
    letterTable_->setSortingEnabled(true);
    letterTable_->sortByColumn(sortCol, sortOrd);
  }
  fitFocusColumns(letterTable_, true);
  fitTableHeight(letterTable_);
  updateScatterHeights();
}

void StatsView::populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly) {
  const int minN = minBigramNSpin_->value();
  if (!focusOnly) bigramTrends_ = computeTrendMap(cachedFiltered_, false);
  const auto& trends = bigramTrends_;
  const auto [model, cache] = englishModel();
  const auto recommended = nextRoundAutoFocus(core::Mode::Bigram, allSessions_, model, cache);
  const std::unordered_set<std::string> autoSet(recommended.begin(), recommended.end());
  const auto& manualBigrams = settings_.manualFor(currentStatsScope(), core::Mode::Bigram);
  const std::unordered_set<std::string> manualSet(manualBigrams.begin(), manualBigrams.end());

  struct RowData {
    std::string key;
    core::BigramCategory cat;
    int n;
    std::optional<double> lat;
    std::optional<double> exLat;
    double exErr;
    double err;
    double impSec;
    LatencyTrend trend;
    bool manual;
  };
  std::vector<RowData> rows;

  for (const auto& [bk, st] : agg.bigrams) {
    if (st.n < minN || bk.size() < 2) continue;
    RowData rd;
    rd.key = bk;
    rd.cat = core::KeyboardLayout::bigramCategory(bk[0], bk[1], currentStatsScope().layout);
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
    sd.errPenaltyMs = rd.exErr;
    sd.categoryLabel = fmt::category(rd.cat);
    sd.detailHint = trendText(rd.trend.change);
    scatterData.push_back(std::move(sd));
  }
  markTopImpact(scatterData, 4);

  bigramScatter_->setData(scatterData, L("Time vs. similar keys × error rate", "相对同类耗时 × 出错率"), !manualSet.empty());
  rebuildFocusChips(false, recommended);
  if (focusOnly) {
    updateFocusCells(bigramTable_, manualSet);
    return;
  }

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
         L("Errors", "出错率"), T("metric.saved_per_1k"), L("Trend", "趋势"), L("Focus", "专练")});
    bigramTable_->setRowCount(static_cast<int>(rows.size()));

    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
      const auto& rd = rows[static_cast<size_t>(r)];
      const QString kq = QString::fromStdString(rd.key);
      auto* kItem = NumericTableItem::makeText(kq, kq);
      kItem->setData(kKeyIdRole, kq);
      kItem->setFont(ThemeManager::monoFont(13, QFont::Bold));

      bigramTable_->setItem(r, 0, kItem);
      bigramTable_->setItem(r, 1, categoryItem(rd.cat));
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
      bigramTable_->setItem(r, 7, trendItem(rd.trend));
    }

    setBarFractions(bigramTable_, {3, 5, 6});
    updateFocusCells(bigramTable_, manualSet);
    bigramTable_->setSortingEnabled(true);
    bigramTable_->sortByColumn(sortCol, sortOrd);
  }
  fitFocusColumns(bigramTable_, false);
  applyBigramRowLimit();
  updateScatterHeights();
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
  fit(v3WeaknessScroll_, v3Scatter_);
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

void StatsView::rebuildFocusChips(bool isLetter, const std::vector<std::string>& recommended) {
  auto* stack = isLetter ? letterChipsStack_ : bigramChipsStack_;
  const core::ScopeKey scope = currentStatsScope();
  const auto& manual = settings_.manualFor(scope, isLetter ? core::Mode::Letter : core::Mode::Bigram);
  stack->setCurrentIndex(manual.empty() ? 0 : 1);
  if (manual.empty()) {
    QStringList keys;
    for (const auto& key : recommended) keys.append(QString::fromStdString(key));
    auto* label = static_cast<QLabel*>(stack->widget(0));
    label->setText(keys.isEmpty()
                       ? L("Click dot to pin (max 4) · Hold for details", "单击圆点指定专练（最多 4 个）· 长按看详情")
                       : L("Auto focus · %1", "自动推荐 · %1").arg(keys.join(QLatin1Char(' '))));
    return;
  }
  QWidget* host = stack->widget(1);
  auto* lay = qobject_cast<QHBoxLayout*>(host->layout());
  if (!lay) return;
  while (QLayoutItem* item = lay->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }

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
    chip->setCheckable(true);
    chip->setChecked(true);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setMaximumHeight(24);
    chip->setToolTip(L("Unpin %1", "取消专练 %1").arg(key));
    repolishWidget(chip);
    connect(chip, &QPushButton::clicked, this,
            [this, isLetter, key, scope]() { emit toggleManualFocusRequested(isLetter, key, scope); });
    lay->addWidget(chip);
  }
  auto* clear = new QPushButton(L("Clear", "清空"), host);
  clear->setProperty("variant", QStringLiteral("ghost"));
  clear->setCursor(Qt::PointingHandCursor);
  clear->setFocusPolicy(Qt::NoFocus);
  clear->setMaximumHeight(24);
  clear->setToolTip(L("Unpin all and let WeakKey pick again", "清除全部手动专练，改回自动选择重点"));
  repolishWidget(clear);
  connect(clear, &QPushButton::clicked, this,
          [this, isLetter, scope]() { emit clearManualFocusRequested(isLetter, scope); });
  lay->addWidget(clear);
}

}  // namespace weakkey::ui
