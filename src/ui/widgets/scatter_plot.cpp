#include "ui/widgets/scatter_plot.hpp"

#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QContextMenuEvent>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numeric>

namespace weakkey::ui {

namespace {

constexpr double kPadL = 50.0;
constexpr double kPadR = 20.0;
constexpr double kPadT = 34.0;
constexpr double kPadB = 42.0;
constexpr double kPinMargin = 0.35;
constexpr qint64 kLongPressMs = 380;
constexpr double kDragCancelPx = 10.0;
constexpr int kUndoToastMs = 2500;

QColor alpha(QColor c, double a) {
  c.setAlphaF(static_cast<float>(std::clamp(a, 0.0, 1.0)));
  return c;
}

QColor mix(const QColor& a, const QColor& b, double t) {
  t = std::clamp(t, 0.0, 1.0);
  const auto lerp = [t](float x, float y) { return x + (y - x) * static_cast<float>(t); };
  QColor out;
  out.setRgbF(lerp(a.redF(), b.redF()), lerp(a.greenF(), b.greenF()), lerp(a.blueF(), b.blueF()),
              lerp(a.alphaF(), b.alphaF()));
  return out;
}

double quantileSorted(const std::vector<double>& s, double q) {
  if (s.empty()) {
    return 0.0;
  }
  const double pos = (static_cast<double>(s.size()) - 1.0) * q;
  const auto lo = static_cast<size_t>(std::floor(pos));
  const auto hi = std::min(s.size() - 1, lo + 1);
  const double frac = pos - static_cast<double>(lo);
  return s[lo] + (s[hi] - s[lo]) * frac;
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

std::vector<double> ticksWithin(double lo, double hi, int count) {
  std::vector<double> out;
  const double step = niceStep(hi - lo, count);
  for (double t = std::ceil(lo / step) * step; t <= hi + step * 1e-6; t += step) {
    out.push_back(std::abs(t) < step * 1e-9 ? 0.0 : t);
    if (out.size() > 40) {
      break;
    }
  }
  return out;
}

QString fmtTick(double v) {
  if (std::abs(v - std::round(v)) < 1e-6) {
    return QString::number(static_cast<long long>(std::llround(v)));
  }
  return QString::number(v, 'f', 1);
}

QString signedMs(double v) {
  return QStringLiteral("%1%2 ms").arg(v >= 0 ? QStringLiteral("+") : QString()).arg(v, 0, 'f', 0);
}

// Halo text: stroked with the card color underneath so it never clashes with lines/dots.
void haloText(QPainter& p, const QPointF& at, const QString& text, const QFont& font, const QColor& fill,
              const QColor& halo, Qt::Alignment align = Qt::AlignLeft) {
  const QFontMetricsF fm(font);
  double x = at.x();
  const double w = fm.horizontalAdvance(text);
  if (align & Qt::AlignRight) {
    x -= w;
  } else if (align & Qt::AlignHCenter) {
    x -= w / 2.0;
  }
  QPainterPath path;
  path.addText(QPointF(x, at.y()), font, text);
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(halo, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  p.drawPath(path);
  p.setPen(Qt::NoPen);
  p.setBrush(fill);
  p.drawPath(path);
  p.restore();
}

struct TipLine {
  QString strong;
  QString normal;
  bool muted = false;
};

void paintTipCard(QPainter& p, const QRectF& bounds, const QPoint& cursor, const std::vector<TipLine>& lines,
                  const ThemePalette& pal) {
  QFont nf;
  nf.setPixelSize(12);
  QFont bf = nf;
  bf.setWeight(QFont::DemiBold);
  const QFontMetricsF fmN(nf);
  const QFontMetricsF fmB(bf);
  const double lineH = 18.0;
  const double padX = 11.0;
  const double padY = 8.0;
  double w = 0.0;
  for (const auto& l : lines) {
    const double lw = fmB.horizontalAdvance(l.strong) + (l.strong.isEmpty() || l.normal.isEmpty() ? 0.0 : 6.0) +
                      fmN.horizontalAdvance(l.normal);
    w = std::max(w, lw);
  }
  QRectF card(0, 0, w + 2 * padX, lines.size() * lineH + 2 * padY - 2.0);
  QPointF at(cursor.x() + 16.0, cursor.y() + 14.0);
  if (at.x() + card.width() > bounds.right() - 2) {
    at.setX(cursor.x() - 16.0 - card.width());
  }
  if (at.y() + card.height() > bounds.bottom() - 2) {
    at.setY(cursor.y() - 12.0 - card.height());
  }
  at.setX(std::clamp(at.x(), bounds.left() + 2.0, std::max(bounds.left() + 2.0, bounds.right() - card.width() - 2.0)));
  at.setY(std::clamp(at.y(), bounds.top() + 2.0, std::max(bounds.top() + 2.0, bounds.bottom() - card.height() - 2.0)));
  card.moveTopLeft(at);

  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(0, 0, 0, pal.dark ? 80 : 36));
  p.drawRoundedRect(card.translated(0, 3), 6, 6);
  p.setBrush(pal.tooltipBg);
  p.drawRoundedRect(card, 6, 6);
  for (size_t i = 0; i < lines.size(); ++i) {
    const auto& l = lines[i];
    double x = card.left() + padX;
    const double y = card.top() + padY + static_cast<double>(i) * lineH + fmN.ascent();
    QColor c = pal.tooltipText;
    if (!l.strong.isEmpty()) {
      p.setFont(bf);
      p.setPen(c);
      p.drawText(QPointF(x, y), l.strong);
      x += fmB.horizontalAdvance(l.strong) + 6.0;
    }
    if (!l.normal.isEmpty()) {
      c.setAlphaF(l.muted ? 0.62f : 0.88f);
      p.setFont(nf);
      p.setPen(c);
      p.drawText(QPointF(x, y), l.normal);
    }
  }
  p.restore();
}

// Nearest dot under `pos` (within its radius + 3px slop); returns data index or -1.
template <typename Points>
int hitTestDots(const Points& pts, const QPointF& pos) {
  int best = -1;
  double bestD = 1e18;
  for (const auto& pp : pts) {
    const double d = std::hypot(pp.screenPos.x() - pos.x(), pp.screenPos.y() - pos.y());
    if (d <= pp.radius + 3.0 && d < bestD) {
      bestD = d;
      best = pp.dataIndex;
    }
  }
  return best;
}

} // namespace

ScatterPlotWidget::ScatterPlotWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  holdTimer_ = new QTimer(this);
  holdTimer_->setInterval(16);
  connect(holdTimer_, &QTimer::timeout, this, &ScatterPlotWidget::onHoldTick);
  toastTimer_ = new QTimer(this);
  toastTimer_->setSingleShot(true);
  connect(toastTimer_, &QTimer::timeout, this, &ScatterPlotWidget::hideToast);
  setFocusPolicy(Qt::StrongFocus);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          qOverload<>(&QWidget::update));
  connect(&I18n::instance(), &I18n::languageChanged, this, [this]() {
    updateGeometry();
    update();
  });
}

int ScatterPlotWidget::indexOfKey(const QString& key) const {
  if (key.isEmpty()) {
    return -1;
  }
  for (size_t i = 0; i < data_.size(); ++i) {
    if (data_[i].key == key) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void ScatterPlotWidget::emitDetailFor(int dataIndex) {
  if (dataIndex < 0 || dataIndex >= static_cast<int>(data_.size()) ||
      dataIndex >= static_cast<int>(plotted_.size())) {
    return;
  }
  const QString key = data_[static_cast<size_t>(dataIndex)].key;
  QStringList nearby;
  for (int idx : findNearbyIndices(plotted_[static_cast<size_t>(dataIndex)].screenPos, 18.0)) {
    if (idx != dataIndex) {
      nearby << data_[static_cast<size_t>(idx)].key;
    }
  }
  emit itemClicked(key, nearby);
}

void ScatterPlotWidget::toggleFocusWithUndo(int dataIndex) {
  if (dataIndex < 0 || dataIndex >= static_cast<int>(data_.size())) {
    return;
  }
  const ScatterDatum& d = data_[static_cast<size_t>(dataIndex)];
  const QString key = d.key;
  toastText_ = key;
  toastRemoved_ = d.isManual;
  toastKey_ = key;
  toastTimer_->start(kUndoToastMs);
  emit itemToggledFocus(key);  // may synchronously call setData(); toast state survives it
  update();
}

void ScatterPlotWidget::hideToast() {
  if (toastText_.isEmpty()) {
    return;
  }
  toastText_.clear();
  toastKey_.clear();
  toastUndoRect_ = QRectF();
  if (toastTimer_) {
    toastTimer_->stop();
  }
  update();
}

void ScatterPlotWidget::setData(const std::vector<ScatterDatum>& data, const QString& subtitle) {
  cancelHold();
  data_ = data;
  subtitle_ = subtitle;
  hoveredIdx_ = -1;
  hoveredGroup_.clear();
  unsetCursor();
  computeProjection();
  update();
}

void ScatterPlotWidget::cancelHold() {
  if (holdTimer_ && holdTimer_->isActive()) {
    holdTimer_->stop();
  }
  const bool wasActive = pressedIdx_ >= 0 || holdProgress_ > 0.0;
  pressedIdx_ = -1;
  longPressFired_ = false;
  holdProgress_ = 0.0;
  if (wasActive) {
    update();
  }
}

void ScatterPlotWidget::onHoldTick() {
  if (pressedIdx_ < 0 || pressedIdx_ >= static_cast<int>(data_.size())) {
    cancelHold();
    return;
  }
  const qint64 ms = holdElapsed_.elapsed();
  holdProgress_ = std::clamp(static_cast<double>(ms) / static_cast<double>(kLongPressMs), 0.0, 1.0);
  if (ms >= kLongPressMs) {
    const int hit = pressedIdx_;
    cancelHold();
    longPressFired_ = true;
    selectedKey_ = data_[static_cast<size_t>(hit)].key;
    emitDetailFor(hit);
    return;
  }
  update();
}

void ScatterPlotWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  computeProjection();
  // Screen positions changed: any hover state is stale.
  hoveredIdx_ = -1;
  hoveredGroup_.clear();
}

QSize ScatterPlotWidget::sizeHint() const {
  return {720, 360};
}

QSize ScatterPlotWidget::minimumSizeHint() const {
  return {340, 260};
}

void ScatterPlotWidget::computeProjection() {
  plotted_.clear();
  plotArea_ = QRectF(kPadL, kPadT, std::max(10.0, width() - kPadL - kPadR),
                     std::max(10.0, height() - kPadT - kPadB));
  if (data_.empty()) {
    return;
  }

  std::vector<double> xs;
  std::vector<double> ys;
  xs.reserve(data_.size());
  ys.reserve(data_.size());
  for (const auto& d : data_) {
    xs.push_back(d.xMs);
    ys.push_back(d.yErrPct);
  }
  std::vector<double> sx = xs;
  std::vector<double> sy = ys;
  std::sort(sx.begin(), sx.end());
  std::sort(sy.begin(), sy.end());

  double xlo = sx.front();
  double xhi = sx.back();
  double yhi = sy.back();
  // Axis range follows the bulk of the data (5th–95th percentile + margin).
  // The rare outliers beyond it are pinned to the edge and labelled with their true value.
  if (data_.size() >= 8) {
    const double a = quantileSorted(sx, 0.05);
    const double b = quantileSorted(sx, 0.95);
    const double sp = (b - a) > 0 ? (b - a) : 1.0;
    const double yb = quantileSorted(sy, 0.95);
    const double ysp = (yb - quantileSorted(sy, 0.05)) > 0 ? (yb - quantileSorted(sy, 0.05)) : 0.5;
    xlo = std::max(xlo, a - sp * kPinMargin);
    xhi = std::min(xhi, b + sp * kPinMargin);
    yhi = std::min(yhi, yb + ysp * kPinMargin);
  }
  // Always keep the 0 ms reference in view: it splits faster/slower than the category baseline.
  xlo = std::min(xlo, 0.0);
  xhi = std::max(xhi, 0.0);
  const double xsp = (xhi - xlo) > 0 ? (xhi - xlo) : 20.0;
  xMin_ = xlo - xsp * 0.06;
  xMax_ = xhi + xsp * 0.06;
  yMax_ = std::max(3.0, yhi * 1.08);
  const double yMin = -yMax_ * 0.05;

  const QRectF& a = plotArea_;
  auto X = [&](double v) { return a.left() + (v - xMin_) / (xMax_ - xMin_) * a.width(); };
  auto Y = [&](double v) { return a.top() + (1.0 - (v - yMin) / (yMax_ - yMin)) * a.height(); };

  const double r = data_.size() <= 24 ? 10.5 : 9.5;
  plotted_.resize(data_.size());
  std::vector<PlottedPoint*> pinL;
  std::vector<PlottedPoint*> pinR;
  std::vector<PlottedPoint*> pinT;
  std::vector<PlottedPoint*> pinB;
  for (size_t i = 0; i < data_.size(); ++i) {
    const auto& d = data_[i];
    auto& pp = plotted_[i];
    pp.dataIndex = static_cast<int>(i);
    pp.radius = r;
    const int px = d.xMs > xMax_ ? 1 : (d.xMs < xMin_ ? -1 : 0);
    const int py = d.yErrPct > yMax_ ? 1 : (d.yErrPct < yMin ? -1 : 0);
    pp.clamped = px != 0 || py != 0;
    pp.screenPos = QPointF(X(std::clamp(d.xMs, xMin_, xMax_)), Y(std::clamp(d.yErrPct, yMin, yMax_)));
    if (px > 0) {
      pp.clampEdge = 1;
      pinR.push_back(&pp);
    } else if (px < 0) {
      pp.clampEdge = 3;
      pinL.push_back(&pp);
    } else if (py > 0) {
      pp.clampEdge = 2;
      pinT.push_back(&pp);
    } else if (py < 0) {
      pp.clampEdge = 4;
      pinB.push_back(&pp);
    } else {
      pp.clampEdge = 0;
    }
  }

  // 1-D collision avoidance only along the clamped edge; un-clamped points keep true coordinates.
  auto spreadEdge = [](std::vector<PlottedPoint*>& arr, bool alongY, double lo, double hi, double gap) {
    if (arr.size() < 2) {
      return;
    }
    auto get = [alongY](const PlottedPoint* p) { return alongY ? p->screenPos.y() : p->screenPos.x(); };
    auto set = [alongY](PlottedPoint* p, double v) {
      if (alongY) {
        p->screenPos.setY(v);
      } else {
        p->screenPos.setX(v);
      }
    };
    std::sort(arr.begin(), arr.end(), [&](const PlottedPoint* l, const PlottedPoint* rr) { return get(l) < get(rr); });
    for (size_t i = 1; i < arr.size(); ++i) {
      if (get(arr[i]) - get(arr[i - 1]) < gap) {
        set(arr[i], get(arr[i - 1]) + gap);
      }
    }
    const double overflow = get(arr.back()) - hi;
    if (overflow > 0) {
      for (auto* p : arr) {
        set(p, get(p) - overflow);
      }
    }
    const double under = lo - get(arr.front());
    if (under > 0) {
      for (auto* p : arr) {
        set(p, get(p) + under);
      }
    }
  };
  spreadEdge(pinL, true, a.top() + r, a.bottom() - r, 2 * r + 4);
  spreadEdge(pinR, true, a.top() + r, a.bottom() - r, 2 * r + 4);
  spreadEdge(pinT, false, a.left() + r, a.right() - r, 2 * r + 56);
  spreadEdge(pinB, false, a.left() + r, a.right() - r, 2 * r + 56);

  // Label anchors for pinned points (text drawn beside the dot, toward the plot interior).
  for (auto& pp : plotted_) {
    if (!pp.clamped) {
      continue;
    }
    const bool labelLeft = pp.clampEdge == 1 || pp.screenPos.x() > a.right() - 110.0;
    const double lx = labelLeft ? pp.screenPos.x() - pp.radius - 5.0 : pp.screenPos.x() + pp.radius + 5.0;
    pp.labelPos = QPointF(lx, pp.screenPos.y() + 4.0);
  }
}

std::vector<int> ScatterPlotWidget::findNearbyIndices(const QPointF& pos, double pixelRadius) const {
  std::vector<std::pair<double, int>> hits;
  for (const auto& pp : plotted_) {
    const double d = std::hypot(pp.screenPos.x() - pos.x(), pp.screenPos.y() - pos.y());
    if (d <= pixelRadius) {
      hits.emplace_back(d, pp.dataIndex);
    }
  }
  std::sort(hits.begin(), hits.end());
  std::vector<int> out;
  out.reserve(hits.size());
  for (const auto& h : hits) {
    out.push_back(h.second);
  }
  return out;
}

void ScatterPlotWidget::paintEvent(QPaintEvent* /*event*/) {
  const ThemePalette& pal = ThemeManager::instance().palette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);

  QFont small;
  small.setPixelSize(11);
  QFont smallBold = small;
  smallBold.setWeight(QFont::DemiBold);
  const QFontMetricsF fmS(small);
  // Chart tokens
  const QColor grid = pal.dark ? QColor("#2c2d31") : QColor("#ececee");   // --grid
  const QColor axis = pal.dark ? QColor("#45464c") : QColor("#c9c9ce");   // --axis
  const QColor dotTok = pal.dark ? QColor("#34353a") : QColor("#e9e9ec"); // --dot
  const QColor heatTok = pal.dark ? QColor("#ff5a46") : QColor("#e0412f"); // --heat
  const QColor text2 = pal.dark ? QColor("#c4c4c8") : QColor("#48484d");  // --text2
  const QColor accentInk = pal.dark ? QColor("#1a1a1a") : QColor("#ffffff");
  const QColor halo = pal.surface;

  // Header: the right-hand quadrant hint is measured first; the subtitle gets the rest.
  {
    const QFontMetricsF fmB(smallBold);
    const double headerW = std::max(0.0, width() - kPadL - kPadR);
    const QString hintFull = L("↗ fix first", "↗ 优先攻克");
    const QString hint = fmB.elidedText(hintFull, Qt::ElideLeft, headerW * 0.62);
    const double hintW = fmB.horizontalAdvance(hint);
    p.setFont(smallBold);
    p.setPen(text2);
    p.drawText(QPointF(width() - kPadR - hintW, 16.0), hint);
    const double subW = headerW - hintW - 16.0;
    if (!subtitle_.isEmpty() && subW > 24.0) {
      p.setFont(small);
      p.setPen(pal.textMuted);
      p.drawText(QPointF(kPadL, 16.0), fmS.elidedText(subtitle_, Qt::ElideRight, subW));
    }
  }

  if (data_.empty()) {
    QFont f;
    f.setPixelSize(13);
    p.setFont(f);
    p.setPen(pal.textMuted);
    p.drawText(plotArea_, Qt::AlignCenter, L("Not enough samples yet — practice a few more rounds",
                                             "样本不足，多练几组再来看"));
    return;
  }

  const QRectF& a = plotArea_;
  const double yMin = -yMax_ * 0.05;
  auto X = [&](double v) { return a.left() + (v - xMin_) / (xMax_ - xMin_) * a.width(); };
  auto Y = [&](double v) { return a.top() + (1.0 - (v - yMin) / (yMax_ - yMin)) * a.height(); };

  // Median error rate splits the "easy to get wrong" half.
  std::vector<double> ys;
  ys.reserve(data_.size());
  for (const auto& d : data_) {
    ys.push_back(d.yErrPct);
  }
  std::sort(ys.begin(), ys.end());
  const double medY = std::clamp(ys[ys.size() / 2], yMin, yMax_);
  const double x0 = X(0.0);
  const double yMed = Y(medY);

  // Grid
  p.setFont(small);
  const auto yTicks = ticksWithin(yMin, yMax_, 4);
  for (double t : yTicks) {
    if (t < 0) {
      continue;
    }
    const double y = Y(t);
    if (std::abs(t) > 1e-9) {
      p.setPen(QPen(grid, 1.0));
      p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
    }
    p.setPen(std::abs(t) < 1e-9 ? pal.text : pal.textMuted);
    const QString lbl = fmtTick(t) + QStringLiteral("%");
    p.drawText(QPointF(a.left() - 8.0 - fmS.horizontalAdvance(lbl), y + 4.0), lbl);
  }
  const auto xTicks = ticksWithin(xMin_, xMax_, 6);
  for (double t : xTicks) {
    const double x = X(t);  // horizontal grid only; x ticks are labels
    p.setPen(pal.textMuted);
    const QString lbl = (t > 0 ? QStringLiteral("+") : QString()) + fmtTick(t);
    p.drawText(QPointF(x - fmS.horizontalAdvance(lbl) / 2.0, a.bottom() + 16.0), lbl);
  }
  // Bottom axis
  p.setPen(QPen(axis, 1.0));
  p.drawLine(QPointF(a.left(), a.bottom()), QPointF(a.right(), a.bottom()));

  // Median error-rate split (solid axis colour, doubles as the quadrant divider)
  p.setPen(QPen(axis, 1.0));
  p.drawLine(QPointF(a.left(), yMed), QPointF(a.right(), yMed));
  // Dashed zero references
  {
    QPen pen(axis, 1.2);
    pen.setDashPattern({4.0, 3.5});
    p.setPen(pen);
    p.drawLine(QPointF(x0, a.top()), QPointF(x0, a.bottom()));
    const double y0 = Y(0.0);
    p.drawLine(QPointF(a.left(), y0), QPointF(a.right(), y0));
    haloText(p, QPointF(x0 + 4.0, a.top() + 11.0), QStringLiteral("0 ms"), small, pal.textMuted, halo);
  }

  // Faint quadrant captions: measured with real font metrics and only drawn where they cover no
  // dot (each caption tries a couple of vertical slots before giving up).
  {
    QFont qf;
    qf.setPixelSize(11);
    const QFontMetricsF fmQ(qf);
    const QColor qc = pal.textMuted;
    const auto clearOfDots = [&](const QRectF& box) {
      for (const auto& pp : plotted_) {
        const QRectF dot(pp.screenPos.x() - pp.radius - 2.0, pp.screenPos.y() - pp.radius - 2.0,
                         2.0 * pp.radius + 4.0, 2.0 * pp.radius + 4.0);
        if (box.intersects(dot)) return false;
      }
      return true;
    };
    const auto place = [&](const QString& text, double anchorX, std::initializer_list<double> baselines,
                           bool alignRight, double maxWidth) {
      const double w = fmQ.horizontalAdvance(text);
      if (w > maxWidth) return;
      const double left = alignRight ? anchorX - w : anchorX;
      for (double baseline : baselines) {
        const QRectF box(left - 2.0, baseline - fmQ.ascent() - 1.0, w + 4.0, fmQ.height() + 2.0);
        if (!a.contains(box) || !clearOfDots(box)) continue;
        haloText(p, QPointF(anchorX, baseline), text, qf, qc, halo, alignRight ? Qt::AlignRight : Qt::AlignLeft);
        return;
      }
    };
    const double y0 = Y(0.0);
    const double lh = fmQ.height() + 2.0;
    const double leftRoom = x0 - a.left() - 12.0;
    const double rightRoom = a.right() - x0 - 12.0;
    place(L("Fast but error-prone", "快但易错"), a.left() + 6.0, {a.top() + 12.0, a.top() + 12.0 + lh}, false, leftRoom);
    place(L("Fast & accurate", "又快又准"), a.left() + 6.0, {y0 - 6.0, y0 - 6.0 - lh}, false, leftRoom);
    place(L("Slow but accurate", "慢但较准"), a.right() - 6.0, {y0 - 6.0, y0 - 6.0 - lh}, true, rightRoom);
  }

  // Axis titles
  p.setFont(small);
  p.setPen(pal.textMuted);
  {
    const QString xl = L("Slower than similar keys (ms, right = slower)", "比同类多耗时（ms，越右越慢）");
    p.drawText(QPointF(a.center().x() - fmS.horizontalAdvance(xl) / 2.0, height() - 6.0), xl);
    p.save();
    p.translate(13.0, a.center().y());
    p.rotate(-90.0);
    const QString yl = L("Error rate", "出错率");
    p.drawText(QPointF(-fmS.horizontalAdvance(yl) / 2.0, 0.0), yl);
    p.restore();
  }

  // Draw order: plain → highlighted → impact, hovered last (brought to front).
  double maxImpact = 0.0;
  for (const auto& d : data_) {
    maxImpact = std::max(maxImpact, d.impactSec);
  }
  std::vector<int> order(data_.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&](int l, int r) {
    const auto& dl = data_[static_cast<size_t>(l)];
    const auto& dr = data_[static_cast<size_t>(r)];
    const bool hl = dl.isFocus || dl.isManual;
    const bool hr = dr.isFocus || dr.isManual;
    if (hl != hr) {
      return !hl;
    }
    return dl.impactSec < dr.impactSec;
  });
  if (hoveredIdx_ >= 0) {
    auto it = std::find(order.begin(), order.end(), hoveredIdx_);
    if (it != order.end()) {
      order.erase(it);
      order.push_back(hoveredIdx_);
    }
  }

  const QFont dotFont = ThemeManager::monoFont(data_.size() <= 24 ? 11 : 10, QFont::DemiBold);
  const QFontMetricsF fmDot(dotFont);

  // ---- Label collision pass (dots themselves always stay at their true coordinates) ----
  // Labels are accepted in priority order (hovered → focus/manual → impact). An interior label
  // that would collide with an already accepted one is hidden and counted on that winner,
  // which then shows a tiny "+N" pill. Hover / click still surface the full overlapping group.
  const size_t nPts = data_.size();
  std::vector<QRectF> labelRect(nPts);
  std::vector<bool> capsule(nPts, false);
  std::vector<bool> showLabel(nPts, true);
  std::vector<int> hiddenCount(nPts, 0);
  for (size_t i = 0; i < nPts; ++i) {
    const auto& pp = plotted_[i];
    const double tw = fmDot.horizontalAdvance(data_[i].key);
    const double th = fmDot.ascent() + fmDot.descent();
    capsule[i] = tw > 2.0 * pp.radius - 3.0;  // long keys get a halo capsule
    const double w = capsule[i] ? tw + 8.0 : tw + 2.0;
    const double h = capsule[i] ? th + 3.0 : th;
    labelRect[i] = QRectF(pp.screenPos.x() - w / 2.0, pp.screenPos.y() - h / 2.0, w, h);
  }
  {
    std::vector<int> prio(nPts);
    std::iota(prio.begin(), prio.end(), 0);
    std::stable_sort(prio.begin(), prio.end(), [&](int l, int r) {
      const auto& dl = data_[static_cast<size_t>(l)];
      const auto& dr = data_[static_cast<size_t>(r)];
      const int pl = (l == hoveredIdx_ ? 4 : 0) + (dl.isFocus || dl.isManual ? 2 : 0);
      const int pr = (r == hoveredIdx_ ? 4 : 0) + (dr.isFocus || dr.isManual ? 2 : 0);
      if (pl != pr) {
        return pl > pr;
      }
      return dl.impactSec > dr.impactSec;
    });
    std::vector<int> accepted;
    accepted.reserve(nPts);
    for (int idx : prio) {
      const auto ui = static_cast<size_t>(idx);
      int blocker = -1;
      if (!plotted_[ui].clamped && idx != hoveredIdx_) {
        for (int a : accepted) {
          if (labelRect[ui].intersects(labelRect[static_cast<size_t>(a)].adjusted(-1.0, -1.0, 1.0, 1.0))) {
            blocker = a;
            break;
          }
        }
      }
      if (blocker >= 0) {
        showLabel[ui] = false;
        ++hiddenCount[static_cast<size_t>(blocker)];
      } else {
        accepted.push_back(idx);
      }
    }
  }

  // Pinned labels first so dots stay above them
  for (int idx : order) {
    const auto& pp = plotted_[static_cast<size_t>(idx)];
    if (!pp.clamped) {
      continue;
    }
    const auto& d = data_[static_cast<size_t>(idx)];
    QStringList parts;
    const bool px = pp.clampEdge == 1 || pp.clampEdge == 3;
    const bool pyTop = d.yErrPct > yMax_;
    if (px) {
      parts << signedMs(d.xMs);
    }
    if (pyTop || pp.clampEdge == 4) {
      parts << QStringLiteral("%1%").arg(d.yErrPct, 0, 'f', 0);
    }
    QString arrow;
    if (pp.clampEdge == 1) {
      arrow = pyTop ? QStringLiteral("↗") : QStringLiteral("→");
    } else if (pp.clampEdge == 3) {
      arrow = pyTop ? QStringLiteral("↖") : QStringLiteral("←");
    } else if (pp.clampEdge == 2) {
      arrow = QStringLiteral("↑");
    } else {
      arrow = QStringLiteral("↓");
    }
    const bool labelLeft = pp.labelPos.x() < pp.screenPos.x();
    const QString txt = labelLeft ? parts.join(QStringLiteral(" · ")) + QLatin1Char(' ') + arrow
                                  : arrow + QLatin1Char(' ') + parts.join(QStringLiteral(" · "));
    haloText(p, pp.labelPos, txt, small, text2, halo, labelLeft ? Qt::AlignRight : Qt::AlignLeft);
  }

  const std::vector<int>& group = hoveredGroup_;
  struct PendingLabel {
    int idx;
    QColor ink;
    QColor stroke;
    bool dimmed;
  };
  std::vector<PendingLabel> pending;
  pending.reserve(nPts);
  for (int idx : order) {
    const auto& pp = plotted_[static_cast<size_t>(idx)];
    const auto& d = data_[static_cast<size_t>(idx)];
    const bool isHover = idx == hoveredIdx_;
    const bool inGroup = std::find(group.begin(), group.end(), idx) != group.end();
    const double r = pp.radius + (isHover ? 1.5 : 0.0);
    const double heat = maxImpact > 0.0 ? std::clamp(d.impactSec / maxImpact, 0.0, 1.0) : 0.0;

    // Reference dot: fill --dot @ 86% (focus = accent with --accent-ink text), stroke --card 1.5,
    // selected (manual) stroke --text 2, hover ring --text 2.5. Bottleneck dots ramp toward --heat.
    QColor fill;
    QColor stroke = pal.surface;
    double strokeW = 1.5;
    QColor ink = pal.text;
    QColor labelEdge = axis;
    if (d.isFocus) {
      fill = pal.accent;
      ink = accentInk;
      labelEdge = pal.accent;
    } else {
      fill = alpha(mix(dotTok, heatTok, 0.78 * std::pow(heat, 1.3)), 0.86);
    }
    if (d.isManual) {
      stroke = pal.text;
      strokeW = 2.0;
    }
    if (isHover) {
      stroke = pal.text;
      strokeW = 2.5;
    }
    if (hoveredIdx_ >= 0 && !inGroup) {
      fill = alpha(fill, fill.alphaF() * 0.5);
      stroke = alpha(stroke, stroke.alphaF() * 0.5);
      ink = alpha(ink, 0.55);
      labelEdge = alpha(labelEdge, 0.5);
    }

    p.setPen(QPen(stroke, strokeW));
    p.setBrush(fill);
    p.drawEllipse(pp.screenPos, r, r);

    // Smooth circular progress ring while holding down for long-press detail view
    if (idx == pressedIdx_ && holdProgress_ > 0.05) {
      const double hr = r + 4.0;
      const QRectF arcRect(pp.screenPos.x() - hr, pp.screenPos.y() - hr, hr * 2.0, hr * 2.0);
      QPen ringPen(pal.accent, 2.8, Qt::SolidLine, Qt::RoundCap);
      p.setPen(ringPen);
      p.setBrush(Qt::NoBrush);
      p.drawArc(arcRect, 90 * 16, static_cast<int>(std::lround(-360.0 * 16.0 * holdProgress_)));
    }

    if (showLabel[static_cast<size_t>(idx)]) {
      pending.push_back({idx, ink, labelEdge, hoveredIdx_ >= 0 && !inGroup});
    }
  }

  // Labels after all dots, so no later (semi-transparent) dot can smear an earlier label.
  p.setFont(dotFont);
  for (const auto& pl : pending) {
    const auto ui = static_cast<size_t>(pl.idx);
    const auto& d = data_[ui];
    const auto& pp = plotted_[ui];
    QColor ink = pl.ink;
    if (capsule[ui]) {
      const QRectF cr = labelRect[ui];
      p.setPen(QPen(pl.stroke, 1.0));
      p.setBrush(alpha(pal.surface, pl.dimmed ? 0.6 : 0.94));
      p.drawRoundedRect(cr, cr.height() / 2.0, cr.height() / 2.0);
      if (d.isFocus) {
        ink = alpha(pal.text, ink.alphaF());  // capsule sits on the card colour
      }
    }
    p.setPen(ink);
    const double tw = fmDot.horizontalAdvance(d.key);
    p.drawText(QPointF(pp.screenPos.x() - tw / 2.0, pp.screenPos.y() + (fmDot.ascent() - fmDot.descent()) / 2.0),
               d.key);
  }

  // "+N" pills for dots that absorbed hidden neighbour labels
  {
    QFont pf;
    pf.setPixelSize(11);
    pf.setWeight(QFont::DemiBold);
    const QFontMetricsF fmP(pf);
    p.setFont(pf);
    std::vector<QRectF> placedPills;
    for (size_t i = 0; i < nPts; ++i) {
      if (hiddenCount[i] <= 0 || !showLabel[i]) {
        continue;
      }
      const auto& pp = plotted_[i];
      const QString t = QStringLiteral("+%1").arg(hiddenCount[i]);
      const double w = fmP.horizontalAdvance(t) + 8.0;
      const double h = 15.0;
      // Try the four "shoulders" of the dot; take the first that clears every visible label
      // and every pill already placed.
      const double cx = pp.screenPos.x();
      const double cy = pp.screenPos.y();
      const double rr = pp.radius;
      const QRectF candidates[] = {
          QRectF(cx + rr * 0.55, cy - rr - h * 0.55, w, h),
          QRectF(cx - rr * 0.55 - w, cy - rr - h * 0.55, w, h),
          QRectF(cx + rr * 0.55, cy + rr - h * 0.45, w, h),
          QRectF(cx - rr * 0.55 - w, cy + rr - h * 0.45, w, h),
      };
      QRectF pill = candidates[0];
      for (const QRectF& c : candidates) {
        bool clash = false;
        for (size_t j = 0; j < nPts && !clash; ++j) {
          clash = j != i && showLabel[j] && c.intersects(labelRect[j]);
        }
        for (const QRectF& placed : placedPills) {
          clash = clash || c.intersects(placed);
        }
        if (!clash) {
          pill = c;
          break;
        }
      }
      placedPills.push_back(pill);
      p.setPen(QPen(pal.surface, 1.0));
      p.setBrush(alpha(pal.text, hoveredIdx_ >= 0 && static_cast<int>(i) != hoveredIdx_ ? 0.45 : 0.78));
      p.drawRoundedRect(pill, h / 2.0, h / 2.0);
      p.setPen(pal.surface);
      p.drawText(pill, Qt::AlignCenter, t);
    }
  }

  // Keyboard selection ring (Enter / context menu target) while the chart has focus
  if (hasFocus()) {
    const int sel = indexOfKey(selectedKey_);
    if (sel >= 0 && sel < static_cast<int>(plotted_.size())) {
      const auto& sp = plotted_[static_cast<size_t>(sel)];
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(pal.accent, 2.0, Qt::DotLine));
      p.drawEllipse(sp.screenPos, sp.radius + 4.0, sp.radius + 4.0);
    }
  }

  // Undo toast after a click toggled manual focus
  toastUndoRect_ = QRectF();
  if (!toastText_.isEmpty()) {
    QFont tf;
    tf.setPixelSize(12);
    QFont tb = tf;
    tb.setWeight(QFont::DemiBold);
    const QFontMetricsF fmT(tf);
    const QFontMetricsF fmTB(tb);
    const QString undo = L("Undo", "撤销");
    const QString toastShown = toastRemoved_ ? L("Removed “%1” from pinned focus", "已将「%1」移出专练").arg(toastKey_)
                                             : L("Pinned “%1” for focused practice", "已将「%1」加入专练").arg(toastKey_);
    const double tw = fmT.horizontalAdvance(toastShown);
    const double uw = fmTB.horizontalAdvance(undo);
    const double h = 28.0;
    const double w = 14.0 + tw + 14.0 + uw + 14.0;
    QRectF card(0, 0, w, h);
    card.moveCenter(QPointF(plotArea_.center().x(), plotArea_.bottom() - h / 2.0 - 8.0));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, pal.dark ? 80 : 36));
    p.drawRoundedRect(card.translated(0, 2), h / 2.0, h / 2.0);
    p.setBrush(pal.tooltipBg);
    p.drawRoundedRect(card, h / 2.0, h / 2.0);
    const double baseY = card.center().y() + (fmT.ascent() - fmT.descent()) / 2.0;
    p.setFont(tf);
    p.setPen(pal.tooltipText);
    p.drawText(QPointF(card.left() + 14.0, baseY), toastShown);
    p.setFont(tb);
    p.setPen(pal.accent);
    const double ux = card.left() + 14.0 + tw + 14.0;
    p.drawText(QPointF(ux, baseY), undo);
    toastUndoRect_ = QRectF(ux - 6.0, card.top(), uw + 14.0, card.height());
  }

  // Floating tooltip card aggregating overlapped neighbours
  if (hoveredIdx_ >= 0 && hoveredIdx_ < static_cast<int>(data_.size())) {
    std::vector<TipLine> lines;
    const auto& d0 = data_[static_cast<size_t>(hoveredIdx_)];
    auto metrics = [](const ScatterDatum& d) {
      return L("%1 · %2% errors · %3 s/1k words", "%1 · 出错 %2% · 影响 %3 s/千词")
          .arg(signedMs(d.xMs))
          .arg(d.yErrPct, 0, 'f', 1)
          .arg(d.impactSec, 0, 'f', 1);
    };
    if (group.size() <= 1) {
      QString title = d0.key;
      QString sub = d0.categoryLabel;
      if (d0.isFocus) {
        sub += (sub.isEmpty() ? QString() : QStringLiteral(" · ")) + L("Current focus", "当前重点");
      }
      if (d0.isManual) {
        sub += (sub.isEmpty() ? QString() : QStringLiteral(" · ")) + T("focus.manual");
      }
      lines.push_back({title, sub, true});
      lines.push_back({QString(), L("vs similar keys  %1", "比同类多耗时  %1").arg(signedMs(d0.xMs)), false});
      lines.push_back({QString(), L("Error rate  %1%", "出错率  %1%").arg(d0.yErrPct, 0, 'f', 1), false});
      lines.push_back({QString(), L("Impact  %1 s / 1k words", "影响  %1 s / 千词").arg(d0.impactSec, 0, 'f', 1), false});
      if (d0.sampleN > 0) {
        lines.push_back({QString(), L("Samples  %1", "样本  %1").arg(timesText(d0.sampleN)), false});
      }
      if (!d0.detailHint.isEmpty()) {
        lines.push_back({QString(), d0.detailHint, true});
      }
      if (plotted_[static_cast<size_t>(hoveredIdx_)].clamped) {
        lines.push_back({QString(), L("Off the chart — pinned to the edge", "超出坐标范围，贴边显示"), true});
      }
    } else {
      lines.push_back({L("%1 overlapping points", "此处 %1 个点重叠").arg(group.size()), QString(), false});
      const size_t shown = std::min<size_t>(group.size(), 6);
      for (size_t i = 0; i < shown; ++i) {
        const auto& d = data_[static_cast<size_t>(group[i])];
        lines.push_back({d.key, metrics(d), i != 0});
      }
      if (group.size() > shown) {
        lines.push_back({QString(), L("…and %1 more", "…另有 %1 个").arg(group.size() - shown), true});
      }
    }
    lines.push_back({QString(), L("Click to pin/unpin · long-press or right-click for details",
                                  "单击切换专练 · 长按或右键查看详情"), true});
    paintTipCard(p, QRectF(rect()), hoverCursor_, lines, pal);
  }
}

void ScatterPlotWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF pos = event->position();
  if (pressedIdx_ >= 0) {
    const QPointF d = pos - pressOrigin_;
    if (std::hypot(d.x(), d.y()) > kDragCancelPx) {
      cancelHold();
    }
  }
  const int best = hitTestDots(plotted_, pos);
  const bool changed = best != hoveredIdx_;
  hoverCursor_ = pos.toPoint();
  if (changed) {
    hoveredIdx_ = best;
    if (best < 0 && toastUndoRect_.contains(pos)) {
      setCursor(Qt::PointingHandCursor);
    } else if (best >= 0) {
      hoveredGroup_ = findNearbyIndices(plotted_[static_cast<size_t>(best)].screenPos, 18.0);
      auto it = std::find(hoveredGroup_.begin(), hoveredGroup_.end(), best);
      if (it != hoveredGroup_.end() && it != hoveredGroup_.begin()) {
        std::rotate(hoveredGroup_.begin(), it, it + 1);
      }
      setCursor(Qt::PointingHandCursor);
    } else {
      hoveredGroup_.clear();
      unsetCursor();
    }
  }
  // Repaint only when hover state changes, or while a tooltip card is following the cursor.
  if (changed || best >= 0) {
    update();
  }
  QWidget::mouseMoveEvent(event);
}

void ScatterPlotWidget::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton && !toastKey_.isEmpty() && toastUndoRect_.contains(event->position())) {
    const QString key = toastKey_;
    hideToast();
    emit undoFocusRequested(key);
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton) {
    // Hit-test the actual press position; never trust a possibly stale hover index.
    const int hit = hitTestDots(plotted_, event->position());
    if (hit >= 0 && hit < static_cast<int>(data_.size())) {
      pressedIdx_ = hit;
      pressOrigin_ = event->position();
      longPressFired_ = false;
      holdProgress_ = 0.0;
      holdElapsed_.restart();
      if (holdTimer_) {
        holdTimer_->start();
      }
      event->accept();
      return;
    }
  }
  QWidget::mousePressEvent(event);
}

void ScatterPlotWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    if (longPressFired_) {
      longPressFired_ = false;
      event->accept();
      return;
    }
    if (pressedIdx_ >= 0 && pressedIdx_ < static_cast<int>(data_.size())) {
      const int hit = pressedIdx_;
      const QPointF d = event->position() - pressOrigin_;
      const bool held = holdElapsed_.elapsed() >= kLongPressMs;
      cancelHold();
      if (std::hypot(d.x(), d.y()) <= kDragCancelPx) {
        selectedKey_ = data_[static_cast<size_t>(hit)].key;
        if (held) {
          emitDetailFor(hit);
        } else {
          toggleFocusWithUndo(hit);
        }
      }
      event->accept();
      return;
    }
  }
  QWidget::mouseReleaseEvent(event);
}

void ScatterPlotWidget::keyPressEvent(QKeyEvent* event) {
  const int key = event->key();
  if (key == Qt::Key_Return || key == Qt::Key_Enter) {
    const int sel = indexOfKey(selectedKey_);
    if (sel >= 0) {
      emitDetailFor(sel);
      event->accept();
      return;
    }
  } else if (key == Qt::Key_Space) {
    const int sel = indexOfKey(selectedKey_);
    if (sel >= 0) {
      toggleFocusWithUndo(sel);
      event->accept();
      return;
    }
  } else if (key == Qt::Key_Escape && !toastText_.isEmpty()) {
    hideToast();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void ScatterPlotWidget::contextMenuEvent(QContextMenuEvent* event) {
  cancelHold();
  int hit = hitTestDots(plotted_, QPointF(event->pos()));
  if (hit < 0 && event->reason() == QContextMenuEvent::Keyboard) {
    hit = indexOfKey(selectedKey_);
  }
  if (hit < 0 || hit >= static_cast<int>(data_.size())) {
    QWidget::contextMenuEvent(event);
    return;
  }
  selectedKey_ = data_[static_cast<size_t>(hit)].key;
  update();
  const ScatterDatum d = data_[static_cast<size_t>(hit)];
  QMenu menu(this);
  QAction* detailAct = menu.addAction(L("Details for “%1”", "查看「%1」详情").arg(d.key));
  QAction* focusAct = menu.addAction(d.isManual ? L("Unpin focus", "移出手动专练") : L("Pin for focused practice", "加入手动专练"));
  QAction* chosen = menu.exec(event->globalPos());
  if (chosen == nullptr) {
    return;
  }
  // The data may have been replaced while the menu was open; resolve by key again.
  const int idx = indexOfKey(d.key);
  if (chosen == detailAct) {
    emitDetailFor(idx);
  } else if (chosen == focusAct) {
    toggleFocusWithUndo(idx);
  }
}

void ScatterPlotWidget::focusOutEvent(QFocusEvent* event) {
  update();  // drop the selection ring
  QWidget::focusOutEvent(event);
}

void ScatterPlotWidget::leaveEvent(QEvent* event) {
  cancelHold();
  if (hoveredIdx_ >= 0 || !hoveredGroup_.empty()) {
    hoveredIdx_ = -1;
    hoveredGroup_.clear();
    unsetCursor();
    update();
  }
  QWidget::leaveEvent(event);
}

} // namespace weakkey::ui
