#pragma once

// Header-only rounded metric card (title + primary value + optional caption).
// Deliberately free of Q_OBJECT so it needs no moc step and no build-system entry.

#include "ui/theme_manager.hpp"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QObject>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QString>
#include <QStringList>
#include <QTextLayout>
#include <QVBoxLayout>
#include <QtGlobal>

#include <algorithm>

namespace weakkey::ui {

// Tabular (fixed-width) digits so live / refreshed numbers never jitter sideways.
// Style-sheet font sizes keep the feature: QFont::resolve() carries unset features over.
inline void enableTabularDigits(QWidget* w) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  if (w == nullptr) return;
  QFont f = w->font();
  f.setFeature(QFont::Tag("tnum"), 1);
  w->setFont(f);
#else
  Q_UNUSED(w);
#endif
}

// Plain-text word wrap limited to `maxLines`; the last line is elided with "…".
inline QString elideToLines(const QString& text, const QFont& font, int width, int maxLines, bool* elided = nullptr) {
  if (elided) *elided = false;
  if (text.isEmpty() || width <= 0 || maxLines <= 0) return text;
  const QFontMetrics fm(font);
  QTextLayout layout(text, font);
  QTextOption opt;
  opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  layout.setTextOption(opt);
  QStringList lines;
  layout.beginLayout();
  for (int i = 0; i < maxLines; ++i) {
    QTextLine line = layout.createLine();
    if (!line.isValid()) break;
    line.setLineWidth(width);
    if (i == maxLines - 1) {
      const QString rest = text.mid(line.textStart());
      const QString shown = fm.elidedText(rest, Qt::ElideRight, width);
      if (elided) *elided = shown != rest;
      lines.push_back(shown);
      break;
    }
    lines.push_back(text.mid(line.textStart(), line.textLength()).trimmed());
  }
  layout.endLayout();
  return lines.join(QLatin1Char('\n'));
}

class MetricTile : public QFrame {
 public:
  // Semantic colour roles resolve against the live palette, so a theme switch never
  // leaves stale hard-coded colours behind.
  enum class Tone { Normal, Muted, Accent, Ok, Err };

  explicit MetricTile(const QString& title = {}, QWidget* parent = nullptr) : QFrame(parent) {
    setObjectName(QStringLiteral("wkMetricTile"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setMinimumWidth(96);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(5, 4, 5, 4);
    lay->setSpacing(2);

    valueLabel_ = new QLabel(QStringLiteral("—"), this);
    valueLabel_->setTextFormat(Qt::PlainText);
    // Inline status capsule to the right of the value, e.g. "98.0%  [On target]".
    badgeLabel_ = new QLabel(this);
    badgeLabel_->setTextFormat(Qt::PlainText);
    badgeLabel_->setFixedHeight(18);
    badgeLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    badgeLabel_->hide();
    valueRow_ = new QHBoxLayout();
    valueRow_->setContentsMargins(0, 0, 0, 0);
    valueRow_->setSpacing(8);
    valueRow_->addWidget(valueLabel_, 0, Qt::AlignVCenter);
    valueRow_->addWidget(badgeLabel_, 0, Qt::AlignVCenter);
    valueRow_->addStretch(1);

    titleLabel_ = new QLabel(this);
    titleLabel_->setTextFormat(Qt::PlainText);
    // Titles stay on one line; long ones are elided and the full text moves to the tooltip.
    titleLabel_->setWordWrap(false);
    titleLabel_->setMinimumWidth(1);
    titleLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    subLabel_ = new QLabel(this);
    subLabel_->setTextFormat(Qt::RichText);
    subLabel_->setWordWrap(true);
    subLabel_->setMinimumWidth(1);
    subLabel_->hide();

    lay->addLayout(valueRow_);
    lay->addWidget(titleLabel_);
    lay->addWidget(subLabel_);
    lay->addStretch(1);

    QObject::connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
                     [this]() { refreshTheme(); });
    refreshTheme();
    setTitle(title);
  }

  void setTitle(const QString& title, const QString& tooltip = {}) {
    fullTitle_ = title;
    tooltip_ = tooltip;
    elideTitle();
  }

  void setValue(const QString& value, Tone tone = Tone::Normal) {
    valueLabel_->setText(value);
    if (tone != valueTone_) {
      valueTone_ = tone;
      refreshTheme();
    }
  }

  // Caption below the title. `richText` may contain inline markup (e.g. a status pill).
  void setSubtitle(const QString& richText, Tone tone = Tone::Muted) {
    subPlain_.clear();
    subMaxLines_ = 0;
    subLabel_->setTextFormat(Qt::RichText);
    subLabel_->setWordWrap(true);
    subLabel_->setToolTip(QString());
    subLabel_->setText(richText);
    subLabel_->setVisible(!richText.isEmpty());
    if (tone != subTone_) {
      subTone_ = tone;
      refreshTheme();
    }
  }

  // Plain caption capped at `maxLines` (elided with "…"); the full text moves to the tooltip.
  void setSubtitleText(const QString& plain, int maxLines, Tone tone = Tone::Muted) {
    subPlain_ = plain;
    subMaxLines_ = std::max(1, maxLines);
    subLabel_->setTextFormat(Qt::PlainText);
    subLabel_->setWordWrap(false);
    subLabel_->setVisible(!plain.isEmpty());
    if (tone != subTone_) {
      subTone_ = tone;
      refreshTheme();
    }
    elideSubtitle();
  }

  void setInlineBadge(const QString& text, Tone tone) {
    badgeLabel_->setText(text);
    badgeLabel_->setVisible(!text.isEmpty());
    badgeTone_ = tone;
    refreshTheme();
  }

  // Put the title above the value (advice-card style) instead of below it.
  void setCaptionAbove(bool above) {
    detachTitle();
    auto* lay = static_cast<QVBoxLayout*>(layout());
    lay->setContentsMargins(above ? 12 : 5, 8, above ? 12 : 5, 9);
    lay->setSpacing(above ? 3 : 0);
    lay->insertWidget(above ? 0 : 1, titleLabel_);
    captionPlacement_ = above ? Caption::Above : Caption::Below;
    refreshTheme();
  }

  // Compact tiles: tighter padding / spacing and a 22 px value (results page, ~74 px tall).
  void setCompact(bool compact) {
    if (compact == compact_) return;
    compact_ = compact;
    auto* lay = static_cast<QVBoxLayout*>(layout());
    if (compact_) {
      lay->setContentsMargins(5, 7, 5, 8);
      lay->setSpacing(0);
      if (!valuePxExplicit_) valuePx_ = 22;
    } else {
      lay->setContentsMargins(5, 4, 5, 4);
      lay->setSpacing(2);
      if (!valuePxExplicit_) valuePx_ = 26;
    }
    refreshTheme();
    elideTitle();
    elideSubtitle();
  }
  bool isCompact() const { return compact_; }

  void setValuePixelSize(int px) {
    valuePx_ = px;
    valuePxExplicit_ = true;
    refreshTheme();
  }

  QString value() const { return valueLabel_->text(); }

 protected:
  void resizeEvent(QResizeEvent* event) override {
    QFrame::resizeEvent(event);
    elideTitle();
    elideSubtitle();
  }

  void refreshTheme() {
    const ThemePalette& pal = ThemeManager::instance().palette();
    const QString background = captionPlacement_ == Caption::Below ? QStringLiteral("transparent")
                                                                   : ThemeManager::cssColor(pal.surfaceAlt);
    setStyleSheet(QStringLiteral("QFrame#wkMetricTile { background: %1; border: none; border-radius: %2px; }")
                      .arg(background).arg(tokens::kSubCardRadius));
    valueLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: %2px; font-weight: 600; background: transparent;")
                                   .arg(ThemeManager::cssColor(toneColor(valueTone_, pal)))
                                   .arg(valuePx_));
    enableTabularDigits(valueLabel_);
    // Compact KPI tiles: numbers have no descenders, so trim the unused half of the descent.
    if (compact_ && captionPlacement_ == Caption::Below) {
      QFont vf = valueLabel_->font();
      vf.setPixelSize(valuePx_);
      vf.setWeight(QFont::DemiBold);
      const QFontMetrics vfm(vf);
      valueLabel_->setFixedHeight(vfm.ascent() + std::max(2, vfm.descent() / 2));
    } else {
      valueLabel_->setMinimumHeight(0);
      valueLabel_->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    titleLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: %2px; background: transparent;")
                                   .arg(ThemeManager::cssColor(pal.textMuted))
                                   .arg(compact_ ? 11 : 12));
    subLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; background: transparent;")
                                 .arg(ThemeManager::cssColor(toneColor(subTone_, pal))));
    const QColor soft = badgeTone_ == Tone::Ok ? pal.okSoft : badgeTone_ == Tone::Err ? pal.errSoft : pal.focusSoft;
    badgeLabel_->setStyleSheet(
        QStringLiteral("background: %1; color: %2; font-size: 11px; font-weight: 600; padding: 0 6px; border-radius: 9px;")
            .arg(ThemeManager::cssColor(soft), toneColor(badgeTone_, pal).name()));
  }

 private:
  int innerWidth() const {
    const QMargins m = layout() ? layout()->contentsMargins() : QMargins();
    return std::max(1, contentsRect().width() - m.left() - m.right());
  }

  void detachTitle() {
    static_cast<QVBoxLayout*>(layout())->removeWidget(titleLabel_);
  }

  void elideTitle() {
    titleLabel_->ensurePolished();
    const int avail = innerWidth();
    const QString shown = QFontMetrics(titleLabel_->font()).elidedText(fullTitle_, Qt::ElideRight, avail);
    titleLabel_->setText(shown);
    const QString tip = tooltip_.isEmpty() ? (shown != fullTitle_ ? fullTitle_ : QString()) : tooltip_;
    titleLabel_->setToolTip(tip);
    setToolTip(tip);
  }

  void elideSubtitle() {
    if (subMaxLines_ <= 0) return;
    subLabel_->ensurePolished();
    bool elided = false;
    const QString shown = elideToLines(subPlain_, subLabel_->font(), innerWidth(), subMaxLines_, &elided);
    subLabel_->setText(shown);
    subLabel_->setToolTip(elided ? subPlain_ : QString());
  }

  static QColor toneColor(Tone tone, const ThemePalette& pal) {
    switch (tone) {
      case Tone::Normal:
        return pal.text;
      case Tone::Muted:
        return pal.textMuted;
      case Tone::Accent:
        return pal.accentText;
      case Tone::Ok:
        return pal.ok;
      case Tone::Err:
        return pal.err;
    }
    return pal.text;
  }

  enum class Caption { Below, Above };

  QLabel* valueLabel_ = nullptr;
  QLabel* badgeLabel_ = nullptr;
  QLabel* titleLabel_ = nullptr;
  QLabel* subLabel_ = nullptr;
  QHBoxLayout* valueRow_ = nullptr;
  QString fullTitle_;
  QString tooltip_;
  QString subPlain_;
  int subMaxLines_ = 0;
  Tone valueTone_ = Tone::Normal;
  Tone badgeTone_ = Tone::Normal;
  Tone subTone_ = Tone::Muted;
  int valuePx_ = 26;
  bool valuePxExplicit_ = false;
  bool compact_ = false;
  Caption captionPlacement_ = Caption::Below;
};

} // namespace weakkey::ui
