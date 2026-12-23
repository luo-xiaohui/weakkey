#pragma once

#include "core/canonical_v3.hpp"
#include "core/types.hpp"

#include <QRectF>
#include <QString>
#include <QWidget>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QTimer;

namespace weakkey::ui {

using RubyLayout = weakkey::v3::RubyLayout;
using HintMode = weakkey::v3::HintMode;

struct RubyChar {
  QString hanzi;
  QString pinyin;
  int keyStart = 0;
  int keyCount = 0;
  bool isFocus = false;
};

struct RubyWord {
  std::vector<RubyChar> chars;
  bool isTarget = true;
};

class TypingCanvasWidget : public QWidget {
  Q_OBJECT

 public:
  explicit TypingCanvasWidget(std::function<double()> pacePosition, QWidget* parent);

  void setSessionData(const std::string& text,
                      const std::string& parts,
                      core::Mode mode,
                      const std::vector<std::string>& focus,
                      bool highlightFocus,const std::vector<bool>& mask={});
  void updateProgress(int cursorPos,
                      const std::vector<std::optional<bool>>& firstTryMarks,
                      bool lastKeyWrong,
                      const QString& wrongCharHint,
                      bool paceEnabled,
                      bool running);

  // v3.0 Chinese Ruby 3-line canvas API (English mode via setSessionData remains 100% unchanged).
  void setRubyContent(const std::vector<RubyWord>& words, RubyLayout layout, HintMode hintMode);
  void setRubyProgress(int activeKeyPos, double paceKeyPos, bool hadWrongKey, char32_t wrongChar);
  void setRubyFirstTryMarks(const std::vector<std::optional<bool>>& firstTryMarks);
  void setRubyLayout(RubyLayout layout);
  void setHintMode(HintMode hintMode);
  bool isRubyMode() const { return rubyMode_; }
  double rubyPinyinAlpha() const { return pyAlpha_; }

  const QString& wrongCharHint() const { return wrongCharHint_; }
  void setHighlightFocus(bool enabled);
  void setLookaheadEnabled(bool enabled);
  void setCodeMode(bool enabled);
  void snapCaret();
  void setCapsLockWarning(bool active);
  bool capsLockWarning() const { return capsWarning_; }
  void setImeWarning(const QString& message);
  void triggerErrorShake();

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

  // Text lines that fit the current height (4–7). Shared by scrolling, painting and edge fades.
  int visibleLines() const;
  // Height the host can spare beyond the 4-line minimum; the size hint grows by whole lines.
  void setExtraHeight(int px);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct CharCell {
    char ch = ' ';
    QRectF rect;
    int line = 0;
  };

  struct RubyCell {
    int wordIndex = 0;
    int charIndexInWord = 0;
    QString hanzi;
    QString pinyin;
    int keyStart = 0;
    int keyCount = 0;
    bool isFocus = false;
    int line = 0;
    QRectF rect;          // full cell (x, line * 72, cellW, 72)
    double pyStartX = 0;  // centered pinyin start x within rect
    double pyCharW = 0;   // single mono char width in pinyin
  };

  struct CaretAnchor {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
  };

  void computeLayout();
  void computeRubyLayout();
  void computeFocusMask();
  void ensureCursorVisible();
  int rubyCanvasHeight() const;
  int rubyPadBottom() const;
  CaretAnchor rubyCaretAnchorForKey(int keyPos, bool usePinyinAnchor) const;
  CaretAnchor rubyPacerAnchorForKey(double paceKeyPos, bool usePinyinAnchor) const;
  void paintRubyCanvas(QPainter& p);

  std::string text_;
  std::string parts_;
  core::Mode mode_ = core::Mode::Letter;
  std::vector<std::string> focus_;
  std::vector<bool> focusMask_;
  std::vector<std::optional<bool>> firstTry_;
  bool highlightFocus_ = true;
  bool lookaheadEnabled_ = true;
  bool codeMode_ = false;

  int cursorPos_ = 0;
  bool lastKeyWrong_ = false;
  QString wrongCharHint_;
  std::function<double()> pacePosition_;
  double visualPace_ = 0.0;
  bool paceEnabled_ = false;
  bool running_ = false;
  bool capsWarning_ = false;
  QString imeWarning_;

  // Ruby 3-line Chinese canvas state
  bool rubyMode_ = false;
  std::vector<RubyWord> rubyWords_;
  std::vector<RubyCell> rubyCells_;
  int rubyTotalKeys_ = 0;
  RubyLayout rubyLayout_ = RubyLayout::PinyinTop;
  HintMode hintMode_ = HintMode::Always;
  double pyAlpha_ = 1.0;
  double targetPyAlpha_ = 1.0;
  double rubyPaceKeyPos_ = -1.0;

  std::vector<CharCell> cells_;
  int preferredLines_ = 4;
  double lineHeight_ = 40.0;
  double scrollOffsetY_ = 0.0;
  double targetScrollY_ = 0.0;
  double smoothCaretX_ = 0.0;
  double smoothCaretY_ = 0.0;
  double smoothCaretW_ = 0.0;
  bool caretInitialized_ = false;
  double shakeOffset_ = 0.0;
  int shakeTicks_ = 0;
  QTimer* animTimer_ = nullptr;
};

} // namespace weakkey::ui
