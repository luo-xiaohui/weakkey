#include "ui/views/stats_view.hpp"
#include "ui/views/stats_view_parts.hpp"

#include "core/keyboard_layout.hpp"
#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/shift_diagnostics_card.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QPainterPath>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <unordered_set>

namespace weakkey::ui {

using namespace stats;

namespace {

constexpr int kV3StatusColumn = 6;
constexpr int kV3StatusRole = Qt::UserRole + 21;  // core::FocusState, or -1 for none
constexpr int kV3CanPinRole = Qt::UserRole + 22;
constexpr int kV3LowSampleRole = Qt::UserRole + 23;

bool v3SubTabIsLetter(v3::Track track, int subTab) {
  if (track == v3::Track::ZhQuanpin) return subTab == 0 || subTab == 1;
  if (track == v3::Track::ZhShuangpin) return subTab == 0;
  if (track == v3::Track::Code) return subTab == 0;
  return subTab == 0;
}

class V3WeaknessDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const int col = index.column();
    const QVariant fraction = index.data(kBarFractionRole);
    const bool isStatusCol = (col == kV3StatusColumn);
    const bool isFocusCol = (col == kV3FocusColumn);
    if (!isStatusCol && !isFocusCol && !fraction.isValid()) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }

    QStyleOptionViewItem cell(option);
    initStyleOption(&cell, index);
    const QString text = cell.text;
    cell.text.clear();

    const auto& pal = ThemeManager::instance().palette();
    const bool lowSample = index.data(kV3LowSampleRole).toBool();
    painter->save();
    const QStyle* style = cell.widget ? cell.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, cell.widget);
    painter->setClipRect(cell.rect, Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing, true);

    if (isFocusCol) {
      const QRectF area = QRectF(cell.rect).adjusted(7, 0, -7, 0);
      if (index.data(kV3CanPinRole).toBool()) {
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
        painter->setPen(pal.textMuted);
        painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("—"));
      }
      painter->restore();
      return;
    }

    if (isStatusCol) {
      const int code = index.data(kV3StatusRole).toInt();
      const auto status = static_cast<core::FocusState>(code);
      const QRectF area = QRectF(cell.rect).adjusted(8, 0, -8, 0);
      const qreal cy = area.center().y();
      QFont f = cell.font;
      f.setPixelSize(12);

      if (code < 0) {
        painter->setFont(f);
        painter->setPen(pal.textMuted);
        painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, text);
      } else if (status == core::FocusState::Active) {  // 6px solid accent dot
        painter->setPen(Qt::NoPen);
        painter->setBrush(pal.accent);
        painter->drawEllipse(QPointF(area.left() + 4.0, cy), 3.0, 3.0);
        f.setWeight(QFont::Medium);
        painter->setFont(f);
        painter->setPen(lowSample ? pal.textMuted : pal.text);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else if (status == core::FocusState::Rest || status == core::FocusState::Verify || status == core::FocusState::Review) {
        // Waiting for something: 6px muted hollow ring
        painter->setPen(QPen(pal.textMuted, 1.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(QPointF(area.left() + 4.0, cy), 3.0, 3.0);
        f.setWeight(QFont::Normal);
        painter->setFont(f);
        painter->setPen(lowSample ? pal.textMuted : pal.text2);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else if (status == core::FocusState::Done) {  // green checkmark
        QPainterPath check;
        const qreal cx = area.left() + 4.5;
        check.moveTo(cx - 3.5, cy + 0.2);
        check.lineTo(cx - 1.0, cy + 2.8);
        check.lineTo(cx + 3.8, cy - 2.6);
        painter->setPen(QPen(pal.ok, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(check);
        f.setWeight(QFont::Medium);
        painter->setFont(f);
        painter->setPen(lowSample ? pal.textMuted : pal.ok);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else {  // Practiced before: muted dot
        painter->setPen(Qt::NoPen);
        painter->setBrush(pal.textMuted);
        painter->drawEllipse(QPointF(area.left() + 4.0, cy), 2.5, 2.5);
        f.setWeight(QFont::Normal);
        painter->setFont(f);
        painter->setPen(pal.textMuted);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      }
      painter->restore();
      return;
    }

    // Inline bar cells (Cols 3, 4, 5)
    const QRectF area = QRectF(cell.rect).adjusted(7, 0, -7, 0);
    painter->setFont(cell.font);
    const int textWidth = index.data(kBarTextWidthRole).toInt();
    const double barWidth = std::min<double>(kBarWidth, area.width() - textWidth - 6);
    if (barWidth >= 12) {
      drawBar(*painter,
              QRectF(area.left(), area.center().y() - tokens::kBarHeight / 2.0, barWidth, tokens::kBarHeight),
              std::max(0.0, fraction.toDouble()));
    }
    painter->setPen(lowSample ? pal.textMuted : pal.text);
    painter->drawText(area, Qt::AlignRight | Qt::AlignVCenter, text);
    painter->restore();
  }

 private:
  static constexpr int kBarWidth = 48;
};

}  // namespace

QWidget* StatsView::buildV3WeaknessPage(QWidget* parent) {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  v3WeaknessScroll_ = makeScrollPage(parent, &content, &lay);
  v3WeaknessScroll_->viewport()->installEventFilter(this);

  // 1. Top Focus Control Bar (aligned with English rebuildFocusChips; no redundant sub-tab title)
  {
    QVBoxLayout* fl = nullptr;
    v3FocusBarCard_ = makeCard(content, &fl);
    v3FocusBarCard_->setObjectName(QStringLiteral("v3FocusBarCard"));
    fl->setContentsMargins(14, 8, 14, 8);
    fl->setSpacing(0);

    v3FocusChipsHost_ = new QWidget(v3FocusBarCard_);
    v3FocusChipsHost_->setObjectName(QStringLiteral("v3FocusChipsHost"));
    v3FocusChipsHost_->setFixedHeight(30);
    auto* chipsLay = new QHBoxLayout(v3FocusChipsHost_);
    chipsLay->setContentsMargins(0, 0, 0, 0);
    chipsLay->setSpacing(6);
    chipsLay->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    fl->addWidget(v3FocusChipsHost_);

    v3ShiftNoticeLabel_ = new QLabel(v3FocusBarCard_);
    v3ShiftNoticeLabel_->setObjectName(QStringLiteral("v3ShiftNoticeLabel"));
    v3ShiftNoticeLabel_->setWordWrap(true);
    v3ShiftNoticeLabel_->hide();
    fl->addWidget(v3ShiftNoticeLabel_);

    lay->addWidget(v3FocusBarCard_);
  }

  // 2. Shared Visualization Area: ScatterPlotWidget (8 focusable sub-tabs) vs ShiftDiagnosticsCard (Code Shift)
  {
    QVBoxLayout* sl = nullptr;
    v3ScatterCard_ = makeCard(content, &sl);
    v3ScatterCard_->setObjectName(QStringLiteral("v3ScatterCard"));

    auto* sHead = new QHBoxLayout();
    sHead->setContentsMargins(0, 0, 0, 0);
    sHead->setSpacing(8);
    v3ScatterSubtitle_ = new QLabel(v3ScatterCard_);
    v3ScatterSubtitle_->setProperty("role", QStringLiteral("muted"));
    repolishWidget(v3ScatterSubtitle_);
    sHead->addWidget(v3ScatterSubtitle_, 1);

    v3ScatterTopToggleBtn_ = new QPushButton(v3ScatterCard_);
    v3ScatterTopToggleBtn_->setObjectName(QStringLiteral("v3ScatterTopToggleBtn"));
    v3ScatterTopToggleBtn_->setProperty("variant", QStringLiteral("ghost"));
    v3ScatterTopToggleBtn_->setCursor(Qt::PointingHandCursor);
    v3ScatterTopToggleBtn_->setFocusPolicy(Qt::NoFocus);
    v3ScatterTopToggleBtn_->setMaximumHeight(24);
    v3ScatterTopToggleBtn_->hide();
    repolishWidget(v3ScatterTopToggleBtn_);
    connect(v3ScatterTopToggleBtn_, &QPushButton::clicked, this, [this]() {
      v3ScatterShowAll_ = !v3ScatterShowAll_;
      populateV3WeaknessTab(effectiveStatsTrack(), weaknessSubIdx_, false);
    });
    minBigramLabel_ = new QLabel(v3ScatterCard_);
    minBigramLabel_->setProperty("role", QStringLiteral("muted"));
    repolishWidget(minBigramLabel_);
    sHead->addWidget(minBigramLabel_);
    minBigramNSpin_ = new QSpinBox(v3ScatterCard_);
    minBigramNSpin_->setRange(1, 200);
    minBigramNSpin_->setValue(10);
    sHead->addWidget(minBigramNSpin_);
    sHead->addWidget(v3ScatterTopToggleBtn_, 0, Qt::AlignVCenter);
    sl->addLayout(sHead);

    v3Scatter_ = new ScatterPlotWidget(v3ScatterCard_);
    v3Scatter_->setObjectName(QStringLiteral("v3ScatterPlot"));
    v3Scatter_->setFixedHeight(360);
    connect(v3Scatter_, &ScatterPlotWidget::itemClicked, this,
            [this](const QString& key, const QStringList& nearby) { openScopedDetail(key, nearby); });
    connect(v3Scatter_, &ScatterPlotWidget::itemToggledFocus, this, [this](const QString& key) {
      const bool isLetterSub = v3SubTabIsLetter(effectiveStatsTrack(), weaknessSubIdx_);
      emit toggleManualFocusRequested(isLetterSub, key, currentStatsScope());
    });
    sl->addWidget(v3Scatter_);
    lay->addWidget(v3ScatterCard_);

    v3ShiftCard_ = new ShiftDiagnosticsCard(content);
    v3ShiftCard_->setObjectName(QStringLiteral("v3ShiftDiagnosticsCard"));
    v3ShiftCard_->hide();
    lay->addWidget(v3ShiftCard_);
  }

  // 3. 8-Column Rich Interactive Diagnostics Table Card
  {
    QVBoxLayout* cl = nullptr;
    v3TableCard_ = makeCard(content, &cl);
    v3TableCard_->setObjectName(QStringLiteral("v3TableCard"));

    auto* tHead = new QHBoxLayout();
    tHead->setContentsMargins(0, 0, 0, 0);
    tHead->setSpacing(10);
    v3TableTitle_ = makeCardTitle(v3TableCard_);
    tHead->addWidget(v3TableTitle_, 1);

    v3HideLowSampleCheck_ = new QCheckBox(v3TableCard_);
    v3HideLowSampleCheck_->setObjectName(QStringLiteral("v3HideLowSampleCheck"));
    v3HideLowSampleCheck_->setCursor(Qt::PointingHandCursor);
    v3HideLowSampleCheck_->setChecked(false);
    connect(v3HideLowSampleCheck_, &QCheckBox::toggled, this, [this](bool checked) {
      v3HideLowSamples_ = checked;
      v3ShowAll_ = false;
      populateV3WeaknessTab(effectiveStatsTrack(), weaknessSubIdx_, false);
    });
    tHead->addWidget(v3HideLowSampleCheck_, 0);
    cl->addLayout(tHead);

    v3WeaknessTable_ = new QTableWidget(v3TableCard_);
    v3WeaknessTable_->setObjectName(QStringLiteral("v3WeaknessTable"));
    configureDataTable(v3WeaknessTable_);
    configureExpandedTable(v3WeaknessTable_);
    v3WeaknessTable_->setItemDelegate(new V3WeaknessDelegate(v3WeaknessTable_));
    v3WeaknessTable_->verticalHeader()->setDefaultSectionSize(tokens::kRecordRowHeight);
    v3WeaknessTable_->setProperty("clickableRows", true);
    repolishWidget(v3WeaknessTable_);
    v3WeaknessTable_->viewport()->setCursor(Qt::PointingHandCursor);
    connect(v3WeaknessTable_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
            [this](int col, Qt::SortOrder order) {
              if (col >= 0) {
                v3SortCol_ = col;
                v3SortOrder_ = order;
              }
            });
    connect(v3WeaknessTable_->model(), &QAbstractItemModel::layoutChanged, this, [this]() { applyV3RowLimit(); });
    connect(v3WeaknessTable_, &QTableWidget::cellClicked, this, [this](int row, int column) {
      if (auto* item = v3WeaknessTable_->item(row, 0)) {
        const QString key = item->data(kKeyIdRole).toString();
        if (key.isEmpty()) return;
        if (column == kV3FocusColumn) {
          if (auto* fItem = v3WeaknessTable_->item(row, kV3FocusColumn);
              fItem && fItem->data(kV3CanPinRole).toBool()) {
            const bool isLetterSub = v3SubTabIsLetter(effectiveStatsTrack(), weaknessSubIdx_);
            emit toggleManualFocusRequested(isLetterSub, key, currentStatsScope());
          }
          return;
        }
        openScopedDetail(key);
      }
    });
    forwardWheelToOuterScroll(v3WeaknessTable_, v3WeaknessScroll_);
    cl->addWidget(v3WeaknessTable_);

    v3ShowAllBtn_ = new QPushButton(v3TableCard_);
    v3ShowAllBtn_->setObjectName(QStringLiteral("v3ShowAllBtn"));
    v3ShowAllBtn_->setProperty("variant", QStringLiteral("ghost"));
    v3ShowAllBtn_->setCursor(Qt::PointingHandCursor);
    v3ShowAllBtn_->hide();
    repolishWidget(v3ShowAllBtn_);
    connect(v3ShowAllBtn_, &QPushButton::clicked, this, [this]() {
      v3ShowAll_ = !v3ShowAll_;
      applyV3RowLimit();
    });
    cl->addWidget(v3ShowAllBtn_, 0, Qt::AlignHCenter);

    lay->addWidget(v3TableCard_);
  }

  lay->addStretch(1);
  return v3WeaknessScroll_;
}

void StatsView::populateV3WeaknessTab(v3::Track track, int subTab, bool focusOnly) {
  if (!v3WeaknessTable_) return;
  const v3::SchemeId sc = effectiveStatsScheme();
  const core::ScopeKey scope = effectiveV3ScopeKey(track, sc);
  const bool isShiftSub = (track == v3::Track::Code && subTab == 2);
  const bool isLetterSub = v3SubTabIsLetter(track, subTab);
  const core::Mode subMode = isLetterSub ? core::Mode::Letter : core::Mode::Bigram;
  const bool isZh = v3::capabilities(track).isChinese;
  const QString unitSuffix = isZh ? T("metric.saved_per_1k_zh")
                             : track == v3::Track::Keys ? QStringLiteral("ms")
                             : track == v3::Track::En   ? T("metric.saved_per_1k") : L("s / 1k chars", "秒 / 千字符");

  // Full-history engine drives mastery status, auto-focus recommendations, and manual focus state.
  const auto& fullEng = fullHistoryEngine(scope);
  const auto fullImpact = fullEng.metrics.impact();
  const auto& fullCapsules = fullEng.capsules();

  // Filtered engine drives period-scoped samples, latencies, error rates, and impact.
  const auto& filtEng = filteredEngine(scope);
  const auto impactV3 = filtEng.metrics.impact();

  const bool own = ownModel(track);
  const auto [english, englishCache] = englishModel();
  const std::vector<std::string> recommended =
      !own ? nextRoundAutoFocus(subMode, allSessions_, english, englishCache) :
      // Until calibration ends the next round has no focus, so nothing is recommended yet.
      isShiftSub || fullImpact.health.regularSeq < core::kColdSessions ? std::vector<std::string>{}
                 : core::selectFocusV3Filtered(fullImpact, fullCapsules, subMode);
  const std::unordered_set<std::string> autoSet(recommended.begin(), recommended.end());
  const std::vector<std::string> emptyManual;
  const std::vector<std::string>& manual =
      isShiftSub ? emptyManual : settings_.manualFor(scope, subMode);
  const std::unordered_set<std::string> manualSet(manual.begin(), manual.end());

  // 1. Update Top Focus Control Bar (or Shift posture notice)
  rebuildV3FocusBar(track, subTab, scope, recommended);

  // 2. Shared Visualization Area: ShiftDiagnosticsCard vs ScatterPlotWidget
  if (isShiftSub) {
    if (v3ScatterCard_) v3ScatterCard_->hide();
    if (v3ShiftCard_) {
      v3ShiftCard_->show();
      if (!focusOnly) {
        const auto baseStats = core::computeTrackBaseStats(cachedFiltered_);
        v3ShiftCard_->setData(baseStats, [this](const QString& unitKey) { openScopedDetail(unitKey); });
      }
    }
    if (focusOnly) return;
  } else {
    if (v3ShiftCard_) v3ShiftCard_->hide();
    if (v3ScatterCard_) v3ScatterCard_->show();
  }

  std::unordered_set<std::string> pastFocusSet;
  if (own && !focusOnly) {
    for (const auto& s : filterSessionsForScope(false)) {
      if (s.mode == core::Mode::Custom) continue;
      for (const auto& fk : s.focus) {
        if (!fullCapsules.contains(fk)) pastFocusSet.insert(fk);
      }
    }
  }

  std::vector<WeakRow> rows;
  if (!own) rows = englishWeakRows(subMode);
  if (!focusOnly) cachedV3Details_.clear();

  if (own) for (const auto& [k, causal] : impactV3.units) {
    if (!core::matchesWeaknessSubTab(track, subTab, k)) continue;
    if (!causal.hasSamples && causal.attempts <= 0.0) continue;
    if (v3HideLowSamples_ && causal.rawAttempts < 5) continue;

    WeakRow r;
    r.key = k;
    r.label = fmt::v3UnitLabel(k, track);
    r.causal = causal;
    const auto cit = fullCapsules.find(k);
    if (cit != fullCapsules.end()) {
      r.state = fmt::focusStateOf(cit->second);
      r.checks = cit->second.checks.size();
    } else if (pastFocusSet.contains(k)) {
      r.state = core::FocusState::Past;
    }
    if (track == v3::Track::ZhShuangpin && k.rfind("final:", 0) == 0) {
      if (auto mit = fullImpact.mastery.levels.find(k); mit != fullImpact.mastery.levels.end()) {
        r.fadeLevel = mit->second;
      } else if (auto mit2 = impactV3.mastery.levels.find(k); mit2 != impactV3.mastery.levels.end()) {
        r.fadeLevel = mit2->second;
      } else {
        r.fadeLevel = 0;
      }
    }
    r.canPin = !isShiftSub && core::validFocus(v3::toString(track), subMode, k);

    if (!focusOnly) {
      DetailDialog::V3Context ctx;
      ctx.scope = scope;
      ctx.track = track;
      ctx.scheme = sc;
      ctx.displayLabel = r.label;
      if (cit != fullCapsules.end()) ctx.capsule = cit->second;
      ctx.causal = r.causal;
      ctx.shuangpinFadeLevel = r.fadeLevel;
      if (r.fadeLevel) ctx.shuangpinSlotKey = QString::fromStdString(k);
      cachedV3Details_[k] = std::move(ctx);
    }
    rows.push_back(std::move(r));
  }

  std::sort(rows.begin(), rows.end(), [](const WeakRow& a, const WeakRow& b) {
    return core::impactBefore(a.causal, a.key, b.causal, b.key);
  });

  // Update ScatterPlotWidget for the 8 focusable sub-tabs
  if (!isShiftSub && v3Scatter_) {
    constexpr std::size_t kScatterCap = 40;
    const std::size_t totalEligible = rows.size();
    std::unordered_set<std::string> plotKeys;
    if (v3ScatterShowAll_ || totalEligible <= kScatterCap) {
      for (const auto& r : rows) plotKeys.insert(r.key);
    } else {
      for (std::size_t i = 0; i < std::min(kScatterCap, rows.size()); ++i) {
        plotKeys.insert(rows[i].key);
      }
      for (const auto& mk : manualSet) plotKeys.insert(mk);
      for (const auto& ak : autoSet) plotKeys.insert(ak);
    }

    std::vector<ScatterDatum> scatterData;
    scatterData.reserve(plotKeys.size());
    for (const auto& r : rows) {
      if (!plotKeys.contains(r.key) || !r.compared) continue;
      const double errRate = r.causal.attempts > 0.0 ? (r.causal.errors / r.causal.attempts) : 0.0;
      ScatterDatum sd;
      sd.key = QString::fromStdString(r.key);
      sd.label = r.label;
      sd.shortLabel = fmt::v3ShortLabel(r.key, track);
      sd.xMs = r.causal.latencyDeltaMs;
      sd.yErrPct = errRate * 100.0;
      sd.impactSec = fmt::savedValue(r.causal.savedSecPerK, track);
      sd.sampleN = static_cast<int>(r.causal.rawAttempts);
      sd.isManual = manualSet.contains(r.key);
      sd.isAutoRecommended = autoSet.contains(r.key);
      sd.isFocus = sd.isManual || (manualSet.empty() && sd.isAutoRecommended);
      sd.errPenaltyMs = r.causal.errorCostMs;
      sd.unitSuffix = unitSuffix;
      sd.canPin = r.canPin;
      if (track == v3::Track::En)
        sd.categoryLabel = isLetterSub ? fmt::fingerForKey(static_cast<unsigned char>(r.key[0]), scope.layout)
                                       : fmt::category(core::KeyboardLayout::bigramCategory(r.key[0], r.key[1], scope.layout));
      scatterData.push_back(std::move(sd));
    }
    markTopImpact(scatterData, 3);

    minBigramLabel_->setVisible(!own && !isLetterSub);
    minBigramNSpin_->setVisible(!own && !isLetterSub);
    v3HideLowSampleCheck_->setVisible(own);  // The built-in deck has minimums of its own.
    const QString subtitle = L("Time vs. similar × error rate", "比同类耗时 × 出错率");
    if (v3ScatterSubtitle_) {
      v3ScatterSubtitle_->setText(
          totalEligible > kScatterCap && !v3ScatterShowAll_
              ? L("%1 · %2 costliest and current focus", "%1 · 只显示最拖慢的 %2 项和当前重点").arg(subtitle).arg(kScatterCap)
              : subtitle);
    }
    if (v3ScatterTopToggleBtn_) {
      v3ScatterTopToggleBtn_->setVisible(totalEligible > kScatterCap);
      v3ScatterTopToggleBtn_->setText(
          v3ScatterShowAll_ ? L("Top %1 only", "仅看 Top %1").arg(kScatterCap)
                            : L("Show all (%1)", "查看全部 (%1)").arg(totalEligible));
    }
    v3Scatter_->setData(scatterData, QString(), !manualSet.empty());
  }

  // Fast path: focusOnly updates only focus bar, scatter highlights, and Col 7 cells — never rebuilds table or resets scroll!
  if (focusOnly) {
    updateV3FocusCells(track, subMode, manualSet);
    return;
  }

  // 3. Full rebuild of the 8-column rich interactive diagnostics table
  if (v3TableTitle_) {
    v3TableTitle_->setText(L("Diagnostic breakdown (%1)", "诊断明细（%1 项）").arg(rows.size()));
  }

  const auto& pal = ThemeManager::instance().palette();
  const QString lowSampleTip = L("Few samples (<5) — interpret with caution", "样本较少（< 5），仅供参考");

  {
    const QSignalBlocker hdrBlock(v3WeaknessTable_->horizontalHeader());
    v3WeaknessTable_->setSortingEnabled(false);
    v3WeaknessTable_->clear();
    v3WeaknessTable_->setColumnCount(8);
    v3WeaknessTable_->setHorizontalHeaderLabels({
        track == v3::Track::Keys ? L("Keys", "键位") : weaknessSubBtns_[static_cast<std::size_t>(subTab)]->text(),
        L("Samples", "样本"),
        L("Time", "耗时"),
        L("vs. similar", "比同类"),
        L("Errors", "出错率"),
        track == v3::Track::Keys ? L("Extra per key", "每键多花")
        : track == v3::Track::En ? L("Per 1k words", "每千词多花")
        : track == v3::Track::Code ? L("Per 1k chars", "每千字符多花") : L("Per 1k chars", "每千字多花"),
        L("Status", "状态"),
        L("Focus", "专练"),
    });
    v3WeaknessTable_->setRowCount(static_cast<int>(rows.size()));

    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      const auto& r = rows[static_cast<std::size_t>(i)];
      const bool lowSample = (r.causal.rawAttempts < 5);

      // Col 0: Unit
      auto* kItem = NumericTableItem::makeText(r.label, r.label);
      kItem->setData(kKeyIdRole, QString::fromStdString(r.key));
      kItem->setFont(ThemeManager::monoFont(12, QFont::Bold));

      // Col 1: Samples
      auto* nItem = new NumericTableItem(QString::number(r.causal.rawAttempts),
                                         static_cast<double>(r.causal.rawAttempts));

      // Col 2: Avg time
      const bool hasPred = r.causal.hasSamples && r.causal.predicted > 0.0;
      auto* avgItem = new NumericTableItem(
          hasPred ? QStringLiteral("%1 ms").arg(std::round(r.causal.predicted), 0, 'f', 0) : QStringLiteral("—"),
          hasPred ? r.causal.predicted : 0.0, !hasPred);

      // Col 3: vs Baseline (inline bar; negative values get 0.0 fraction -> no filled bar)
      auto* deltaItem = new NumericTableItem(r.compared ? fmtSignedMs(r.causal.latencyDeltaMs) : QStringLiteral("—"),
                                             r.causal.latencyDeltaMs, !r.compared);

      // Col 4: Error rate
      const double errRate = r.causal.attempts > 0.0 ? (r.causal.errors / r.causal.attempts) : 0.0;
      auto* errItem = new NumericTableItem(fmtPct(errRate), errRate);

      // Col 5: Saved per 1k (eliminate walls of "0.0 s")
      const double impSec = fmt::savedValue(r.causal.savedSecPerK, track);
      QString impText;
      bool impNull = false;
      if (track == v3::Track::Keys ? impSec < 0.5 : impSec <= 0.0) {
        impText = QStringLiteral("—");
        impNull = true;
      } else if (track == v3::Track::Keys) {
        impText = QStringLiteral("%1 ms").arg(impSec, 0, 'f', 0);
      } else {
        impText = fmt::savedSeconds(impSec) + QStringLiteral(" s");
      }
      auto* impItem = new NumericTableItem(impText, impNull ? 0.0 : impSec, impNull);

      // Col 6: Status from the full history, plus the Shuangpin hint level L0-L3
      const auto& state = r.state;
      QString stStr = state ? fmt::focusStateFull(*state, r.checks) : QStringLiteral("—");
      if (r.fadeLevel) {
        const QString lvl = QStringLiteral("L%1").arg(std::clamp(*r.fadeLevel, 0, 3));
        stStr = !state ? lvl : (stStr + QStringLiteral(" · ") + lvl);
      }
      auto* stItem = NumericTableItem::makeText(stStr, stStr);
      stItem->setData(kV3StatusRole, state ? static_cast<int>(*state) : -1);
      if (state) stItem->setToolTip(fmt::focusStateTip(*state, r.checks));

      v3WeaknessTable_->setItem(i, 0, kItem);
      v3WeaknessTable_->setItem(i, 1, nItem);
      v3WeaknessTable_->setItem(i, 2, avgItem);
      v3WeaknessTable_->setItem(i, 3, deltaItem);
      v3WeaknessTable_->setItem(i, 4, errItem);
      v3WeaknessTable_->setItem(i, 5, impItem);
      v3WeaknessTable_->setItem(i, 6, stItem);

      if (lowSample) {
        for (int c = 0; c < 7; ++c) {
          if (auto* it = v3WeaknessTable_->item(i, c)) {
            it->setForeground(pal.textMuted);
            it->setData(kV3LowSampleRole, true);
            it->setToolTip(it->toolTip().isEmpty() ? lowSampleTip : it->toolTip() + QLatin1Char('\n') + lowSampleTip);
          }
        }
      }
    }

    setBarFractions(v3WeaknessTable_, {3, 4, 5});
    updateV3FocusCells(track, subMode, manualSet);
    v3WeaknessTable_->setColumnHidden(kV3FocusColumn, isShiftSub);

    const int effectiveSortCol = (isShiftSub && v3SortCol_ == kV3FocusColumn) ? 5 : std::clamp(v3SortCol_, 0, 7);
    v3WeaknessTable_->setSortingEnabled(true);
    v3WeaknessTable_->sortByColumn(effectiveSortCol, v3SortOrder_);
  }

  fitV3WeaknessColumns(v3WeaknessTable_, isShiftSub);
  applyV3RowLimit();
  updateScatterHeights();
}

void StatsView::rebuildV3FocusBar(v3::Track track, int subTab, const core::ScopeKey& scope,
                                  const std::vector<std::string>& recommended) {
  if (!v3FocusChipsHost_ || !v3ShiftNoticeLabel_) return;
  const bool isShiftSub = (track == v3::Track::Code && subTab == 2);
  v3FocusChipsHost_->setVisible(!isShiftSub);
  v3ShiftNoticeLabel_->setVisible(isShiftSub);
  if (isShiftSub) return;

  auto* lay = qobject_cast<QHBoxLayout*>(v3FocusChipsHost_->layout());
  if (!lay) return;
  while (QLayoutItem* item = lay->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }

  const bool isLetterSub = v3SubTabIsLetter(track, subTab);
  const core::Mode subMode = isLetterSub ? core::Mode::Letter : core::Mode::Bigram;
  const auto& manual = settings_.manualFor(scope, subMode);
  constexpr int kCapacity = 4;

  QString sharedPoolTag;
  QString otherSubTabName;
  if (track == v3::Track::ZhQuanpin && (subTab == 0 || subTab == 1)) {
    sharedPoolTag = L(" (keys + initials/finals)", "（键位+声韵共用）");
    otherSubTabName = (subTab == 0) ? L("Initials/Finals", "声韵") : L("Keys", "键位");
  } else if (track == v3::Track::ZhShuangpin && (subTab == 1 || subTab == 2)) {
    sharedPoolTag = L(" (in + cross-char)", "（字内+跨字共用）");
    otherSubTabName = (subTab == 1) ? L("Cross-char", "跨字连接") : L("In-syllable", "字内连接");
  }
  const auto addOtherTabNoteIfNeeded = [&](const std::vector<std::string>& items) {
    if (otherSubTabName.isEmpty() || items.empty()) return;
    const bool anyHere = std::any_of(items.begin(), items.end(), [&](const std::string& id) {
      return core::matchesWeaknessSubTab(track, subTab, id);
    });
    if (!anyHere) {
      auto* note = new QLabel(L("· all on %1 tab", "· 当前均在「%1」页").arg(otherSubTabName), v3FocusChipsHost_);
      note->setProperty("role", QStringLiteral("muted"));
      repolishWidget(note);
      lay->addWidget(note);
    }
  };

  if (manual.empty()) {
    if (recommended.empty()) {
      auto* hint = new QLabel(
          L("Click a dot or '+ Pin' to focus (max 4)", "单击散点或表格「+ 专练」指定重点（最多 4 项）"),
          v3FocusChipsHost_);
      hint->setProperty("role", QStringLiteral("muted"));
      repolishWidget(hint);
      lay->addWidget(hint);
      lay->addStretch(1);
      return;
    }
    auto* lbl = new QLabel(L("Auto focus%1", "自动推荐%1").arg(sharedPoolTag), v3FocusChipsHost_);
    lbl->setProperty("role", QStringLiteral("muted"));
    repolishWidget(lbl);
    lay->addWidget(lbl);

    for (const auto& id : recommended) {
      const QString key = QString::fromStdString(id);
      const QString label = fmt::v3UnitLabel(id, track);
      auto* chip = new QPushButton(label, v3FocusChipsHost_);
      chip->setProperty("variant", QStringLiteral("chip"));
      chip->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
      chip->setCursor(Qt::PointingHandCursor);
      chip->setFocusPolicy(Qt::NoFocus);
      chip->setMaximumHeight(24);
      chip->setToolTip(L("View details for %1", "查看 %1 详情").arg(label));
      repolishWidget(chip);
      connect(chip, &QPushButton::clicked, this, [this, key]() { openScopedDetail(key); });
      lay->addWidget(chip);
    }
    addOtherTabNoteIfNeeded(recommended);
    lay->addStretch(1);
    return;
  }

  auto* count = new QLabel(
      L("Pinned %1/%2%3", "手动专练 %1/%2%3").arg(manual.size()).arg(kCapacity).arg(sharedPoolTag),
      v3FocusChipsHost_);
  count->setProperty("role", QStringLiteral("muted"));
  repolishWidget(count);
  lay->addWidget(count);

  for (const auto& id : manual) {
    const QString key = QString::fromStdString(id);
    const QString label = fmt::v3UnitLabel(id, track);
    auto* chip = new QPushButton(QStringLiteral("%1 ×").arg(label), v3FocusChipsHost_);
    chip->setProperty("variant", QStringLiteral("chip"));
    chip->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setCheckable(true);
    chip->setChecked(true);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setMaximumHeight(24);
    chip->setToolTip(L("Unpin %1", "取消专练 %1").arg(label));
    repolishWidget(chip);
    connect(chip, &QPushButton::clicked, this,
            [this, isLetterSub, key, scope]() { emit toggleManualFocusRequested(isLetterSub, key, scope); });
    lay->addWidget(chip);
  }
  addOtherTabNoteIfNeeded(manual);

  auto* restoreBtn = new QPushButton(L("Auto", "恢复自动"), v3FocusChipsHost_);
  restoreBtn->setObjectName(QStringLiteral("v3RestoreAutoBtn"));
  restoreBtn->setProperty("variant", QStringLiteral("ghost"));
  restoreBtn->setCursor(Qt::PointingHandCursor);
  restoreBtn->setFocusPolicy(Qt::NoFocus);
  restoreBtn->setMaximumHeight(24);
  restoreBtn->setToolTip(L("Unpin all and let WeakKey pick again", "清除全部手动专练，恢复自动推荐"));
  repolishWidget(restoreBtn);
  connect(restoreBtn, &QPushButton::clicked, this,
          [this, isLetterSub, scope]() { emit clearManualFocusRequested(isLetterSub, scope); });
  lay->addWidget(restoreBtn);
  lay->addStretch(1);
}

void StatsView::updateV3FocusCells(v3::Track track, core::Mode subMode,
                                   const std::unordered_set<std::string>& manual) {
  if (!v3WeaknessTable_ || v3WeaknessTable_->columnCount() <= kV3FocusColumn) return;
  const bool sorting = v3WeaknessTable_->isSortingEnabled() &&
                       v3WeaknessTable_->horizontalHeader()->sortIndicatorSection() == kV3FocusColumn;
  if (sorting) v3WeaknessTable_->setSortingEnabled(false);
  const std::string_view trackStr = v3::toString(track);
  for (int row = 0; row < v3WeaknessTable_->rowCount(); ++row) {
    const auto* keyItem = v3WeaknessTable_->item(row, 0);
    if (!keyItem) continue;
    const QString key = keyItem->data(kKeyIdRole).toString();
    const std::string keyStd = key.toStdString();
    const bool canPin = core::validFocus(trackStr, subMode, keyStd);
    const bool pinned = canPin && manual.contains(keyStd);
    const auto* prev = v3WeaknessTable_->item(row, kV3FocusColumn);
    if (prev && prev->data(kV3CanPinRole).toBool() == canPin && prev->data(kSortValueRole).toBool() == pinned) {
      continue;
    }
    const QString label = keyItem->text();
    auto* item = new NumericTableItem(
        canPin ? (pinned ? L("Pinned ×", "已选 ×") : L("+ Pin", "+ 专练")) : QStringLiteral("—"),
        pinned ? 1.0 : 0.0, !canPin);
    item->setData(kV3CanPinRole, canPin);
    if (canPin) {
      item->setToolTip((pinned ? L("Unpin %1", "取消专练 %1") : L("Pin %1", "专练 %1")).arg(label));
    }
    v3WeaknessTable_->setItem(row, kV3FocusColumn, item);
  }
  if (sorting) v3WeaknessTable_->setSortingEnabled(true);
}

}  // namespace weakkey::ui
