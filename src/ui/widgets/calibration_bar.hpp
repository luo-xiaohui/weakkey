#pragma once

// Header-only segmented calibration progress bar shared by the practice header and the stats
// first-run page. Reads the dynamic "done" / "total" properties; no Q_OBJECT, so no moc step.

#include "ui/theme_manager.hpp"

#include <QPainter>
#include <QSizePolicy>
#include <QVariant>
#include <QWidget>

#include <algorithm>

namespace weakkey::ui {

class CalibrationBarWidget final : public QWidget {
 public:
  explicit CalibrationBarWidget(QWidget* parent = nullptr, int width = 48) : QWidget(parent) {
    setFixedSize(width, 12);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const auto& pal = ThemeManager::instance().palette();
    const int total = std::max(1, property("total").toInt());
    const int done = std::max(0, property("done").toInt());
    const qreal gap = 3.0;
    const qreal segW = (width() - gap * (total - 1)) / static_cast<qreal>(total);
    const qreal segH = 4.0;
    const qreal y = (height() - segH) * 0.5;
    p.setPen(Qt::NoPen);
    for (int i = 0; i < total; ++i) {
      const qreal x = i * (segW + gap);
      p.setBrush(i < done ? pal.accent : pal.border);
      p.drawRoundedRect(QRectF(x, y, segW, segH), 2.0, 2.0);
    }
  }
};

} // namespace weakkey::ui
