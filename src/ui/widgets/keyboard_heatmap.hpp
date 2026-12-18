#pragma once

#include "core/keyboard_layout.hpp"
#include "core/types.hpp"

#include <QWidget>
#include <map>
#include <optional>
#include <string>

class QTimer;

namespace weakkey::ui {

class KeyboardHeatmapWidget : public QWidget {
  Q_OBJECT

 public:
  explicit KeyboardHeatmapWidget(QWidget* parent = nullptr);

  void setHeatmapMode(core::HeatmapMode mode);
  void setAggregateStats(const core::AggregateStats& agg);
  void setSessionLetterStats(const std::map<char, core::RawKeyStat>* sessionLetters);
  void setNextExpectedKey(std::optional<char> nextKey);
  void setFocusKeys(const std::vector<std::string>& focus, core::Mode mode);
  void flashKey(char32_t key, bool correct);
  // Physical key legends follow the active layout (QWERTY / Colemak / Colemak-DH / Dvorak).
  void setLayoutId(core::KeyboardLayoutId layout);
  core::KeyboardLayoutId layoutId() const { return layout_; }
  // Dim: keys fade to a low-contrast outline so the board stays available without pulling focus.
  void setDimmed(bool dimmed);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;

 private:
  struct DrawnKey {
    core::KeyCapSpec spec;
    QRectF rect;
    QString label;  // platform-specific caption for non-printable keys
  };

  void rebuildKeyGeometry();
  QColor heatColorForKey(char key) const;
  QString tooltipForKey(char key) const;

  core::HeatmapMode heatMode_ = core::HeatmapMode::Off;
  std::map<char, core::RawKeyStat> aggLetters_;
  std::map<char, core::RawKeyStat> sessionLetters_;
  bool useSessionLetters_ = false;
  std::optional<char> nextExpectedKey_;
  std::vector<std::string> focus_;
  core::Mode mode_ = core::Mode::Letter;
  core::KeyboardLayoutId layout_ = core::KeyboardLayoutId::QwertyUs;
  bool dimmed_ = false;

  char32_t flashChar_ = 0;
  bool flashOk_ = true;
  int flashFrames_ = 0;
  QTimer* flashTimer_ = nullptr;

  char hoveredChar_ = '\0';
  QPoint hoverPos_;
  std::vector<DrawnKey> drawnKeys_;
};

} // namespace weakkey::ui
