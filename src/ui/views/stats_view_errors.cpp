#include "ui/views/stats_view.hpp"
#include "ui/views/stats_view_parts.hpp"

#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/metric_tile.hpp"

#include <QBoxLayout>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace weakkey::ui {

using namespace stats;

namespace {

constexpr int kMatrixBgRole = Qt::UserRole + 20;
constexpr int kErrorsSideBySideMinW = 760;

class KindBar final : public QWidget {
 public:
  explicit KindBar(double fraction, QWidget* parent = nullptr) : QWidget(parent), fraction_(std::clamp(fraction, 0.0, 1.0)) {
    setFixedHeight(tokens::kBarHeight);
    setMinimumWidth(60);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    drawBar(painter, QRectF(rect()), fraction_);
  }

 private:
  double fraction_ = 0.0;
};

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

}  // namespace

// Tab 4 · Errors: compact type-distribution bars, then matrix + common pairs side by side on
// wide windows (6:4) and stacked on narrow ones — no splitters.
QWidget* StatsView::buildErrorsPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  errorsScroll_ = makeScrollPage(pages_, &content, &lay);
  errorsScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;

  // Chinese Phonetic Confusion Card (4 fixed symmetric axes, shown on Chinese tracks)
  zhPhoneticCard_ = makeCard(content, &cl);
  zhPhoneticCard_->setObjectName(QStringLiteral("zhPhoneticCard"));
  zhPhoneticTitle_ = makeCardTitle(zhPhoneticCard_);
  cl->addWidget(zhPhoneticTitle_);
  auto* phHost = new QWidget(zhPhoneticCard_);
  zhPhoneticGrid_ = new QGridLayout(phHost);
  zhPhoneticGrid_->setContentsMargins(0, 0, 0, 0);
  zhPhoneticGrid_->setHorizontalSpacing(12);
  zhPhoneticGrid_->setVerticalSpacing(6);
  cl->addWidget(phHost);
  zhPhoneticCard_->hide();
  lay->addWidget(zhPhoneticCard_);

  // Shuangpin Cross-Scheme Transfer Card (shown only when data > 0 on Shuangpin)
  spTransferCard_ = makeCard(content, &cl);
  spTransferTitle_ = makeCardTitle(spTransferCard_);
  spTransferBody_ = makeRichLabel(spTransferCard_);
  cl->addWidget(spTransferTitle_);
  cl->addWidget(spTransferBody_);
  spTransferCard_->hide();
  lay->addWidget(spTransferCard_);

  errorKindsCard_ = makeCard(content, &cl);
  auto* kindsCard = errorKindsCard_;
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

  errorsPairCard_ = makeCard(content, &cl);
  auto* pairCard = errorsPairCard_;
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
  confusionMatrixTable_->setObjectName(QStringLiteral("confusionMatrix"));
  configureDataTable(confusionMatrixTable_);
  configureExpandedTable(confusionMatrixTable_);
  confusionMatrixTable_->horizontalHeader()->setStretchLastSection(false);
  confusionMatrixTable_->horizontalHeader()->setMinimumSectionSize(24);
  confusionMatrixTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  confusionMatrixTable_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
  // The corner caption owns the table's top-left rounding, so the first column header is square.
  confusionMatrixTable_->horizontalHeader()->setStyleSheet(
      QStringLiteral("QHeaderView { border-top-left-radius: 0px; } "
                     "QHeaderView::section { padding-left: 2px; padding-right: 2px; } "
                     "QHeaderView::section:first { border-top-left-radius: 0px; }"));
  confusionMatrixTable_->setShowGrid(true);
  confusionMatrixTable_->setItemDelegate(new MatrixCellDelegate(confusionMatrixTable_));
  auto* expectedHeader = confusionMatrixTable_->verticalHeader();
  expectedHeader->setMinimumWidth(48);
  expectedHeader->setSectionsClickable(true);
  expectedHeader->setSectionResizeMode(QHeaderView::Fixed);
  expectedHeader->viewport()->setMouseTracking(true);
  expectedHeader->viewport()->installEventFilter(this);
  const auto openExpected = [this](const QTableWidgetItem* item) {
    if (!item) return;
    const QString key = item->data(kKeyIdRole).toString();
    if (key.isEmpty()) return;
    if (effectiveStatsTrack() == v3::Track::Keys) openScopedDetail(key);
    else emit openDetailRequested(true, key, {});
  };
  connect(expectedHeader, &QHeaderView::sectionClicked, this, [this, openExpected](int row) {
    openExpected(confusionMatrixTable_->verticalHeaderItem(row));
  });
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
  confusionPairsTable_->setObjectName(QStringLiteral("confusionPairs"));
  configureDataTable(confusionPairsTable_);
  configureExpandedTable(confusionPairsTable_);
  confusionPairsTable_->setProperty("clickableRows", true);
  confusionPairsTable_->setMouseTracking(true);
  repolishWidget(confusionPairsTable_);
  connect(confusionPairsTable_, &QTableWidget::cellClicked, this, [this, openExpected](int row, int) {
    openExpected(confusionPairsTable_->item(row, 0));
  });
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

void StatsView::populateErrorsTab(const core::AggregateStats& agg) {
  const auto& pal = ThemeManager::instance().palette();
  const auto layoutId = currentStatsScope().layout;

  // 0. Chinese Phonetic Confusion Card (hide zero-sample axes + real missed hanzi examples) + Shuangpin Transfer
  const v3::Track effTrack = effectiveStatsTrack();
  const bool isZhErrors = v3::capabilities(effTrack).isChinese;
  const bool isCodeErrors = (effTrack == v3::Track::Code);
  const auto baseErrors=core::computeTrackBaseStats(cachedFiltered_);
  if (zhPhoneticCard_ && zhPhoneticGrid_) {
    while (QLayoutItem* item = zhPhoneticGrid_->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->deleteLater();
      }
      delete item;
    }
    if (isZhErrors) {
      const v3::SchemeId sc = effectiveStatsScheme();
      const core::ScopeKey scope = effectiveV3ScopeKey(effTrack, sc);
      const auto& eng=filteredEngine(scope);
      const auto& counts = eng.metrics.impact().phonetic.counts;

      const char* kFixedAxes[] = {"flat_retroflex", "front_back_nasal", "initial_nl", "initial_fh", "yu_v"};
      int maxAxis = 0;
      for (const char* ax : kFixedAxes) {
        if (auto it = counts.find(ax); it != counts.end()) maxAxis = std::max(maxAxis, it->second);
      }
      QWidget* host = zhPhoneticGrid_->parentWidget();
      int row = 0;
      for (const char* ax : kFixedAxes) {
        const std::string axKey = ax;
        const int cnt = counts.count(axKey) ? counts.at(axKey) : 0;
        if (cnt <= 0) continue;  // Hide zero-sample axes instead of empty rows
        auto* name = new QLabel(fmt::phoneticAxis(axKey), host);
        name->setStyleSheet(QStringLiteral("font-weight: 600; background: transparent;"));
        auto* bar = new KindBar(maxAxis > 0 ? static_cast<double>(cnt) / maxAxis : 0.0, host);
        bar->setFixedWidth(180);
        auto* countLbl = new QLabel(timesText(cnt), host);
        countLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        enableTabularDigits(countLbl);
        zhPhoneticGrid_->addWidget(name, row, 0);
        zhPhoneticGrid_->addWidget(bar, row, 1, Qt::AlignVCenter);
        zhPhoneticGrid_->addWidget(countLbl, row, 2);
        ++row;
      }
      // Show real missed Chinese words via Wave A zhErrorCounts
      const auto zhErrCounts = core::zhErrorCounts(cachedFiltered_, "", scope);
      std::vector<std::pair<std::string, int>> missedWords(zhErrCounts.begin(), zhErrCounts.end());
      std::sort(missedWords.begin(), missedWords.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
      });
      if (row == 0 && missedWords.empty()) {
        auto* none = new QLabel(L("No Chinese phonetic or word slips recorded in this range.",
                                  "当前范围内暂无中文声韵混淆或错词记录。"), host);
        none->setProperty("role", QStringLiteral("muted"));
        repolishWidget(none);
        zhPhoneticGrid_->addWidget(none, 0, 0, 1, 3);
      } else if (!missedWords.empty()) {
        QStringList exParts;
        for (size_t i = 0; i < std::min<size_t>(6, missedWords.size()); ++i) {
          exParts << QStringLiteral("%1 (%2)").arg(QString::fromStdString(missedWords[i].first)).arg(missedWords[i].second);
        }
        auto* exLbl = new QLabel(
            L("Most missed words: %1", "最常打错的词：%1").arg(exParts.join(L(", ", "、"))), host);
        exLbl->setWordWrap(true);
        exLbl->setProperty("role", QStringLiteral("muted"));
        repolishWidget(exLbl);
        zhPhoneticGrid_->addWidget(exLbl, row, 0, 1, 3);
      }
      zhPhoneticGrid_->setColumnStretch(1, 1);
      zhPhoneticCard_->show();

      if (spTransferCard_ && spTransferBody_) {
        const int crossCnt = counts.count("cross_scheme") ? counts.at("cross_scheme") : 0;
        const int variantCnt = counts.count("scheme_variant") ? counts.at("scheme_variant") : 0;
        if (effTrack == v3::Track::ZhShuangpin && (crossCnt + variantCnt) > 0) {
          spTransferBody_->setText(
              L("Cross-scheme transfer slips: <b>%1</b> · Scheme variant slips: <b>%2</b>",
                "跨双拼方案迁移误按：<b>%1</b> 次 · 同方案变体键位误按：<b>%2</b> 次")
                  .arg(crossCnt)
                  .arg(variantCnt));
          spTransferCard_->show();
        } else {
          spTransferCard_->hide();
        }
      }
    } else {
      zhPhoneticCard_->hide();
      if (spTransferCard_) spTransferCard_->hide();
    }
  }

  // 1. Error kinds summary (track-isolated: hidden for ZH; Code-native for Code; EN adjacent/transposition for EN)
  while (QLayoutItem* item = errorKindsGrid_->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }
  QWidget* gridHost = errorKindsGrid_->parentWidget();
  if (isZhErrors) {
    if (errorKindsCard_) errorKindsCard_->hide();
  } else if (isCodeErrors) {
    if (errorKindsCard_) errorKindsCard_->show();
    errorKindsTitle_->setText(L("Code error analysis", "编程错误分析"));
    const int ms = baseErrors.shiftMissed, es = baseErrors.shiftExtra, bm = baseErrors.bracketMismatch;
    const int otherCodeErr = baseErrors.other;
    const int leftShift = baseErrors.leftShift, rightShift = baseErrors.rightShift;
    const int shiftedKnown = leftShift + rightShift, sameHandShift = baseErrors.sameHandShift;
    const int totalCodeErr = ms + es + bm + otherCodeErr;
    errorKindsNote_->setText(L("%1 first-try misses across code sessions", "编程记录中共 %1 次首次出错").arg(totalCodeErr));
    struct CodeRow { QString name; int count; QString tip; };
    std::vector<CodeRow> codeRows;
    if (ms > 0) codeRows.push_back({L("Missing Shift", "漏按 Shift"), ms,
                                    L("Hold opposite-hand Shift slightly before pressing the symbol.", "先稳住异手 Shift，再敲击目标符号。")});
    if (es > 0) codeRows.push_back({L("Extra Shift", "多按 Shift"), es,
                                    L("Release Shift cleanly before returning to lowercase or unshifted symbols.", "敲完大写/符号后及时松开 Shift，避免带出多余符号。")});
    if (bm > 0) codeRows.push_back({L("Bracket mismatch", "括号错配"), bm,
                                    L("Anchor right pinky reach on () [] {} to avoid adjacent bracket slips.", "稳住右手小指在 () [] {} 的落点，减少相邻括号误击。")});
    if (otherCodeErr > 0) codeRows.push_back({L("Other slips", "其他误击"), otherCodeErr,
                                              L("Check the confusion matrix below for specific character pairs.", "可结合下方混淆矩阵定位高频错键。")});
    int row = 0;
    auto* errSectionLbl = new QLabel(L("First-try errors", "首次错误"), gridHost);
    errSectionLbl->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 11.5px; font-weight: 600; background: transparent; }")
                                     .arg(pal.textMuted.name()));
    errorKindsGrid_->addWidget(errSectionLbl, row++, 0, 1, 4);
    if (codeRows.empty()) {
      auto* none = new QLabel(L("No code misses in the current range.", "当前筛选范围内没有编程错误记录。"), gridHost);
      none->setProperty("role", QStringLiteral("muted"));
      repolishWidget(none);
      errorKindsGrid_->addWidget(none, row++, 0, 1, 4);
    } else {
      for (const auto& cr : codeRows) {
        auto* name = new QLabel(cr.name, gridHost);
        name->setStyleSheet(QStringLiteral("font-weight: 600; background: transparent;"));
        auto* bar = new KindBar(totalCodeErr > 0 ? static_cast<double>(cr.count) / totalCodeErr : 0.0, gridHost);
        bar->setFixedWidth(160);
        auto* count = new QLabel(QStringLiteral("%1 · %2%").arg(timesText(cr.count)).arg(100.0 * cr.count / totalCodeErr, 0, 'f', 1), gridHost);
        count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        enableTabularDigits(count);
        auto* note = new ElidedLabel(cr.tip, gridHost);
        note->setProperty("role", QStringLiteral("muted"));
        note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        repolishWidget(note);
        errorKindsGrid_->addWidget(name, row, 0);
        errorKindsGrid_->addWidget(bar, row, 1, Qt::AlignVCenter);
        errorKindsGrid_->addWidget(count, row, 2);
        errorKindsGrid_->addWidget(note, row, 3);
        ++row;
      }
    }
    const auto cpIt = settings_.trackPrefs.find("code");
    const bool sameHandWarnOn = (cpIt != settings_.trackPrefs.end()) ? cpIt->second.codeSameHandWarn : true;
    if (shiftedKnown > 0) {
      auto* sep = new QFrame(gridHost);
      sep->setFrameShape(QFrame::HLine);
      sep->setFixedHeight(1);
      sep->setStyleSheet(QStringLiteral("QFrame { background: %1; border: none; margin: 4px 0px; }").arg(pal.hair.name()));
      errorKindsGrid_->addWidget(sep, row++, 0, 1, 4);

      auto* postureHdr = new QLabel(L("Shift posture observations (correct shifted keys, not counted as errors)",
                                      "手法观察（正确按出的 Shift 组合，不计入错误）"),
                                    gridHost);
      postureHdr->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 11.5px; font-weight: 600; background: transparent; }")
                                    .arg(pal.textMuted.name()));
      errorKindsGrid_->addWidget(postureHdr, row++, 0, 1, 4);

      const double ratio = static_cast<double>(sameHandShift) / static_cast<double>(shiftedKnown);
      const QString summary = L("Left Shift: %1 · Right Shift: %2 · Same-hand Shift: %3 (%4/%5)",
                                "左 Shift：%1 · 右 Shift：%2 · 同手 Shift 占比：%3（%4/%5）")
                                  .arg(timesText(leftShift), timesText(rightShift), fmtPct(ratio))
                                  .arg(sameHandShift)
                                  .arg(shiftedKnown);
      const QString tipText =
          (sameHandWarnOn && shiftedKnown >= 3)
              ? QStringLiteral(" — ") +
                    (ratio > 0.25 ? L("try alternating opposite-hand Shift for less wrist strain.", "建议改用异手 Shift 以降低手腕负担。")
                                  : L("solid opposite-hand Shift habit.", "异手 Shift 手法很规范。"))
              : QString();
      auto* postureLbl = new QLabel(summary + tipText, gridHost);
      postureLbl->setWordWrap(true);
      postureLbl->setProperty("role", QStringLiteral("muted"));
      repolishWidget(postureLbl);
      errorKindsGrid_->addWidget(postureLbl, row++, 0, 1, 4);
    }
    errorKindsGrid_->setColumnStretch(3, 1);
  } else {
    if (errorKindsCard_) errorKindsCard_->show();
    errorKindsTitle_->setText(L("Error types", "错误类型"));
    std::vector<std::pair<core::ErrorKind, int>> kinds(agg.errorKinds.begin(), agg.errorKinds.end());
    std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    int totalErr = 0;
    for (const auto& [k, c] : kinds) totalErr += c;

    errorKindsNote_->setText(L("%1 first-try misses, classified by how the wrong key relates to its neighbours",
                               "共 %1 次首次出错，按打错键与前后字母关系自动分类").arg(totalErr));
    errorKindsNote_->setToolTip(errorKindsNote_->text());
    if (kinds.empty() || totalErr == 0) {
      auto* none = new QLabel(L("No misses in the current range.", "当前筛选范围内没有错误记录。"), gridHost);
      none->setProperty("role", QStringLiteral("muted"));
      repolishWidget(none);
      errorKindsGrid_->addWidget(none, 0, 0, 1, 4);
    } else {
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
        auto* bar = new KindBar(static_cast<double>(cnt) / totalErr, gridHost);
        bar->setFixedWidth(160);
        bar->setToolTip(fullTip);
        auto* count = new QLabel(QStringLiteral("%1 · %2%").arg(timesText(cnt)).arg(100.0 * cnt / totalErr, 0, 'f', 1),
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

  for (const auto& [k, cnt] : (isZhErrors||isCodeErrors?baseErrors.confusions:agg.confusions)) {
    ConfEntry ce{k.target, k.typed, cnt, std::nullopt};
    if (auto mit = agg.confMeta.find(k); mit != agg.confMeta.end()) ce.meta = mit->second;
    confList.push_back(ce);
    byTarget[ce.target] += cnt;
    maxCell = std::max(maxCell, cnt);
  }

  if (errorsPairCard_) {
    errorsPairCard_->setVisible(!confList.empty());
  }
  if (confList.empty()) {
    confusionMatrixTable_->clear();
    confusionMatrixTable_->setRowCount(0);
    confusionMatrixTable_->setColumnCount(0);
    confusionPairsTable_->clear();
    confusionPairsTable_->setRowCount(0);
    return;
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

  // Preserve the raw expected key separately from localized labels (e.g. Space).
  const auto expectedItem = [isZhErrors,isCodeErrors](char target, const QString& label) {
    auto* item = new QTableWidgetItem(label);
    if (!isZhErrors && !isCodeErrors && core::isLowerLetter(target)) {
      const QString key = QString(QChar::fromLatin1(target));
      item->setData(kKeyIdRole, key);
      item->setToolTip(L("View letter details · %1", "查看字母详情 · %1").arg(key));
    }
    return item;
  };
  QStringList colHeaders;
  for (char32_t ch : topCols) colHeaders.push_back(glyph(ch));
  if (hasOther) colHeaders.push_back(L("Other", "其他"));

  confusionMatrixTable_->verticalHeader()->setVisible(true);
  confusionMatrixTable_->setHorizontalHeaderLabels(colHeaders);

  for (int r = 0; r < static_cast<int>(targetVec.size()); ++r) {
    const char targetCh = targetVec[static_cast<size_t>(r)].first;
    const char32_t target32 = static_cast<unsigned char>(targetCh);
    confusionMatrixTable_->setVerticalHeaderItem(r, expectedItem(targetCh, glyph(target32)));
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
    confusionPairsTable_->setItem(i, 0, expectedItem(ce.target, pairTxt));
    confusionPairsTable_->setItem(i, 1, new QTableWidgetItem(QString::number(ce.count)));
    confusionPairsTable_->setItem(i, 2, new QTableWidgetItem(fmt::relationForPair(target32, ce.typed, layoutId, ce.meta)));
  }
  confusionPairsTable_->resizeColumnsToContents();
  fitTableHeight(confusionPairsTable_);
  updateErrorsLayoutDirection();
}

// Matrix + pairs sit side by side (6:4) when the content area is at least 860 px wide.
void StatsView::updateErrorsLayoutDirection() {
  if (!errorsPairLayout_ || !errorsScroll_) return;
  // Measured without the gutter so a scroll bar coming or going cannot flip the direction.
  const QWidget* content = errorsScroll_->widget();
  const int right = content && content->layout() ? content->layout()->contentsMargins().right() : 0;
  const bool wide = errorsScroll_->viewport()->width() - right >= kErrorsSideBySideMinW - 8;
  const auto dir = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
  if (errorsPairLayout_->direction() != dir) {
    errorsPairLayout_->setDirection(dir);
    errorsPairLayout_->setStretch(0, wide ? 6 : 0);
    errorsPairLayout_->setStretch(1, wide ? 4 : 0);
    errorsPairLayout_->setSpacing(wide ? 16 : 12);
  }
}

}  // namespace weakkey::ui
