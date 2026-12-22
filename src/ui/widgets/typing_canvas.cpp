#include "ui/widgets/typing_canvas.hpp"

#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScreen>
#include <QTimer>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace weakkey::ui {

namespace {

constexpr double kPadX = 0.0;   // outer .card provides horizontal 24px padding
// Dedicated bottom banner band cleanly below line 4 descenders for Caps Lock / IME warnings.
constexpr double kPillH = 26.0;
constexpr double kPillGap = 12.0;
constexpr double kTextTop = 10.0;
constexpr double kPadBottom = 46.0;
constexpr double kCompactRubyPadBottom = 34.0;
constexpr int kCompactScreenMaxH = 610;
constexpr int kMinVisibleLines = 4;
constexpr int kMaxVisibleLines = 7;
constexpr double kLineHeight = 48.0;      // .text line-height 1.85 × 26px
constexpr int kFontPx = 26;               // .text font-size
constexpr double kCodeLineHeight = 38.5;  // code line-height 1.75 × 22px
constexpr int kCodeFontPx = 22;           // code font-size
constexpr int kShakeTicks = 16;

// Ruby 3-line geometry (all primary constants sourced from generated_tokens.hpp)
constexpr double kRubyCharGap = 6.0;
constexpr double kRubyPinyinBandH = 23.0;
constexpr double kRubyHanziBandH = 28.0;
constexpr double kRubyAlphaThreshold = 0.15;

// Always resolve directly from ThemeManager::monoFont so global QSS `QWidget { font-size: 13px; }`
// can never shrink the 26px/22px typing font.
QFont typingMonoFont(QFont::Weight weight = QFont::Normal, bool codeMode = false) {
  QFont f = ThemeManager::monoFont(codeMode ? kCodeFontPx : kFontPx, weight);
  if (!codeMode) f.setLetterSpacing(QFont::PercentageSpacing, 101.0);
  return f;
}

bool isCodeSymbolChar(char ch) {
  const unsigned char u = static_cast<unsigned char>(ch);
  if (u < 33 || u > 126) return false;
  return !((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_');
}

// Explicit family: QPainter::setFont resolves unset attributes against the widget font,
// which is monospaced here. Uses the (installed) application UI family, so no font-alias lookup.
QFont uiFont(int px, QFont::Weight weight = QFont::Normal) {
  QFont f(QGuiApplication::font().family());
  f.setPixelSize(px);
  f.setWeight(weight);
  return f;
}

QFont rubyPinyinFont(QFont::Weight weight = QFont::Normal) {
  return ThemeManager::monoFont(tokens::kRubyPinyinFontPx, weight);
}

QFont rubyHanziFont(QFont::Weight weight = QFont::Normal) {
  return uiFont(tokens::kRubyHanziFontPx, weight);
}

QString formatWrongChar(char32_t ch) {
  if (ch == 0) return {};
  if (ch == U' ') return QStringLiteral("␣");
  if (ch == U'\t') return QStringLiteral("⇥");
  if (ch == U'\r' || ch == U'\n') return QStringLiteral("↵");
  return QString::fromUcs4(&ch, 1);
}

// Caret anchor (content coordinates, before scrolling) for a text index; index == size
// means "after the last character".
template <typename Cells>
QPointF caretPosForIndex(const Cells& cells, int idx) {
  if (cells.empty()) {
    return {kPadX, 0.0};
  }
  const int n = static_cast<int>(cells.size());
  if (idx < n) {
    const auto& c = cells[static_cast<size_t>(std::max(0, idx))];
    return c.rect.topLeft();
  }
  const auto& c = cells.back();
  return {c.rect.right(), c.rect.top()};
}

// Start index of the look-ahead word: once the cursor reaches the
// midpoint of the current word, the next word is pre-emphasised. -1 = none.
int lookaheadStart(const std::string& t, int p) {
  const int n = static_cast<int>(t.size());
  if (p < 0 || p >= n) {
    return -1;
  }
  int ns = -1;
  if (t[static_cast<size_t>(p)] == ' ') {
    ns = p + 1;
  } else {
    int a = p;
    int b = p;
    while (a > 0 && t[static_cast<size_t>(a - 1)] != ' ') {
      --a;
    }
    while (b < n && t[static_cast<size_t>(b)] != ' ') {
      ++b;
    }
    if (p - a >= (b - a) / 2 && b < n) {
      ns = b + 1;
    }
  }
  return ns >= n ? -1 : ns;
}

double approach(double cur, double target, double k, double eps = 0.25) {
  const double d = target - cur;
  if (std::abs(d) < eps) {
    return target;
  }
  return cur + d * k;
}

void drawPill(QPainter& p, const QRectF& r, const QColor& bg, const QColor& fg, const QString& text,
              const QFont& font) {
  p.save();
  p.setPen(Qt::NoPen);  // flat, like .banner
  p.setBrush(bg);
  p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
  p.setPen(fg);
  p.setFont(font);
  p.drawText(r, Qt::AlignCenter, text);
  p.restore();
}

} // namespace

TypingCanvasWidget::TypingCanvasWidget(std::function<double()> pacePosition, QWidget* parent)
    : QWidget(parent), pacePosition_(std::move(pacePosition)) {
  setAttribute(Qt::WA_OpaquePaintEvent, false);
  setFocusPolicy(Qt::NoFocus);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  lineHeight_ = kLineHeight;
  QFont mono = ThemeManager::monoFont(kFontPx);
  mono.setLetterSpacing(QFont::PercentageSpacing, 101.0);
  setFont(mono);

  animTimer_ = new QTimer(this);
  animTimer_->setTimerType(Qt::PreciseTimer);
  animTimer_->setInterval(16);
  connect(animTimer_, &QTimer::timeout, this, [this]() {
    bool busy = false;

    // Scroll
    const double newScroll = approach(scrollOffsetY_, targetScrollY_, 0.20);
    busy |= newScroll != targetScrollY_;
    scrollOffsetY_ = newScroll;

    if (rubyMode_) {
      // Smooth pinyin fade lerp (stops timer when converged -> 0 CPU idle).
      const double nextAlpha = approach(pyAlpha_, targetPyAlpha_, 0.16, 0.005);
      busy |= nextAlpha != targetPyAlpha_;
      pyAlpha_ = nextAlpha;

      const bool usePinyinAnchor =
          (rubyLayout_ == RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);
      const CaretAnchor target = rubyCaretAnchorForKey(cursorPos_, usePinyinAnchor);
      if (!caretInitialized_ || std::abs(target.y - smoothCaretY_) > 0.5) {
        smoothCaretX_ = target.x;
        smoothCaretY_ = target.y;
        smoothCaretW_ = target.w;
        caretInitialized_ = true;
      } else {
        smoothCaretX_ = approach(smoothCaretX_, target.x, 0.42);
        smoothCaretY_ = approach(smoothCaretY_, target.y, 0.42);
        smoothCaretW_ = approach(smoothCaretW_, target.w, 0.42);
      }
      busy |= smoothCaretX_ != target.x || smoothCaretY_ != target.y || smoothCaretW_ != target.w;

      if (rubyPaceKeyPos_ >= 0.0 && pacePosition_) {
        const double nextPace = pacePosition_();
        if (nextPace != rubyPaceKeyPos_) {
          rubyPaceKeyPos_ = nextPace;
          if (nextPace < static_cast<double>(rubyTotalKeys_)) {
            busy = true;
          }
        }
      }
    } else {
      // Primary caret target (English mode)
      const QPointF caret = caretPosForIndex(cells_, cursorPos_);
      const double cx = caret.x();
      const double cy = caret.y();
      if (!caretInitialized_ || cy != smoothCaretY_) {
        smoothCaretX_ = cx;
        smoothCaretY_ = cy;
        caretInitialized_ = true;
      }
      smoothCaretX_ = approach(smoothCaretX_, cx, 0.42);
      smoothCaretY_ = approach(smoothCaretY_, cy, 0.42);
      busy |= smoothCaretX_ != cx || smoothCaretY_ != cy;

      // Sample the same capped clock as scoring, without rounding it to a cell.
      if (paceEnabled_ && running_) {
        const double next = pacePosition_();
        busy |= next != visualPace_ && next < static_cast<double>(cells_.size());
        visualPace_ = next;
      }
    }

    // Error shake: damped sine
    if (shakeTicks_ > 0) {
      --shakeTicks_;
      const double t = static_cast<double>(kShakeTicks - shakeTicks_);
      const double decay = static_cast<double>(shakeTicks_) / kShakeTicks;
      shakeOffset_ = std::sin(t * 1.9) * 3.2 * decay;
      busy = true;
    } else {
      shakeOffset_ = 0.0;
    }

    update();
    if (!busy) {
      animTimer_->stop();
    }
  });

  connect(&I18n::instance(), &I18n::languageChanged, this, [this]() {
    updateGeometry();
    update();
  });
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          qOverload<>(&QWidget::update));
}

void TypingCanvasWidget::setSessionData(const std::string& text,
                                        const std::string& parts,
                                        core::Mode mode,
                                        const std::vector<std::string>& focus,
                                        bool highlightFocus,const std::vector<bool>& mask) {
  const bool wasRuby = rubyMode_;
  rubyMode_ = false;
  rubyWords_.clear();
  rubyCells_.clear();
  rubyTotalKeys_ = 0;
  lineHeight_ = kLineHeight;

  text_ = text;
  parts_ = parts;
  mode_ = mode;
  focus_ = focus;
  highlightFocus_ = highlightFocus;
  firstTry_.assign(text_.size(), std::nullopt);
  cursorPos_ = 0;
  lastKeyWrong_ = false;
  wrongCharHint_.clear();
  visualPace_ = 0.0;
  running_ = false;
  shakeTicks_ = 0;
  shakeOffset_ = 0.0;
  scrollOffsetY_ = 0.0;
  targetScrollY_ = 0.0;
  if(mask.size()==text.size()) focusMask_=mask;
  else computeFocusMask();
  computeLayout();
  ensureCursorVisible();
  scrollOffsetY_ = targetScrollY_;
  // Snap synchronously so the first painted frame already has the caret in place.
  const QPointF caret = caretPosForIndex(cells_, cursorPos_);
  smoothCaretX_ = caret.x();
  smoothCaretY_ = caret.y();
  caretInitialized_ = true;
  if (wasRuby) updateGeometry();
  animTimer_->start();
  update();
}

void TypingCanvasWidget::updateProgress(int cursorPos,
                                        const std::vector<std::optional<bool>>& firstTryMarks,
                                        bool lastKeyWrong,
                                        const QString& wrongCharHint,
                                        bool paceEnabled,
                                        bool running) {
  const int n = static_cast<int>(text_.size());
  cursorPos_ = std::clamp(cursorPos, 0, n);
  firstTry_ = firstTryMarks;
  if (firstTry_.size() < text_.size()) {
    firstTry_.resize(text_.size(), std::nullopt);
  }
  lastKeyWrong_ = lastKeyWrong;
  wrongCharHint_ = lastKeyWrong ? wrongCharHint : QString();
  paceEnabled_ = paceEnabled;
  running_ = running;
  if (paceEnabled_ && running_) visualPace_ = pacePosition_();
  const auto target = caretPosForIndex(cells_, cursorPos_);
  if (target.y() != smoothCaretY_) {
    smoothCaretX_ = target.x();
    smoothCaretY_ = target.y();
  }
  ensureCursorVisible();
  if (!animTimer_->isActive()) {
    animTimer_->start();
  }
  update();
}

void TypingCanvasWidget::setRubyContent(const std::vector<RubyWord>& words,
                                        RubyLayout layout,
                                        HintMode hintMode) {
  const bool wasRuby = rubyMode_;
  rubyMode_ = true;
  rubyWords_ = words;
  rubyLayout_ = layout;
  hintMode_ = hintMode;
  lineHeight_ = static_cast<double>(tokens::kRubyLineHeight);

  // Compute total flattened keystroke count.
  rubyTotalKeys_ = 0;
  for (const auto& w : rubyWords_) {
    for (const auto& ch : w.chars) {
      rubyTotalKeys_ = std::max(rubyTotalKeys_, ch.keyStart + ch.keyCount);
    }
  }
  firstTry_.assign(static_cast<size_t>(std::max(0, rubyTotalKeys_)), std::nullopt);
  cursorPos_ = 0;
  rubyPaceKeyPos_ = -1.0;
  lastKeyWrong_ = false;
  wrongCharHint_.clear();
  shakeTicks_ = 0;
  shakeOffset_ = 0.0;
  scrollOffsetY_ = 0.0;
  targetScrollY_ = 0.0;

  // Initial pinyin visibility per HintMode.
  switch (hintMode_) {
    case HintMode::Always:
    case HintMode::SmartFade:
      pyAlpha_ = 1.0;
      targetPyAlpha_ = 1.0;
      break;
    case HintMode::ErrorOnly:
      pyAlpha_ = 0.0;
      targetPyAlpha_ = 0.0;
      break;
  }

  computeRubyLayout();
  ensureCursorVisible();
  scrollOffsetY_ = targetScrollY_;

  const bool usePinyinAnchor =
      (rubyLayout_ == RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);
  const CaretAnchor anchor = rubyCaretAnchorForKey(cursorPos_, usePinyinAnchor);
  smoothCaretX_ = anchor.x;
  smoothCaretY_ = anchor.y;
  smoothCaretW_ = anchor.w;
  caretInitialized_ = true;

  if (!wasRuby) updateGeometry();
  update();
}

void TypingCanvasWidget::setRubyProgress(int activeKeyPos,
                                         double paceKeyPos,
                                         bool hadWrongKey,
                                         char32_t wrongChar) {
  if (!rubyMode_) return;
  cursorPos_ = std::clamp(activeKeyPos, 0, rubyTotalKeys_);
  rubyPaceKeyPos_ = paceKeyPos;
  lastKeyWrong_ = hadWrongKey;
  wrongCharHint_ = hadWrongKey ? formatWrongChar(wrongChar) : QString();

  // 3-tier fade rule: Always / SmartFade (per-char fade) / ErrorOnly
  switch (hintMode_) {
    case HintMode::Always:
    case HintMode::SmartFade:
      targetPyAlpha_ = 1.0;
      break;
    case HintMode::ErrorOnly:
      targetPyAlpha_ = hadWrongKey ? 1.0 : 0.0;
      break;
  }

  const bool usePinyinAnchor =
      (rubyLayout_ == RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);
  const CaretAnchor target = rubyCaretAnchorForKey(cursorPos_, usePinyinAnchor);
  if (std::abs(target.y - smoothCaretY_) > 0.5) {
    smoothCaretX_ = target.x;
    smoothCaretY_ = target.y;
    smoothCaretW_ = target.w;
  }
  ensureCursorVisible();
  if (!animTimer_->isActive()) {
    animTimer_->start();
  }
  update();
}

void TypingCanvasWidget::setRubyFirstTryMarks(const std::vector<std::optional<bool>>& firstTryMarks) {
  firstTry_ = firstTryMarks;
  if (static_cast<int>(firstTry_.size()) < rubyTotalKeys_) {
    firstTry_.resize(static_cast<size_t>(rubyTotalKeys_), std::nullopt);
  }
  if (rubyMode_) update();
}

void TypingCanvasWidget::setRubyLayout(RubyLayout layout) {
  if (rubyLayout_ == layout) return;
  rubyLayout_ = layout;
  if (rubyMode_) {
    const bool usePinyinAnchor =
        (rubyLayout_ == RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);
    const CaretAnchor anchor = rubyCaretAnchorForKey(cursorPos_, usePinyinAnchor);
    smoothCaretX_ = anchor.x;
    smoothCaretY_ = anchor.y;
    smoothCaretW_ = anchor.w;
    update();
  }
}

void TypingCanvasWidget::setHintMode(HintMode hintMode) {
  if (hintMode_ == hintMode) return;
  hintMode_ = hintMode;
  if (rubyMode_) {
    switch (hintMode_) {
      case HintMode::Always:
      case HintMode::SmartFade:
        targetPyAlpha_ = 1.0;
        break;
      case HintMode::ErrorOnly:
        targetPyAlpha_ = lastKeyWrong_ ? 1.0 : 0.0;
        break;
    }
    if (!animTimer_->isActive()) {
      animTimer_->start();
    }
    update();
  }
}

void TypingCanvasWidget::setHighlightFocus(bool enabled) {
  if (highlightFocus_ == enabled) {
    return;
  }
  highlightFocus_ = enabled;
  if (!rubyMode_) computeFocusMask();
  update();
}

void TypingCanvasWidget::setLookaheadEnabled(bool enabled) {
  if (lookaheadEnabled_ == enabled) {
    return;
  }
  lookaheadEnabled_ = enabled;
  update();
}

void TypingCanvasWidget::setCodeMode(bool enabled) {
  if (codeMode_ == enabled) return;
  codeMode_ = enabled;
  lineHeight_ = codeMode_ ? kCodeLineHeight : kLineHeight;
  if (!rubyMode_) {
    computeLayout();
    ensureCursorVisible();
    scrollOffsetY_ = targetScrollY_;
    const QPointF p = caretPosForIndex(cells_, cursorPos_);
    smoothCaretX_ = p.x();
    smoothCaretY_ = p.y();
    updateGeometry();
  }
  update();
}

void TypingCanvasWidget::snapCaret() {
  if (rubyMode_) {
    const bool usePinyinAnchor =
        (rubyLayout_ == v3::RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);
    const CaretAnchor target = rubyCaretAnchorForKey(cursorPos_, usePinyinAnchor);
    smoothCaretX_ = target.x;
    smoothCaretY_ = target.y;
    smoothCaretW_ = target.w;
    caretInitialized_ = true;
    scrollOffsetY_ = targetScrollY_;
  } else {
    ensureCursorVisible();
    scrollOffsetY_ = targetScrollY_;
    const QPointF p = caretPosForIndex(cells_, cursorPos_);
    smoothCaretX_ = p.x();
    smoothCaretY_ = p.y();
    caretInitialized_ = true;
  }
  update();
}

void TypingCanvasWidget::setCapsLockWarning(bool active) {
  if (capsWarning_ == active) {
    return;
  }
  capsWarning_ = active;
  update();
}

void TypingCanvasWidget::setImeWarning(const QString& message) {
  if (imeWarning_ == message) {
    return;
  }
  imeWarning_ = message;
  update();
}

void TypingCanvasWidget::triggerErrorShake() {
  shakeTicks_ = kShakeTicks;
  if (!animTimer_->isActive()) {
    animTimer_->start();
  }
}

int TypingCanvasWidget::rubyPadBottom() const {
  QScreen* scr = window() ? window()->screen() : nullptr;
  if (!scr) scr = QGuiApplication::primaryScreen();
  const bool compact = scr && scr->availableGeometry().height() < kCompactScreenMaxH;
  return static_cast<int>(compact ? kCompactRubyPadBottom : kPadBottom);
}

int TypingCanvasWidget::rubyCanvasHeight() const {
  const int padB = rubyPadBottom();
  if (padB == static_cast<int>(kPadBottom)) {
    return tokens::kRubyCanvasHeight;  // 10 + 3 * 72 + 46 = 272
  }
  return static_cast<int>(kTextTop) + tokens::kRubyVisibleLines * tokens::kRubyLineHeight + padB;  // 260
}

QSize TypingCanvasWidget::sizeHint() const {
  if (rubyMode_) {
    return {780, rubyCanvasHeight()};
  }
  const int h = static_cast<int>(std::ceil(kTextTop + preferredLines_ * kLineHeight + kPadBottom));
  return {780, h};
}

QSize TypingCanvasWidget::minimumSizeHint() const {
  if (rubyMode_) {
    return {360, rubyCanvasHeight()};
  }
  const int h = static_cast<int>(std::ceil(kTextTop + kMinVisibleLines * kLineHeight + kPadBottom));
  return {360, h};
}

int TypingCanvasWidget::visibleLines() const {
  const double room = height() - kTextTop - kPadBottom;
  return std::clamp(static_cast<int>(std::floor(room / lineHeight_ + 1e-6)), kMinVisibleLines, kMaxVisibleLines);
}

void TypingCanvasWidget::setExtraHeight(int px) {
  const int lines = std::clamp(kMinVisibleLines + static_cast<int>(std::floor(std::max(0, px) / kLineHeight)),
                               kMinVisibleLines, kMaxVisibleLines);
  if (lines == preferredLines_) return;
  preferredLines_ = lines;
  updateGeometry();
}

void TypingCanvasWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (rubyMode_) {
    computeRubyLayout();
    ensureCursorVisible();
    scrollOffsetY_ = targetScrollY_;
    const bool usePinyinAnchor =
        (rubyLayout_ == RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);
    const CaretAnchor anchor = rubyCaretAnchorForKey(cursorPos_, usePinyinAnchor);
    smoothCaretX_ = anchor.x;
    smoothCaretY_ = anchor.y;
    smoothCaretW_ = anchor.w;
    caretInitialized_ = true;
  } else {
    computeLayout();
    ensureCursorVisible();
    scrollOffsetY_ = targetScrollY_;
    const QPointF caret = caretPosForIndex(cells_, cursorPos_);
    smoothCaretX_ = caret.x();
    smoothCaretY_ = caret.y();
    caretInitialized_ = true;
  }
  if (!animTimer_->isActive()) {
    animTimer_->start();
  }
}

void TypingCanvasWidget::computeFocusMask() {
  const size_t n = text_.size();
  focusMask_.assign(n, false);
  if (!highlightFocus_ || focus_.empty() || mode_ == core::Mode::Test) {
    return;
  }
  auto isTarget = [this](size_t i) { return i >= parts_.size() || parts_[i] == 't'; };
  if (mode_ == core::Mode::Letter) {
    std::set<char> fs;
    for (const auto& f : focus_) {
      if (f.size() == 1) {
        fs.insert(f[0]);
      }
    }
    for (size_t i = 0; i < n; ++i) {
      if (isTarget(i) && fs.count(text_[i]) > 0) {
        focusMask_[i] = true;
      }
    }
  } else {
    std::set<std::string> fs(focus_.begin(), focus_.end());
    for (size_t i = 1; i < n; ++i) {
      if (isTarget(i) && fs.count(text_.substr(i - 1, 2)) > 0) {
        focusMask_[i - 1] = true;
        focusMask_[i] = true;
      }
    }
  }
}

void TypingCanvasWidget::computeLayout() {
  cells_.clear();
  cells_.reserve(text_.size());
  if (text_.empty()) {
    return;
  }
  lineHeight_ = codeMode_ ? kCodeLineHeight : kLineHeight;
  const QFontMetricsF fm(typingMonoFont(QFont::Normal, codeMode_));
  const double cw = std::max(1.0, fm.horizontalAdvance(QLatin1Char('M')));
  const double avail = std::max(cw * 8.0, width() - 2.0 * kPadX);
  const int maxCols = std::max(8, static_cast<int>(std::floor(avail / cw)));

  int line = 0;
  int col = 0;
  auto place = [&](size_t i) {
    CharCell cell;
    cell.ch = text_[i];
    cell.line = line;
    cell.rect = QRectF(kPadX + col * cw, line * lineHeight_, cw, lineHeight_);
    cells_.push_back(cell);
    ++col;
  };

  size_t i = 0;
  const size_t n = text_.size();
  while (i < n) {
    if (text_[i] == '\n') {
      place(i);
      ++line;
      col = 0;
      ++i;
      continue;
    }
    if (text_[i] == ' ') {
      // Spaces hang at the end of a line (like CSS white-space: normal) so the
      // next word starts flush left.
      place(i);
      ++i;
      continue;
    }
    size_t j = i;
    while (j < n && text_[j] != ' ' && text_[j] != '\n') {
      ++j;
    }
    const int wordLen = static_cast<int>(j - i);
    if (col > 0 && col + wordLen > maxCols) {
      ++line;
      col = 0;
    }
    for (size_t k = i; k < j; ++k) {
      if (col >= maxCols) {
        // A single word wider than the whole line: hard-break as a last resort.
        ++line;
        col = 0;
      }
      place(k);
    }
    i = j;
  }
}

void TypingCanvasWidget::computeRubyLayout() {
  rubyCells_.clear();
  if (rubyWords_.empty()) return;

  const QFontMetricsF pyFm(rubyPinyinFont());
  const QFontMetricsF hzFm(rubyHanziFont());
  const double pyCharW = std::max(6.0, pyFm.horizontalAdvance(QLatin1Char('m')));
  const double minHanziW = static_cast<double>(tokens::kRubyHanziFontPx);
  const double lineH = static_cast<double>(tokens::kRubyLineHeight);
  const double wordGap = static_cast<double>(tokens::kRubyWordGap);
  const double availW = std::max(120.0, static_cast<double>(width()) - 2.0 * kPadX);

  int line = 0;
  double x = kPadX;

  for (size_t wi = 0; wi < rubyWords_.size(); ++wi) {
    const auto& word = rubyWords_[wi];
    if (word.chars.empty()) continue;

    // Pre-measure every char cell in this word so GB/T 16159 keeps words intact on line wrap.
    std::vector<double> cellWidths;
    cellWidths.reserve(word.chars.size());
    double wordW = 0.0;
    for (size_t ci = 0; ci < word.chars.size(); ++ci) {
      const auto& rc = word.chars[ci];
      const double hzW = std::max(minHanziW, hzFm.horizontalAdvance(rc.hanzi));
      const double pyW = static_cast<double>(rc.pinyin.size()) * pyCharW;
      const double cw = std::ceil(std::max(hzW, pyW) + 2.0);
      cellWidths.push_back(cw);
      wordW += cw;
      if (ci > 0) wordW += kRubyCharGap;
    }

    if (x > kPadX && x + wordW > kPadX + availW) {
      ++line;
      x = kPadX;
    }

    for (size_t ci = 0; ci < word.chars.size(); ++ci) {
      const auto& rc = word.chars[ci];
      const double cw = cellWidths[ci];
      // Hard-break only if a single word itself exceeds the entire line width.
      if (x > kPadX && x + cw > kPadX + availW) {
        ++line;
        x = kPadX;
      }
      RubyCell cell;
      cell.wordIndex = static_cast<int>(wi);
      cell.charIndexInWord = static_cast<int>(ci);
      cell.hanzi = rc.hanzi;
      cell.pinyin = rc.pinyin;
      cell.keyStart = rc.keyStart;
      cell.keyCount = rc.keyCount;
      cell.isFocus = rc.isFocus;
      cell.line = line;
      cell.rect = QRectF(x, line * lineH, cw, lineH);
      const double pyW = static_cast<double>(rc.pinyin.size()) * pyCharW;
      cell.pyStartX = x + (cw - pyW) / 2.0;
      cell.pyCharW = pyCharW;
      rubyCells_.push_back(std::move(cell));
      x += cw + (ci + 1 < word.chars.size() ? kRubyCharGap : 0.0);
    }

    x += wordGap;
  }
}

TypingCanvasWidget::CaretAnchor TypingCanvasWidget::rubyCaretAnchorForKey(
    int keyPos, bool usePinyinAnchor) const {
  if (rubyCells_.empty()) {
    return {kPadX, 0.0, static_cast<double>(tokens::kRubyHanziFontPx)};
  }
  const RubyCell* matched = &rubyCells_.back();
  const RubyCell* prev = nullptr;
  bool inWordGap = false;
  bool pastEnd = true;
  for (const auto& cell : rubyCells_) {
    if (keyPos >= cell.keyStart && keyPos < cell.keyStart + std::max(1, cell.keyCount)) {
      matched = &cell;
      pastEnd = false;
      break;
    }
    if (keyPos < cell.keyStart) {
      if (prev != nullptr) {
        matched = prev;
        inWordGap = true;
      } else {
        matched = &cell;
      }
      pastEnd = false;
      break;
    }
    prev = &cell;
  }

  const double corridor = static_cast<double>(tokens::kRubyWrongCorridor);
  const double innerGap = static_cast<double>(tokens::kRubyInnerGap);
  const double lineTop = matched->rect.top();

  double caretY = 0.0;
  if (rubyLayout_ == RubyLayout::PinyinTop) {
    if (usePinyinAnchor) {
      // Directly under the pinyin band (14 + 19 = 33 -> bar at 33.5).
      caretY = lineTop + corridor + kRubyPinyinBandH + 0.5;
    } else {
      // Hidden pinyin -> fall back to bottom of hanzi (14 + 19 + 4 + 29 = 66 -> bar at 67).
      caretY = lineTop + corridor + kRubyPinyinBandH + innerGap + kRubyHanziBandH + 1.0;
    }
  } else {
    // hanzi_top: always anchored under the bottom pinyin band (14 + 29 + 4 + 19 = 66 -> bar at 67).
    caretY = lineTop + corridor + kRubyHanziBandH + innerGap + kRubyPinyinBandH + 1.0;
  }

  if (inWordGap) {
    const double wordGap = static_cast<double>(tokens::kRubyWordGap);
    return {matched->rect.right() + 2.0, caretY, std::max(8.0, wordGap - 4.0)};
  }

  if (!usePinyinAnchor && rubyLayout_ == RubyLayout::PinyinTop) {
    // Full hanzi cell width when pinyin is hidden.
    return {matched->rect.left() + 1.0, caretY, std::max(4.0, matched->rect.width() - 2.0)};
  }

  const int pyLen = static_cast<int>(matched->pinyin.size());
  if (pyLen <= 0) {
    return {matched->rect.left() + 1.0, caretY, std::max(4.0, matched->rect.width() - 2.0)};
  }
  const int offset = pastEnd ? (pyLen - 1) : std::clamp(keyPos - matched->keyStart, 0, pyLen - 1);
  const double letterX = matched->pyStartX + static_cast<double>(offset) * matched->pyCharW;
  return {letterX, caretY, std::max(4.0, matched->pyCharW)};
}

TypingCanvasWidget::CaretAnchor TypingCanvasWidget::rubyPacerAnchorForKey(
    double paceKeyPos, bool usePinyinAnchor) const {
  const int baseIdx = std::clamp(static_cast<int>(std::floor(paceKeyPos)), 0, std::max(0, rubyTotalKeys_ - 1));
  const double frac = std::clamp(paceKeyPos - std::floor(paceKeyPos), 0.0, 1.0);
  CaretAnchor a = rubyCaretAnchorForKey(baseIdx, usePinyinAnchor);
  if (usePinyinAnchor) {
    a.x += frac * a.w;
  }
  return a;
}

void TypingCanvasWidget::ensureCursorVisible() {
  if (rubyMode_) {
    if (rubyCells_.empty()) {
      targetScrollY_ = 0.0;
      return;
    }
    int activeLine = rubyCells_.back().line;
    const RubyCell* prev = nullptr;
    for (const auto& cell : rubyCells_) {
      if (cursorPos_ >= cell.keyStart && cursorPos_ < cell.keyStart + std::max(1, cell.keyCount)) {
        activeLine = cell.line;
        break;
      }
      if (cursorPos_ < cell.keyStart) {
        activeLine = prev ? prev->line : cell.line;
        break;
      }
      prev = &cell;
    }
    const int totalLines = rubyCells_.back().line + 1;
    const int topLine = std::max(0, activeLine - 1);
    const int maxTop = std::max(0, totalLines - tokens::kRubyVisibleLines);
    targetScrollY_ = std::min(topLine, maxTop) * static_cast<double>(tokens::kRubyLineHeight);
    return;
  }

  if (cells_.empty()) {
    targetScrollY_ = 0.0;
    return;
  }
  const int n = static_cast<int>(cells_.size());
  const int activeLine = cursorPos_ < n ? cells_[static_cast<size_t>(cursorPos_)].line : cells_.back().line;
  const int totalLines = cells_.back().line + 1;
  // Keep the active line on the 2nd visual row (upper-middle band) once we are past the first line.
  const int topLine = std::max(0, activeLine - 1);
  const int maxTop = std::max(0, totalLines - visibleLines());
  targetScrollY_ = std::min(topLine, maxTop) * lineHeight_;
}

void TypingCanvasWidget::paintRubyCanvas(QPainter& p) {
  const ThemePalette& pal = ThemeManager::instance().palette();
  const double lineH = static_cast<double>(tokens::kRubyLineHeight);
  const double corridor = static_cast<double>(tokens::kRubyWrongCorridor);
  const double innerGap = static_cast<double>(tokens::kRubyInnerGap);
  const QRectF card(rect());
  const QRectF textArea(0.0, kTextTop, width(), tokens::kRubyVisibleLines * lineH);

  if (rubyCells_.empty()) {
    p.setPen(pal.textMuted);
    p.setFont(uiFont(14));
    p.drawText(textArea, Qt::AlignCenter, L("Preparing…", "准备中…"));
  } else {
    p.save();
    const QRectF clipArea = textArea.adjusted(0, -2, 0, 4);
    p.setClipRect(clipArea);

    const double yBase = kTextTop - scrollOffsetY_;
    const int firstVisibleLine = static_cast<int>(std::floor(scrollOffsetY_ / lineH)) - 1;
    const int lastVisibleLine = static_cast<int>(std::ceil((scrollOffsetY_ + textArea.height()) / lineH)) + 1;

    const QFont pyFont = rubyPinyinFont(QFont::Normal);
    const QFont hzFont = rubyHanziFont(QFont::Normal);
    const QFont hzBold = rubyHanziFont(QFont::DemiBold);
    const QFontMetricsF pyFm(pyFont);
    const QFontMetricsF hzFm(hzFont);

    // Fixed band offsets within each 72px line (hanzi Y never shifts regardless of pyAlpha -> 0px jitter).
    const double pyTopOff = (rubyLayout_ == RubyLayout::PinyinTop)
                                ? corridor
                                : (corridor + kRubyHanziBandH + innerGap);
    const double hzTopOff = (rubyLayout_ == RubyLayout::PinyinTop)
                                ? (corridor + kRubyPinyinBandH + innerGap)
                                : corridor;
    const double pyBaselineOff = pyTopOff + (kRubyPinyinBandH + pyFm.ascent() - pyFm.descent()) / 2.0;
    const double hzBaselineOff = hzTopOff + (kRubyHanziBandH + hzFm.ascent() - hzFm.descent()) / 2.0;

    // Identify active cell index (or word-gap predecessor) for wrong-key highlight & corridor hint.
    int activeCellIdx = -1;
    int gapPrevIdx = -1;
    for (int i = 0; i < static_cast<int>(rubyCells_.size()); ++i) {
      const auto& cell = rubyCells_[static_cast<size_t>(i)];
      if (cursorPos_ >= cell.keyStart && cursorPos_ < cell.keyStart + std::max(1, cell.keyCount)) {
        activeCellIdx = i;
        break;
      }
      if (cursorPos_ < cell.keyStart) {
        gapPrevIdx = i - 1;
        break;
      }
    }

    auto drawCorridorHint = [&](const QRectF& slotRect) {
      if (wrongCharHint_.isEmpty()) return;
      const QRectF corridorRect(slotRect.left() - 6.0, slotRect.top() + 0.5, slotRect.width() + 12.0,
                                corridor - 1.0);
      const QFont hintFont = ThemeManager::monoFont(11, QFont::DemiBold);
      QPainterPath glyph;
      glyph.addText(0.0, 0.0, hintFont, wrongCharHint_);
      const QRectF ink = glyph.boundingRect();
      if (!ink.isEmpty() && corridorRect.height() > 2.0) {
        const double scale = std::min(1.0, (corridorRect.height() - 1.0) / ink.height());
        const double halfW = ink.width() * scale / 2.0;
        const double cx = std::clamp(slotRect.center().x(), clipArea.left() + halfW, clipArea.right() - halfW);
        p.save();
        p.setClipRect(QRectF(clipArea.left(), corridorRect.top(), clipArea.width(), corridorRect.height()),
                      Qt::IntersectClip);
        p.translate(cx, corridorRect.center().y());
        p.scale(scale, scale);
        p.translate(-ink.center());
        p.setPen(Qt::NoPen);
        p.setBrush(pal.err);
        p.drawPath(glyph);
        p.restore();
      }
    };

    // 1) Focus highlight + error highlight + glyphs
    for (int i = 0; i < static_cast<int>(rubyCells_.size()); ++i) {
      const auto& cell = rubyCells_[static_cast<size_t>(i)];
      if (cell.line < firstVisibleLine || cell.line > lastVisibleLine) continue;

      const bool isActive = (i == activeCellIdx);
      const int cellEnd = cell.keyStart + std::max(1, cell.keyCount);
      const bool cellDone = cursorPos_ >= cellEnd;
      bool cellMissed = false;
      for (int k = cell.keyStart; k < cellEnd && k < static_cast<int>(firstTry_.size()); ++k) {
        if (firstTry_[static_cast<size_t>(k)].has_value() && !*firstTry_[static_cast<size_t>(k)]) {
          cellMissed = true;
          break;
        }
      }

      QRectF r = cell.rect.translated(0.0, yBase);
      if (isActive && lastKeyWrong_) {
        r.translate(shakeOffset_, 0.0);
      }

      const QRectF hzRect(r.left(), r.top() + hzTopOff, r.width(), kRubyHanziBandH);
      const QRectF pyRect(r.left(), r.top() + pyTopOff, r.width(), kRubyPinyinBandH);

      // Focus tint behind hanzi box
      if (highlightFocus_ && cell.isFocus) {
        QColor bar = pal.accent;
        bar.setAlphaF(0.28f);
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(pal.focusSoft);
        p.drawRoundedRect(hzRect, 3.0, 3.0);
        p.setBrush(bar);
        p.drawRect(QRectF(hzRect.left(), hzRect.bottom() - 1.5, hzRect.width(), 1.5));
        p.restore();
      }

      // Error box behind active hanzi
      if (isActive && lastKeyWrong_) {
        p.setPen(Qt::NoPen);
        p.setBrush(pal.errSoft);
        p.drawRoundedRect(hzRect, 3.0, 3.0);
        drawCorridorHint(r);
      }

      // Draw Hanzi (fixed Y coordinate -> 0px vertical jitter)
      QColor hzColor = pal.text;
      if (cellDone) {
        hzColor = cellMissed ? pal.err : pal.typingDone;
      }
      p.setFont(isActive ? hzBold : hzFont);
      p.setPen(hzColor);
      const double hzTextW = QFontMetricsF(p.font()).horizontalAdvance(cell.hanzi);
      p.drawText(QPointF(r.left() + (r.width() - hzTextW) / 2.0, r.top() + hzBaselineOff), cell.hanzi);

      // Draw Pinyin letters (SmartFade fades completed chars individually while keeping active/upcoming & errors visible)
      const bool cellHasError = cellMissed || (isActive && lastKeyWrong_);
      double cellPyAlpha = pyAlpha_;
      if (hintMode_ == HintMode::SmartFade) {
        cellPyAlpha = cellHasError ? 1.0 : (cellDone ? 0.14 : 1.0);
      } else if (hintMode_ == HintMode::ErrorOnly) {
        cellPyAlpha = cellHasError ? 1.0 : pyAlpha_;
      }
      if (cellPyAlpha > 0.01 && !cell.pinyin.isEmpty()) {
        p.setFont(pyFont);
        const int pyLen = static_cast<int>(cell.pinyin.size());
        const double xShift = (isActive && lastKeyWrong_) ? shakeOffset_ : 0.0;
        for (int li = 0; li < pyLen; ++li) {
          const int kIdx = cell.keyStart + li;
          const bool kDone = kIdx < cursorPos_;
          const bool kCur = (kIdx == cursorPos_);
          const bool kMissed = kDone && kIdx < static_cast<int>(firstTry_.size()) &&
                               firstTry_[static_cast<size_t>(kIdx)].has_value() &&
                               !*firstTry_[static_cast<size_t>(kIdx)];
          QColor pyColor = pal.rubyPinyinMuted;
          if (kDone) {
            pyColor = kMissed ? pal.err : pal.typingDone;
          } else if (kCur) {
            pyColor = lastKeyWrong_ ? pal.err : pal.text;
          }
          pyColor.setAlphaF(static_cast<float>(pyColor.alphaF() * std::clamp(cellPyAlpha, 0.0, 1.0)));
          p.setPen(pyColor);
          const double lx = cell.pyStartX + static_cast<double>(li) * cell.pyCharW + xShift;
          p.drawText(QPointF(lx, r.top() + pyBaselineOff), cell.pinyin.mid(li, 1));
        }
      }
      (void)pyRect;
    }

    // 1b) Word-gap space slot indicator & error feedback when cursor sits on inter-word space
    if (activeCellIdx == -1 && cursorPos_ < rubyTotalKeys_ && gapPrevIdx >= 0) {
      const auto& prevCell = rubyCells_[static_cast<size_t>(gapPrevIdx)];
      if (prevCell.line >= firstVisibleLine && prevCell.line <= lastVisibleLine) {
        const double wordGap = static_cast<double>(tokens::kRubyWordGap);
        const double gapW = std::max(8.0, wordGap - 4.0);
        QRectF gapRect(prevCell.rect.right() + 2.0, prevCell.rect.top() + yBase, gapW, lineH);
        if (lastKeyWrong_) {
          gapRect.translate(shakeOffset_, 0.0);
        }
        const QRectF gapHzRect(gapRect.left(), gapRect.top() + hzTopOff, gapRect.width(), kRubyHanziBandH);
        if (lastKeyWrong_) {
          p.setPen(Qt::NoPen);
          p.setBrush(pal.errSoft);
          p.drawRoundedRect(gapHzRect, 3.0, 3.0);
          drawCorridorHint(gapRect);
        }
        QColor spaceColor = lastKeyWrong_ ? pal.err : pal.rubyPinyinMuted;
        if (!lastKeyWrong_) {
          spaceColor.setAlphaF(0.65f);
        }
        p.setFont(pyFont);
        p.setPen(spaceColor);
        const QString spaceGlyph = QStringLiteral("␣");
        const double sw = pyFm.horizontalAdvance(spaceGlyph);
        p.drawText(QPointF(gapRect.left() + (gapRect.width() - sw) / 2.0, gapRect.top() + hzBaselineOff), spaceGlyph);
      }
    }

    const bool usePinyinAnchor =
        (rubyLayout_ == RubyLayout::HanziTop) || (pyAlpha_ >= kRubyAlphaThreshold);

    // 2) Ghost Pacer Caret (2px)
    if (rubyPaceKeyPos_ >= 0.0 && rubyPaceKeyPos_ < static_cast<double>(rubyTotalKeys_)) {
      const int paceInt = static_cast<int>(std::floor(rubyPaceKeyPos_));
      if (paceInt != cursorPos_) {
        const CaretAnchor pa = rubyPacerAnchorForKey(rubyPaceKeyPos_, usePinyinAnchor);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.paceCaret);
        p.drawRoundedRect(QRectF(pa.x, kTextTop - scrollOffsetY_ + pa.y + 0.5, pa.w, 2.0), 1.0, 1.0);
      }
    }

    // 3) Primary Caret (3px)
    if (cursorPos_ < rubyTotalKeys_) {
      const double y = kTextTop - scrollOffsetY_ + smoothCaretY_;
      const double x = smoothCaretX_ + (lastKeyWrong_ ? shakeOffset_ : 0.0);
      p.setPen(Qt::NoPen);
      p.setBrush(lastKeyWrong_ ? pal.err : pal.caret);
      p.drawRoundedRect(QRectF(x, y, std::max(4.0, smoothCaretW_), 3.0), 1.0, 1.0);
    }

    p.restore();

    // Soft edge fade when scrolled
    {
      QColor s0 = pal.surface;
      QColor s1 = pal.surface;
      s1.setAlpha(0);
      const double fadeH = 8.0;
      const int topLine = static_cast<int>(std::lround(scrollOffsetY_ / lineH));
      const bool moreBelow = rubyCells_.back().line > topLine + tokens::kRubyVisibleLines - 1;
      p.save();
      p.setClipRect(card);
      p.setPen(Qt::NoPen);
      if (scrollOffsetY_ > 0.5) {
        QLinearGradient topG(0, kTextTop - 2, 0, kTextTop + fadeH);
        topG.setColorAt(0, s0);
        topG.setColorAt(1, s1);
        p.setBrush(topG);
        p.drawRect(QRectF(1, kTextTop - 2, width() - 2, fadeH + 2));
      }
      if (moreBelow) {
        QLinearGradient botG(0, textArea.bottom() - fadeH, 0, textArea.bottom() + 2);
        botG.setColorAt(0, s1);
        botG.setColorAt(1, s0);
        p.setBrush(botG);
        p.drawRect(QRectF(1, textArea.bottom() - fadeH, width() - 2, fadeH + 2));
      }
      p.restore();
    }
  }

  // Inline pill banners (Caps Lock / IME warnings) in bottom band
  const QFont bannerFont = uiFont(12, QFont::DemiBold);
  const QFontMetricsF bfm(bannerFont);
  const double maxPillW = std::max(60.0, width() - 16.0);
  const double padB = static_cast<double>(rubyPadBottom());
  const double bannerY = textArea.bottom() + std::max(4.0, (padB - kPillH) / 2.0);
  if (capsWarning_) {
    const QString msg = L("⇪  Caps Lock is on — turn it off to keep typing", "⇪  Caps Lock 已开启，请关闭大写锁定");
    const double w = std::min(maxPillW, bfm.horizontalAdvance(msg) + 28.0);
    const QRectF r((width() - w) / 2.0, bannerY, w, kPillH);
    drawPill(p, r, pal.errSoft, pal.err, bfm.elidedText(msg, Qt::ElideRight, w - 24.0), bannerFont);
  } else if (!imeWarning_.isEmpty()) {
    const double w = std::min(maxPillW, bfm.horizontalAdvance(imeWarning_) + 28.0);
    const QRectF r((width() - w) / 2.0, bannerY, w, kPillH);
    const QColor bg = pal.dark ? ThemeManager::blendOver(pal.focusSoft, pal.surface) : pal.focusSoft;
    const QColor fg = pal.text2;
    drawPill(p, r, bg, fg, bfm.elidedText(imeWarning_, Qt::ElideRight, w - 24.0), bannerFont);
  }
}

void TypingCanvasWidget::paintEvent(QPaintEvent* /*event*/) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);

  if (rubyMode_) {
    paintRubyCanvas(p);
    return;
  }

  const ThemePalette& pal = ThemeManager::instance().palette();
  const QRectF card = QRectF(rect());
  const QRectF textArea(0.0, kTextTop, width(), visibleLines() * lineHeight_);
  const QFont mono = typingMonoFont(QFont::Normal, codeMode_);
  const QFontMetricsF fm(mono);
  const int activeFontPx = codeMode_ ? kCodeFontPx : kFontPx;
  // Geometry relative to a line's top edge
  const double baselineOff = (lineHeight_ + fm.ascent() - fm.descent()) / 2.0;
  const double boxTop = baselineOff - fm.ascent();      // inline .c span box
  const double boxBottom = baselineOff + fm.descent();
  // .c.cur::after { bottom: -.2em; height: 3px }
  const double underlineTop = std::min(boxBottom + 0.2 * activeFontPx - 3.0, lineHeight_ - 3.5);

  if (cells_.empty()) {
    p.setPen(pal.textMuted);
    p.setFont(uiFont(14));
    p.drawText(textArea, Qt::AlignCenter, L("Preparing…", "准备中…"));
  } else {
    p.save();
    const QRectF clipArea = textArea.adjusted(0, -4, 0, 4);
    p.setClipRect(clipArea);
    const double yBase = kTextTop - scrollOffsetY_;
    const int n = static_cast<int>(cells_.size());
    const double cw = cells_.front().rect.width();
    const int firstVisibleLine = static_cast<int>(std::floor(scrollOffsetY_ / lineHeight_)) - 1;
    const int lastVisibleLine = static_cast<int>(std::ceil((scrollOffsetY_ + textArea.height()) / lineHeight_)) + 1;

    auto cellRect = [&](int i) {
      QRectF r = cells_[static_cast<size_t>(i)].rect;
      r.translate(0.0, yBase);
      return r;
    };
    auto visible = [&](int i) {
      const int ln = cells_[static_cast<size_t>(i)].line;
      return ln >= firstVisibleLine && ln <= lastVisibleLine;
    };

    // 1) .c.fx — focus-soft fill + inset 1.5px bottom bar (accent @ 28%), merged per line run.
    //    The mark stays on characters after they are typed.
    if (highlightFocus_ && !focusMask_.empty()) {
      QColor bar = pal.accent;
      bar.setAlphaF(0.28f);
      int i = 0;
      while (i < n) {
        if (!focusMask_[static_cast<size_t>(i)] || !visible(i)) {
          ++i;
          continue;
        }
        int j = i;
        while (j + 1 < n && focusMask_[static_cast<size_t>(j + 1)] &&
               cells_[static_cast<size_t>(j + 1)].line == cells_[static_cast<size_t>(i)].line) {
          ++j;
        }
        const QRectF a = cellRect(i);
        const QRectF b = cellRect(j);
        const QRectF run(a.left(), a.top() + boxTop, b.right() - a.left(), boxBottom - boxTop);
        QPainterPath clip;
        clip.addRoundedRect(run, 3.0, 3.0);
        p.save();
        p.setClipPath(clip, Qt::IntersectClip);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.focusSoft);
        p.drawRect(run);
        p.setBrush(bar);
        p.drawRect(QRectF(run.left(), run.bottom() - 1.5, run.width(), 1.5));
        p.restore();
        i = j + 1;
      }
    }

    // 2) .c.cur.bad — err-soft box behind the current character (shakes with it)
    const bool curInRange = cursorPos_ < n;
    if (curInRange && lastKeyWrong_) {
      const QRectF c = cellRect(cursorPos_).translated(shakeOffset_, 0.0);
      p.setPen(Qt::NoPen);
      p.setBrush(pal.errSoft);
      p.drawRoundedRect(QRectF(c.left(), c.top() + boxTop, c.width(), boxBottom - boxTop), 3.0, 3.0);

      if (!wrongCharHint_.isEmpty()) {
        // Fit the actual glyph outline (including descenders and fallback glyphs) between the
        // previous line's descent and this line's ascent using exact vector path bounds so
        // DirectWrite/CoreText hinting differences never spill past the safe corridor.
        const double top = std::max(clipArea.top(), c.top() - lineHeight_ + boxBottom) + 1.0;
        const double bottom = c.top() + boxTop - 1.0;
        const QFont hintFont = ThemeManager::monoFont(12, QFont::DemiBold);
        QPainterPath glyph;
        glyph.addText(0.0, 0.0, hintFont, wrongCharHint_);
        const QRectF ink = glyph.boundingRect();
        if (bottom > top && !ink.isEmpty() && clipArea.width() >= ink.width()) {
          const double scale = std::min(1.0, (bottom - top) / ink.height());
          const double halfWidth = ink.width() * scale / 2.0;
          const double x = std::clamp(c.center().x(), halfWidth, clipArea.right() - halfWidth);
          p.save();
          p.setClipRect(QRectF(clipArea.left(), top, clipArea.width(), bottom - top), Qt::IntersectClip);
          p.translate(x, bottom - ink.height() * scale / 2.0);
          p.scale(scale, scale);
          p.translate(-ink.center());
          p.setPen(Qt::NoPen);
          p.setBrush(pal.err);
          p.drawPath(glyph);
          p.restore();
        }
      }
    }

    // 3) Glyphs (drawn strictly one character at a time so ligatures like != -> => never form)
    QFont monoBold = mono;
    monoBold.setWeight(QFont::Bold);  // .c.look { font-weight: 700 } — monospace keeps advance width
    QFont monoMedium = mono;
    monoMedium.setWeight(QFont::Medium);
    const QColor doneColor = pal.typingDone;
    int lookFrom = -1;
    int lookTo = -1;
    if (lookaheadEnabled_ && !codeMode_) {
      lookFrom = lookaheadStart(text_, cursorPos_);
      if (lookFrom >= 0) {
        lookTo = lookFrom;
        while (lookTo < n && text_[static_cast<size_t>(lookTo)] != ' ') {
          ++lookTo;
        }
      }
    }
    for (int i = 0; i < n; ++i) {
      const auto& cell = cells_[static_cast<size_t>(i)];
      if (cell.ch == ' ' || !visible(i)) {
        continue;
      }
      QRectF r = cellRect(i);
      const bool done = i < cursorPos_;
      const bool isCur = i == cursorPos_;
      const auto mark = static_cast<size_t>(i) < firstTry_.size() ? firstTry_[static_cast<size_t>(i)]
                                                                    : std::optional<bool>{};
      const bool missed = done && mark.has_value() && !*mark;
      if (isCur && lastKeyWrong_) {
        r.translate(shakeOffset_, 0.0);
      }
      if (cell.ch == '\n') {
        if (codeMode_) {
          QColor retColor = pal.dark ? pal.text2 : pal.textMuted;
          const float baseAlpha = pal.dark ? 0.62f : 0.42f;
          const float doneAlpha = pal.dark ? 0.36f : 0.25f;
          retColor.setAlphaF(done ? (missed ? 0.88f : doneAlpha) : (isCur ? 0.92f : baseAlpha));
          if (done && missed) retColor = pal.err;
          QFont retFont = uiFont(14, QFont::Normal);
          p.setFont(retFont);
          p.setPen(retColor);
          p.drawText(QRectF(r.left(), r.top() + boxTop, r.width(), boxBottom - boxTop),
                     Qt::AlignCenter, QStringLiteral("↵"));
        }
        continue;
      }
      QColor color = pal.text;
      if (done) {
        color = missed ? pal.err : doneColor;  // .c.d / .c.d.e
      }
      const bool look = i >= lookFrom && i < lookTo;
      if (look) {
        p.setFont(monoBold);
      } else if (codeMode_ && !done && isCodeSymbolChar(cell.ch)) {
        p.setFont(monoMedium);
      } else {
        p.setFont(mono);
      }
      p.setPen(color);
      p.drawText(QPointF(r.left(), r.top() + baselineOff), QString(QChar::fromLatin1(cell.ch)));
    }

    // 4) Optional ghost pacer caret (2px subtle underline gliding smoothly at the target WPM)
    const int paceCell = static_cast<int>(visualPace_);
    if (paceEnabled_ && running_ && paceCell < n && paceCell != cursorPos_) {
      // Travel to this cell's right edge before snapping to the next line.
      const QRectF r = cellRect(paceCell);
      const double py = r.top() + underlineTop + 0.5;
      const double px = r.left() + (visualPace_ - paceCell) * cw + 1.0;
      p.setPen(Qt::NoPen);
      p.setBrush(pal.paceCaret);
      p.drawRoundedRect(QRectF(px, py, cw - 2.0, 2.0), 1.0, 1.0);
    }

    // 5) .c.cur::after — crisp 3px underline (left/right inset 1px), gliding between characters
    if (curInRange) {
      const double y = kTextTop - scrollOffsetY_ + smoothCaretY_ + underlineTop;
      const double x = smoothCaretX_ + 1.0 + (lastKeyWrong_ ? shakeOffset_ : 0.0);
      p.setPen(Qt::NoPen);
      p.setBrush(lastKeyWrong_ ? pal.err : pal.caret);
      p.drawRect(QRectF(x, y, cw - 2.0, 3.0));
    }

    p.restore();

    // Soft fade at the viewport edges, only where more text is scrolled out of view
    {
      QColor s0 = pal.surface;
      QColor s1 = pal.surface;
      s1.setAlpha(0);
      const double fadeH = 8.0;
      const int topLine = static_cast<int>(std::lround(scrollOffsetY_ / lineHeight_));
      const bool moreBelow = cells_.back().line > topLine + visibleLines() - 1;
      p.save();
      p.setClipRect(card);
      p.setPen(Qt::NoPen);
      if (scrollOffsetY_ > 0.5) {
        QLinearGradient topG(0, kTextTop - 2, 0, kTextTop + fadeH);
        topG.setColorAt(0, s0);
        topG.setColorAt(1, s1);
        p.setBrush(topG);
        p.drawRect(QRectF(1, kTextTop - 2, width() - 2, fadeH + 2));
      }
      if (moreBelow) {
        QLinearGradient botG(0, textArea.bottom() - fadeH, 0, textArea.bottom() + 2);
        botG.setColorAt(0, s1);
        botG.setColorAt(1, s0);
        p.setBrush(botG);
        p.drawRect(QRectF(1, textArea.bottom() - fadeH, width() - 2, fadeH + 2));
      }
      p.restore();
    }
  }

  // 6) Inline pill banners cleanly placed in the dedicated bottom band below line 4 descenders
  const QFont bannerFont = uiFont(12, QFont::DemiBold);
  const QFontMetricsF bfm(bannerFont);
  const double maxPillW = std::max(60.0, width() - 16.0);
  const double bannerY = textArea.bottom() + kPillGap;
  if (capsWarning_) {
    const QString msg = L("⇪  Caps Lock is on — turn it off to keep typing", "⇪  Caps Lock 已开启，请关闭大写锁定");
    const double w = std::min(maxPillW, bfm.horizontalAdvance(msg) + 28.0);
    const QRectF r((width() - w) / 2.0, bannerY, w, kPillH);
    drawPill(p, r, pal.errSoft, pal.err, bfm.elidedText(msg, Qt::ElideRight, w - 24.0), bannerFont);
  } else if (!imeWarning_.isEmpty()) {
    const double w = std::min(maxPillW, bfm.horizontalAdvance(imeWarning_) + 28.0);
    const QRectF r((width() - w) / 2.0, bannerY, w, kPillH);
    const QColor bg = pal.dark ? ThemeManager::blendOver(pal.focusSoft, pal.surface) : pal.focusSoft;
    const QColor fg = pal.dark ? QColor("#c4c4c8") : QColor("#48484d");  // --text2
    drawPill(p, r, bg, fg, bfm.elidedText(imeWarning_, Qt::ElideRight, w - 24.0), bannerFont);
  }
}

} // namespace weakkey::ui
