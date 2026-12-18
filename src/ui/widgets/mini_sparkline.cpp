#include "ui/widgets/mini_sparkline.hpp"

#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <limits>

namespace weakkey::ui {

namespace {

constexpr double kPadX = 12.0;
constexpr double kPadTop = 10.0;
constexpr double kPadBottom = 10.0;
constexpr double kHeaderH = 24.0;

QColor alpha(QColor c, double a) {
  c.setAlphaF(static_cast<float>(std::clamp(a, 0.0, 1.0)));
  return c;
}

QString formatValue(double v, const QString& unit) {
  const int decimals = (unit == QStringLiteral("%") || std::abs(v) < 100.0) ? 1 : 0;
  QString s = QString::number(v, 'f', decimals);
  if (unit.isEmpty()) {
    return s;
  }
  if (unit == QStringLiteral("%")) {
    return s + unit;
  }
  return s + QLatin1Char(' ') + unit;
}

} // namespace

MiniSparklineWidget::MiniSparklineWidget(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(&I18n::instance(), &I18n::languageChanged, this, [this]() {
    updateGeometry();
    update();
  });
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          qOverload<>(&QWidget::update));
}

void MiniSparklineWidget::setSeries(const QString& title,
                                    const std::vector<std::optional<double>>& values,
                                    const QString& unit,
                                    const QColor& strokeColor,
                                    std::optional<double> refValue) {
  title_ = title;
  values_ = values;
  unit_ = unit;
  strokeColor_ = strokeColor;
  refValue_ = refValue;
  update();
}

QSize MiniSparklineWidget::sizeHint() const {
  return {240, 104};
}

QSize MiniSparklineWidget::minimumSizeHint() const {
  return {150, 84};
}

void MiniSparklineWidget::paintEvent(QPaintEvent* /*event*/) {
  const ThemePalette& pal = ThemeManager::instance().palette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);

  const QColor series = pal.dark ? QColor("#f0953a") : QColor("#d9772a");  // --series
  const QColor stroke = strokeColor_.isValid() ? strokeColor_ : series;

  // Soft card
  const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  // .mini { background: var(--soft); border-radius: 10px }
  p.setPen(Qt::NoPen);
  p.setBrush(pal.surfaceAlt);
  p.drawRoundedRect(card, 10.0, 10.0);

  // Collect valid points
  int validCount = 0;
  std::optional<double> latest;
  double lo = std::numeric_limits<double>::max();
  double hi = std::numeric_limits<double>::lowest();
  for (const auto& v : values_) {
    if (v && std::isfinite(*v)) {
      ++validCount;
      latest = *v;
      lo = std::min(lo, *v);
      hi = std::max(hi, *v);
    }
  }

  // Header: title (left) + latest value badge (right)
  QFont titleFont;
  titleFont.setPixelSize(12);
  QFont badgeFont;
  badgeFont.setPixelSize(11);
  badgeFont.setWeight(QFont::DemiBold);
  const QFontMetricsF fmT(titleFont);
  const QFontMetricsF fmB(badgeFont);

  double badgeW = 0.0;
  if (latest) {
    const QString txt = formatValue(*latest, unit_);
    badgeW = fmB.horizontalAdvance(txt) + 14.0;
    const QRectF badge(width() - kPadX - badgeW, kPadTop, badgeW, 18.0);
    p.setPen(Qt::NoPen);
    p.setBrush(alpha(stroke, pal.dark ? 0.20 : 0.13));
    p.drawRoundedRect(badge, 9.0, 9.0);
    p.setFont(badgeFont);
    p.setPen(pal.dark ? stroke.lighter(115) : stroke.darker(112));
    p.drawText(badge, Qt::AlignCenter, txt);
  }
  p.setFont(titleFont);
  p.setPen(pal.textMuted);
  p.drawText(QPointF(kPadX, kPadTop + 13.0),
             fmT.elidedText(title_, Qt::ElideRight, std::max(10.0, width() - 2 * kPadX - badgeW - 8.0)));

  const QRectF plot(kPadX + 2.0, kPadTop + kHeaderH + 4.0, std::max(10.0, width() - 2 * kPadX - 4.0),
                    std::max(10.0, height() - kPadTop - kHeaderH - kPadBottom - 6.0));

  if (validCount < 2) {
    QFont ef;
    ef.setPixelSize(12);
    p.setFont(ef);
    p.setPen(pal.textFaint);
    p.drawText(plot, Qt::AlignCenter, L("Not enough data", "数据不足"));
    return;
  }

  const std::optional<double> ref = refValue_ && std::isfinite(*refValue_) ? refValue_ : std::nullopt;
  if (ref) {
    lo = std::min(lo, *ref);
    hi = std::max(hi, *ref);
  }
  const double span = hi - lo;
  const double pad = span > 0 ? span * 0.12 : std::max(1.0, std::abs(hi) * 0.05);
  lo -= pad;
  hi += pad;

  const size_t n = values_.size();
  auto X = [&](size_t i) {
    return n <= 1 ? plot.center().x() : plot.left() + static_cast<double>(i) * plot.width() / static_cast<double>(n - 1);
  };
  auto Y = [&](double v) { return plot.top() + (1.0 - (v - lo) / (hi - lo)) * plot.height(); };

  // Dashed reference
  if (ref) {
    QPen dash(alpha(pal.textMuted, 0.75), 1.0);
    dash.setDashPattern({3.0, 3.0});
    p.setPen(dash);
    const double y = Y(*ref);
    p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
  }

  // Build runs of consecutive valid values (nulls break the line)
  std::vector<std::vector<QPointF>> runs;
  std::vector<QPointF> cur;
  for (size_t i = 0; i < n; ++i) {
    const auto& v = values_[i];
    if (v && std::isfinite(*v)) {
      cur.emplace_back(X(i), Y(*v));
    } else if (!cur.empty()) {
      runs.push_back(std::move(cur));
      cur.clear();
    }
  }
  if (!cur.empty()) {
    runs.push_back(std::move(cur));
  }

  QLinearGradient g(0, plot.top(), 0, plot.bottom());
  g.setColorAt(0.0, alpha(stroke, pal.dark ? 0.24 : 0.16));
  g.setColorAt(1.0, alpha(stroke, 0.0));
  for (const auto& run : runs) {
    if (run.size() < 2) {
      p.setPen(Qt::NoPen);
      p.setBrush(stroke);
      p.drawEllipse(run.front(), 1.8, 1.8);
      continue;
    }
    QPainterPath line(run.front());
    for (size_t i = 1; i < run.size(); ++i) {
      line.lineTo(run[i]);
    }
    QPainterPath area = line;
    area.lineTo(run.back().x(), plot.bottom());
    area.lineTo(run.front().x(), plot.bottom());
    area.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawPath(area);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(stroke, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(line);
  }

  // Latest point marker
  if (!runs.empty() && !runs.back().empty()) {
    const QPointF last = runs.back().back();
    p.setPen(QPen(pal.surfaceAlt, 2.0));
    p.setBrush(stroke);
    p.drawEllipse(last, 3.4, 3.4);
  }
}

} // namespace weakkey::ui
