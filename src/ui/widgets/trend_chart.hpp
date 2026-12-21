#pragma once

#include <QString>
#include <QWidget>
#include <cstdint>
#include <optional>
#include <vector>

namespace weakkey::ui {

struct TrendPoint {
  QString sessionId;
  int64_t startedAtMs = 0;
  double wpm = 0.0;
  double accPct = 100.0;
  double rhythmIqrPct = 0.0;
  std::optional<double> probeWpm;     // random common-word ("probe") part only
  std::optional<double> probeAccPct;
  std::optional<double> wordInitialMs;  // extra pause before a word's first letter (start − in-word)
  int hesitations = 0;
  int keys = 0;
  int errors = 0;
  QString focusSummary;
  std::optional<double> paceWpm;
  QString modeLabel;
  QString contextLabel;
  QString pointSpeedUnit;
  bool drill = false;
};

class TrendChartWidget : public QWidget {
  Q_OBJECT

 public:
  enum class Metric {
    Wpm,
    Accuracy,
    RhythmIqr,
    WordInitial
  };

  explicit TrendChartWidget(QWidget* parent = nullptr);

  // Replaces the dataset. When the session id sequence is unchanged (e.g. a target or basis
  // refresh) the zoom window and pinned card are kept; otherwise the pinned session is re-found
  // by id and the viewport resets.
  void setPoints(const std::vector<TrendPoint>& points);
  void setMetric(Metric metric);
  void setSpeedUnit(const QString& unit);
  // true = plot the probe (random common-word) part; sessions without probe data are skipped.
  void setProbeBasis(bool probe);
  bool probeBasis() const { return probeBasis_; }
  // Platform-aware one-line interaction hint for captions.
  static QString interactionHint();
  void setTargetLine(std::optional<double> value, const QString& label = {});
  void resetZoom();
  bool isZoomed() const;

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 signals:
  void sessionClicked(const QString& sessionId);
  void zoomChanged(bool zoomed, const QString& rangeLabel);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool event(QEvent* event) override;

 private:
  double valueOf(const TrendPoint& pt) const;
  QString formatValue(double v) const;
  QStringList buildTimeLabels() const;
  void clampViewWindow();
  void emitZoomSummary();
  int hitTestPoint(const QPointF& pos, double maxDistPx = 22.0) const;
  void zoomAround(double factor, double anchorRel);
  void panBySpanFraction(double fraction);

  std::vector<TrendPoint> points_;
  Metric metric_ = Metric::Wpm;
  QString speedUnit_ = QStringLiteral("WPM");
  bool probeBasis_ = false;
  std::optional<double> targetLine_;
  QString targetLabel_;
  std::vector<QPointF> screenPts_;
  QRectF plotArea_;
  int hoveredIdx_ = -1;
  int pinnedIdx_ = -1;

  double viewStart_ = 0.0;
  double viewEnd_ = 1.0;
  enum class ScrollAxis { None, Horizontal, Vertical };
  ScrollAxis scrollAxis_ = ScrollAxis::None;
  bool pinching_ = false;
  bool dragging_ = false;
  bool dragMoved_ = false;
  double dragOriginX_ = 0.0;
  double dragStartView_ = 0.0;
  double dragEndView_ = 1.0;
};

} // namespace weakkey::ui
