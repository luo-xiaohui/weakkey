#include "ui/widgets/scatter_plot.hpp"

#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QContextMenuEvent>
#include <QCursor>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QResizeEvent>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace weakkey::ui {

namespace {

constexpr double kPadL = 50.0;
constexpr double kPadR = 20.0;
constexpr double kPadT = 34.0;
constexpr double kPadB = 42.0;
constexpr double kPinMargin = 0.35;
constexpr int kHoldDelayMs = 160;
constexpr int kLongPressMs = 450;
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

constexpr double kMinReachMs = 20.0;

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

const QString& displayLabel(const ScatterDatum& d) {
  return d.label.isEmpty() ? d.key : d.label;
}

const QString& dotLabel(const ScatterDatum& d) {
  return d.shortLabel.isEmpty() ? displayLabel(d) : d.shortLabel;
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
  holdTimer_->setSingleShot(true);
  holdTimer_->setTimerType(Qt::PreciseTimer);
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
  if (!d.canPin) {
    return;
  }
  const QString key = d.key;
  toastText_ = displayLabel(d);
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

void ScatterPlotWidget::setData(const std::vector<ScatterDatum>& data, const QString& subtitle,
                                bool hasManualOverride) {
  cancelHold();
  const QString hoverKey = hoveredIdx_ >= 0 ? data_[static_cast<size_t>(hoveredIdx_)].key : QString();
  data_ = data;
  subtitle_ = subtitle;
  hasManual_ = hasManualOverride;
  for (auto& point : data_) point.isFocus = hasManual_ ? point.isManual : point.isAutoRecommended;
  impactOrder_.resize(data_.size());
  std::iota(impactOrder_.begin(), impactOrder_.end(), 0);
  std::stable_sort(impactOrder_.begin(), impactOrder_.end(), [this](int l, int r) {
    return data_[static_cast<size_t>(l)].impactSec > data_[static_cast<size_t>(r)].impactSec;
  });
  if (keyboardFocusVisible_) selectByImpact(0);
  computeProjection();
  hoverCursor_ = mapFromGlobal(QCursor::pos());
  setHovered(underMouse() && rect().contains(hoverCursor_) ? indexOfKey(hoverKey) : -1);
  update();
}

void ScatterPlotWidget::setHovered(int index) {
  hoveredIdx_ = index;
  hoveredGroup_.clear();
  if (index >= 0) {
    hoveredGroup_ = findNearbyIndices(plotted_[static_cast<size_t>(index)].screenPos);
    const auto it = std::find(hoveredGroup_.begin(), hoveredGroup_.end(), index);
    if (it != hoveredGroup_.end()) std::rotate(hoveredGroup_.begin(), it, it + 1);
    setCursor(Qt::PointingHandCursor);
  } else {
    unsetCursor();
  }
}

void ScatterPlotWidget::selectByImpact(int step) {
  if (impactOrder_.empty()) {
    selectedKey_.clear();
    return;
  }
  const auto it = std::find(impactOrder_.begin(), impactOrder_.end(), indexOfKey(selectedKey_));
  const int count = static_cast<int>(impactOrder_.size());
  const int rank = it == impactOrder_.end() ? 0 : (static_cast<int>(it - impactOrder_.begin()) + step + count) % count;
  const int index = impactOrder_[static_cast<size_t>(rank)];
  selectedKey_ = data_[static_cast<size_t>(index)].key;
}

void ScatterPlotWidget::cancelHold() {
  holdTimer_->stop();
  const bool hadArc = holdProgress_ > 0.0;
  pressedIdx_ = -1;
  longPressFired_ = false;
  holdProgress_ = 0.0;
  if (hadArc) {
    update();
  }
}

void ScatterPlotWidget::onHoldTick() {
  if (pressedIdx_ < 0 || pressedIdx_ >= static_cast<int>(data_.size())) {
    cancelHold();
    return;
  }
  const qint64 ms = holdElapsed_.elapsed();
  if (ms <= kHoldDelayMs) {
    holdTimer_->start(std::max(1, kHoldDelayMs - static_cast<int>(ms)));
    return;
  }
  if (ms >= kLongPressMs) {
    const int hit = pressedIdx_;
    cancelHold();
    longPressFired_ = true;
    selectedKey_ = data_[static_cast<size_t>(hit)].key;
    emitDetailFor(hit);
    return;
  }
  holdProgress_ = static_cast<double>(ms - kHoldDelayMs) / (kLongPressMs - kHoldDelayMs);
  holdTimer_->start(std::min(16, kLongPressMs - static_cast<int>(ms)));
  update();
}

void ScatterPlotWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  computeProjection();
  // Screen positions changed: any hover state is stale.
  setHovered(-1);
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

  std::vector<double> sx;
  std::vector<double> sy;
  sx.reserve(data_.size());
  sy.reserve(data_.size());
  for (const auto& d : data_) {
    sx.push_back(d.xMs);
    sy.push_back(d.yErrPct);
  }
  std::sort(sx.begin(), sx.end());
  std::sort(sy.begin(), sy.end());
  medianError_ = quantileSorted(sy, 0.5);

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
  // Keep the 0 ms reference in view. Differences of a few milliseconds are noise: a narrower axis would blow
  // them up and repeat its ticks.
  xlo = std::min(xlo, -kMinReachMs);
  xhi = std::max(xhi, kMinReachMs);
  const double xsp = xhi - xlo;
  xMin_ = xlo - xsp * 0.06;
  xMax_ = xhi + xsp * 0.06;
  yMax_ = std::max(3.0, yhi * 1.08);
  // Leave a caption row clear of the cluster of dots at zero errors.
  yMin_ = -yMax_ * 34.0 / std::max(1.0, plotArea_.height() - 34.0);

  const QRectF& a = plotArea_;
  auto X = [&](double v) { return a.left() + (v - xMin_) / (xMax_ - xMin_) * a.width(); };
  auto Y = [&](double v) { return a.top() + (1.0 - (v - yMin_) / (yMax_ - yMin_)) * a.height(); };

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
    const int py = d.yErrPct > yMax_ ? 1 : (d.yErrPct < yMin_ ? -1 : 0);
    pp.clamped = px != 0 || py != 0;
    pp.screenPos = QPointF(X(std::clamp(d.xMs, xMin_, xMax_)), Y(std::clamp(d.yErrPct, yMin_, yMax_)));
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
  const QFontMetricsF fmS(small);
  const QColor grid = pal.grid;
  const QColor axis = pal.axis;
  const QColor dotTok = pal.dot;
  const QColor heatTok = pal.heat;
  const QColor text2 = pal.text2;
  const QPen manualRing(alpha(pal.accent, 0.75), 1.5);
  const QColor halo = pal.surface;

  // Keep the legend on one line. The subtitle gives up space first.
  {
    const QString legend = hasManual_
        ? L("Pinned only · Redder = bigger slowdown", "手动专练，其余越红越拖慢")
        : L("Auto focus · Redder = bigger slowdown", "自动推荐，其余越红越拖慢");
    const double legendW = fmS.horizontalAdvance(legend);
    const double legendX = width() - kPadR - legendW;
    p.setPen(Qt::NoPen);
    p.setBrush(pal.accent);
    const QPointF swatch(legendX - 11.0, 12.0);
    p.drawEllipse(swatch, 4.0, 4.0);
    if (hasManual_) {
      p.setPen(manualRing);
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(swatch, 6.5, 6.5);
    }
    p.setFont(small);
    p.setPen(text2);
    p.drawText(QPointF(legendX, 16.0), legend);
    const double subW = legendX - 26.0 - kPadL;
    if (!subtitle_.isEmpty() && subW > 24.0) {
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
  auto X = [&](double v) { return a.left() + (v - xMin_) / (xMax_ - xMin_) * a.width(); };
  auto Y = [&](double v) { return a.top() + (1.0 - (v - yMin_) / (yMax_ - yMin_)) * a.height(); };

  const double x0 = X(0.0);
  const double yMed = Y(std::clamp(medianError_, yMin_, yMax_));

  // Grid
  p.setFont(small);
  const auto yTicks = ticksWithin(0.0, yMax_, 4);
  for (double t : yTicks) {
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
  }

  // Axis titles
  p.setFont(small);
  p.setPen(pal.textMuted);
  {
    const QString xl = L("vs. similar keys (ms, slower to the right)", "比同类（ms，越靠右越慢）");
    p.drawText(QPointF(a.center().x() - fmS.horizontalAdvance(xl) / 2.0, height() - 6.0), xl);
    p.save();
    p.translate(13.0, a.center().y());
    p.rotate(-90.0);
    const QString yl = L("Error rate", "出错率");
    p.drawText(QPointF(-fmS.horizontalAdvance(yl) / 2.0, 0.0), yl);
    p.restore();
  }

  // Bring the active point above its neighbours, including during keyboard navigation.
  const int active = hasFocus() && keyboardFocusVisible_ ? indexOfKey(selectedKey_) : hoveredIdx_;
  double maxImpact = 0.0;
  for (const auto& d : data_) {
    maxImpact = std::max(maxImpact, d.impactSec);
  }
  std::vector<int> order(impactOrder_.rbegin(), impactOrder_.rend());
  const auto priority = [&](int idx) {
    const auto& d = data_[static_cast<size_t>(idx)];
    if (idx == active) return 3;
    if (d.isFocus) return 2;
    return d.isTopImpact ? 1 : 0;
  };
  std::stable_sort(order.begin(), order.end(), [&](int l, int r) { return priority(l) < priority(r); });

  const int basePx = data_.size() <= 24 ? 11 : 10;
  const QFont dotFont = ThemeManager::monoFont(basePx, QFont::DemiBold);
  const QFont smallDotFont = ThemeManager::monoFont(std::max(8, basePx - 2), QFont::DemiBold);
  const QFontMetricsF fmDot(dotFont);
  const QFontMetricsF fmSmallDot(smallDotFont);

  // ---- Label & cluster-pill collision pass (dots themselves always stay at their true coordinates) ----
  // Labels are accepted in priority order (hovered → focus/manual → impact). An interior label
  // that would collide with an already accepted label or "+N" cluster pill is hidden and counted on
  // that winner. Near the 0% horizontal axis / plot bottom, capsule labels shift upward above their
  // dot so they never sit across the 0% axis line. Hover / click still surface the full group.
  const double y0 = Y(0.0);
  const size_t nPts = data_.size();
  std::vector<QRectF> labelRect(nPts);
  std::vector<bool> capsule(nPts, false);
  std::vector<bool> showLabel(nPts, true);
  std::vector<bool> merged(nPts, false);  // covered by another dot, which counts it
  std::vector<int> hiddenCount(nPts, 0);
  std::vector<bool> inlineCount(nPts, false);
  for (size_t i = 0; i < nPts; ++i) {
    const auto& pp = plotted_[i];
    const QString& disp = dotLabel(data_[i]);
    const QFontMetricsF& fm = disp.size() > 3 ? fmSmallDot : fmDot;
    const double tw = fm.horizontalAdvance(disp);
    const double th = fm.ascent() + fm.descent();
    capsule[i] = tw > 2.0 * pp.radius - 3.0;  // long keys get a halo capsule
    const double w = capsule[i] ? tw + 8.0 : tw + 2.0;
    const double h = capsule[i] ? th + 3.0 : th;
    double lx = pp.screenPos.x() - w / 2.0;
    double ly = pp.screenPos.y() - h / 2.0;
    if (capsule[i]) {
      const bool nearBottom = (pp.screenPos.y() + h / 2.0 >= y0 - 2.0) || (pp.screenPos.y() >= a.bottom() - 48.0);
      const bool nearTop = pp.clamped || (pp.screenPos.y() - h / 2.0 <= a.top() + 18.0);
      if (nearTop && !nearBottom) {
        ly = pp.screenPos.y() + pp.radius + 3.0;
      } else if (nearBottom) {
        ly = std::min(pp.screenPos.y() - pp.radius - 3.0, y0 - 4.0) - h;
      }
      lx = std::clamp(lx, a.left() + 2.0, std::max(a.left() + 2.0, a.right() - w - 2.0));
      ly = std::clamp(ly, a.top() + 2.0, std::max(a.top() + 2.0, a.bottom() - h - 2.0));
    }
    labelRect[i] = QRectF(lx, ly, w, h);
  }
  {
    std::vector<int> accepted;
    accepted.reserve(nPts);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
      const int idx = *it;
      const auto ui = static_cast<size_t>(idx);
      int blocker = -1;
      for (int aIdx : accepted) {
        const auto gap = plotted_[ui].screenPos - plotted_[static_cast<size_t>(aIdx)].screenPos;
        if (std::hypot(gap.x(), gap.y()) < mergeDistancePx) {
          merged[ui] = true;
          blocker = aIdx;
          break;
        }
        if (blocker < 0 && labelRect[ui].intersects(labelRect[static_cast<size_t>(aIdx)].adjusted(-2, -2, 2, 2)))
          blocker = aIdx;
      }
      if (blocker >= 0) {
        showLabel[ui] = false;
        ++hiddenCount[static_cast<size_t>(blocker)];
      } else {
        accepted.push_back(idx);
      }
    }
  }

  // Place "+N" cluster pills in priority order and reserve their rectangles in the collision set so
  // no secondary label draws on top of a "+N" bubble (and no pill overlaps the 0% axis or another pill).
  QFont pillFont;
  pillFont.setPixelSize(11);
  pillFont.setWeight(QFont::DemiBold);
  const QFontMetricsF fmP(pillFont);
  struct PlacedPill {
    size_t owner;
    QRectF rect;
  };
  std::vector<PlacedPill> placedPills;
  {
    std::vector<size_t> confirmedLabels;
    confirmedLabels.reserve(nPts);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
      const int idx = *it;
      const auto ui = static_cast<size_t>(idx);
      if (!showLabel[ui]) continue;
      if (!plotted_[ui].clamped && idx != active) {
        int pillBlocker = -1;
        for (const auto& ppill : placedPills) {
          if (labelRect[ui].intersects(ppill.rect.adjusted(-1.5, -1.5, 1.5, 1.5))) {
            pillBlocker = static_cast<int>(ppill.owner);
            break;
          }
        }
        if (pillBlocker >= 0) {
          showLabel[ui] = false;
          hiddenCount[static_cast<size_t>(pillBlocker)] += 1 + hiddenCount[ui];
          hiddenCount[ui] = 0;
          continue;
        }
      }
      confirmedLabels.push_back(ui);
      if (hiddenCount[ui] <= 0) continue;

      const auto& pp = plotted_[ui];
      const QRectF& anchor = capsule[ui] ? labelRect[ui] : QRectF(pp.screenPos.x() - pp.radius,
                                                                  pp.screenPos.y() - pp.radius,
                                                                  2.0 * pp.radius, 2.0 * pp.radius);
      const QString t = QStringLiteral("+%1").arg(hiddenCount[ui]);
      const double w = fmP.horizontalAdvance(t) + 8.0;
      const double h = 15.0;
      const bool nearBottom = (pp.screenPos.y() >= y0 - 16.0) || (pp.screenPos.y() >= a.bottom() - 48.0);
      const double maxBottom = nearBottom ? (y0 - 3.0) : (a.bottom() - 2.0);
      auto clampPill = [&](QRectF r) {
        r.moveLeft(std::clamp(r.left(), a.left() + 2.0, std::max(a.left() + 2.0, a.right() - r.width() - 2.0)));
        r.moveTop(std::clamp(r.top(), a.top() + 2.0, std::max(a.top() + 2.0, maxBottom - r.height())));
        return r;
      };
      std::vector<QRectF> candidates;
      candidates.push_back(clampPill(QRectF(anchor.right() + 2.0, anchor.top() - h * 0.35, w, h)));
      candidates.push_back(clampPill(QRectF(anchor.left() - w - 2.0, anchor.top() - h * 0.35, w, h)));
      candidates.push_back(clampPill(QRectF(anchor.center().x() - w / 2.0, anchor.top() - h - 2.0, w, h)));
      candidates.push_back(clampPill(QRectF(anchor.right() + 2.0, anchor.center().y() - h / 2.0, w, h)));
      candidates.push_back(clampPill(QRectF(anchor.left() - w - 2.0, anchor.center().y() - h / 2.0, w, h)));
      if (!nearBottom) {
        candidates.push_back(clampPill(QRectF(anchor.right() + 2.0, anchor.bottom() - h * 0.65, w, h)));
        candidates.push_back(clampPill(QRectF(anchor.left() - w - 2.0, anchor.bottom() - h * 0.65, w, h)));
      }
      // Try a second ring when all adjacent corners are occupied.
      for (int ring : {2, 3}) {
        for (int dx : {0, -1, 1}) for (int dy : {-1, 1}) {
          candidates.push_back(clampPill(QRectF(pp.screenPos.x() + dx * ring * 17 - w / 2,
              pp.screenPos.y() + dy * ring * 17 - h / 2, w, h)));
        }
      }
      QRectF chosen;
      for (const QRectF& c : candidates) {
        // Every visible dot carries its letter, so a count must not sit on any of them.
        bool clash = false;
        for (size_t j = 0; j < nPts && !clash; ++j) {
          const double rj = plotted_[j].radius + 1.0;
          clash = !merged[j] &&
                  c.intersects(QRectF(plotted_[j].screenPos.x() - rj, plotted_[j].screenPos.y() - rj, 2 * rj, 2 * rj));
        }
        for (size_t j : confirmedLabels) {
          if (j != ui && c.intersects(labelRect[j].adjusted(-1.0, -1.0, 1.0, 1.0))) {
            clash = true;
            break;
          }
        }
        if (!clash) {
          for (const auto& placed : placedPills) {
            if (c.intersects(placed.rect.adjusted(-1.0, -1.0, 1.0, 1.0))) {
              clash = true;
              break;
            }
          }
        }
        if (!clash) {
          chosen = c;
          break;
        }
      }
      if (chosen.isEmpty()) inlineCount[ui] = true;
      else placedPills.push_back({ui, chosen});
    }
  }

  // Quadrant captions share the label, point, edge annotation and pill exclusion areas.
  std::vector<QRectF> occupied;
  for (size_t i = 0; i < nPts; ++i) {
    const auto& pp = plotted_[i];
    const double r = pp.radius + 2.5;
    occupied.emplace_back(pp.screenPos.x() - r, pp.screenPos.y() - r, 2.0 * r, 2.0 * r);
    if (showLabel[i]) occupied.push_back(labelRect[i]);
  }
  for (const auto& placed : placedPills) {
    occupied.push_back(placed.rect);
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
    const double w = fmS.horizontalAdvance(txt);
    occupied.emplace_back(pp.labelPos.x() - (labelLeft ? w : 0.0) - 2.0, pp.labelPos.y() - fmS.ascent() - 2.0,
                          w + 4.0, fmS.height() + 4.0);
    haloText(p, pp.labelPos, txt, small, text2, halo, labelLeft ? Qt::AlignRight : Qt::AlignLeft);
  }

  struct PendingLabel {
    int idx;
    QColor ink;
    QColor fill;
  };
  std::vector<PendingLabel> pending;
  pending.reserve(nPts);
  for (int idx : order) {
    const auto& pp = plotted_[static_cast<size_t>(idx)];
    if (merged[static_cast<size_t>(idx)]) continue;
    const auto& d = data_[static_cast<size_t>(idx)];
    const bool isHover = idx == hoveredIdx_;
    const double r = pp.radius + (isHover ? 1.5 : 0.0);
    const double heat = maxImpact > 0.0 ? std::clamp(d.impactSec / maxImpact, 0.0, 1.0) : 0.0;

    const QColor fill = d.isFocus ? pal.accent : mix(dotTok, heatTok, 0.36 * std::pow(heat, 0.8));
    const QColor ink = d.isFocus ? pal.accentInk : pal.text;
    if (isHover) {
      const QPointF center = pp.screenPos + QPointF(0.0, 2.0);
      const double radius = r + 6.0;
      QRadialGradient shadow(center, radius);
      shadow.setColorAt(0.5, QColor(0, 0, 0, pal.dark ? 125 : 65));
      shadow.setColorAt(1.0, Qt::transparent);
      p.setPen(Qt::NoPen);
      p.setBrush(shadow);
      p.drawEllipse(center, radius, radius);
    }

    const auto pointIndex = static_cast<size_t>(idx);
    const bool detachedCapsule =
        capsule[pointIndex] && showLabel[pointIndex] && !labelRect[pointIndex].contains(pp.screenPos);
    const double drawR = detachedCapsule ? (isHover ? 5.5 : 4.0) : r;
    p.setPen(QPen(pal.surface, 1.5));
    p.setBrush(fill);
    p.drawEllipse(pp.screenPos, drawR, drawR);
    if (d.isManual && !(capsule[pointIndex] && showLabel[pointIndex])) {
      p.setPen(manualRing);
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(pp.screenPos, drawR + 2.5, drawR + 2.5);
    }

    // Smooth circular progress ring while holding down for long-press detail view
    if (idx == pressedIdx_ && holdProgress_ > 0.0) {
      const double hr = r + (d.isManual ? 6.0 : 4.0);
      const QRectF arcRect(pp.screenPos.x() - hr, pp.screenPos.y() - hr, hr * 2.0, hr * 2.0);
      QPen ringPen(pal.accent, 2.8, Qt::SolidLine, Qt::RoundCap);
      p.setPen(ringPen);
      p.setBrush(Qt::NoBrush);
      p.drawArc(arcRect, 90 * 16, static_cast<int>(std::lround(-360.0 * 16.0 * holdProgress_)));
    }

    if (showLabel[static_cast<size_t>(idx)]) {
      pending.push_back({idx, ink, fill});
    }
  }

  // Draw labels above all fills, including overlapping points.
  for (const auto& pl : pending) {
    const auto ui = static_cast<size_t>(pl.idx);
    const auto& d = data_[ui];
    const auto& pp = plotted_[ui];
    const QString disp = inlineCount[ui] ? QStringLiteral("+%1").arg(hiddenCount[ui]) : dotLabel(d);
    const bool useSmall = inlineCount[ui] || disp.size() > 3;
    const QFontMetricsF& fm = useSmall ? fmSmallDot : fmDot;
    if (capsule[ui]) {
      const QRectF cr = labelRect[ui];
      if (d.isManual) {
        const QRectF outer = cr.adjusted(-2.5, -2.5, 2.5, 2.5);
        p.setPen(manualRing);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(outer, outer.height() / 2.0, outer.height() / 2.0);
      }
      p.setPen(QPen(pal.surface, 1.5));
      p.setBrush(pl.fill);
      p.drawRoundedRect(cr, cr.height() / 2.0, cr.height() / 2.0);
    }
    p.setFont(useSmall ? smallDotFont : dotFont);
    p.setPen(pl.ink);
    const double tw = fm.horizontalAdvance(disp);
    const QPointF anchorCenter = capsule[ui] ? labelRect[ui].center() : pp.screenPos;
    p.drawText(QPointF(anchorCenter.x() - tw / 2.0, anchorCenter.y() + (fm.ascent() - fm.descent()) / 2.0),
               disp);
  }

  // "+N" pills for dots that absorbed hidden neighbour labels (already collision-resolved above)
  {
    p.setFont(pillFont);
    for (const auto& placed : placedPills) {
      const size_t i = placed.owner;
      if (hiddenCount[i] <= 0 || !showLabel[i]) continue;
      const QString t = QStringLiteral("+%1").arg(hiddenCount[i]);
      const double w = fmP.horizontalAdvance(t) + 8.0;
      const double h = placed.rect.height();
      QRectF pill = placed.rect;
      if (w > pill.width()) {
        pill.setWidth(w);
        pill.moveLeft(std::clamp(pill.left(), a.left() + 2.0, std::max(a.left() + 2.0, a.right() - w - 2.0)));
      }
      p.setPen(QPen(pal.surface, 1.0));
      p.setBrush(alpha(pal.text, hoveredIdx_ >= 0 && static_cast<int>(i) != hoveredIdx_ ? 0.45 : 0.78));
      p.drawRoundedRect(pill, h / 2.0, h / 2.0);
      p.setPen(pal.surface);
      p.drawText(pill, Qt::AlignCenter, t);
    }
  }

  // Search inward from each corner, keeping captions clear of all accepted labels.
  const auto caption = [&](const QString& text, bool right, bool top) {
    const double w = fmS.horizontalAdvance(text) + 4.0;
    const double h = fmS.height() + 2.0;
    const double room = (right ? a.right() - x0 : x0 - a.left()) - 8.0;
    for (int row = 0; row < 3; ++row) {
      const double y = top ? a.top() + 2.0 + row * h : a.bottom() - 2.0 - (row + 1) * h;
      if (top ? y + h > yMed : y < yMed) break;
      for (double offset = 0; offset + w <= room; offset += 6.0) {
        const double x = right ? a.right() - 4.0 - w - offset : a.left() + 4.0 + offset;
        const QRectF box(x, y, w, h);
        if (std::any_of(occupied.begin(), occupied.end(), [&](const QRectF& r) { return r.intersects(box); })) continue;
        occupied.push_back(box);
        haloText(p, QPointF(x + 2.0, y + fmS.ascent() + 1.0), text, small, pal.textMuted, halo);
        return;
      }
    }
  };
  caption(L("Fast, error-prone", "快但易错"), false, true);
  caption(L("Slow & error-prone ↗", "又慢又易错 ↗"), true, true);
  caption(L("Fast & accurate", "又快又准"), false, false);
  caption(L("Slow, accurate", "慢但较准"), true, false);

  if (hasFocus() && keyboardFocusVisible_) {
    const int sel = indexOfKey(selectedKey_);
    if (sel >= 0 && sel < static_cast<int>(plotted_.size())) {
      const auto& sp = plotted_[static_cast<size_t>(sel)];
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(pal.textMuted, 1.5, Qt::DashLine));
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
    const QString toastShown = toastRemoved_ ? L("Removed “%1” from pinned focus", "已将「%1」移出专练").arg(toastText_)
                                             : L("Pinned “%1” for focused practice", "已将「%1」加入专练").arg(toastText_);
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

  // The hovered key owns the metrics. List neighbours once without repeating detailHint.
  if (hoveredIdx_ >= 0 && hoveredIdx_ < static_cast<int>(data_.size())) {
    const auto& d = data_[static_cast<size_t>(hoveredIdx_)];
    const QString& disp = displayLabel(d);
    std::vector<TipLine> lines{{disp, d.categoryLabel, true}};
    QString status;
    if (d.isManual) {
      status = d.isAutoRecommended ? L("Manual focus · also recommended", "手动专练 · 也是自动推荐")
                                   : L("Manual focus", "手动专练");
    } else if (d.isAutoRecommended) {
      status = hasManual_ ? L("Auto recommendation (replaced by manual focus)", "自动推荐（已由手动专练替代）")
                          : L("Auto recommendation", "自动推荐");
    }
    if (!status.isEmpty()) lines.push_back({status, {}});
    lines.push_back({L("vs. similar", "比同类"), signedMs(d.xMs)});
    lines.push_back({L("Error rate", "出错率"), QStringLiteral("%1%").arg(d.yErrPct, 0, 'f', 1)});
    if (d.errPenaltyMs > 0.0) {
      lines.push_back({L("Correction penalty", "纠错折算"), signedMs(d.errPenaltyMs)});
    }
    lines.push_back({L("Samples", "样本"), groupedNumber(d.sampleN)});
    if (!d.unitSuffix.isEmpty()) {
      const bool perKey = d.unitSuffix == QStringLiteral("ms");
      lines.push_back({perKey ? L("Extra per key", "每键多花") : L("Extra time", "多花"),
                       QStringLiteral("%1 %2").arg(perKey ? QString::number(d.impactSec, 'f', 0) : fmt::savedSeconds(d.impactSec), d.unitSuffix)});
    } else {
      lines.push_back({L("Extra per 1k words", "每千词多花"), L("%1 s", "%1 秒").arg(fmt::savedSeconds(d.impactSec))});
    }
    if (plotted_[static_cast<size_t>(hoveredIdx_)].clamped) {
      lines.push_back({{}, L("Off the chart — pinned to the edge", "超出坐标范围，贴边显示"), true});
    }
    const auto& group = hoveredGroup_;
    if (group.size() > 1) {
      QStringList others;
      for (size_t i = 1; i < std::min<size_t>(group.size(), 6); ++i) {
        others << displayLabel(data_[static_cast<size_t>(group[i])]);
      }
      if (group.size() > 6) others << QStringLiteral("+%1").arg(group.size() - 6);
      lines.push_back({L("Nearby", "附近还有"), others.join(QStringLiteral(" · ")), true});
    }
    if (d.canPin) {
      lines.push_back({{}, L("Click to pin/unpin · Hold or right-click for details",
                             "单击切换专练 · 长按或右键查看详情"), true});
    } else {
      lines.push_back({{}, L("Diagnostic only · Click or right-click for details",
                             "仅诊断展示，暂不支持单独专练 · 单击或右键查看详情"), true});
    }
    QRectF bounds(rect());
    if (!toastUndoRect_.isEmpty()) bounds.setBottom(toastUndoRect_.top() - 4.0);
    paintTipCard(p, bounds, hoverCursor_, lines, pal);
  }
}

void ScatterPlotWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF pos = event->position();
  if (pressedIdx_ >= 0) {
    const QPointF d = pos - pressOrigin_;
    if (std::hypot(d.x(), d.y()) <= kDragCancelPx) {
      // Ignore small pointer movements during a press, including the initial silent interval.
      event->accept();
      return;
    }
    cancelHold();
  }
  const bool overUndo = toastUndoRect_.contains(pos);
  const int best = overUndo ? -1 : hitTestDots(plotted_, pos);
  const bool changed = best != hoveredIdx_;
  hoverCursor_ = pos.toPoint();
  if (changed) setHovered(best);
  if (overUndo) setCursor(Qt::PointingHandCursor);
  else if (best < 0) unsetCursor();
  if (changed || best >= 0) update();
  QWidget::mouseMoveEvent(event);
}

void ScatterPlotWidget::mousePressEvent(QMouseEvent* event) {
  if (keyboardFocusVisible_) {
    keyboardFocusVisible_ = false;
    update();
  }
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
      if (data_[static_cast<size_t>(hit)].canPin) {
        holdTimer_->start(kHoldDelayMs);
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
        const auto& item = data_[static_cast<size_t>(hit)];
        selectedKey_ = item.key;
        if (!item.canPin || held) {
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
  const bool prev = key == Qt::Key_Left || key == Qt::Key_Up;
  const bool next = key == Qt::Key_Right || key == Qt::Key_Down;
  const bool enter = key == Qt::Key_Return || key == Qt::Key_Enter;
  if (prev || next || enter || key == Qt::Key_Space) {
    keyboardFocusVisible_ = true;
    selectByImpact(prev ? -1 : next ? 1 : 0);
    update();
    event->accept();
    if (enter) emitDetailFor(indexOfKey(selectedKey_));
    if (key == Qt::Key_Space && !event->isAutoRepeat()) toggleFocusWithUndo(indexOfKey(selectedKey_));
    return;
  }
  if (key == Qt::Key_Escape && !toastText_.isEmpty()) {
    hideToast();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void ScatterPlotWidget::contextMenuEvent(QContextMenuEvent* event) {
  cancelHold();
  const int hit = event->reason() == QContextMenuEvent::Keyboard
                      ? indexOfKey(selectedKey_) : hitTestDots(plotted_, QPointF(event->pos()));
  if (hit < 0 || hit >= static_cast<int>(data_.size())) {
    QWidget::contextMenuEvent(event);
    return;
  }
  selectedKey_ = data_[static_cast<size_t>(hit)].key;
  update();
  const ScatterDatum d = data_[static_cast<size_t>(hit)];
  const QString& disp = displayLabel(d);
  QMenu menu(this);
  QAction* detailAct = menu.addAction(L("Details for “%1”", "查看「%1」详情").arg(disp));
  QAction* focusAct = nullptr;
  if (d.canPin) {
    focusAct = menu.addAction(d.isManual ? L("Unpin focus", "移出手动专练") : L("Pin for focused practice", "加入手动专练"));
  }
  QAction* chosen = menu.exec(event->globalPos());
  if (chosen == nullptr) {
    return;
  }
  // The data may have been replaced while the menu was open; resolve by key again.
  const int idx = indexOfKey(d.key);
  if (chosen == detailAct) {
    emitDetailFor(idx);
  } else if (focusAct != nullptr && chosen == focusAct) {
    toggleFocusWithUndo(idx);
  }
}

void ScatterPlotWidget::hideEvent(QHideEvent* event) {
  cancelHold();
  setHovered(-1);
  QWidget::hideEvent(event);
}

void ScatterPlotWidget::focusInEvent(QFocusEvent* event) {
  QWidget::focusInEvent(event);
  const auto reason = event->reason();
  keyboardFocusVisible_ = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
                          reason == Qt::ShortcutFocusReason;
  if (keyboardFocusVisible_) {
    selectByImpact(0);
    update();
  }
}

void ScatterPlotWidget::focusOutEvent(QFocusEvent* event) {
  cancelHold();
  if (keyboardFocusVisible_) {
    keyboardFocusVisible_ = false;
    update();
  }
  QWidget::focusOutEvent(event);
}

void ScatterPlotWidget::leaveEvent(QEvent* event) {
  cancelHold();
  if (hoveredIdx_ >= 0 || !hoveredGroup_.empty()) {
    setHovered(-1);
    update();
  }
  QWidget::leaveEvent(event);
}

} // namespace weakkey::ui
