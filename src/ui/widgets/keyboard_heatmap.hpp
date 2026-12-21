#pragma once

#include "core/canonical_v3.hpp"
#include "core/keyboard_layout.hpp"
#include "core/types.hpp"

#include <QString>
#include <QWidget>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class QTimer;

namespace weakkey::ui {

struct ShuangpinKeyOverlay {
  char key = '\0';               // 'a'..'z' or ';'
  QString initialTag;            // Zone B top-right capsule ("zh" / "ch" / "sh")
  std::vector<QString> finals;   // Zone C middle-bottom finals (1 or 2 lines)
};

enum class ShuangpinFadeLevel : std::uint8_t {
  L0_Always = 0,     // 0s immediate
  L1_Delay400 = 1,   // 0.4s delay
  L2_Delay800 = 2,   // 0.8s delay
  L3_Hidden = 3      // hidden until hover or Alt
};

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
  void setShiftGuideEnabled(bool enabled);

  // v3.0 Shuangpin 3-zone micro-grid keycap API (including 27th key ';' for Microsoft/Sogou).
  // Passing SchemeId::None or SchemeId::Quanpin restores the English/Quanpin single-letter baseline.
  void setShuangpinMode(weakkey::v3::SchemeId scheme,
                        const std::vector<ShuangpinKeyOverlay>& overlays = {});
  weakkey::v3::SchemeId shuangpinScheme() const { return shuangpinScheme_; }
  void setShuangpinFadeLevel(ShuangpinFadeLevel level);
  ShuangpinFadeLevel shuangpinFadeLevel() const { return fadeLevel_; }
  void setPerKeyFadeOverrides(const std::unordered_map<char, ShuangpinFadeLevel>& overrides);
  void notifyShuangpinKeyActivity();
  void setAltRevealActive(bool active);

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
    bool isLeftShift = false;
    bool isRightShift = false;
    bool isReturn = false;
  };

  void rebuildKeyGeometry();
  void populateDefaultShuangpinOverlays(weakkey::v3::SchemeId scheme);
  void restartFadeDelayTimer();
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
  bool shiftGuideEnabled_ = true;

  // Shuangpin 3-zone overlay & 4-level progressive fade state
  weakkey::v3::SchemeId shuangpinScheme_ = weakkey::v3::SchemeId::None;
  std::unordered_map<char, ShuangpinKeyOverlay> shuangpinOverlays_;
  ShuangpinFadeLevel fadeLevel_ = ShuangpinFadeLevel::L0_Always;
  std::unordered_map<char, ShuangpinFadeLevel> perKeyFadeOverrides_;
  bool fadeRevealed_ = true;
  bool altReveal_ = false;
  QTimer* fadeDelayTimer_ = nullptr;

  char32_t flashChar_ = 0;
  bool flashOk_ = true;
  int flashFrames_ = 0;
  QTimer* flashTimer_ = nullptr;

  char hoveredChar_ = '\0';
  QPoint hoverPos_;
  std::vector<DrawnKey> drawnKeys_;
};

} // namespace weakkey::ui
