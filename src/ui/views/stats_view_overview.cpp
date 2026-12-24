#include "ui/views/stats_view.hpp"
#include "ui/views/stats_view_parts.hpp"

#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/metric_tile.hpp"

#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_set>

namespace weakkey::ui {

using namespace stats;

namespace {

QString htmlEsc(const QString& s) {
  return s.toHtmlEscaped();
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

QString focusStatePillHtml(core::FocusState st, const ThemePalette& pal) {
  switch (st) {
    case core::FocusState::Active:
      return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>%2</span>")
          .arg(pal.accent.name(), L("Practicing", "练习中"));
    case core::FocusState::Done:
      return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>&#10003;&nbsp;%2</span>")
          .arg(pal.ok.name(), L("Mastered", "已攻克"));
    case core::FocusState::Rest:
      return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>%2</span>")
          .arg(pal.text2.name(), L("Retest", "待复测"));
    case core::FocusState::Past:
      break;
  }
  return QStringLiteral("<span style='color:%1;font-size:11px;'>%2</span>")
      .arg(pal.textMuted.name(), L("Past", "以前练过"));
}

// Compact wrapping flow layout for clickable focus progress keycap chips.
class ChipFlowLayout final : public QLayout {
 public:
  explicit ChipFlowLayout(QWidget* parent = nullptr, int hSpace = 6, int vSpace = 6)
      : QLayout(parent), hSpace_(hSpace), vSpace_(vSpace) {
    setContentsMargins(0, 0, 0, 0);
  }
  ~ChipFlowLayout() override {
    while (QLayoutItem* item = takeAt(0)) delete item;
  }

  void addItem(QLayoutItem* item) override { items_.push_back(item); }
  int count() const override { return static_cast<int>(items_.size()); }
  QLayoutItem* itemAt(int index) const override {
    return (index >= 0 && index < count()) ? items_[static_cast<std::size_t>(index)] : nullptr;
  }
  QLayoutItem* takeAt(int index) override {
    if (index < 0 || index >= count()) return nullptr;
    auto it = items_.begin() + index;
    QLayoutItem* item = *it;
    items_.erase(it);
    return item;
  }
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
  void setGeometry(const QRect& rect) override {
    QLayout::setGeometry(rect);
    doLayout(rect, false);
  }
  QSize sizeHint() const override { return minimumSize(); }
  QSize minimumSize() const override {
    QSize sz;
    for (QLayoutItem* item : items_) sz = sz.expandedTo(item->minimumSize());
    const QMargins m = contentsMargins();
    sz += QSize(m.left() + m.right(), m.top() + m.bottom());
    return sz;
  }

 private:
  int doLayout(const QRect& rect, bool testOnly) const {
    const QMargins m = contentsMargins();
    const QRect eff = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = eff.x();
    int y = eff.y();
    int lineH = 0;
    for (QLayoutItem* item : items_) {
      const QSize hint = item->sizeHint();
      int nextX = x + hint.width() + hSpace_;
      if (nextX - hSpace_ > eff.right() + 1 && lineH > 0) {
        x = eff.x();
        y += lineH + vSpace_;
        nextX = x + hint.width() + hSpace_;
        lineH = 0;
      }
      if (!testOnly) item->setGeometry(QRect(QPoint(x, y), hint));
      x = nextX;
      lineH = std::max(lineH, hint.height());
    }
    return y + lineH - rect.y() + m.bottom();
  }

  std::vector<QLayoutItem*> items_;
  int hSpace_ = 6;
  int vSpace_ = 6;
};

struct FocusProgressEntry {
  QString key;
  QString label;
  QString deltaText;
  core::FocusState state = core::FocusState::Past;
};

class FocusKeyChipWidget final : public QWidget {
 public:
  FocusKeyChipWidget(const QString& keyText, const QString& deltaText, core::FocusState /*state*/,
                     std::function<void()> onClick, QWidget* parent = nullptr)
      : QWidget(parent),
        keyText_(keyText),
        deltaText_(deltaText),
        onClick_(std::move(onClick)) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setMouseTracking(true);
    setFixedHeight(22);
    recalcWidth();
  }

  QSize sizeHint() const override { return QSize(widthHint_, 22); }
  QSize minimumSizeHint() const override { return sizeHint(); }

 protected:
  void enterEvent(QEnterEvent* event) override {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
  }
  void leaveEvent(QEvent* event) override {
    hovered_ = false;
    pressed_ = false;
    update();
    QWidget::leaveEvent(event);
  }
  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      pressed_ = true;
      update();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton && pressed_) {
      pressed_ = false;
      const bool inside = rect().contains(event->pos());
      update();
      if (inside && onClick_) onClick_();
      event->accept();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

  void paintEvent(QPaintEvent* /*event*/) override {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (hovered_ || pressed_) {
      p.setPen(Qt::NoPen);
      p.setBrush(pressed_ ? pal.pill : pal.surfaceAlt);
      p.drawRoundedRect(QRectF(rect()), 4.0, 4.0);
    }

    const QFont kf = ThemeManager::monoFont(12, QFont::Bold);
    const QFontMetricsF kfm(kf);
    const qreal kw = kfm.horizontalAdvance(keyText_);

    p.setFont(kf);
    p.setPen(pal.text);
    p.drawText(QRectF(4.0, 0.0, kw + 2.0, height()), Qt::AlignLeft | Qt::AlignVCenter, keyText_);

    if (!deltaText_.isEmpty()) {
      QFont df = font();
      df.setPixelSize(11);
      df.setWeight(QFont::Normal);
      p.setFont(df);
      p.setPen(pal.textMuted);
      const qreal dx = 4.0 + kw + 4.0;
      p.drawText(QRectF(dx, 0.0, width() - dx - 4.0, height()), Qt::AlignLeft | Qt::AlignVCenter, deltaText_);
    }
  }

 private:
  void recalcWidth() {
    const QFont kf = ThemeManager::monoFont(12, QFont::Bold);
    QFont df = font();
    df.setPixelSize(11);
    const int kw = static_cast<int>(std::ceil(QFontMetricsF(kf).horizontalAdvance(keyText_)));
    const int dw = deltaText_.isEmpty() ? 0 : static_cast<int>(std::ceil(QFontMetricsF(df).horizontalAdvance(deltaText_)));
    widthHint_ = 4 + kw + (dw > 0 ? 4 + dw : 0) + 5;
    setFixedWidth(widthHint_);
  }

  QString keyText_;
  QString deltaText_;
  std::function<void()> onClick_;
  int widthHint_ = 52;
  bool hovered_ = false;
  bool pressed_ = false;
};

}  // namespace

class FocusProgressGroupWidget final : public QWidget {
 public:
  explicit FocusProgressGroupWidget(QWidget* parent = nullptr) : QWidget(parent) {
    root_ = new QVBoxLayout(this);
    root_->setContentsMargins(0, 0, 0, 0);
    root_->setSpacing(6);
  }

  void setEntries(const QString& title,
                  const std::vector<FocusProgressEntry>& entries,
                  const std::function<void(const QString&)>& onOpen) {
    while (QLayoutItem* item = root_->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->setParent(nullptr);
        w->deleteLater();
      }
      delete item;
    }

    const auto& pal = ThemeManager::instance().palette();
    auto* hdr = new QLabel(title, this);
    hdr->setStyleSheet(
        QStringLiteral("QLabel { color: %1; font-size: 12.5px; font-weight: 600; padding-bottom: 2px; background: transparent; }")
            .arg(pal.text.name()));
    root_->addWidget(hdr);

    const core::FocusState order[] = {
        core::FocusState::Active, core::FocusState::Done, core::FocusState::Rest, core::FocusState::Past};
    constexpr std::size_t kMaxChipsPerRow = 6;
    int addedRows = 0;

    for (auto st : order) {
      std::vector<FocusProgressEntry> items;
      for (const auto& entry : entries) {
        if (entry.state == st) items.push_back(entry);
      }
      if (items.empty()) continue;

      if (addedRows > 0) {
        auto* div = new QFrame(this);
        div->setFrameShape(QFrame::HLine);
        div->setFixedHeight(1);
        div->setStyleSheet(QStringLiteral("QFrame { background: %1; border: none; }").arg(pal.hair.name()));
        root_->addWidget(div);
      }

      auto* rowWidget = new QWidget(this);
      auto* rowLay = new QHBoxLayout(rowWidget);
      rowLay->setContentsMargins(0, 2, 0, 2);
      rowLay->setSpacing(10);

      QString pillText;
      QString pillBgCss = QStringLiteral("transparent");
      QColor pillFg = pal.textMuted;
      int pillWeight = 600;
      switch (st) {
        case core::FocusState::Active:
          pillText = L("Practicing", "练习中");
          pillBgCss = ThemeManager::blendOver(pal.accentSoft, pal.surface).name();
          pillFg = pal.accent;
          break;
        case core::FocusState::Done:
          pillText = L("Mastered", "已攻克");
          pillBgCss = ThemeManager::blendOver(pal.okSoft, pal.surface).name();
          pillFg = pal.ok;
          break;
        case core::FocusState::Rest:
          pillText = L("Retest", "待复测");
          pillBgCss = pal.pill.name();
          pillFg = pal.text2;
          break;
        case core::FocusState::Past:
          pillText = L("Past", "以前练过");
          pillBgCss = QStringLiteral("transparent");
          pillFg = pal.textMuted;
          pillWeight = 500;
          break;
      }

      const int badgeW = I18n::instance().isChinese() ? 60 : 72;
      auto* pillHost = new QWidget(rowWidget);
      pillHost->setFixedWidth(badgeW + 4);
      auto* pillHostLay = new QVBoxLayout(pillHost);
      pillHostLay->setContentsMargins(0, 1, 0, 0);
      pillHostLay->setSpacing(0);
      auto* pillLbl = new QLabel(pillText, pillHost);
      pillLbl->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
      pillLbl->setFixedSize(badgeW, 20);
      pillLbl->setStyleSheet(
          QStringLiteral("QLabel { background: %1; color: %2; border: none; border-radius: 4px; "
                         "padding: 0px 6px; font-size: 11px; font-weight: %3; }")
              .arg(pillBgCss, pillFg.name())
              .arg(pillWeight));
      pillHostLay->addWidget(pillLbl, 0, Qt::AlignLeft | Qt::AlignTop);
      pillHostLay->addStretch(1);
      rowLay->addWidget(pillHost, 0, Qt::AlignTop);

      auto* chipsHost = new QWidget(rowWidget);
      auto* flow = new ChipFlowLayout(chipsHost, 8, 4);
      const std::size_t shown = std::min(kMaxChipsPerRow, items.size());
      for (std::size_t i = 0; i < shown; ++i) {
        const auto& item = items[i];
        const QString keyCopy = item.key;
        auto* chip = new FocusKeyChipWidget(
            item.label, item.deltaText, st,
            [onOpen, keyCopy]() {
              if (onOpen) onOpen(keyCopy);
            },
            chipsHost);
        flow->addWidget(chip);
      }
      if (items.size() > kMaxChipsPerRow) {
        auto* more = new QLabel(QStringLiteral("+%1").arg(items.size() - kMaxChipsPerRow), chipsHost);
        more->setFixedHeight(22);
        more->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        more->setStyleSheet(
            QStringLiteral("QLabel { color: %1; font-size: 11px; padding: 0px 4px; background: transparent; }")
                .arg(pal.textMuted.name()));
        QStringList allTip;
        allTip.reserve(static_cast<qsizetype>(items.size()));
        for (const auto& item : items) {
          allTip << (item.deltaText.isEmpty() ? item.label : QStringLiteral("%1 %2").arg(item.label, item.deltaText));
        }
        more->setToolTip(allTip.join(L(", ", "、")));
        flow->addWidget(more);
      }
      rowLay->addWidget(chipsHost, 1);
      root_->addWidget(rowWidget);
      ++addedRows;
    }

    if (addedRows == 0) {
      auto* empty = new QLabel(L("No focus practiced in this scope yet", "当前维度还没有练习过重点"), this);
      empty->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; padding: 2px 0; background: transparent; }")
                               .arg(pal.textMuted.name()));
      root_->addWidget(empty);
    }
    root_->addStretch(1);
  }

 private:
  QVBoxLayout* root_ = nullptr;
};

// Tab 0 · Overview: one natural scroll page (tiles + native rounded cards).
QWidget* StatsView::buildOverviewPage() {
  overviewStack_ = new QStackedWidget(pages_);

  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  auto* scroll = makeScrollPage(overviewStack_, &content, &lay);

  QVBoxLayout* metricsLayout = nullptr;
  auto* metricsCard = makeCard(content, &metricsLayout);
  auto* tileRow = new QHBoxLayout();
  tileRow->setSpacing(12);
  for (int i = 0; i < 5; ++i) {
    auto* tile = new MetricTile(QString(), metricsCard);
    tileRow->addWidget(tile, 1);
    overviewTiles_.push_back(tile);
  }
  metricsLayout->addLayout(tileRow);
  lay->addWidget(metricsCard);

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
  focusRow->setSpacing(24);
  focusLetterWidget_ = new FocusProgressGroupWidget(focusCard);
  focusBigramWidget_ = new FocusProgressGroupWidget(focusCard);
  focusRow->addWidget(focusLetterWidget_, 1);
  focusRow->addWidget(focusBigramWidget_, 1);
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

  crossTrackCard_ = new QFrame(content);
  crossTrackCard_->setObjectName(QStringLiteral("crossTrackStrip"));
  crossTrackCard_->setFrameShape(QFrame::NoFrame);
  crossTrackLayout_ = new QHBoxLayout(crossTrackCard_);
  crossTrackLayout_->setContentsMargins(2, 6, 2, 2);
  crossTrackLayout_->setSpacing(4);
  crossTrackTitle_ = nullptr;
  crossTrackBody_ = nullptr;
  crossTrackCard_->hide();
  lay->addWidget(crossTrackCard_);

  lay->addStretch(1);

  for (QLabel* l : {progressBody_, bnLetterBody_, bnLetterLink_, bnBigramBody_,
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
    if (cachedScopeTotal_ == 0) {
      emptyTitle_->setText(L("No rounds on this track yet", "当前轨道还没有练习记录"));
      emptyBody_->setText(L("Switch back to practice to start building stats for %1.",
                            "前往练习页面完成第一组 %1 练习，这里就会开始生成统计。")
                              .arg(trackLabel(effectiveStatsTrack())));
      emptyActionBtn_->setText(L("Start practicing", "开始练习"));
    } else {
      emptyTitle_->setText(L("No rounds in this range", "这个范围内没有记录"));
      emptyBody_->setText(L("Nothing matches the current time range — widen the filter to see your history.",
                            "当前时间范围下没有练习记录，可以放宽筛选再看。"));
      emptyActionBtn_->setText(L("Reset filters", "重置筛选"));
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
  int rhyCount = 0;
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
    if (m.rhythmIqr > 0.0) {
      sumRhy += m.rhythmIqr;
      ++rhyCount;
    }
    sumHes += static_cast<double>(m.hesitations);
    ++count;
    if (core::trainingPolicy(s).contributesProbe && m.hasProbe && m.probeSpeed > 0.0 && m.probeAcc) probes.push_back(&m);
  }

  const double avgWpm = count > 0 ? sumWpm / count : 0.0;
  const double avgAcc = totalKeys > 0 ? static_cast<double>(totalOk) / totalKeys : 0.0;
  const double avgRhy = rhyCount > 0 ? sumRhy / rhyCount : 0.0;
  const double avgHes = count > 0 ? sumHes / count : 0.0;
  const QString startGapStr = (agg.startLat > 0.0 && agg.meanLat > 0.0)
                                  ? fmtSignedMs(agg.startLat - agg.meanLat)
                                  : QStringLiteral("—");

  // Single-track speed isolation (EN WPM vs ZH CPM) + multi-track cross-track summary.
  struct TrackAgg {
    int rounds = 0;
    int64_t durMs = 0;
    double sumSpeed = 0.0;
    double bestSpeed = 0.0;
    bool isZh = false;
  };
  std::map<std::string, TrackAgg> byTrack;
  for (const auto& s : filtered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    const std::string tr = s.track.empty() ? "en" : s.track;
    auto& ta = byTrack[tr];
    ta.isZh = v3::capabilities(tr).speedUnit!=v3::SpeedUnit::Wpm;
    ta.rounds += 1;
    ta.durMs += it->second.durationMs;
    double sp = it->second.speed;
    ta.sumSpeed += sp;
    ta.bestSpeed = std::max(ta.bestSpeed, sp);
  }
  const bool hasEn = byTrack.count("en") > 0 || byTrack.count("keys") > 0;  // Both speeds are in WPM.
  const bool hasZh = byTrack.count("code") > 0 || byTrack.count("zh-quanpin") > 0 || byTrack.count("zh-shuangpin") > 0;
  const bool mixedUnits = (hasEn && hasZh) || (byTrack.contains("code") && byTrack.size()>1);

  // Lightweight bottom cross-track strip (hidden when only 1 track has history).
  if (crossTrackCard_ && crossTrackLayout_) {
    while (QLayoutItem* item = crossTrackLayout_->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->setParent(nullptr);
        w->deleteLater();
      }
      delete item;
    }
    std::map<std::string, TrackAgg> allByTrack;
    for (const auto& s : allSessions_) {
      if (s.source == "sandbox") continue;
      auto it = summaries_.find(s.id);
      if (it == summaries_.end()) continue;
      const std::string tr = s.track.empty() ? "en" : s.track;
      auto& ta = allByTrack[tr];
      ta.isZh = v3::capabilities(tr).speedUnit != v3::SpeedUnit::Wpm;
      ta.rounds += 1;
      ta.durMs += it->second.durationMs;
      const double sp = it->second.speed;
      ta.sumSpeed += sp;
      ta.bestSpeed = std::max(ta.bestSpeed, sp);
    }
    const std::string curTrackStr = std::string(v3::toString(effectiveStatsTrack()));
    std::vector<std::pair<std::string, TrackAgg>> otherTracks;
    for (const auto& [tr, ta] : allByTrack) {
      if (tr != curTrackStr) otherTracks.emplace_back(tr, ta);
    }
    if (allByTrack.size() >= 2 && !otherTracks.empty()) {
      crossTrackCard_->setStyleSheet(
          QStringLiteral("QFrame#crossTrackStrip { border: none; border-top: 1px solid %1; background: transparent; }")
              .arg(pal.hair.name()));
      auto* prefix = new QLabel(L("Other tracks:", "其他轨道："), crossTrackCard_);
      prefix->setStyleSheet(
          QStringLiteral("QLabel { color: %1; font-size: 12px; background: transparent; padding-right: 2px; }")
              .arg(pal.textMuted.name()));
      crossTrackLayout_->addWidget(prefix);

      const QString btnStyle =
          QStringLiteral("QPushButton { background: transparent; border: none; border-radius: 5px; "
                         "padding: 3px 7px; color: %1; font-size: 12px; font-weight: 500; } "
                         "QPushButton:hover { background: %2; color: %3; }")
              .arg(pal.text2.name(), pal.pill.name(), pal.text.name());

      for (std::size_t i = 0; i < otherTracks.size(); ++i) {
        if (i > 0) {
          auto* sep = new QLabel(QStringLiteral("·"), crossTrackCard_);
          sep->setStyleSheet(
              QStringLiteral("QLabel { color: %1; font-size: 12px; background: transparent; }")
                  .arg(pal.textMuted.name()));
          crossTrackLayout_->addWidget(sep);
        }
        const auto& [tr, ta] = otherTracks[i];
        const double avgSp = ta.rounds > 0 ? ta.sumSpeed / ta.rounds : 0.0;
        const v3::Track parsedTr = v3::parseTrack(tr).value_or(v3::Track::En);
        const QString unit = v3::capabilities(parsedTr).isChinese
                                 ? L("CPM", "字/分")
                                 : (parsedTr == v3::Track::Code ? L("CPM", "字符/分") : QStringLiteral("WPM"));
        const QString label = QStringLiteral("%1 %2 · %3 %4 →")
                                  .arg(trackLabel(parsedTr), sessionsText(ta.rounds),
                                       QString::number(avgSp, 'f', 1), unit);
        auto* btn = new QPushButton(label, crossTrackCard_);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFlat(true);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setStyleSheet(btnStyle);
        btn->setToolTip(L("Switch to %1 stats", "切换到%1统计").arg(trackLabel(parsedTr)));
        const QString trLink = QStringLiteral("track:") + QString::fromStdString(tr);
        connect(btn, &QPushButton::clicked, this, [this, trLink]() { handleOverviewLink(trLink); });
        crossTrackLayout_->addWidget(btn);
      }
      crossTrackLayout_->addStretch(1);
      crossTrackCard_->show();
    } else {
      crossTrackCard_->hide();
    }
  }

  // Focus progress across the full history of the current ScopeKey (unaffected by time range filter).
  const v3::Track effTr = effectiveStatsTrack();
  const v3::SchemeId effSc = effectiveStatsScheme();
  const core::ScopeKey effScope = effectiveV3ScopeKey(effTr, effSc);
  const auto scopeAllSessions = filterSessionsForScope(false);
  std::map<std::string, core::FocusItemStatus> fsl;
  std::map<std::string, core::FocusItemStatus> fsb;

  focusTitle_->parentWidget()->setVisible(!mixedUnits);
  if (focusBigramWidget_) focusBigramWidget_->setVisible(effTr != v3::Track::Keys);
  const bool own = ownModel(effTr);
  // Results may span layouts, but weak keys belong to one, so say which.
  const bool several = !own && std::any_of(scopeAllSessions.begin(), scopeAllSessions.end(),
                                           [&](const auto& s) { return s.layout != effScope.layout; });
  const QString layoutName = several ? QStringLiteral(" · ") + fmt::layout(effScope.layout) : QString();
  focusTitle_->setText(L("Focus progress", "攻破进度") + layoutName);
  if (!own) {
    if (scopeBank_ == "default") {
      const auto [impact, cache] = englishModel();
      fsl = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, allSessions_, impact, cache);
      fsb = core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, allSessions_, impact, cache);
    } else {
      core::HistoryCache cache(effScope.layout);
      const auto scopeImp = core::MetricsEngine::computeImpact(scopeAllSessions, effScope.layout);
      fsl = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, scopeAllSessions, scopeImp, &cache);
      fsb = core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, scopeAllSessions, scopeImp, &cache);
    }
    auto toEntries = [](const std::map<std::string, core::FocusItemStatus>& fs) {
      std::vector<FocusProgressEntry> out;
      out.reserve(fs.size());
      for (const auto& [k, info] : fs) {
        const QString kq = QString::fromStdString(k);
        const QString delta = info.startExcess
                                  ? QStringLiteral("%1→%2 ms")
                                        .arg(std::round(*info.startExcess), 0, 'f', 0)
                                        .arg(std::round(info.excess), 0, 'f', 0)
                                  : QStringLiteral("%1 ms").arg(std::round(info.excess), 0, 'f', 0);
        out.push_back({kq, kq, delta, info.status});
      }
      return out;
    };
    if (focusLetterWidget_) {
      focusLetterWidget_->setEntries(fmt::mode(core::Mode::Letter), toEntries(fsl),
                                     [this](const QString& key) { emit openDetailRequested(true, key, {}); });
    }
    if (focusBigramWidget_) {
      focusBigramWidget_->setEntries(fmt::mode(core::Mode::Bigram), toEntries(fsb),
                                     [this](const QString& key) { emit openDetailRequested(false, key, {}); });
    }
  } else {
    const auto& fullEng = fullHistoryEngine(effScope);
    const auto fullImp = fullEng.metrics.impact();
    const auto& capsules = fullEng.capsules();

    std::vector<FocusProgressEntry> leftEntries;
    std::vector<FocusProgressEntry> rightEntries;
    std::unordered_set<std::string> seenKeys;

    auto classifyAndPush = [&](const std::string& k, core::FocusState st) {
      if (!seenKeys.insert(k).second) return;
      double curExcess = 0.0;
      if (auto uit = fullImp.units.find(k); uit != fullImp.units.end()) {
        curExcess = std::max(0.0, uit->second.latencyDeltaMs) + uit->second.errorCostMs;
      }
      QString delta;
      if (const auto p = fullEng.progress(k)) {
        delta = QStringLiteral("%1→%2 ms")
                    .arg(std::round(p->from), 0, 'f', 0)
                    .arg(std::round(p->to), 0, 'f', 0);
      } else {
        delta = QStringLiteral("%1 ms").arg(std::round(curExcess), 0, 'f', 0);
      }
      FocusProgressEntry entry{QString::fromStdString(k), fmt::v3UnitLabel(k, effTr), delta, st};
      const bool isSingleKey = (k.size() == 1 && k != " ");
      if (effTr == v3::Track::ZhQuanpin) {
        if (isSingleKey || k.rfind("dim:", 0) == 0) leftEntries.push_back(std::move(entry));
        else if (k.rfind("syl:", 0) == 0) rightEntries.push_back(std::move(entry));
      } else if (effTr == v3::Track::ZhShuangpin) {
        if (isSingleKey || k.rfind("final:", 0) == 0) leftEntries.push_back(std::move(entry));
        else if (k.rfind("in_syllable:", 0) == 0 || k.rfind("cross_syllable:", 0) == 0) rightEntries.push_back(std::move(entry));
      } else if (effTr == v3::Track::Code) {
        if (k.rfind("sym:", 0) == 0) leftEntries.push_back(std::move(entry));
        else if (k.rfind("cpair:", 0) == 0) rightEntries.push_back(std::move(entry));
      } else if (isSingleKey) {
        leftEntries.push_back(std::move(entry));
      } else if (core::matchesWeaknessSubTab(effTr, 1, k)) {
        rightEntries.push_back(std::move(entry));
      }
    };

    for (const auto& [k, cap] : capsules) {
      classifyAndPush(k, capsuleFocusState(cap));
    }
    for (const auto& s : scopeAllSessions) {
      if (s.mode == core::Mode::Custom) continue;
      for (const auto& fk : s.focus) {
        if (!seenKeys.count(fk) && fullImp.units.contains(fk)) {
          classifyAndPush(fk, core::FocusState::Past);
        }
      }
    }

    QString leftTitle, rightTitle;
    if (effTr == v3::Track::ZhQuanpin) {
      leftTitle = L("Keys & Sounds", "键位与声韵");
      rightTitle = L("Syllables", "音节");
    } else if (effTr == v3::Track::ZhShuangpin) {
      leftTitle = L("Scheme keys", "方案键位");
      rightTitle = L("In- & Cross-char", "字内与跨字");
    } else if (effTr == v3::Track::Keys) {
      leftTitle = L("Single keys", "单键练习");
    } else if (effTr == v3::Track::En) {
      leftTitle = fmt::mode(core::Mode::Letter);
      rightTitle = fmt::mode(core::Mode::Bigram);
    } else {
      leftTitle = L("Symbols", "符号");
      rightTitle = L("Symbol pairs", "符号组合");
    }
    const auto openV3Focus = [this](const QString& key) { openScopedDetail(key); };
    if (focusLetterWidget_) focusLetterWidget_->setEntries(leftTitle, leftEntries, openV3Focus);
    if (focusBigramWidget_) {
      focusBigramWidget_->setEntries(rightTitle, rightEntries, openV3Focus);
    }
  }

  // Top bottlenecks
  const auto topLetters = core::AdaptiveEngine::rankImpact(core::Mode::Letter, imp);
  const auto topBigrams = core::AdaptiveEngine::rankImpact(core::Mode::Bigram, imp);

  auto renderBottlenecks = [&pal](const QString& typeStr, const std::vector<core::RankedImpact>& items,
                                  const std::map<std::string, core::FocusItemStatus>& fs) {
    if (items.empty()) {
      return QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough data yet", "数据还不够"));
    }
    QString html = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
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
                  .arg(typeStr, htmlEsc(kq), pal.text.name(), pill,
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
    errHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
    const size_t n = std::min<size_t>(5, kinds.size());
    for (size_t i = 0; i < n; ++i) {
      errHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2 · %3%</td></tr>")
                     .arg(htmlEsc(fmt::errorKind(kinds[i].first)), timesText(kinds[i].second))
                     .arg(std::round(100.0 * kinds[i].second / totalErrs), 0, 'f', 0);
    }
    errHtml += QStringLiteral("</table>");
  }

  const bool isKeys = effTr == v3::Track::Keys;
  const bool isSingleCode = (byTrack.size() == 1 && byTrack.count("code") > 0);
  const bool isSingleZh = !mixedUnits && hasZh && !hasEn && !isSingleCode;
  const QString singleUnit = isSingleZh ? L("CPM", "字/分")
                           : isSingleCode ? L("CPM", "字符/分")
                                          : QStringLiteral("WPM");

  // Progress card: earliest vs latest probe rounds (random common words only = fair comparison).
  if (probes.size() >= 4 && !mixedUnits) {
    const std::size_t k = std::min<std::size_t>(5, probes.size() / 2);
    double w0 = 0, a0 = 0, w1 = 0, a1 = 0;
    for (std::size_t i = 0; i < k; ++i) {
      w0 += probes[i]->probeSpeed;
      a0 += *probes[i]->probeAcc;
      w1 += probes[probes.size() - 1 - i]->probeSpeed;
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
                       "<td width='50%'><span style='font-size:20px;font-weight:700;'>%1 → %2</span> %7 &nbsp;%3</td>"
                       "<td width='50%'><span style='font-size:20px;font-weight:700;'>%4 → %5</span> &nbsp;%6</td>"
                       "</tr></table>")
            .arg(std::round(w0), 0, 'f', 0)
            .arg(std::round(w1), 0, 'f', 0)
            .arg(delta(dw, QStringLiteral("%1%2").arg(dw >= 0 ? QStringLiteral("+") : QString()).arg(dw, 0, 'f', 1)))
            .arg(fmtPct(a0), fmtPct(a1),
                 delta(da, L("%1%2 pts", "%1%2 个百分点").arg(da >= 0 ? QStringLiteral("+") : QString()).arg(da, 0, 'f', 1)),
                 singleUnit));
    progressNote_->setText((isKeys ? L("First %1 vs latest %1 rounds (only the part without the focus)", "最早 %1 组 vs 最近 %1 组（只算不加重点的部分）")
                                   : L("First %1 vs latest %1 probe rounds (random common words only)",
                                       "最早 %1 组 vs 最近 %1 组探针（只算随机常用词部分）")).arg(k));
    progressCard_->show();
  } else {
    progressCard_->hide();
  }

  if (mixedUnits) {
    overviewTiles_[0]->setTitle(L("Speed (by track)", "均速（分轨道）"));
    overviewTiles_[0]->setValue(QStringLiteral("—"));
    overviewTiles_[0]->setSubtitle(L("See cross-track rows below", "不混算 WPM/CPM，见下方汇总"));
  } else if (hasZh && !hasEn) {
    double sumCpm = 0.0;
    double bestCpm = 0.0;
    int zhRounds = 0;
    for (const auto& [_, ta] : byTrack) {
      sumCpm += ta.sumSpeed;
      bestCpm = std::max(bestCpm, ta.bestSpeed);
      zhRounds += ta.rounds;
    }
    const double avgCpm = zhRounds > 0 ? sumCpm / zhRounds : 0.0;
    overviewTiles_[0]->setTitle(isSingleCode ? L("Avg CPM", "平均字符/分") : L("Avg CPM", "平均净字/分"));
    overviewTiles_[0]->setValue(QString::number(avgCpm, 'f', 1));
    overviewTiles_[0]->setSubtitle(L("best %1", "最好一组 %1").arg(std::round(bestCpm), 0, 'f', 0));
  } else {
    overviewTiles_[0]->setTitle(L("Avg WPM", "平均 WPM"));
    overviewTiles_[0]->setValue(QString::number(avgWpm, 'f', 1));
    overviewTiles_[0]->setSubtitle(L("best %1", "最好一组 %1").arg(std::round(bestWpm), 0, 'f', 0));
  }
  overviewTiles_[1]->setValue(fmtPct(avgAcc),
                              core::isAccOk(avgAcc, settings_.targetFor(std::string(v3::toString(effTr)))) ? MetricTile::Tone::Ok : MetricTile::Tone::Normal);
  overviewTiles_[1]->setSubtitle(L("target %1%", "目标 %1%").arg(settings_.targetFor(std::string(v3::toString(effTr)))));
  overviewTiles_[2]->setValue(QString::number(filtered.size()));
  overviewTiles_[2]->setSubtitle(fmtDuration(totalDurMs));
  overviewTiles_[3]->setValue(rhyCount > 0 ? QStringLiteral("%1%").arg(std::round(avgRhy * 100.0), 0, 'f', 0)
                                           : QStringLiteral("—"));
  overviewTiles_[3]->setSubtitle(L("%1 hesitations / round", "平均卡顿 %1 处/组").arg(avgHes, 0, 'f', 1));
  const auto overviewBase = (isSingleZh || isSingleCode || isKeys || own) ? core::computeTrackBaseStats(filtered) : core::TrackBaseStats{};
  if (isSingleZh || isSingleCode) {
    overviewTiles_[4]->setTitle(L("Avg keystroke", "平均击键间隔"),
                                L("Average interval between valid keystrokes", "有效击键之间的平均耗时"));
    const auto& base = overviewBase;
    overviewTiles_[4]->setValue(base.meanKeyLatMs
                                    ? QStringLiteral("%1 ms").arg(std::round(*base.meanKeyLatMs), 0, 'f', 0)
                                    : QStringLiteral("—"));
    if (isSingleCode) {
      overviewTiles_[4]->setSubtitle(
          base.symbolExtraMs ? L("symbols %1", "符号 %1").arg(fmtSignedMs(*base.symbolExtraMs))
                             : L("code rhythm baseline", "编程击键基准"));
    } else {
      QString zhSub;
      if (base.firstKeyExtraMs) {
        zhSub = L("first key %1", "首键 %1").arg(fmtSignedMs(*base.firstKeyExtraMs));
      } else {
        int unitCount = 0;
        int keyChars = 0;
        for (const auto& s : filtered) {
          if (s.mode == core::Mode::Custom) continue;
          for (const auto& u : core::decodedUnits(s)) {
            if (u.length > 0) {
              ++unitCount;
              keyChars += u.length;
            }
          }
        }
        if (unitCount > 0) {
          zhSub = L("avg %1 keys/char", "均码长 %1").arg(static_cast<double>(keyChars) / unitCount, 0, 'f', 1);
        } else {
          zhSub = L("pinyin input baseline", "拼音击键基准");
        }
      }
      overviewTiles_[4]->setSubtitle(zhSub);
    }
  } else {
    overviewTiles_[4]->setValue(agg.meanLat > 0.0 ? QStringLiteral("%1 ms").arg(std::round(agg.meanLat), 0, 'f', 0)
                                                  : QStringLiteral("—"));
    overviewTiles_[4]->setSubtitle((isKeys ? L("group start %1", "串首多停 %1") : L("word start %1", "词首多停 %1")).arg(startGapStr));
  }

  // Native rounded cards; rich text only inside them (no nested text browsers / scroll bars).
  const QString css = QStringLiteral(
                          "<style>"
                          ".muted { color:%1; font-size:12px; }"
                          "table.mini { width:100%; border-collapse:collapse; margin-top:2px; }"
                          "table.mini td { padding:4px 2px; border-top:1px solid %2; font-size:12px; }"
                          "</style>")
                          .arg(pal.textMuted.name(), pal.hair.name());
  const auto linkHtml = [&pal](const QString& href, const QString& text) {
    return QStringLiteral("<a href='%1' style='color:%2;text-decoration:none;font-size:12px;font-weight:600;'>%3</a>")
        .arg(href, pal.text.name(), text);
  };
  // Focus progress widgets already populated above.

  const auto confusionsHtml = [&](const QString& none) {
    if (overviewBase.confusions.empty()) return QStringLiteral("<div class='muted'>%1</div>").arg(none);
    std::vector<std::pair<core::ConfusionKey, int>> pairs(overviewBase.confusions.begin(), overviewBase.confusions.end());
    std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    QString rows = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
    for (std::size_t i = 0; i < std::min<std::size_t>(5, pairs.size()); ++i) {
      const auto& [k, n] = pairs[i];
      rows += QStringLiteral("<tr><td><span style=\"font-family:%4;font-weight:600;\">%1 → %2</span></td><td align='right'>%3</td></tr>")
                  .arg(htmlEsc(fmt::visibleChar(static_cast<unsigned char>(k.target))),
                       htmlEsc(fmt::visibleChar(k.typed)), timesText(n), ThemeManager::monoCss());
    }
    return rows + QStringLiteral("</table>");
  };

  if (isSingleZh || isSingleCode || isKeys || (own && !mixedUnits)) {
    const auto& eng = filteredEngine(effScope);
    const auto v3Imp = eng.metrics.impact();
    std::vector<std::pair<std::string, core::CausalReasonVM>> v3Ranked(v3Imp.units.begin(), v3Imp.units.end());
    std::sort(v3Ranked.begin(), v3Ranked.end(), [](const auto& a, const auto& b) {
      return core::impactBefore(a.second, a.first, b.second, b.first);
    });
    std::vector<std::pair<std::string, core::CausalReasonVM>> topWeak;
    std::unordered_set<std::string> seenWeakLabels;
    for (const auto& [k, vm] : v3Ranked) {
      if (!vm.hasSamples || !(vm.savedSecPerK > 0.0)) continue;
      bool matches = false;
      if (isSingleCode) {
        matches = (k.rfind("sym:", 0) == 0 || k.rfind("cpair:", 0) == 0);
      } else {
        for (int i = 0; i < 3; ++i) {
          if (core::matchesWeaknessSubTab(effTr, i, k)) {
            matches = true;
            break;
          }
        }
      }
      if (!matches) continue;
      const std::string lblKey = fmt::v3UnitLabel(k, effTr).toStdString();
      if (!seenWeakLabels.insert(lblKey).second) continue;
      topWeak.emplace_back(k, vm);
      if (topWeak.size() >= 5) break;
    }

    const auto& fullCapsules = fullHistoryEngine(effScope).capsules();
    QString v3Html;
    if (topWeak.empty()) {
      v3Html = QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough data yet", "数据还不够"));
    } else {
      v3Html = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
      for (const auto& [k, vm] : topWeak) {
        QString pill;
        if (auto cit = fullCapsules.find(k); cit != fullCapsules.end()) {
          const core::FocusState st = capsuleFocusState(cit->second);
          if (st == core::FocusState::Active || st == core::FocusState::Rest) {
            pill = QStringLiteral(" ") + focusStatePillHtml(st, pal);
          }
        }
        // Put font styling inside <a> (not on <td>) so table.mini td border-top hairline stays unbroken.
        QString savedCompact = fmt::secondsPerThousand(vm.savedSecPerK, effTr);
        savedCompact.replace(QStringLiteral(" / "), QStringLiteral("/"));
        v3Html += QStringLiteral("<tr><td><a href='%5' style=\"font-family:%1;font-weight:700;color:%2;text-decoration:none;\">%3</a>%6</td>"
                                 "<td align='right' style='white-space:nowrap;'>%4</td></tr>")
                      .arg(ThemeManager::monoCss(), pal.text.name(),
                           htmlEsc(fmt::v3UnitLabel(k, effTr)),
                           // The cost of a press already includes its delay in letter groups.
                           isKeys ? QStringLiteral("+") + savedCompact
                                  : QStringLiteral("+%1 ms · %2").arg(std::round(vm.excessLowMs), 0, 'f', 0).arg(savedCompact),
                           fmt::detailHref(true, QString::fromStdString(k)),
                           pill);
      }
      v3Html += QStringLiteral("</table>");
    }
    bnLetterTitle_->setText(isSingleCode ? L("Core weaknesses", "核心弱项")
                                         : L("Core weaknesses", "核心弱项"));
    bnLetterBody_->setText(css + v3Html);
    bnLetterLink_->setText(linkHtml(QStringLiteral("tab:weakness"), L("All weaknesses →", "看全部弱项 →")));

    if (isSingleZh) {
      bnBigramTitle_->setText(L("Most missed words", "高频错词"));
      const auto zhErr = core::zhErrorCounts(filtered, "", effScope);
      std::vector<std::pair<std::string, int>> zhVec(zhErr.begin(), zhErr.end());
      std::sort(zhVec.begin(), zhVec.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
      });
      QString zhWordHtml;
      if (zhVec.empty()) {
        zhWordHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No missed words yet", "暂无打错的中文词"));
      } else {
        zhWordHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        for (size_t i = 0; i < std::min<size_t>(5, zhVec.size()); ++i) {
          zhWordHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                            .arg(htmlEsc(QString::fromStdString(zhVec[i].first)), timesText(zhVec[i].second));
        }
        zhWordHtml += QStringLiteral("</table>");
      }
      bnBigramBody_->setText(css + zhWordHtml);
      bnBigramLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Phonetic errors →", "看声韵混淆 →")));

      // Right column: phonetic/transfer axes first, fallback to physical key confusions (never contradict missed words).
      errMixTitle_->setText(L("Phonetic & key slips", "声韵与错误分布"));
      std::vector<std::pair<std::string, int>> phRows;
      for (const auto& [ax, cnt] : overviewBase.phonetic.counts) {
        if (cnt > 0) phRows.emplace_back(ax, cnt);
      }
      std::sort(phRows.begin(), phRows.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
      });
      if (!phRows.empty()) {
        errHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        for (std::size_t i = 0; i < std::min<std::size_t>(5, phRows.size()); ++i) {
          errHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                         .arg(htmlEsc(fmt::phoneticAxis(phRows[i].first)), timesText(phRows[i].second));
        }
        errHtml += QStringLiteral("</table>");
      } else if (!overviewBase.confusions.empty()) {
        errHtml = confusionsHtml({});
      } else if (!zhVec.empty()) {
        errHtml = QStringLiteral("<div class='muted'>%1</div>")
                      .arg(L("Missed words did not map to a specific phonetic axis", "错词未归类到特定声韵混淆轴"));
      } else {
        errHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No misses recorded", "没有错误记录"));
      }
    } else if (!isSingleCode) {
      bnBigramTitle_->setText(L("Wrong keys", "常见错键"));
      bnBigramBody_->setText(css + confusionsHtml(L("No misses recorded", "没有错误记录")));
      bnBigramLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Error types →", "看错误类型 →")));
      errMixTitle_->setText(L("Error mix", "最近错误分布"));
    } else {
      bnBigramTitle_->setText(L("Shift & bracket slips", "Shift 与括号痛点"));
      const auto& codeStats = overviewBase;
      const int ms = codeStats.shiftMissed, es = codeStats.shiftExtra, bm = codeStats.bracketMismatch;
      const int shiftedKnown = codeStats.leftShift + codeStats.rightShift;
      const bool hasPosture = shiftedKnown >= 3;
      QString codeErrHtml;
      if (ms + es + bm == 0 && !hasPosture) {
        codeErrHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No Shift or bracket slips", "暂无 Shift 或括号痛点"));
      } else {
        codeErrHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        if (ms > 0) codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(L("Missing Shift", "漏按 Shift"), timesText(ms));
        if (es > 0) codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(L("Extra Shift", "多按 Shift"), timesText(es));
        if (bm > 0) codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(L("Bracket mismatch", "括号错配"), timesText(bm));
        if (hasPosture) {
          const double ratio = static_cast<double>(codeStats.sameHandShift) / static_cast<double>(shiftedKnown);
          codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2 (%3/%4)</td></tr>")
                             .arg(L("Same-hand Shift", "同手 Shift 占比"), fmtPct(ratio))
                             .arg(codeStats.sameHandShift)
                             .arg(shiftedKnown);
        }
        codeErrHtml += QStringLiteral("</table>");
      }
      bnBigramBody_->setText(css + codeErrHtml);
      bnBigramLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Code error analysis →", "看编程错误分析 →")));

      errMixTitle_->setText(L("Top symbol slips", "高频误击符号对"));
      errHtml = confusionsHtml(L("No symbol slips recorded", "暂无误击符号对"));
    }
  } else {
    bnLetterTitle_->setText(L("Letters to work on", "最该练的字母") + layoutName);
    bnBigramTitle_->setText(L("Bigrams to work on", "最该练的组合") + layoutName);
    errMixTitle_->setText(L("Error mix", "最近错误分布"));
    bnLetterBody_->setText(css + renderBottlenecks(QStringLiteral("letter"), topLetters, fsl));
    bnBigramBody_->setText(css + renderBottlenecks(QStringLiteral("bigram"), topBigrams, fsb));
    bnLetterLink_->setText(linkHtml(QStringLiteral("tab:letters"), L("All letters →", "看全部字母 →")));
    bnBigramLink_->setText(linkHtml(QStringLiteral("tab:bigrams"), L("All bigrams →", "看全部组合 →")));
  }
  errMixBody_->setText(css + errHtml);
  errMixLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Error types →", "看错误类型 →")));
}

void StatsView::handleOverviewLink(const QString& link) {
  const QUrl url(link);
  const QString scheme = url.scheme();
  const QString path = url.path(QUrl::FullyDecoded);
  if (scheme == QStringLiteral("detail")) {
    if(auto parsed=fmt::parseDetailPath(path)) {
      if(ownModel(effectiveStatsTrack()))openScopedDetail(parsed->second);
      else emit openDetailRequested(parsed->first,parsed->second,{});
    }
  } else if (scheme == QStringLiteral("track")) {
    if (trackCombo_) {
      const int idx = trackCombo_->findData(path);
      if (idx >= 0) {
        trackCombo_->setCurrentIndex(idx);
      }
    }
  } else if (scheme == QStringLiteral("tab")) {
    if (path == QStringLiteral("letters")) {
      weaknessSubIdx_ = 0;
      updateWeaknessSubTabs();
      tabDirty_[2] = true;
    } else if (path == QStringLiteral("bigrams")) {
      weaknessSubIdx_ = 1;
      updateWeaknessSubTabs();
      tabDirty_[2] = true;
    }
    selectTab(tabNameToIndex(path.toStdString()), /*silent=*/false);
  }
}

}  // namespace weakkey::ui
