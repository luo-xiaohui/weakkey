#include "ui/widgets/trend_chart.hpp"

#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QDateTime>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace weakkey::ui {

namespace {

constexpr double kPadL = 52.0;
constexpr double kPadR = 16.0;
constexpr double kPadT = 26.0;
constexpr double kPadB = 34.0;

QColor alpha(QColor c, double a) {
  c.setAlphaF(static_cast<float>(std::clamp(a, 0.0, 1.0)));
  return c;
}

double niceStep(double range, int count) {
  if (range <= 0.0 || count <= 0) {
    return 1.0;
  }
  const double raw = range / count;
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  const double norm = raw / mag;
  double nice = 10.0;
  if (norm <= 1.0) {
    nice = 1.0;
  } else if (norm <= 2.0) {
    nice = 2.0;
  } else if (norm <= 2.5) {
    nice = 2.5;
  } else if (norm <= 5.0) {
    nice = 5.0;
  }
  return nice * mag;
}

// Monotone cubic (Fritsch–Carlson): smooth curve that passes through every point and
// never overshoots between them, so the line stays faithful to the data.
QPainterPath monotonePath(const std::vector<QPointF>& pts) {
  QPainterPath path;
  const size_t n = pts.size();
  if (n == 0) {
    return path;
  }
  path.moveTo(pts[0]);
  if (n == 1) {
    return path;
  }
  if (n == 2) {
    path.lineTo(pts[1]);
    return path;
  }
  std::vector<double> dx(n - 1);
  std::vector<double> slope(n - 1);
  for (size_t i = 0; i + 1 < n; ++i) {
    dx[i] = pts[i + 1].x() - pts[i].x();
    slope[i] = dx[i] != 0.0 ? (pts[i + 1].y() - pts[i].y()) / dx[i] : 0.0;
  }
  std::vector<double> m(n);
  m[0] = slope[0];
  m[n - 1] = slope[n - 2];
  for (size_t i = 1; i + 1 < n; ++i) {
    if (slope[i - 1] * slope[i] <= 0.0) {
      m[i] = 0.0;
    } else {
      const double w1 = 2.0 * dx[i] + dx[i - 1];
      const double w2 = dx[i] + 2.0 * dx[i - 1];
      m[i] = (w1 + w2) / (w1 / slope[i - 1] + w2 / slope[i]);
    }
  }
  for (size_t i = 0; i + 1 < n; ++i) {
    const double h = dx[i] / 3.0;
    path.cubicTo(QPointF(pts[i].x() + h, pts[i].y() + m[i] * h),
                 QPointF(pts[i + 1].x() - h, pts[i + 1].y() - m[i + 1] * h), pts[i + 1]);
  }
  return path;
}

void haloText(QPainter& p, const QPointF& at, const QString& text, const QFont& font, const QColor& fill,
              const QColor& halo, bool alignRight) {
  const QFontMetricsF fm(font);
  const double x = alignRight ? at.x() - fm.horizontalAdvance(text) : at.x();
  QPainterPath path;
  path.addText(QPointF(x, at.y()), font, text);
  p.save();
  p.setPen(QPen(halo, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  p.drawPath(path);
  p.setPen(Qt::NoPen);
  p.setBrush(fill);
  p.drawPath(path);
  p.restore();
}

void drawDiamond(QPainter& p, const QPointF& c, double r) {
  QPainterPath d;
  d.moveTo(c.x(), c.y() - r);
  d.lineTo(c.x() + r, c.y());
  d.lineTo(c.x(), c.y() + r);
  d.lineTo(c.x() - r, c.y());
  d.closeSubpath();
  p.drawPath(d);
}

} // namespace

TrendChartWidget::TrendChartWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  // Theme switches only restyle: viewport, pinned card and data stay untouched.
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          qOverload<>(&QWidget::update));
  // Language switches re-label in place; zoom window and pinned card are untouched.
  connect(&I18n::instance(), &I18n::languageChanged, this, [this]() {
    emitZoomSummary();
    updateGeometry();
    update();
  });
}

QString TrendChartWidget::interactionHint() {
#ifdef Q_OS_MACOS
  return L("Pinch or scroll to zoom · swipe or drag to pan · ←/→ pan · +/− zoom · click to pin · double-click to reset",
           "双指上下 / 滚轮缩放 · 左右滑动或拖拽平移 · ←/→ 平移 · +/− 缩放 · 点击固定 · 双击复位");
#else
  return L("Scroll to zoom · Shift+scroll or drag to pan · ←/→ pan · +/− zoom · click to pin · double-click to reset",
           "滚轮缩放 · Shift+滚轮或拖拽平移 · ←/→ 平移 · +/− 缩放 · 点击固定 · 双击复位");
#endif
}

void TrendChartWidget::setPoints(const std::vector<TrendPoint>& points) {
  bool sameSeries = points.size() == points_.size();
  for (size_t i = 0; sameSeries && i < points.size(); ++i) {
    sameSeries = points[i].sessionId == points_[i].sessionId;
  }
  QString pinnedId;
  if (pinnedIdx_ >= 0 && static_cast<size_t>(pinnedIdx_) < points_.size()) {
    pinnedId = points_[static_cast<size_t>(pinnedIdx_)].sessionId;
  }
  points_ = points;
  dragging_ = false;
  dragMoved_ = false;
  if (!sameSeries) {
    hoveredIdx_ = -1;
    pinnedIdx_ = -1;
    if (!pinnedId.isEmpty()) {
      for (size_t i = 0; i < points_.size(); ++i) {
        if (points_[i].sessionId == pinnedId) {
          pinnedIdx_ = static_cast<int>(i);
          break;
        }
      }
    }
    viewStart_ = 0.0;
    viewEnd_ = 1.0;
    screenPts_.clear();
    unsetCursor();
  }
  emitZoomSummary();
  update();
}

void TrendChartWidget::setMetric(Metric metric) {
  metric_ = metric;
  update();
}

void TrendChartWidget::setSpeedUnit(const QString& unit) {
  const QString next = unit.isEmpty() ? QStringLiteral("WPM") : unit;
  if (speedUnit_ == next) return;
  speedUnit_ = next;
  update();
}

void TrendChartWidget::setProbeBasis(bool probe) {
  if (probeBasis_ == probe) {
    return;
  }
  probeBasis_ = probe;
  update();
}

void TrendChartWidget::setTargetLine(std::optional<double> value, const QString& label) {
  targetLine_ = value;
  targetLabel_ = label;
  update();
}

void TrendChartWidget::resetZoom() {
  viewStart_ = 0.0;
  viewEnd_ = 1.0;
  pinnedIdx_ = -1;
  dragging_ = false;
  dragMoved_ = false;
  unsetCursor();
  emitZoomSummary();
  update();
}

bool TrendChartWidget::isZoomed() const {
  return (viewEnd_ - viewStart_) < 1.0 - 1e-4;
}

QSize TrendChartWidget::sizeHint() const {
  return {720, 240};
}

QSize TrendChartWidget::minimumSizeHint() const {
  return {320, 180};
}

void TrendChartWidget::clampViewWindow() {
  const size_t n = points_.size();
  const double minSpan = (n > 5) ? std::min(1.0, 4.0 / static_cast<double>(n - 1)) : 1.0;
  double span = std::clamp(viewEnd_ - viewStart_, minSpan, 1.0);
  if (span >= 1.0 - 1e-4) span = 1.0;
  viewStart_ = std::clamp(viewStart_, 0.0, 1.0 - span);
  viewEnd_ = viewStart_ + span;
}

void TrendChartWidget::emitZoomSummary() {
  const size_t n = points_.size();
  if (n == 0) {
    emit zoomChanged(false, QString());
    return;
  }
  if (!isZoomed() || n <= 1) {
    const QString d0 = QDateTime::fromMSecsSinceEpoch(points_.front().startedAtMs).toString(QStringLiteral("MM-dd"));
    const QString d1 = QDateTime::fromMSecsSinceEpoch(points_.back().startedAtMs).toString(QStringLiteral("MM-dd"));
    const QString span = (d0 == d1) ? d0 : QStringLiteral("%1 ~ %2").arg(d0, d1);
    emit zoomChanged(false, L("All %1 (%2)", "全部 %1（%2）").arg(sessionsText(static_cast<long long>(n)), span));
    return;
  }
  const int loIdx = std::clamp(static_cast<int>(std::floor(viewStart_ * static_cast<double>(n - 1))),
                               0, static_cast<int>(n - 1));
  const int hiIdx = std::clamp(static_cast<int>(std::ceil(viewEnd_ * static_cast<double>(n - 1))),
                               loIdx, static_cast<int>(n - 1));
  const QString d0 = QDateTime::fromMSecsSinceEpoch(points_[static_cast<size_t>(loIdx)].startedAtMs)
                         .toString(QStringLiteral("MM-dd HH:mm"));
  const QString d1 = QDateTime::fromMSecsSinceEpoch(points_[static_cast<size_t>(hiIdx)].startedAtMs)
                         .toString(QStringLiteral("MM-dd HH:mm"));
  emit zoomChanged(true, L("%1–%2 / %3 (%4 ~ %5)", "%1–%2 / %3 组（%4 ~ %5）")
                             .arg(loIdx + 1)
                             .arg(hiIdx + 1)
                             .arg(n)
                             .arg(d0, d1));
}

int TrendChartWidget::hitTestPoint(const QPointF& pos, double maxDistPx) const {
  int hit = -1;
  double best = maxDistPx;
  for (size_t i = 0; i < screenPts_.size() && i < points_.size(); ++i) {
    const QPointF& c = screenPts_[i];
    if (!std::isfinite(c.y()) || c.x() < plotArea_.left() - 8.0 || c.x() > plotArea_.right() + 8.0) {
      continue;
    }
    const double d = std::hypot(c.x() - pos.x(), c.y() - pos.y());
    if (d <= best) {
      best = d;
      hit = static_cast<int>(i);
    }
  }
  return hit;
}

double TrendChartWidget::valueOf(const TrendPoint& pt) const {
  constexpr double kMissing = std::numeric_limits<double>::quiet_NaN();
  switch (metric_) {
    case Metric::Wpm:
      return probeBasis_ ? pt.probeWpm.value_or(kMissing) : pt.wpm;
    case Metric::Accuracy:
      return probeBasis_ ? pt.probeAccPct.value_or(kMissing) : pt.accPct;
    case Metric::RhythmIqr:
      return pt.rhythmIqrPct;
    case Metric::WordInitial:
      return pt.wordInitialMs.value_or(kMissing);
  }
  return pt.wpm;
}

QString TrendChartWidget::formatValue(double v) const {
  switch (metric_) {
    case Metric::Wpm:
      return QString::number(v, 'f', 1);
    case Metric::Accuracy:
      return QString::number(v, 'f', 1) + QStringLiteral("%");
    case Metric::RhythmIqr:
      return QString::number(v, 'f', 0) + QStringLiteral("%");
    case Metric::WordInitial:
      return QStringLiteral("%1 ms").arg(std::llround(v));
  }
  return QString::number(v, 'f', 1);
}

QStringList TrendChartWidget::buildTimeLabels() const {
  QStringList out;
  const size_t n = points_.size();
  if (n == 0) {
    return out;
  }
  const size_t loIdx = (n > 1) ? static_cast<size_t>(std::clamp(
                                     static_cast<int>(std::floor(viewStart_ * static_cast<double>(n - 1))),
                                     0, static_cast<int>(n - 1)))
                               : 0;
  const size_t hiIdx = (n > 1) ? static_cast<size_t>(std::clamp(
                                     static_cast<int>(std::ceil(viewEnd_ * static_cast<double>(n - 1))),
                                     static_cast<int>(loIdx), static_cast<int>(n - 1)))
                               : 0;
  const QDate firstDay = QDateTime::fromMSecsSinceEpoch(points_[loIdx].startedAtMs).date();
  bool sameDay = true;
  for (size_t i = loIdx; i <= hiIdx; ++i) {
    if (QDateTime::fromMSecsSinceEpoch(points_[i].startedAtMs).date() != firstDay) {
      sameDay = false;
      break;
    }
  }
  const QString fmt = sameDay ? QStringLiteral("HH:mm") : QStringLiteral("MM-dd");
  out.reserve(static_cast<qsizetype>(n));
  for (const auto& pt : points_) {
    out << QDateTime::fromMSecsSinceEpoch(pt.startedAtMs).toString(fmt);
  }
  return out;
}

void TrendChartWidget::paintEvent(QPaintEvent* /*event*/) {
  const ThemePalette& pal = ThemeManager::instance().palette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);

  QFont small;
  small.setPixelSize(11);
  QFont smallBold = small;
  smallBold.setWeight(QFont::DemiBold);
  const QFontMetricsF fm(small);
  const QColor series = pal.series;
  const QColor seriesSoft = pal.seriesSoft;
  const QColor grid = pal.trendGrid;
  const QColor axis = pal.axis;
  const QColor good = pal.ok;
  const QColor halo = pal.surface;

  plotArea_ = QRectF(kPadL, kPadT, std::max(10.0, width() - kPadL - kPadR),
                     std::max(10.0, height() - kPadT - kPadB));
  const QRectF& a = plotArea_;
  screenPts_.clear();

  const std::optional<double> target =
      targetLine_ && std::isfinite(*targetLine_) ? targetLine_ : std::nullopt;
  const size_t n = points_.size();
  std::vector<bool> finite(n, false);
  size_t finiteCount = 0;
  for (size_t i = 0; i < n; ++i) {
    finite[i] = std::isfinite(valueOf(points_[i]));
    finiteCount += finite[i] ? 1 : 0;
  }
  bool anyDrill = false;
  for (const auto& pt : points_) {
    anyDrill = anyDrill || pt.drill;
  }

  // Legend
  {
    p.setFont(small);
    double x = kPadL;
    const double y = 13.0;
    p.setPen(Qt::NoPen);
    p.setBrush(seriesSoft);
    p.drawEllipse(QPointF(x + 4.0, y - 4.0), 4.0, 4.0);
    p.setPen(pal.textMuted);
    QString metricName;
    switch (metric_) {
      case Metric::Wpm:
        metricName = probeBasis_
                         ? L("%1 per round (probe only)", "每组 %1（探针口径）").arg(speedUnit_)
                         : L("%1 per round", "每组 %1").arg(speedUnit_);
        break;
      case Metric::Accuracy:
        metricName = probeBasis_ ? L("Accuracy per round (probe only)", "每组准确率（探针口径）")
                                 : L("Accuracy per round", "每组准确率");
        break;
      case Metric::RhythmIqr:
        metricName = L("Rhythm IQR (lower = steadier)", "节奏波动 IQR（越低越稳）");
        break;
      case Metric::WordInitial:
        metricName = L("Word-initial pause (ms)", "词首停顿（ms）");
        break;
    }
    p.drawText(QPointF(x + 12.0, y), metricName);
    x += 12.0 + fm.horizontalAdvance(metricName) + 16.0;
    if (anyDrill) {
      p.setPen(QPen(pal.surface, 1.5));
      p.setBrush(series);
      drawDiamond(p, QPointF(x + 4.0, y - 4.0), 4.5);
      p.setPen(pal.textMuted);
      const QString t = L("Drill", "错词加练");
      p.drawText(QPointF(x + 12.0, y), t);
      x += 12.0 + fm.horizontalAdvance(t) + 16.0;
    }
    if (target) {
      QPen dash(good, 1.5);
      dash.setDashPattern({3.0, 2.5});
      p.setPen(dash);
      p.drawLine(QPointF(x, y - 4.0), QPointF(x + 16.0, y - 4.0));
      p.setPen(pal.textMuted);
      p.drawText(QPointF(x + 22.0, y), L("Target", "目标"));
    }
  }

  if (finiteCount == 0) {
    QFont f;
    f.setPixelSize(13);
    p.setFont(f);
    p.setPen(pal.textMuted);
    const bool probeEmpty = probeBasis_ && n > 0 && (metric_ == Metric::Wpm || metric_ == Metric::Accuracy);
    p.drawText(a, Qt::AlignCenter | Qt::TextWordWrap,
               probeEmpty ? L("No probe data yet: only focused rounds after calibration include random common words.\n"
                              "Switch to “Full Session” to see every round.",
                              "探针口径暂无数据：只有带重点的非冷启动组才含随机常用词部分。\n可切换到「整组」口径查看全部记录。")
                          : L("No data yet", "暂无数据"));
    return;
  }

  const double span = std::max(1e-6, viewEnd_ - viewStart_);
  auto X = [&](size_t i) {
    if (n <= 1) {
      return a.center().x();
    }
    const double u = static_cast<double>(i) / static_cast<double>(n - 1);
    return a.left() + ((u - viewStart_) / span) * a.width();
  };

  // Y range fitted to visible points in [viewStart_, viewEnd_] (fallback to all points)
  double lo = std::numeric_limits<double>::max();
  double hi = std::numeric_limits<double>::lowest();
  int visibleFinite = 0;
  for (size_t i = 0; i < n; ++i) {
    if (!finite[i]) {
      continue;
    }
    const double x = X(i);
    if (x >= a.left() - 2.0 && x <= a.right() + 2.0) {
      const double v = valueOf(points_[i]);
      lo = std::min(lo, v);
      hi = std::max(hi, v);
      ++visibleFinite;
    }
  }
  if (visibleFinite == 0) {
    for (size_t i = 0; i < n; ++i) {
      if (!finite[i]) continue;
      const double v = valueOf(points_[i]);
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
  }
  if (target) {
    lo = std::min(lo, *target);
    hi = std::max(hi, *target);
  }
  const double minPad = metric_ == Metric::Accuracy ? 1.0 : (metric_ == Metric::Wpm ? 3.0 : 2.0);
  const double pad = std::max((hi - lo) * 0.12, minPad);
  lo -= pad;
  hi += pad;
  if (metric_ != Metric::WordInitial) lo = std::max(lo, 0.0);
  if (metric_ == Metric::Accuracy) {
    hi = std::min(hi, 100.0);
    if (hi - lo < 2.0) {
      lo = std::max(0.0, hi - 2.0);
    }
  }
  const int targetTicks = std::clamp(static_cast<int>(std::round(a.height() / 72.0)), 4, 8);
  const double step = niceStep(hi - lo, targetTicks);
  lo = std::floor(lo / step) * step;
  hi = std::ceil(hi / step) * step;
  if (hi <= lo) {
    hi = lo + step;
  }
  auto Y = [&](double v) { return a.top() + (1.0 - (v - lo) / (hi - lo)) * a.height(); };

  const int activeIdxPre = (hoveredIdx_ >= 0 && static_cast<size_t>(hoveredIdx_) < n) ? hoveredIdx_
                           : ((pinnedIdx_ >= 0 && static_cast<size_t>(pinnedIdx_) < n) ? pinnedIdx_ : -1);
  std::optional<double> activePillY;
  if (activeIdxPre >= 0 && finite[static_cast<size_t>(activeIdxPre)]) {
    const double ax = X(static_cast<size_t>(activeIdxPre));
    if (ax >= a.left() - 2.0 && ax <= a.right() + 2.0) {
      const double pillH = std::max(18.0, QFontMetricsF(smallBold).height() + 4.0);
      activePillY = std::clamp(Y(valueOf(points_[static_cast<size_t>(activeIdxPre)])),
                               a.top() + pillH / 2.0, a.bottom() - pillH / 2.0);
    }
  }

  // Grid + Y labels
  p.setFont(small);
  for (double t = lo; t <= hi + step * 1e-6; t += step) {
    const double y = Y(t);
    p.setPen(QPen(grid, 1.0));
    p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
    if (activePillY && std::abs(y - *activePillY) < 14.0) {
      continue;
    }
    p.setPen(pal.textMuted);
    QString lbl = std::abs(step - std::round(step)) < 1e-9 ? QString::number(std::llround(t))
                                                           : QString::number(t, 'f', 1);
    if (metric_ == Metric::Accuracy || metric_ == Metric::RhythmIqr) {
      lbl += QStringLiteral("%");
    }
    p.drawText(QPointF(a.left() - 8.0 - fm.horizontalAdvance(lbl), y + 4.0), lbl);
  }
  p.setPen(QPen(axis, 1.0));
  p.drawLine(QPointF(a.left(), a.bottom()), QPointF(a.right(), a.bottom()));

  // X labels over visible window
  {
    const QStringList labels = buildTimeLabels();
    double lastX = -1e9;
    QString lastLabel;
    for (size_t i = 0; i < n && static_cast<qsizetype>(i) < labels.size(); ++i) {
      const double x = X(i);
      if (x < a.left() - 2.0 || x > a.right() + 2.0) {
        continue;
      }
      const QString& lbl = labels[static_cast<qsizetype>(i)];
      if ((lbl == lastLabel && !isZoomed()) || x - lastX < 62.0) {
        continue;
      }
      const double w = fm.horizontalAdvance(lbl);
      const double tx = std::clamp(x - w / 2.0, a.left(), std::max(a.left(), width() - w));
      p.setPen(pal.textMuted);
      p.drawText(QPointF(tx, a.bottom() + 16.0), lbl);
      p.setPen(QPen(axis, 1.0));
      p.drawLine(QPointF(x, a.bottom()), QPointF(x, a.bottom() + 3.0));
      lastX = x;
      lastLabel = lbl;
    }
  }

  // Subtle horizontal viewport scrub bar when zoomed
  if (isZoomed()) {
    const QRectF track(a.left(), height() - 5.0, a.width(), 3.0);
    p.setPen(Qt::NoPen);
    p.setBrush(grid);
    p.drawRoundedRect(track, 1.5, 1.5);
    const QRectF thumb(a.left() + viewStart_ * a.width(), height() - 5.0,
                       std::max(14.0, (viewEnd_ - viewStart_) * a.width()), 3.0);
    p.setBrush(alpha(series, 0.72));
    p.drawRoundedRect(thumb, 1.5, 1.5);
  }

  // Series screen coordinates
  screenPts_.reserve(n);
  std::vector<QPointF> curvePts;
  curvePts.reserve(finiteCount);
  for (size_t i = 0; i < n; ++i) {
    if (finite[i]) {
      screenPts_.emplace_back(X(i), Y(valueOf(points_[i])));
      curvePts.push_back(screenPts_.back());
    } else {
      screenPts_.emplace_back(X(i), std::numeric_limits<double>::quiet_NaN());
    }
  }

  // Clip curve, area fill, and nodes cleanly inside plotArea_
  p.save();
  p.setClipRect(a.adjusted(-6.0, -6.0, 6.0, 6.0));

  if (curvePts.size() >= 2) {
    const QPainterPath line = monotonePath(curvePts);
    QPainterPath area = line;
    area.lineTo(curvePts.back().x(), a.bottom());
    area.lineTo(curvePts.front().x(), a.bottom());
    area.closeSubpath();
    QLinearGradient g(0, a.top(), 0, a.bottom());
    g.setColorAt(0.0, alpha(seriesSoft, pal.dark ? 0.45 : 0.55));
    g.setColorAt(1.0, alpha(seriesSoft, 0.0));
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawPath(area);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(series, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(line);
  }

  const bool targetVisible = target && *target >= lo && *target <= hi;
  if (targetVisible) {
    QPen dash(good, 1.5);
    dash.setDashPattern({5.0 / 1.5, 4.0 / 1.5});
    p.setPen(dash);
    const double y = Y(*target);
    p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
  }

  const int activeIdx = (hoveredIdx_ >= 0 && static_cast<size_t>(hoveredIdx_) < n) ? hoveredIdx_
                        : ((pinnedIdx_ >= 0 && static_cast<size_t>(pinnedIdx_) < n) ? pinnedIdx_ : -1);

  if (activeIdx >= 0) {
    const QPointF anchor = screenPts_[static_cast<size_t>(activeIdx)];
    if (anchor.x() >= a.left() - 2.0 && anchor.x() <= a.right() + 2.0) {
      p.setPen(QPen(pal.textMuted, 1.0));
      p.drawLine(QPointF(anchor.x(), a.top()), QPointF(anchor.x(), a.bottom()));
      if (std::isfinite(anchor.y())) {
        QPen hGuide(alpha(pal.textMuted, 0.55), 1.0);
        hGuide.setDashPattern({3.0, 3.0});
        p.setPen(hGuide);
        p.drawLine(QPointF(a.left(), anchor.y()), QPointF(anchor.x(), anchor.y()));
      }
    }
  }

  const double visiblePts = std::max(1.0, span * static_cast<double>(std::max<size_t>(1, n - 1)));
  const double spacing = a.width() / visiblePts;
  const double nodeR = spacing < 7.0 ? 2.5 : (spacing < 14.0 ? 3.2 : 4.0);
  for (size_t i = 0; i < n; ++i) {
    if (!finite[i]) {
      continue;
    }
    const QPointF& c = screenPts_[i];
    if (c.x() < a.left() - 6.0 || c.x() > a.right() + 6.0) {
      continue;
    }
    const bool act = static_cast<int>(i) == activeIdx;
    const bool pin = static_cast<int>(i) == pinnedIdx_;
    p.setPen(QPen(pin ? pal.text : pal.surface, pin ? 2.2 : 2.0));
    if (points_[i].drill) {
      p.setBrush(series);
      drawDiamond(p, c, (act ? 7.0 : nodeR + 1.8));
    } else if (act) {
      p.setBrush(series);
      p.drawEllipse(c, 5.2, 5.2);
    } else {
      p.setBrush(seriesSoft);
      p.drawEllipse(c, nodeR, nodeR);
    }
  }
  p.restore();

  if (activeIdx >= 0 && static_cast<size_t>(activeIdx) < n) {
    const QPointF anchor = screenPts_[static_cast<size_t>(activeIdx)];
    if (std::isfinite(anchor.y()) && anchor.x() >= a.left() - 2.0 && anchor.x() <= a.right() + 2.0) {
      const QString valLbl = formatValue(valueOf(points_[static_cast<size_t>(activeIdx)]));
      const QFontMetricsF pillFm(smallBold);
      const double pillW = pillFm.horizontalAdvance(valLbl) + 8.0;
      const double pillH = std::max(18.0, pillFm.height() + 4.0);
      const double rightEdge = a.left() - 4.0;
      const double pillX = std::max(2.0, rightEdge - pillW);
      const double clampedY = std::clamp(anchor.y(), a.top() + pillH / 2.0, a.bottom() - pillH / 2.0);
      const QRectF pillRect(pillX, clampedY - pillH / 2.0, std::min(pillW, rightEdge - pillX), pillH);
      p.setPen(Qt::NoPen);
      p.setBrush(pal.accent);
      p.drawRoundedRect(pillRect, 4.0, 4.0);
      p.setFont(smallBold);
      p.setPen(pal.accentInk);
      p.drawText(pillRect, Qt::AlignCenter, valLbl);
    }
  }

  if (targetVisible) {
    const QString lbl = targetLabel_.isEmpty() ? L("Target ", "目标 ") + formatValue(*target) : targetLabel_;
    const double ty = Y(*target);
    const double labelY = ty - a.top() < 16.0 ? ty + 5.0 + QFontMetricsF(smallBold).ascent() : ty - 5.0;
    haloText(p, QPointF(a.right(), labelY), lbl, smallBold, pal.textMuted, halo, true);
  }

  // Rich in-place hover/pinned session card (replaces redundant jump to Records)
  if (activeIdx >= 0 && static_cast<size_t>(activeIdx) < n) {
    const QPointF anchor = screenPts_[static_cast<size_t>(activeIdx)];
    if (anchor.x() >= a.left() - 6.0 && anchor.x() <= a.right() + 6.0) {
      const auto& pt = points_[static_cast<size_t>(activeIdx)];
      const QDateTime dt = QDateTime::fromMSecsSinceEpoch(pt.startedAtMs);
      QStringList lines;
      lines << QStringLiteral("#%1 · %2").arg(activeIdx + 1).arg(dt.toString(QStringLiteral("yyyy-MM-dd HH:mm")));

      QString meta = pt.modeLabel;
      if (!pt.contextLabel.isEmpty()) {
        meta = meta.isEmpty() ? pt.contextLabel : (pt.contextLabel + QStringLiteral(" · ") + meta);
      }
      if (pt.drill) {
        meta += L(" (drill)", "（错词加练）");
      }
      if (pt.paceWpm && std::isfinite(*pt.paceWpm)) {
        meta += QStringLiteral(" · %1 %2 WPM").arg(T("metric.pacer")).arg(std::llround(*pt.paceWpm));
      }
      if (!meta.isEmpty()) {
        lines << meta;
      }

      const auto num = [](double v, int dec) {
        return std::isfinite(v) ? QString::number(v, 'f', dec) : QStringLiteral("—");
      };
      const QString ptUnit = pt.pointSpeedUnit.isEmpty() ? speedUnit_ : pt.pointSpeedUnit;
      lines << L("%1 %2 · accuracy %3% · rhythm %4%", "%1 %2 · 准确率 %3% · 波动 %4%")
                   .arg(num(pt.wpm, 1), ptUnit, num(pt.accPct, 1), num(pt.rhythmIqrPct, 0));
      if (pt.probeWpm && pt.probeAccPct) {
        lines << L("Probe part %1 %2 · accuracy %3%", "探针部分 %1 %2 · 准确率 %3%")
                     .arg(num(*pt.probeWpm, 1), ptUnit, num(*pt.probeAccPct, 1));
      }

      if (pt.keys > 0 || pt.hesitations > 0) {
        lines << L("%1 (%2 wrong) · %3 hesitations", "共 %1（错 %2）· 词内卡顿 %3 次")
                     .arg(keysText(pt.keys))
                     .arg(pt.errors)
                     .arg(pt.hesitations);
      }
      if (pt.wordInitialMs && std::isfinite(*pt.wordInitialMs)) {
        lines << L("Word-initial pause %1 ms", "词首停顿 %1 ms").arg(std::llround(*pt.wordInitialMs));
      }
      if (!pt.focusSummary.isEmpty()) {
        lines << L("Focus: %1", "本组重点：%1").arg(pt.focusSummary);
      }
      lines << (activeIdx == pinnedIdx_
                    ? L("Pinned · click again or Esc to release · double-click resets zoom",
                        "已固定卡片 · 再次点击或 Esc 取消 · 双击重置缩放")
#ifdef Q_OS_MACOS
                    : L("Pinch to zoom · swipe or drag to pan · click to pin", "双指缩放 · 左右滑动或拖拽平移 · 点击固定卡片"));
#else
                    : L("Scroll to zoom · Shift+scroll or drag to pan · click to pin",
                        "滚轮缩放 · Shift+滚轮或拖拽平移 · 点击固定卡片"));
#endif

      QFont nf;
      nf.setPixelSize(12);
      QFont bf = nf;
      bf.setWeight(QFont::DemiBold);
      const QFontMetricsF fmN(nf);
      const QFontMetricsF fmB(bf);
      double w = 0.0;
      for (int i = 0; i < lines.size(); ++i) {
        w = std::max(w, (i == 0 ? fmB : fmN).horizontalAdvance(lines[i]));
      }
      const double lineH = 18.0;
      QRectF card(0, 0, w + 22.0, lines.size() * lineH + 14.0);
      QPointF an = anchor;
      if (!std::isfinite(an.y())) {
        an.setY(a.center().y());
      }
      double cx = an.x() + 14.0;
      if (cx + card.width() > width() - 2.0) {
        cx = an.x() - 14.0 - card.width();
      }
      double cy = an.y() - card.height() / 2.0;
      cx = std::clamp(cx, 2.0, std::max(2.0, width() - card.width() - 2.0));
      cy = std::clamp(cy, 2.0, std::max(2.0, height() - card.height() - 2.0));
      card.moveTopLeft(QPointF(cx, cy));
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(0, 0, 0, pal.dark ? 80 : 36));
      p.drawRoundedRect(card.translated(0, 3), 6, 6);
      p.setBrush(pal.tooltipBg);
      p.drawRoundedRect(card, 6, 6);
      for (int i = 0; i < lines.size(); ++i) {
        QColor c = pal.tooltipText;
        if (i > 0) {
          c.setAlphaF(i == lines.size() - 1 ? 0.62f : 0.90f);
        }
        p.setFont(i == 0 ? bf : nf);
        p.setPen(c);
        p.drawText(QPointF(card.left() + 11.0, card.top() + 8.0 + i * lineH + fmN.ascent()), lines[i]);
      }
    }
  }
}

void TrendChartWidget::zoomAround(double factor, double anchorRel) {
  if (points_.size() <= 5) {
    return;
  }
  const double rel = std::clamp(anchorRel, 0.0, 1.0);
  const double span = viewEnd_ - viewStart_;
  const double anchor = viewStart_ + rel * span;
  const double minSpan = std::min(1.0, 4.0 / static_cast<double>(points_.size() - 1));
  const double newSpan = std::clamp(span * factor, minSpan, 1.0);
  viewStart_ = anchor - rel * newSpan;
  viewEnd_ = viewStart_ + newSpan;
  clampViewWindow();
  emitZoomSummary();
  update();
}

void TrendChartWidget::panBySpanFraction(double fraction) {
  if (!isZoomed()) {
    return;
  }
  const double shift = fraction * (viewEnd_ - viewStart_);
  viewStart_ += shift;
  viewEnd_ += shift;
  clampViewWindow();
  emitZoomSummary();
  update();
}

bool TrendChartWidget::event(QEvent* event) {
  if (event->type() == QEvent::Hide || event->type() == QEvent::WindowDeactivate) {
    pinching_ = false;
    scrollAxis_ = ScrollAxis::None;
  }
  if (event->type() == QEvent::NativeGesture) {
    auto* gesture = static_cast<QNativeGestureEvent*>(event);
    const auto type = gesture->gestureType();
    if (type == Qt::EndNativeGesture) {
      const bool handled = pinching_;
      pinching_ = false;
      scrollAxis_ = ScrollAxis::None;
      if (handled) {
        event->accept();
        return true;
      }
    } else if (points_.size() > 5 && plotArea_.width() > 10.0 &&
               (pinching_ || plotArea_.contains(gesture->position()))) {
      if (type == Qt::BeginNativeGesture || type == Qt::ZoomNativeGesture) {
        pinching_ = true;
        scrollAxis_ = ScrollAxis::None;
        if (type == Qt::ZoomNativeGesture) {
          const double scale = 1.0 + gesture->value();
          if (std::isfinite(scale) && scale > 0.0) {
            zoomAround(1.0 / scale, (gesture->position().x() - plotArea_.left()) / plotArea_.width());
          }
        }
        event->accept();
        return true;
      }
    }
  }
  // Claim Esc from the window-level "back to practice" shortcut while a card is pinned.
  if (event->type() == QEvent::ShortcutOverride && pinnedIdx_ >= 0) {
    auto* ke = static_cast<QKeyEvent*>(event);
    if (ke->key() == Qt::Key_Escape && ke->modifiers() == Qt::NoModifier) {
      event->accept();
      return true;
    }
  }
  return QWidget::event(event);
}

void TrendChartWidget::keyPressEvent(QKeyEvent* event) {
  switch (event->key()) {
    case Qt::Key_Left:
      panBySpanFraction(-0.15);
      break;
    case Qt::Key_Right:
      panBySpanFraction(0.15);
      break;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
      zoomAround(0.8, 0.5);
      break;
    case Qt::Key_Minus:
    case Qt::Key_Underscore:
      zoomAround(1.25, 0.5);
      break;
    case Qt::Key_0:
    case Qt::Key_Home:
      resetZoom();
      break;
    case Qt::Key_Escape:
      if (pinnedIdx_ < 0) {
        QWidget::keyPressEvent(event);  // let Esc bubble (e.g. back to practice)
        return;
      }
      pinnedIdx_ = -1;
      update();
      break;
    default:
      QWidget::keyPressEvent(event);
      return;
  }
  event->accept();
}

void TrendChartWidget::wheelEvent(QWheelEvent* event) {
  if (points_.size() <= 5 || plotArea_.width() <= 10.0) {
    QWidget::wheelEvent(event);
    return;
  }
  if (pinching_) {
    event->accept();
    return;
  }
  const auto phase = event->phase();
  if (phase == Qt::ScrollBegin || phase == Qt::NoScrollPhase) scrollAxis_ = ScrollAxis::None;
  const bool pixels = !event->pixelDelta().isNull();
  const QPoint delta = pixels ? event->pixelDelta() : event->angleDelta();
  if (!delta.isNull()) {
    const bool horizontal = std::abs(delta.x()) > std::abs(delta.y());
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    if (scrollAxis_ == ScrollAxis::None) {
      scrollAxis_ = horizontal || shift ? ScrollAxis::Horizontal : ScrollAxis::Vertical;
    }
    if (shift || scrollAxis_ == ScrollAxis::Horizontal) {
      const double distance = shift && !horizontal ? delta.y() : delta.x();
      panBySpanFraction(-distance * (pixels ? 1.0 : 0.5) / plotArea_.width());
    } else if (delta.y() != 0) {
      const double anchor = (event->position().x() - plotArea_.left()) / plotArea_.width();
      zoomAround(std::pow(pixels ? 1.0045 : 1.0018, -static_cast<double>(delta.y())), anchor);
    }
  }
  if (phase == Qt::ScrollEnd || phase == Qt::NoScrollPhase) scrollAxis_ = ScrollAxis::None;
  event->accept();
}

void TrendChartWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF pos = event->position();
  if (dragging_ && isZoomed() && plotArea_.width() > 10.0) {
    const double deltaPx = pos.x() - dragOriginX_;
    if (std::abs(deltaPx) > 4.0) {
      dragMoved_ = true;
    }
    const double span = dragEndView_ - dragStartView_;
    const double shift = -(deltaPx / plotArea_.width()) * span;
    viewStart_ = dragStartView_ + shift;
    viewEnd_ = dragEndView_ + shift;
    clampViewWindow();
    emitZoomSummary();
    update();
    event->accept();
    return;
  }

  int idx = -1;
  if (!screenPts_.empty() && pos.x() >= plotArea_.left() - 12.0 && pos.x() <= plotArea_.right() + 12.0 &&
      pos.y() >= 0 && pos.y() <= height()) {
    double best = 1e18;
    for (size_t i = 0; i < screenPts_.size(); ++i) {
      if (screenPts_[i].x() < plotArea_.left() - 6.0 || screenPts_[i].x() > plotArea_.right() + 6.0) {
        continue;
      }
      const double d = std::abs(screenPts_[i].x() - pos.x());
      if (d < best) {
        best = d;
        idx = static_cast<int>(i);
      }
    }
  }
  if (idx != hoveredIdx_) {
    hoveredIdx_ = idx;
    if (isZoomed()) {
      setCursor(Qt::OpenHandCursor);
    } else if (idx >= 0) {
      setCursor(Qt::PointingHandCursor);
    } else {
      unsetCursor();
    }
    update();
  }
  QWidget::mouseMoveEvent(event);
}

void TrendChartWidget::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && plotArea_.contains(event->position())) {
    dragging_ = true;
    dragMoved_ = false;
    dragOriginX_ = event->position().x();
    dragStartView_ = viewStart_;
    dragEndView_ = viewEnd_;
    if (isZoomed()) {
      setCursor(Qt::ClosedHandCursor);
    }
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void TrendChartWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && dragging_) {
    dragging_ = false;
    if (isZoomed()) {
      setCursor(Qt::OpenHandCursor);
    } else {
      unsetCursor();
    }
    if (!dragMoved_) {
      // Short click pins/unpins the rich session card in-place instead of jumping tabs
      const int hit = hitTestPoint(event->position(), 22.0);
      if (hit >= 0) {
        pinnedIdx_ = (pinnedIdx_ == hit) ? -1 : hit;
      } else {
        pinnedIdx_ = -1;
      }
      update();
    }
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void TrendChartWidget::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && isZoomed()) {
    resetZoom();
    event->accept();
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

void TrendChartWidget::leaveEvent(QEvent* event) {
  dragging_ = false;
  if (hoveredIdx_ >= 0) {
    hoveredIdx_ = -1;
    unsetCursor();
    update();
  }
  QWidget::leaveEvent(event);
}

} // namespace weakkey::ui
