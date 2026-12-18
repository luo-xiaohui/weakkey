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
    lay->setContentsMargins(14, 10, 14, 11);
    lay->setSpacing(2);

    valueLabel_ = new QLabel(QStringLiteral("—"), this);
    valueLabel_->setTextFormat(Qt::PlainText);
    // Inline status capsule to the right of the value, e.g. "98.0%  [On target]".
    badgeLabel_ = new QLabel(this);
    badgeLabel_->setTextFormat(Qt::RichText);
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

  // Rich-text capsule shown on the value row (empty hides it).
  void setInlineBadgeHtml(const QString& html) {
    badgeLabel_->setText(html);
    badgeLabel_->setVisible(!html.isEmpty());
  }

  // Put the title above the value (advice-card style) instead of below it.
  void setCaptionAbove(bool above) {
    detachTitle();
    auto* lay = static_cast<QVBoxLayout*>(layout());
    lay->insertWidget(above ? 0 : 1, titleLabel_);
    captionPlacement_ = above ? Caption::Above : Caption::Below;
    refreshTheme();
  }

  // Put the title on the value row, left of the value ("Next round  Push the speed a bit"):
  // saves a whole line on compact advice cards.
  void setCaptionInline(bool inlineCaption) {
    if (!inlineCaption) {
      setCaptionAbove(false);
      return;
    }
    detachTitle();
    titleLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    valueRow_->insertWidget(0, titleLabel_, 0, Qt::AlignVCenter);
    captionPlacement_ = Caption::Inline;
    refreshTheme();
    elideTitle();
  }

  // Compact tiles: tighter padding / spacing and a 22 px value (results page, ~74 px tall).
  void setCompact(bool compact) {
    if (compact == compact_) return;
    compact_ = compact;
    auto* lay = static_cast<QVBoxLayout*>(layout());
    if (compact_) {
      lay->setContentsMargins(12, 7, 12, 8);
      lay->setSpacing(0);
      if (!valuePxExplicit_) valuePx_ = 22;
    } else {
      lay->setContentsMargins(14, 10, 14, 11);
      lay->setSpacing(2);
      if (!valuePxExplicit_) valuePx_ = 24;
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
    setStyleSheet(QStringLiteral("QFrame#wkMetricTile { background: %1; border: 1px solid %2; border-radius: 10px; }")
                      .arg(ThemeManager::cssColor(pal.surfaceAlt), ThemeManager::cssColor(pal.border)));
    valueLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: %2px; font-weight: 700; background: transparent;")
                                   .arg(ThemeManager::cssColor(toneColor(valueTone_, pal)))
                                   .arg(valuePx_));
    enableTabularDigits(valueLabel_);
    // Compact KPI tiles: numbers have no descenders, so trim the unused half of the descent.
    if (compact_ && captionPlacement_ == Caption::Below) {
      QFont vf = valueLabel_->font();
      vf.setPixelSize(valuePx_);
      vf.setWeight(QFont::Bold);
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
    badgeLabel_->setStyleSheet(QStringLiteral("background: transparent;"));
  }

 private:
  int innerWidth() const {
    const QMargins m = layout() ? layout()->contentsMargins() : QMargins();
    return std::max(1, contentsRect().width() - m.left() - m.right());
  }

  void detachTitle() {
    if (captionPlacement_ == Caption::Inline) {
      valueRow_->removeWidget(titleLabel_);
      titleLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    } else {
      static_cast<QVBoxLayout*>(layout())->removeWidget(titleLabel_);
    }
  }

  void elideTitle() {
    titleLabel_->ensurePolished();
    const int full = std::max(1, contentsRect().width() - 28);
    const int avail = captionPlacement_ == Caption::Inline ? std::max(1, full / 2) : full;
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

  enum class Caption { Below, Above, Inline };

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
  Tone subTone_ = Tone::Muted;
  int valuePx_ = 24;
  bool valuePxExplicit_ = false;
  bool compact_ = false;
  Caption captionPlacement_ = Caption::Below;
};

} // namespace weakkey::ui
