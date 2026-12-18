#pragma once

#include "core/types.hpp"

#include <QString>
#include <QWidget>
#include <optional>
#include <string>
#include <vector>

class QTimer;

namespace weakkey::ui {

class TypingCanvasWidget : public QWidget {
  Q_OBJECT

 public:
  explicit TypingCanvasWidget(QWidget* parent = nullptr);

  void setSessionData(const std::string& text,
                      const std::string& parts,
                      core::Mode mode,
                      const std::vector<std::string>& focus,
                      bool highlightFocus);
  void updateProgress(int cursorPos,
                      const std::vector<std::optional<bool>>& firstTryMarks,
                      bool lastKeyWrong,
                      int paceTargetPos,
                      bool paceEnabled,
                      bool running);
  void setHighlightFocus(bool enabled);
  void setLookaheadEnabled(bool enabled);
  void setCapsLockWarning(bool active);
  void setImeWarning(const QString& message);
  void triggerErrorShake();

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  void computeLayout();
  void computeFocusMask();
  void ensureCursorVisible();

  struct CharCell {
    char ch = ' ';
    QRectF rect;
    int line = 0;
  };

  std::string text_;
  std::string parts_;
  core::Mode mode_ = core::Mode::Letter;
  std::vector<std::string> focus_;
  std::vector<bool> focusMask_;
  std::vector<std::optional<bool>> firstTry_;
  bool highlightFocus_ = true;
  bool lookaheadEnabled_ = true;

  int cursorPos_ = 0;
  bool lastKeyWrong_ = false;
  int paceTargetPos_ = 0;
  bool paceEnabled_ = false;
  bool running_ = false;
  bool capsWarning_ = false;
  QString imeWarning_;

  std::vector<CharCell> cells_;
  double lineHeight_ = 40.0;
  double scrollOffsetY_ = 0.0;
  double targetScrollY_ = 0.0;
  double smoothCaretX_ = 0.0;
  double smoothCaretY_ = 0.0;
  double smoothPaceX_ = 0.0;
  double smoothPaceY_ = 0.0;
  bool caretInitialized_ = false;
  double shakeOffset_ = 0.0;
  int shakeTicks_ = 0;
  QTimer* animTimer_ = nullptr;
};

} // namespace weakkey::ui
