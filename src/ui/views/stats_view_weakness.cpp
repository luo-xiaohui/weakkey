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

std::vector<std::string> stats::nextRoundAutoFocus(core::Mode mode, const std::vector<core::SessionRecord>& sessions,
                                                   const core::ImpactModel& impact, core::HistoryCache* cache) {
  const auto normal = std::count_if(sessions.begin(), sessions.end(), [&](const auto& s) {
    return cache->covers(s) && core::trainingPolicy(s).contributesColdStart;
  });
  if (normal < core::kColdSessions) return {};
  return core::AdaptiveEngine::selectAutoFocus(mode, sessions, impact, cache);
}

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

  root->addWidget(buildV3WeaknessPage(container), 1);

  connect(weaknessSubGroup_, &QButtonGroup::idClicked, this, [this](int id) {
    weaknessSubIdx_ = id;
    v3ShowAll_ = false;
    v3ScatterShowAll_ = false;
    populateWeaknessTab();
  });

  return container;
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
  for (auto* btn : weaknessSubBtns_) {
    QFont bold = btn->font();
    bold.setWeight(QFont::Bold);
    btn->setMinimumWidth(std::max(68, QFontMetrics(bold).horizontalAdvance(btn->text()) + 32));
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
    populateWeaknessTab(true);
    tabDirty_[2] = false;
  }
}

void StatsView::openScopedDetail(const QString& key, const QStringList& nearby) {
  if (!ownModel(effectiveStatsTrack())) {
    emit openDetailRequested(key.size() == 1, key, nearby);
    return;
  }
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

void StatsView::populateWeaknessTab(bool focusOnly) {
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

  populateV3WeaknessTab(tr, weaknessSubIdx_, focusOnly);
}

void StatsView::showCalibrationWeakness(const core::SessionRecord& rec, const QString& firstKey) {
  const auto scope = core::trainingScope(rec);
  scopeTrack_ = scope.track;
  scopeScheme_ = scope.schemeId;
  scopeLayout_ = core::layoutToString(scope.layout);
  pickedLayout_ = false;
  scopeBank_ = "default";
  if (!scope.partitionId.empty()) {
    for (const auto& [id, bank] : bankScopes_) {
      if (bank.first == core::bankKey(rec) && bank.second == scope.partitionId) scopeBank_ = id;
    }
  }
  for (int i = 0; i < 3; ++i) {
    if (core::matchesWeaknessSubTab(scope.track, i, firstKey.toStdString())) {
      weaknessSubIdx_ = i;
      break;
    }
  }
  syncScopeCombos();
  syncSourceCombos();
  rebuildFilteredViews();
}

void StatsView::scrollWeaknessToTable() {
  auto* area = v3WeaknessScroll_;
  auto* tbl = v3WeaknessTable_;
  if (!area || !tbl) return;
  area->ensureWidgetVisible(tbl, 0, 24);
  if (QScrollBar* sb = area->verticalScrollBar()) {
    const int y = tbl->mapTo(area->widget(), QPoint(0, 0)).y();
    sb->setValue(std::max(0, y - 44));
  }
}

// Rows of the built-in English deck, whose older model needs a minimum of samples.
std::vector<StatsView::WeakRow> StatsView::englishWeakRows(core::Mode mode) {
  const auto [model, cache] = englishModel();
  const auto states = core::AdaptiveEngine::computeFocusStatus(mode, allSessions_, model, cache);
  std::vector<WeakRow> rows;
  const auto add = [&](const std::string& key, const core::RawKeyStat& st, const auto& models, const auto& modelKey) {
    WeakRow r;
    r.key = key;
    r.label = QString::fromStdString(key);
    r.causal.rawAttempts = st.n;
    r.causal.attempts = st.n;
    r.causal.errors = st.errRate() * st.n;
    r.causal.predicted = st.meanLat().value_or(0);
    r.causal.hasSamples = st.meanLat().has_value();
    r.compared = false;
    if (const auto it = models.find(modelKey); it != models.end()) {
      // Items without a timed sample have no comparison.
      const std::optional<double> delta = it->second.exLatSigned;
      r.compared = r.causal.hasSamples && delta.has_value();
      r.causal.latencyDeltaMs = delta.value_or(0);
      r.causal.errorCostMs = it->second.exErr;
      r.causal.savedSecPerK = it->second.impact / 1000.0;
    }
    if (const auto it = states.find(key); it != states.end()) r.state = it->second.status;
    r.canPin = core::validFocus("en", mode, key);
    rows.push_back(std::move(r));
  };
  if (mode == core::Mode::Letter) {
    for (const auto& [ch, st] : cachedAgg_.letters)
      if (core::isLowerLetter(ch) && st.n >= 10) add(std::string(1, ch), st, cachedImp_.letters, ch);
  } else {
    for (const auto& [pair, st] : cachedAgg_.bigrams)
      if (st.n >= minBigramNSpin_->value()) add(pair, st, cachedImp_.bigrams, pair);
  }
  return rows;
}

// Scatter cards get a comfortable height from the page viewport: clamp(viewport − 140, 300, 440).
void StatsView::updateScatterHeights() {
  const auto fit = [](QScrollArea* scroll, ScatterPlotWidget* plot) {
    if (!scroll || !plot) return;
    const int h = std::clamp(scroll->viewport()->height() - 140, 300, 440);
    if (plot->height() != h || plot->minimumHeight() != h) plot->setFixedHeight(h);
  };
  fit(v3WeaknessScroll_, v3Scatter_);
}

}  // namespace weakkey::ui
