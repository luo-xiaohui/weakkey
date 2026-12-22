#pragma once

// Header-only Shift usage and posture diagnostics card for the Code track.
// No Q_OBJECT, so no moc step or CMakeLists.txt changes are needed.

#include "core/metrics_engine.hpp"
#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QColor>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRectF>
#include <QSizePolicy>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace weakkey::ui {

class ShiftDiagnosticsCard final : public QWidget {
 public:
  explicit ShiftDiagnosticsCard(QWidget* parent = nullptr) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    card_ = new QFrame(this);
    card_->setObjectName(QStringLiteral("shiftDiagnosticsCardFrame"));
    outer->addWidget(card_);

    auto* root = new QVBoxLayout(card_);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);

    // Header row: title + sample count summary
    auto* header = new QHBoxLayout();
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(8);
    titleLabel_ = new QLabel(card_);
    sampleLabel_ = new QLabel(card_);
    sampleLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    header->addWidget(titleLabel_, 0);
    header->addStretch(1);
    header->addWidget(sampleLabel_, 0);
    root->addLayout(header);

    // Empty state label
    emptyLabel_ = new QLabel(card_);
    emptyLabel_->setWordWrap(true);
    root->addWidget(emptyLabel_);

    // Content container (shown when leftShift + rightShift > 0)
    contentWidget_ = new QWidget(card_);
    auto* content = new QVBoxLayout(contentWidget_);
    content->setContentsMargins(0, 2, 0, 0);
    content->setSpacing(10);

    // Bar 1: Left vs Right Shift share
    {
      auto* row = new QVBoxLayout();
      row->setContentsMargins(0, 0, 0, 0);
      row->setSpacing(4);
      auto* labels = new QHBoxLayout();
      labels->setContentsMargins(0, 0, 0, 0);
      leftShiftLabel_ = new QLabel(contentWidget_);
      rightShiftLabel_ = new QLabel(contentWidget_);
      rightShiftLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      labels->addWidget(leftShiftLabel_);
      labels->addStretch(1);
      labels->addWidget(rightShiftLabel_);
      lrBar_ = new SplitBarWidget(contentWidget_);
      row->addLayout(labels);
      row->addWidget(lrBar_);
      content->addLayout(row);
    }

    // Bar 2: Opposite-hand vs Same-hand Shift share
    {
      auto* row = new QVBoxLayout();
      row->setContentsMargins(0, 0, 0, 0);
      row->setSpacing(4);
      auto* labels = new QHBoxLayout();
      labels->setContentsMargins(0, 0, 0, 0);
      oppHandLabel_ = new QLabel(contentWidget_);
      sameHandLabel_ = new QLabel(contentWidget_);
      sameHandLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      labels->addWidget(oppHandLabel_);
      labels->addStretch(1);
      labels->addWidget(sameHandLabel_);
      handBar_ = new SplitBarWidget(contentWidget_);
      postureHintLabel_ = new QLabel(contentWidget_);
      postureHintLabel_->setWordWrap(true);
      row->addLayout(labels);
      row->addWidget(handBar_);
      row->addWidget(postureHintLabel_);
      content->addLayout(row);
    }

    // Top 5 same-hand Shift symbols
    {
      auto* symSection = new QVBoxLayout();
      symSection->setContentsMargins(0, 2, 0, 0);
      symSection->setSpacing(6);
      symHeaderLabel_ = new QLabel(contentWidget_);
      symSection->addWidget(symHeaderLabel_);

      symChipsRow_ = new QHBoxLayout();
      symChipsRow_->setContentsMargins(0, 0, 0, 0);
      symChipsRow_->setSpacing(8);
      symSection->addLayout(symChipsRow_);

      noSameHandLabel_ = new QLabel(contentWidget_);
      noSameHandLabel_->setWordWrap(true);
      symSection->addWidget(noSameHandLabel_);
      content->addLayout(symSection);
    }

    root->addWidget(contentWidget_);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() { restyleForTheme(); });
    connect(&I18n::instance(), &I18n::languageChanged, this, [this]() { rebuildContent(); });

    rebuildContent();
    restyleForTheme();
  }

  void setData(const core::TrackBaseStats& baseStats,
               const std::function<void(const QString& unitKey)>& onOpenSymbol) {
    stats_ = baseStats;
    onOpenSymbol_ = onOpenSymbol;
    rebuildContent();
    restyleForTheme();
  }

  void restyleForTheme() {
    const auto& pal = ThemeManager::instance().palette();
    card_->setStyleSheet(QStringLiteral(
        "QFrame#shiftDiagnosticsCardFrame {"
        "  background: %1;"
        "  border: 1px solid %2;"
        "  border-radius: %3px;"
        "}")
                             .arg(pal.surface.name(), pal.border.name())
                             .arg(tokens::kCardRadius));

    titleLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 14px; font-weight: 600; background: transparent;")
            .arg(pal.text.name()));
    sampleLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; background: transparent;").arg(pal.textMuted.name()));
    emptyLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; background: transparent; padding: 4px 0;")
            .arg(pal.textMuted.name()));

    leftShiftLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-weight: 500; background: transparent;")
            .arg(pal.text2.name()));
    rightShiftLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-weight: 500; background: transparent;")
            .arg(pal.text2.name()));

    oppHandLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-weight: 600; background: transparent;")
            .arg(pal.ok.name()));
    sameHandLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-weight: 600; background: transparent;")
            .arg(pal.accentText.name()));
    postureHintLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; background: transparent; padding-top: 2px;")
            .arg(pal.accentText.name()));

    symHeaderLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-weight: 500; background: transparent;")
            .arg(pal.textMuted.name()));
    noSameHandLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; font-weight: 500; background: transparent;")
            .arg(pal.ok.name()));

    lrBar_->setColors(pal.verify, pal.accent, pal.barTrack);
    handBar_->setColors(pal.ok, pal.accent, pal.barTrack);

    const QString chipCss = QStringLiteral(
        "QPushButton {"
        "  background: %1;"
        "  color: %2;"
        "  border: 1px solid %3;"
        "  border-radius: %4px;"
        "  padding: 4px 10px;"
        "  font-size: 12px;"
        "  font-weight: 600;"
        "}"
        "QPushButton:hover {"
        "  background: %5;"
        "  border-color: %6;"
        "  color: %6;"
        "}"
        "QPushButton:pressed {"
        "  background: %5;"
        "  border-color: %7;"
        "}")
                                .arg(pal.surfaceAlt.name(), pal.text.name(), pal.border.name())
                                .arg(tokens::kChipRadius)
                                .arg(ThemeManager::cssColor(pal.accentSoft), pal.accent.name(),
                                     pal.accentPressed.name());
    for (QPushButton* btn : chipButtons_) {
      btn->setStyleSheet(chipCss);
    }
  }

 private:
  class SplitBarWidget final : public QWidget {
   public:
    explicit SplitBarWidget(QWidget* parent = nullptr) : QWidget(parent) {
      setFixedHeight(tokens::kBarHeight);
      setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setRatio(double leftRatio, bool hasRight) {
      leftRatio_ = std::clamp(leftRatio, 0.0, 1.0);
      hasRight_ = hasRight;
      update();
    }

    void setColors(const QColor& left, const QColor& right, const QColor& track) {
      leftColor_ = left;
      rightColor_ = right;
      trackColor_ = track;
      update();
    }

   protected:
    void paintEvent(QPaintEvent* /*event*/) override {
      QPainter p(this);
      p.setRenderHint(QPainter::Antialiasing, true);
      const QRectF full(0.0, 0.0, static_cast<qreal>(width()), static_cast<qreal>(height()));
      const qreal radius = full.height() * 0.5;
      p.setPen(Qt::NoPen);

      QPainterPath clip;
      clip.addRoundedRect(full, radius, radius);
      p.setClipPath(clip);

      p.setBrush(trackColor_);
      p.drawRect(full);

      const qreal w = full.width();
      const qreal leftW = w * static_cast<qreal>(leftRatio_);
      const qreal gap = (leftRatio_ > 0.0 && leftRatio_ < 1.0 && hasRight_) ? 2.0 : 0.0;
      if (leftW > 0.5) {
        p.setBrush(leftColor_);
        p.drawRect(QRectF(0.0, 0.0, std::max<qreal>(0.0, leftW - gap * 0.5), full.height()));
      }
      const qreal rightX = leftW + gap * 0.5;
      if (hasRight_ && rightX < w - 0.5) {
        p.setBrush(rightColor_);
        p.drawRect(QRectF(rightX, 0.0, std::max<qreal>(0.0, w - rightX), full.height()));
      }
    }

   private:
    double leftRatio_ = 0.0;
    bool hasRight_ = false;
    QColor leftColor_;
    QColor rightColor_;
    QColor trackColor_;
  };

  void clearSymbolChips() {
    for (QPushButton* btn : chipButtons_) {
      btn->deleteLater();
    }
    chipButtons_.clear();
    while (QLayoutItem* item = symChipsRow_->takeAt(0)) {
      delete item;
    }
  }

  void rebuildContent() {
    titleLabel_->setText(L("Shift Usage & Posture", "Shift 使用与手法诊断"));

    const int leftN = std::max(0, stats_.leftShift);
    const int rightN = std::max(0, stats_.rightShift);
    const int knownTotal = leftN + rightN;
    const int unknownN = std::max(0, stats_.unknownShift);

    QString sampleText = L("%1 side-known presses", "可识别侧别 %1 次").arg(groupedNumber(knownTotal));
    if (unknownN > 0) {
      sampleText += L(" · %1 unknown", " · 未识别 %1 次").arg(groupedNumber(unknownN));
    }
    sampleLabel_->setText(sampleText);

    if (knownTotal <= 0) {
      emptyLabel_->setText(L("No side-identifiable Shift presses yet — practice code symbols to see posture diagnostics.",
                             "暂无可识别左右侧的 Shift 样本，练习代码符号后将自动生成手法诊断。"));
      emptyLabel_->show();
      contentWidget_->hide();
      clearSymbolChips();
      return;
    }

    emptyLabel_->hide();
    contentWidget_->show();

    const double leftRatio = static_cast<double>(leftN) / static_cast<double>(knownTotal);
    const int leftPct = static_cast<int>(std::lround(leftRatio * 100.0));
    const int rightPct = 100 - leftPct;
    leftShiftLabel_->setText(L("Left Shift %1% (%2)", "左 Shift %1% (%2 次)")
                                 .arg(leftPct)
                                 .arg(groupedNumber(leftN)));
    rightShiftLabel_->setText(L("Right Shift %1% (%2)", "右 Shift %1% (%2 次)")
                                  .arg(rightPct)
                                  .arg(groupedNumber(rightN)));
    lrBar_->setRatio(leftRatio, rightN > 0);

    const int sameN = std::clamp(stats_.sameHandShift, 0, knownTotal);
    const double sameRatio = static_cast<double>(sameN) / static_cast<double>(knownTotal);
    const double oppRatio = 1.0 - sameRatio;
    const int samePct = static_cast<int>(std::lround(sameRatio * 100.0));
    const int oppPct = 100 - samePct;
    oppHandLabel_->setText(L("Opposite-hand %1%", "异手规范 %1%").arg(oppPct));
    sameHandLabel_->setText(L("Same-hand %1%", "同手代按 %1%").arg(samePct));
    handBar_->setRatio(oppRatio, sameN > 0);

    if (sameRatio > 0.25) {
      postureHintLabel_->setText(
          L("Same-hand Shift exceeds 25% — using the opposite-hand Shift helps reduce pinky strain.",
            "同手 Shift 占比高于 25%，建议配合异手 Shift 减轻小指与手腕负担。"));
      postureHintLabel_->show();
    } else {
      postureHintLabel_->hide();
    }

    symHeaderLabel_->setText(L("Top same-hand Shift symbols", "高频同手 Shift 符号"));
    clearSymbolChips();

    std::vector<std::pair<char, int>> topSyms;
    topSyms.reserve(stats_.sameHandBySymbol.size());
    for (const auto& [ch, count] : stats_.sameHandBySymbol) {
      if (count > 0) {
        topSyms.emplace_back(ch, count);
      }
    }
    std::sort(topSyms.begin(), topSyms.end(), [](const auto& a, const auto& b) {
      return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    if (topSyms.size() > 5) {
      topSyms.resize(5);
    }

    if (topSyms.empty()) {
      noSameHandLabel_->setText(L("No same-hand Shift habits detected — great posture.",
                                  "暂无同手 Shift 习惯，继续保持。"));
      noSameHandLabel_->show();
    } else {
      noSameHandLabel_->hide();
      for (const auto& [ch, count] : topSyms) {
        const QString sym = QString(QChar::fromLatin1(ch));
        auto* btn = new QPushButton(L("%1  %2", "%1  %2 次").arg(sym).arg(groupedNumber(count)), contentWidget_);
        btn->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setAutoDefault(false);
        btn->setToolTip(L("Inspect “%1” and start focused practice", "查看「%1」详情并专练").arg(sym));
        const QString unitKey = QStringLiteral("sym:") + sym;
        connect(btn, &QPushButton::clicked, this, [this, unitKey]() {
          if (onOpenSymbol_) {
            onOpenSymbol_(unitKey);
          }
        });
        symChipsRow_->addWidget(btn);
        chipButtons_.push_back(btn);
      }
      symChipsRow_->addStretch(1);
    }
  }

  core::TrackBaseStats stats_;
  std::function<void(const QString& unitKey)> onOpenSymbol_;

  QFrame* card_ = nullptr;
  QLabel* titleLabel_ = nullptr;
  QLabel* sampleLabel_ = nullptr;
  QLabel* emptyLabel_ = nullptr;
  QWidget* contentWidget_ = nullptr;

  QLabel* leftShiftLabel_ = nullptr;
  QLabel* rightShiftLabel_ = nullptr;
  SplitBarWidget* lrBar_ = nullptr;

  QLabel* oppHandLabel_ = nullptr;
  QLabel* sameHandLabel_ = nullptr;
  SplitBarWidget* handBar_ = nullptr;
  QLabel* postureHintLabel_ = nullptr;

  QLabel* symHeaderLabel_ = nullptr;
  QHBoxLayout* symChipsRow_ = nullptr;
  QLabel* noSameHandLabel_ = nullptr;
  std::vector<QPushButton*> chipButtons_;
};

} // namespace weakkey::ui
