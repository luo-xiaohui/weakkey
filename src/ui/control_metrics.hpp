#pragma once

#include "ui/generated_tokens.hpp"

#include <QAbstractButton>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QEnterEvent>
#include <QFontMetricsF>
#include <QHoverEvent>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QStyleOptionSpinBox>

#include <algorithm>
#include <cmath>

namespace weakkey::ui {

namespace detail {

// Take the inherited member pointer in a derived scope. The receiver is the
// real widget, which need not be an instance of either probe class.
class ComboOptionProbe final : public QComboBox {
 public:
  static void initOpt(const QComboBox* combo, QStyleOptionComboBox* opt) {
    (combo->*&ComboOptionProbe::initStyleOption)(opt);
  }
};

class SpinOptionProbe final : public QSpinBox {
 public:
  static void initOpt(const QSpinBox* spin, QStyleOptionSpinBox* opt) {
    (spin->*&SpinOptionProbe::initStyleOption)(opt);
  }
  static QString digits(const QSpinBox* spin, int value) {
    return (spin->*&SpinOptionProbe::textFromValue)(value);
  }
};

inline qreal measureTextExtent(const QFontMetricsF& fm, const QString& text) {
  if (text.isEmpty()) return 0.0;
  const qreal advance = fm.horizontalAdvance(text);
  const QRectF ink = fm.boundingRect(text);
  const qreal allowance = std::max<qreal>(1.0, fm.height());
  if (!ink.isValid() || !std::isfinite(ink.left()) || !std::isfinite(ink.right()) ||
      ink.left() < -allowance || ink.right() > advance + allowance) {
    return advance;
  }
  return std::max(advance, ink.right()) - std::min<qreal>(0.0, ink.left());
}

inline void fitEditField(QWidget* widget, QStyleOptionComplex& opt, QStyle::ComplexControl control,
                         QStyle::SubControl field, int requiredText, int margin, int fixedHeight,
                         bool clampToMinHint = true) {
  if (fixedHeight > 0) widget->setFixedHeight(fixedHeight);
  opt.subControls = QStyle::SC_All;
  const auto editWidth = [&](const QRect& rect) {
    opt.rect = rect;
    return widget->style()->subControlRect(control, &opt, field, widget).width();
  };
  const QRect probe(0, 0, 1000, fixedHeight > 0 ? widget->height() : widget->sizeHint().height());
  const int chrome = std::max(0, probe.width() - editWidth(probe));
  const int measured = requiredText + chrome + margin;
  widget->setFixedWidth(clampToMinHint ? std::max(widget->minimumSizeHint().width(), measured) : measured);

  // Recheck at the actual size: a style can round or change its insets at narrow widths.
  // Stop if a custom style reports a constant or invalid edit rectangle.
  int available = editWidth(widget->rect());
  while (available < requiredText) {
    widget->setFixedWidth(widget->width() + requiredText - available);
    const int next = editWidth(widget->rect());
    if (next <= available) break;
    available = next;
  }
}

}  // namespace detail

inline void fitComboBoxWidth(QComboBox* combo, int fixedHeight = 0) {
  if (!combo) return;
  combo->ensurePolished();
  const QFontMetricsF fm(combo->font(), combo);
  qreal maxText = detail::measureTextExtent(fm, combo->currentText());
  for (int i = 0; i < combo->count(); ++i) {
    maxText = std::max(maxText, detail::measureTextExtent(fm, combo->itemText(i)));
  }
  QStyleOptionComboBox opt;
  detail::ComboOptionProbe::initOpt(combo, &opt);
  // Fusion leaves two pixels on either side of the label.
  detail::fitEditField(combo, opt, QStyle::CC_ComboBox, QStyle::SC_ComboBoxEditField,
                       static_cast<int>(std::ceil(maxText)), 4, fixedHeight);
}

inline void fitComboBoxCurrentWidth(QComboBox* combo, int fixedHeight = 0) {
  if (!combo) return;
  combo->ensurePolished();
  const QFontMetricsF fm(combo->font(), combo);
  const qreal textW = detail::measureTextExtent(fm, combo->currentText());
  QStyleOptionComboBox opt;
  detail::ComboOptionProbe::initOpt(combo, &opt);
  detail::fitEditField(combo, opt, QStyle::CC_ComboBox, QStyle::SC_ComboBoxEditField,
                       static_cast<int>(std::ceil(textW)), 4, fixedHeight, /*clampToMinHint=*/false);
}

inline void fitSpinBoxWidth(QSpinBox* spin, const QString& sampleDigits = QStringLiteral("200"),
                            int fixedHeight = 0) {
  if (!spin) return;
  spin->ensurePolished();
  const QFontMetricsF fm(spin->font(), spin);
  const auto measure = [&](const QString& digits) {
    return detail::measureTextExtent(fm, spin->prefix() + digits + spin->suffix());
  };
  qreal maxText = std::max(measure(sampleDigits), detail::measureTextExtent(fm, spin->specialValueText()));
  // Proportional digits can make an interior value wider than the maximum.
  if (qint64(spin->maximum()) - spin->minimum() <= 1000) {
    for (qint64 n = spin->minimum(); n <= spin->maximum(); ++n) {
      maxText = std::max(maxText, measure(detail::SpinOptionProbe::digits(spin, static_cast<int>(n))));
    }
  } else {
    for (int n : {spin->minimum(), spin->value(), spin->maximum()}) {
      maxText = std::max(maxText, measure(detail::SpinOptionProbe::digits(spin, n)));
    }
  }
  QStyleOptionSpinBox opt;
  detail::SpinOptionProbe::initOpt(spin, &opt);
  // Allow for the embedded line edit's margins and cursor.
  detail::fitEditField(spin, opt, QStyle::CC_SpinBox, QStyle::SC_SpinBoxEditField,
                       static_cast<int>(std::ceil(maxText)), 8, fixedHeight, /*clampToMinHint=*/false);
}

inline void fitDeckCapsuleWidth(QAbstractButton* button, int fixedHeight = 0) {
  if (!button) return;
  button->ensurePolished();
  if (fixedHeight > 0) button->setFixedHeight(fixedHeight);
  const QFontMetricsF fm(button->font(), button);
  QString displayText = button->text();
  displayText.replace(QStringLiteral("&&"), QStringLiteral("&"));
  const qreal textW = detail::measureTextExtent(fm, displayText);
  const int iconW = button->icon().isNull() ? 0 : (button->iconSize().width() + 6);
  // Horizontal padding (10px left + 8px right) + gap (6px) + custom 10px chevron.
  constexpr int kCapsuleChrome = 36;
  constexpr int kMinCapsuleWidth = 56;
  const int desired = static_cast<int>(std::ceil(textW)) + iconW + kCapsuleChrome;
  const int clamped = std::clamp(desired, kMinCapsuleWidth, tokens::kDeckCapsuleMaxWidth);
  button->setMinimumWidth(kMinCapsuleWidth);
  button->setMaximumWidth(tokens::kDeckCapsuleMaxWidth);
  button->setFixedWidth(clamped);
}

inline void resyncWidgetHover(QWidget* widget) {
  if (!widget) return;
  if (auto* btn = qobject_cast<QAbstractButton*>(widget); btn && btn->isDown()) btn->setDown(false);
  const QPoint global = QCursor::pos();
  const QPoint local = widget->mapFromGlobal(global);
  const bool inside = widget->isVisible() && widget->rect().contains(local);
  if (inside != widget->underMouse()) {
    widget->setAttribute(Qt::WA_UnderMouse, inside);
    if (inside) {
      QEnterEvent enter(local, widget->window()->mapFromGlobal(global), global);
      QCoreApplication::sendEvent(widget, &enter);
    } else {
      QEvent leave(QEvent::Leave);
      QCoreApplication::sendEvent(widget, &leave);
    }
    const QPointF outside(-1, -1);
    QHoverEvent hover(inside ? QEvent::HoverEnter : QEvent::HoverLeave,
                      inside ? QPointF(local) : outside, global, inside ? outside : QPointF(local));
    QCoreApplication::sendEvent(widget, &hover);
  }
  widget->update();
}

}  // namespace weakkey::ui
