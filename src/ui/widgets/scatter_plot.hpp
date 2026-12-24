#pragma once

#include "core/types.hpp"

#include <QElapsedTimer>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <vector>

class QTimer;

namespace weakkey::ui {

struct ScatterDatum {
  QString key;
  double xMs = 0.0;        // Smoothed excess latency (signed ms)
  double yErrPct = 0.0;    // Error rate (%)
  double impactSec = 0.0;  // Extra seconds per 1000 words
  int sampleN = 0;
  bool isFocus = false;
  bool isManual = false;
  bool isTopImpact = false;
  bool isAutoRecommended = false;
  double errPenaltyMs = 0.0;
  QString categoryLabel;
  QString detailHint;
  QString label;       // Readable display label for tooltips/toasts (falls back to key when empty)
  QString shortLabel;  // Compact label drawn inside/on the scatter dot (falls back to label when empty)
  QString unitSuffix;  // e.g. "秒 / 千字", "秒 / 千字符" (empty falls back to / 1k words)
  bool canPin = true;  // When false, disables pin/unpin focus toggling
};

class ScatterPlotWidget : public QWidget {
  Q_OBJECT

 public:
  static constexpr double mergeDistancePx = 21.0;
  explicit ScatterPlotWidget(QWidget* parent = nullptr);

  void setData(const std::vector<ScatterDatum>& data, const QString& subtitle, bool hasManualOverride);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 signals:
  void itemToggledFocus(const QString& key);
  void undoFocusRequested(const QString& key);
  void itemClicked(const QString& key, const QStringList& nearbyKeys);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;

 private:
  struct PlottedPoint {
    int dataIndex = 0;
    QPointF screenPos;
    double radius = 10.0;
    bool clamped = false;
    int clampEdge = 0; // 1=right, 2=top, 3=left, 4=bottom
    QPointF labelPos;
  };

  void computeProjection();
  void setHovered(int index);
  void selectByImpact(int step);
  void cancelHold();
  void onHoldTick();
  std::vector<int> findNearbyIndices(const QPointF& pos, double pixelRadius = 18.0) const;
  int indexOfKey(const QString& key) const;
  void emitDetailFor(int dataIndex);
  void toggleFocusWithUndo(int dataIndex);
  void hideToast();

  std::vector<ScatterDatum> data_;
  QString subtitle_;
  std::vector<PlottedPoint> plotted_;
  QRectF plotArea_;
  double xMin_ = -60.0;
  double xMax_ = 120.0;
  double medianError_ = 0.0;
  double yMin_ = 0.0;
  double yMax_ = 12.0;

  int hoveredIdx_ = -1;
  std::vector<int> hoveredGroup_;
  QPoint hoverCursor_;

  int pressedIdx_ = -1;
  QPointF pressOrigin_;
  bool longPressFired_ = false;
  double holdProgress_ = 0.0;
  QElapsedTimer holdElapsed_;
  QTimer* holdTimer_ = nullptr;

  // Keyboard / context-menu fallback: last clicked dot (by key so it survives setData()).
  QString selectedKey_;
  std::vector<int> impactOrder_;
  bool keyboardFocusVisible_ = false;
  bool hasManual_ = false;

  // 2.5 s undo toast after a click toggles manual focus.
  QString toastText_;      // non-empty while the toast is visible (text resolved at paint time)
  bool toastRemoved_ = false;
  QString toastKey_;
  QRectF toastUndoRect_;
  QTimer* toastTimer_ = nullptr;
};

} // namespace weakkey::ui
