#pragma once

// Header-only rounded metric card (title + primary value + optional caption).
// Deliberately free of Q_OBJECT so it needs no moc step and no build-system entry.

#include "ui/theme_manager.hpp"

#include <QColor>
#include <QFontMetrics>
#include <QResizeEvent>
#include <QFrame>
#include <QLabel>
#include <QObject>
#include <QSizePolicy>
#include <QString>
#include <QVBoxLayout>

#include <algorithm>

namespace weakkey::ui {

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
    titleLabel_ = new QLabel(this);
    titleLabel_->setTextFormat(Qt::PlainText);
    // Titles stay on one line; long ones are elided and the full text moves to the tooltip.
    titleLabel_->setWordWrap(false);
    titleLabel_->setMinimumWidth(1);
    titleLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    subLabel_ = new QLabel(this);
    subLabel_->setTextFormat(Qt::RichText);
    subLabel_->setWordWrap(true);
    subLabel_->hide();

    lay->addWidget(valueLabel_);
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
    subLabel_->setText(richText);
    subLabel_->setVisible(!richText.isEmpty());
    if (tone != subTone_) {
      subTone_ = tone;
      refreshTheme();
    }
  }

  // Put the title above the value (advice-card style) instead of below it.
  void setCaptionAbove(bool above) {
    auto* lay = static_cast<QVBoxLayout*>(layout());
    lay->removeWidget(titleLabel_);
    lay->insertWidget(above ? 0 : 1, titleLabel_);
  }

  void setValuePixelSize(int px) {
    valuePx_ = px;
    refreshTheme();
  }

  QString value() const { return valueLabel_->text(); }

 protected:
  void resizeEvent(QResizeEvent* event) override {
    QFrame::resizeEvent(event);
    elideTitle();
  }

  void refreshTheme() {
    const ThemePalette& pal = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral("QFrame#wkMetricTile { background: %1; border: 1px solid %2; border-radius: 10px; }")
                      .arg(ThemeManager::cssColor(pal.surfaceAlt), ThemeManager::cssColor(pal.border)));
    valueLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: %2px; font-weight: 700; background: transparent;")
                                   .arg(ThemeManager::cssColor(toneColor(valueTone_, pal)))
                                   .arg(valuePx_));
    titleLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; background: transparent;")
                                   .arg(ThemeManager::cssColor(pal.textMuted)));
    subLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; background: transparent;")
                                 .arg(ThemeManager::cssColor(toneColor(subTone_, pal))));
  }

 private:
  void elideTitle() {
    titleLabel_->ensurePolished();
    const int avail = std::max(1, contentsRect().width() - 28);
    const QString shown = QFontMetrics(titleLabel_->font()).elidedText(fullTitle_, Qt::ElideRight, avail);
    titleLabel_->setText(shown);
    const QString tip = tooltip_.isEmpty() ? (shown != fullTitle_ ? fullTitle_ : QString()) : tooltip_;
    titleLabel_->setToolTip(tip);
    setToolTip(tip);
  }

  static QColor toneColor(Tone tone, const ThemePalette& pal) {
    switch (tone) {
      case Tone::Normal:
        return pal.text;
      case Tone::Muted:
        return pal.textMuted;
      case Tone::Accent:
        return pal.accent;
      case Tone::Ok:
        return pal.ok;
      case Tone::Err:
        return pal.err;
    }
    return pal.text;
  }

  QLabel* valueLabel_ = nullptr;
  QLabel* titleLabel_ = nullptr;
  QLabel* subLabel_ = nullptr;
  QString fullTitle_;
  QString tooltip_;
  Tone valueTone_ = Tone::Normal;
  Tone subTone_ = Tone::Muted;
  int valuePx_ = 24;
};

} // namespace weakkey::ui
