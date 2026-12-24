#include "ui/views/stats_view.hpp"
#include "ui/views/stats_view_parts.hpp"

#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/records_table_model.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>

namespace weakkey::ui {

using namespace stats;

namespace {

// Pages that manage their own scrolling (trend chart, records table) share the same gutter.
QWidget* wrapInGutter(QWidget* parent, QWidget* card) {
  auto* page = new QWidget(parent);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(0, 0, kPageGutter, 0);
  lay->setSpacing(0);
  lay->addWidget(card);
  return page;
}

}  // namespace

// Tab 1 · Trend: fills the whole viewport (no outer scroll) so wheel zoom / swipe / pan / pin
// never fight a scroll area.
QWidget* StatsView::buildTrendPage() {
  QVBoxLayout* trLayout = nullptr;
  auto* trendTab = makeCard(pages_, &trLayout);
  auto* trTop = new QHBoxLayout();
  trTop->setSpacing(8);
  const auto segments = [trendTab, trTop](int count) {
    auto* frame = new QFrame(trendTab);
    frame->setProperty("segmented", true);
    frame->setFixedHeight(kFilterBarH);
    auto* layout = new QHBoxLayout(frame);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* group = new QButtonGroup(frame);
    for (int index = 0; index < count; ++index) {
      auto* button = new QPushButton(frame);
      button->setCursor(Qt::PointingHandCursor);
      button->setCheckable(true);
      button->setChecked(index == 0);
      button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
      group->addButton(button, index);
      layout->addWidget(button);
    }
    trTop->addWidget(frame);
    return group;
  };
  trendMetricGroup_ = segments(4);
  trendBasisGroup_ = segments(2);
  trTop->addSpacing(4);
  trendHintLabel_ = new ElidedLabel(trendTab);
  trendHintLabel_->setProperty("role", QStringLiteral("muted"));
  trendHintLabel_->setMinimumWidth(0);
  trendHintLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  repolishWidget(trendHintLabel_);
  trTop->addWidget(trendHintLabel_, 1);
  trendRangeLabel_ = new ElidedLabel(trendTab);
  trendRangeLabel_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
  trendRangeLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(trendRangeLabel_);
  trTop->addWidget(trendRangeLabel_);
  trendResetZoomBtn_ = new QPushButton(trendTab);
  trendResetZoomBtn_->setProperty("variant", QStringLiteral("ghost"));
  trendResetZoomBtn_->setCursor(Qt::PointingHandCursor);
  trendResetZoomBtn_->setMaximumHeight(kFilterBarH);
  trendResetZoomBtn_->setObjectName(QStringLiteral("trendResetZoom"));
  trendResetZoomBtn_->hide();  // only offered while zoomed
  repolishWidget(trendResetZoomBtn_);
  trTop->addWidget(trendResetZoomBtn_);
  trendSourceCombo_ = new QComboBox(trendTab);
  trendSourceCombo_->setObjectName(QStringLiteral("trendSourceCombo"));
  for (const char* m : {"all", "letter", "bigram", "affix", "test", "custom"}) {
    trendSourceCombo_->addItem(QString(), QString::fromLatin1(m));
  }
  trTop->addWidget(trendSourceCombo_);
  trLayout->addLayout(trTop);

  trendChart_ = new TrendChartWidget(trendTab);
  trendChart_->setMinimumHeight(260);
  trLayout->addWidget(trendChart_, 1);
  return wrapInGutter(pages_, trendTab);
}

QWidget* StatsView::buildRecordsPage() {
  QVBoxLayout* recLayout = nullptr;
  auto* recordsTab = makeCard(pages_, &recLayout);
  auto* recTop = new QHBoxLayout();
  recTop->setContentsMargins(0, 0, 0, 0);
  recTop->setSpacing(8);
  recTop->addStretch(1);
  recordsSourceCombo_ = new QComboBox(recordsTab);
  recordsSourceCombo_->setObjectName(QStringLiteral("recordsSourceCombo"));
  for (const char* m : {"all", "letter", "bigram", "affix", "test", "custom"}) {
    recordsSourceCombo_->addItem(QString(), QString::fromLatin1(m));
  }
  recTop->addWidget(recordsSourceCombo_);
  recLayout->addLayout(recTop);

  recordsTable_ = new QTableView(recordsTab);
  recordsModel_ = new RecordsTableModel(recordsTable_);
  recordsTable_->setModel(recordsModel_);
  configureDataTable(recordsTable_);
  recordsTable_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  auto* vertical = recordsTable_->verticalHeader();
  vertical->setSectionResizeMode(QHeaderView::Fixed);
  vertical->setMinimumSectionSize(tokens::kRecordRowHeight);
  vertical->setDefaultSectionSize(tokens::kRecordRowHeight);
  auto* horizontal = recordsTable_->horizontalHeader();
  horizontal->setStretchLastSection(false);
  horizontal->setMinimumSectionSize(64);
  horizontal->setSectionResizeMode(0, QHeaderView::Fixed);
  horizontal->resizeSection(0, 158);
  horizontal->setSectionResizeMode(1, QHeaderView::Fixed);
  horizontal->resizeSection(1, 102);
  horizontal->setSectionResizeMode(2, QHeaderView::Stretch);
  horizontal->setSectionResizeMode(3, QHeaderView::Fixed);
  horizontal->resizeSection(3, 102);
  horizontal->setSectionResizeMode(4, QHeaderView::Fixed);
  horizontal->resizeSection(4, 72);
  horizontal->setSectionResizeMode(5, QHeaderView::Fixed);
  horizontal->resizeSection(5, 136);
  horizontal->setSectionResizeMode(6, QHeaderView::Fixed);
  horizontal->resizeSection(6, 92);
  recordsTable_->setProperty("clickableRows", true);
  repolishWidget(recordsTable_);
  recordsTable_->setContextMenuPolicy(Qt::DefaultContextMenu);
  recordsTable_->installEventFilter(this);
  recordsTable_->viewport()->installEventFilter(this);
  recLayout->addWidget(recordsTable_, 1);

  auto* actionRow = new QHBoxLayout();
  actionRow->setSpacing(6);
  recordReplayBtn_ = new QPushButton(recordsTab);
  recordDrillBtn_ = new QPushButton(recordsTab);
  recordDeleteBtn_ = new QPushButton(recordsTab);
  for (QPushButton* b : {recordReplayBtn_, recordDrillBtn_, recordDeleteBtn_}) {
    b->setProperty("variant", QStringLiteral("ghost"));
    b->setCursor(Qt::PointingHandCursor);
    b->setEnabled(false);
    repolishWidget(b);
    actionRow->addWidget(b);
  }
  recordsHint_ = new ElidedLabel(recordsTab);
  recordsHint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  recordsHint_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(recordsHint_);
  actionRow->addSpacing(6);
  actionRow->addWidget(recordsHint_, 1);
  recordsCountLabel_ = new QLabel(recordsTab);
  recordsCountLabel_->setProperty("role", QStringLiteral("muted"));
  actionRow->addWidget(recordsCountLabel_);
  recLayout->addLayout(actionRow);
  return wrapInGutter(pages_, recordsTab);
}

void StatsView::jumpToRecord(const QString& sessionId) {
  selectTab(4, /*silent=*/false);
  const int row = recordsModel_->rowForId(sessionId);
  if (row < 0) return;
  recordsTable_->selectRow(row);
  recordsTable_->scrollTo(recordsModel_->index(row, 0), QAbstractItemView::PositionAtCenter);
}

void StatsView::updateTrendHint() {
  if (trendHintLabel_) {
    const QString fullHint = TrendChartWidget::interactionHint();
    const QString shortHint = L("Pinch or scroll to zoom · Drag to pan", "捏合或滚轮缩放 · 拖拽平移");
    trendHintLabel_->setText(shortHint);
    trendHintLabel_->setToolTip(fullHint);
  }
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
  return rows.front().data(Qt::UserRole).toString();
}

void StatsView::updateRecordActions() {
  bool hasDrill = false;
  const auto selected = recordsTable_->selectionModel()->selectedRows();
  const QString id = selected.isEmpty() ? QString() : selected.front().data(Qt::UserRole).toString();
  const auto it=std::find_if(cachedFiltered_.begin(),cachedFiltered_.end(),
      [&](const auto& s){return s.id==id.toStdString();});
  if (!id.isEmpty() && it!=cachedFiltered_.end()) {
    const auto& session=*it;
    const auto summary = summaries_.find(session.id);
    if (session.mode != core::Mode::Custom && session.mode != core::Mode::Affix && summary != summaries_.end()) {
      const std::string recTrack = session.track.empty() ? "en" : session.track;
      if (recTrack == "en" && !session.bankId) {
        hasDrill = !core::MetricsEngine::extractDrillWords(session, summary->second).empty();
      } else {
        hasDrill = !core::generateDrillV3(session, summary->second).drillWords.empty();
      }
    }
  }
  recordReplayBtn_->setEnabled(!id.isEmpty());
  recordDrillBtn_->setVisible(hasDrill);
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
  const v3::Track delTr = v3::parseTrack(rec->track).value_or(v3::Track::En);
  const QString delUnit = v3::capabilities(delTr).isChinese
                              ? L("CPM", "字/分")
                              : (delTr == v3::Track::Code ? L("CPM", "字符/分") : QStringLiteral("WPM"));
  box.setInformativeText(
      L("%1 · %2 · %3 %4 · accuracy %5\nThis can't be undone.", "%1 · %2 · %3 %4 · 准确率 %5\n删除后无法恢复。")
          .arg(QDateTime::fromMSecsSinceEpoch(rec->startedAtMs).toString(QStringLiteral("yyyy-MM-dd HH:mm")),
               fmt::modeForTrack(rec->mode, delTr), QString::number(m.speed, 'f', 1), delUnit, fmtPct(m.acc)));
  QPushButton* cancelBtn = box.addButton(L("Cancel", "取消"), QMessageBox::RejectRole);
  QPushButton* confirmBtn = box.addButton(L("Delete", "确认删除"), QMessageBox::DestructiveRole);
  confirmBtn->setProperty("variant", QStringLiteral("danger"));
  repolishWidget(confirmBtn);
  box.setDefaultButton(cancelBtn);
  box.setEscapeButton(cancelBtn);
  box.exec();
  if (box.clickedButton() == confirmBtn) {
    emit deleteSessionRequested(recId);
  }
}

void StatsView::populateTrendTab(const std::vector<core::SessionRecord>& filtered) {
  const auto modeFiltered = applyStatsModeFilter(filtered);
  bool allZh = !modeFiltered.empty();
  bool allCode = !modeFiltered.empty();
  bool allEn = !modeFiltered.empty();
  if (!modeFiltered.empty()) {
    for (const auto& s : modeFiltered) {
      const v3::Track tr = v3::parseTrack(s.track).value_or(v3::Track::En);
      if (!v3::capabilities(tr).isChinese) allZh = false;
      if (tr != v3::Track::Code) allCode = false;
      if (v3::capabilities(tr).speedUnit != v3::SpeedUnit::Wpm) allEn = false;
    }
  } else {
    const v3::Track eff = effectiveStatsTrack();
    allZh = v3::capabilities(eff).isChinese;
    allCode = (eff == v3::Track::Code);
    allEn = v3::capabilities(eff).speedUnit == v3::SpeedUnit::Wpm;
  }
  const QString speedUnit = allZh ? L("CPM", "字/分")
                          : allCode ? L("CPM", "字符/分")
                          : allEn ? QStringLiteral("WPM")
                                  : L("Speed", "速度");
  if (trendMetricGroup_ && trendMetricGroup_->button(0)) {
    trendMetricGroup_->button(0)->setText(allZh ? L("CPM", "字/分 (CPM)")
                                        : allCode ? L("CPM", "字符/分 (CPM)")
                                        : allEn ? QStringLiteral("WPM")
                                                : L("Speed", "速度"));
  }
  trendChart_->setSpeedUnit(speedUnit);

  auto bankDisplayName = [this](const core::SessionRecord& row) -> QString {
    const auto& bankId=row.bankId;
    if (!bankId || bankId->empty()) return {};
    for (const auto& b : wordBanks_) {
      if (core::bankKey(b)==core::bankKey(row)) return QString::fromStdString(b.name);
    }
    return QString::fromStdString(*bankId);
  };

  std::vector<TrendPoint> pts;
  pts.reserve(modeFiltered.size());
  for (const auto& s : modeFiltered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    const v3::Track tr = v3::parseTrack(s.track).value_or(v3::Track::En);
    const bool isCpm = v3::capabilities(tr).speedUnit != v3::SpeedUnit::Wpm;
    TrendPoint tp;
    tp.sessionId = QString::fromStdString(s.id);
    tp.startedAtMs = s.startedAtMs;
    tp.wpm = isCpm ? it->second.speed : it->second.wpm;
    tp.pointSpeedUnit = v3::capabilities(tr).isChinese
                            ? L("CPM", "字/分")
                            : (tr == v3::Track::Code ? L("CPM", "字符/分") : QStringLiteral("WPM"));
    tp.accPct = it->second.acc * 100.0;
    tp.rhythmIqrPct = it->second.rhythmIqr * 100.0;
    if(it->second.hasProbe) tp.probeWpm=it->second.probeSpeed;
    if (it->second.hasProbe && it->second.probeAcc) {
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
        focusList.push_back(fmt::v3UnitLabel(f,tr));
      }
      tp.focusSummary = focusList.join(QStringLiteral(" · "));
    }
    if (s.pace && std::isfinite(*s.pace)) tp.pace = fmt::paceText(*s.pace, s);
    tp.modeLabel = fmt::modeForTrack(s.mode, tr);
    QStringList ctxParts;
    ctxParts << trackLabel(tr);
    if (tr == v3::Track::Keys) {
      ctxParts << schemeLabel(v3::parseSchemeId(s.schemeId).value_or(v3::SchemeId::KeysRandom));
    } else if (tr == v3::Track::ZhShuangpin && !s.schemeId.empty()) {
      ctxParts << QString::fromStdString(s.schemeId);
    }
    if (const QString bn = bankDisplayName(s); !bn.isEmpty()) {
      ctxParts << bn;
    }
    tp.contextLabel = ctxParts.join(QStringLiteral(" · "));
    tp.drill = s.drill;
    pts.push_back(std::move(tp));
  }

  const auto metric = static_cast<TrendChartWidget::Metric>(trendMetricGroup_->checkedId());
  trendChart_->setMetric(metric);
  if (metric == TrendChartWidget::Metric::Accuracy) {
    const int target = settings_.targetFor(std::string(v3::toString(effectiveStatsTrack())));
    trendChart_->setTargetLine(static_cast<double>(target), L("Target %1%", "目标 %1%").arg(target));
  } else {
    trendChart_->setTargetLine(std::nullopt);
  }
  trendChart_->setPoints(pts);
}

void StatsView::populateRecordsTab(const std::vector<core::SessionRecord>& filtered) {
  const auto modeFiltered = applyStatsModeFilter(filtered);
  const QString selected = selectedRecordId();
  const int oldRow = recordsTable_->currentIndex().row();
  auto* scroll = recordsTable_->verticalScrollBar();
  const int position = resetRecordScroll_ ? 0 : scroll->value();
  recordsModel_->setSessions(modeFiltered, summaries_);
  const int total = recordsModel_->rowCount();
  recordsCountLabel_->setText(I18n::instance().isChinese() ? QStringLiteral("共 %1 组").arg(total) : sessionsText(total));
  int row = recordsModel_->rowForId(selected);
  if (row < 0 && !resetRecordScroll_ && !selected.isEmpty()) row = std::min(oldRow, total - 1);
  if (row >= 0) recordsTable_->selectRow(row);
  recordsTable_->doItemsLayout();
  scroll->setValue(position);
  resetRecordScroll_ = false;
  updateRecordActions();
}

}  // namespace weakkey::ui
