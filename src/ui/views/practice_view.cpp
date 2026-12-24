#include <tuple>
#include "ui/views/practice_view.hpp"

#include "core/adaptive_engine.hpp"
#include "core/canonical_v3.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/custom_text_generator.hpp"
#include "core/session_generator.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/calibration_bar.hpp"
#include "ui/widgets/keyboard_heatmap.hpp"
#include "ui/widgets/metric_tile.hpp"
#include "ui/widgets/typing_canvas.hpp"

#include <QtGlobal>
// Shared Track 1 header: its QHoverEvent call uses a constructor deprecated in Qt 6.x.
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
#include "ui/control_metrics.hpp"
QT_WARNING_POP

#include <QAbstractTextDocumentLayout>
#include <QDateTime>
#include <QEvent>
#include <QFocusEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLayoutItem>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStyle>
#include <QTextBrowser>
#include <QTextDocument>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace weakkey::ui {

namespace {

constexpr double kReplaySpeeds[] = {0.5, 1.0, 2.0, 4.0};
constexpr double kRealtimeMaxGapMs = 2500.0;  // longer recorded pauses are compressed
constexpr int kKeyboardMinPx = 150;
constexpr int kKeyboardMaxPx = 296;
constexpr int kKeyboardGivePx = 24;  // how much the typing page may take from the keyboard for one more line
// Result page: the per-round heatmap keyboard only appears when at least this much height is left
// below the summary card (fixed action bar included).
constexpr int kResultKeyboardRoomPx = 160;
constexpr int kKeyboardFitHysteresisPx = 12;
constexpr int kReplayMaxPx = 220;  // longer replays follow the newest key
constexpr int kReplayMinPx = 90;   // two lines
constexpr int kReplayKeyboardPx = 170;  // the keyboard may shrink this far to keep an open replay from scrolling
const char* const kReplaySpeedKey = "practice/replaySpeed";
const char* const kReplayRealtimeKey = "practice/replayRealtime";

// Real Caps Lock toggle state where the platform exposes it synchronously.
std::optional<bool> systemCapsLockOn() {
#ifdef Q_OS_WIN
  return (::GetKeyState(VK_CAPITAL) & 0x0001) != 0;
#else
  return std::nullopt;
#endif
}

QString kbdChip(const QString& text, const ThemePalette& pal) {
  return QStringLiteral("<code style=\"font-family:%1; font-size:11px; font-weight:600; color:%2;\">%3</code>")
      .arg(ThemeManager::monoCss(), pal.text.name(), text.toHtmlEscaped());
}

std::mt19937& sharedRng() {
  static std::mt19937 rng{std::random_device{}()};
  return rng;
}

QString htmlEsc(const QString& s) {
  return s.toHtmlEscaped();
}

QString pctStr(double ratio) {
  return QStringLiteral("%1%").arg(ratio * 100.0, 0, 'f', 1);
}

QString signedDelta(double v, int decimals = 1) {
  const double a = std::abs(v);
  return QStringLiteral("%1%2").arg(v >= 0.0 ? QStringLiteral("+") : QStringLiteral("−"))
      .arg(a, 0, 'f', decimals);
}

void repolishWidget(QWidget* w) {
  if (w && w->style()) {
    w->style()->unpolish(w);
    w->style()->polish(w);
  }
}

QString focusStatePill(core::FocusState st, const ThemePalette& pal, const QColor& /*bgBase*/) {
  QColor fg;
  switch (st) {
    case core::FocusState::Done:
      fg = pal.ok;
      break;
    case core::FocusState::Rest:
      fg = pal.textMuted;
      break;
    case core::FocusState::Active:
      fg = pal.text;
      break;
    case core::FocusState::Past:
      return {};
  }
  return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>%2</span>")
      .arg(fg.name(), fmt::focusState(st));
}

QString buildReplayHtml(const core::SessionRecord& rec, const core::SessionSummary& summary,
                        int maxEvents, const ThemePalette& pal) {
  std::map<int, std::vector<char32_t>> wrongAt;
  std::map<int, double> latAt;
  const double thr = core::MetricsEngine::computeHesitationThreshold(summary.medIn);

  const int limit = std::min(maxEvents, static_cast<int>(rec.events.size()));
  int reachedPos = 0;
  for (int i = 0; i < limit; ++i) {
    const auto& e = rec.events[static_cast<size_t>(i)];
    if (e.isBackspace) {
      continue;
    }
    if (!e.ok) {
      wrongAt[e.pos].push_back(e.typed);
    } else {
      if (e.pos + 1 > reachedPos) {
        reachedPos = e.pos + 1;
      }
      if (e.firstTry && e.latMs && *e.latMs < core::kLatencyCapMs && *e.latMs > thr &&
          core::MetricsEngine::isInWordTransition(rec, e)) {
        latAt[e.pos] = *e.latMs;
      }
    }
  }

  const int endPos = std::min(static_cast<int>(rec.text.size()),
                              rec.pos > 0 ? rec.pos : static_cast<int>(rec.text.size()));
  const int showEnd = (limit >= static_cast<int>(rec.events.size())) ? endPos : std::min(endPos, reachedPos + 1);

  const QString errBg = ThemeManager::blendOver(pal.errSoft, pal.surfaceAlt).name();
  auto renderCodeChar = [&](int i) -> QString {
    const char c = rec.text[static_cast<size_t>(i)];
    if (c == '\n') {
      if (auto wit = wrongAt.find(i); wit != wrongAt.end()) {
        QStringList typedList;
        for (char32_t k : wit->second) {
          typedList.push_back(k == U' ' ? QStringLiteral("␣") : fmt::visibleChar(k));
        }
        return QStringLiteral(
                   "<span style='color:%1;font-weight:700;background:%2;padding:0 2px;' title='%3'>"
                   "↵<sup style='font-size:10px;'>%4</sup></span><br/>")
            .arg(pal.err.name(), errBg,
                 L("Typed: %1", "实际按键：%1").arg(htmlEsc(typedList.join(QStringLiteral("·")))),
                 htmlEsc(typedList.join(QStringLiteral("·"))));
      }
      return QStringLiteral("<span style='color:%1;'>↵</span><br/>")
          .arg(i < reachedPos ? pal.textMuted.name() : pal.textFaint.name());
    }
    const QString chDisp = (c == ' ') ? QStringLiteral(" ") : htmlEsc(QString(QChar(c)));
    if (auto wit = wrongAt.find(i); wit != wrongAt.end()) {
      QStringList typedList;
      for (char32_t k : wit->second) {
        typedList.push_back(k == U' ' ? QStringLiteral("␣") : fmt::visibleChar(k));
      }
      return QStringLiteral(
                 "<span style='color:%1;font-weight:700;background:%2;padding:0 2px;'"
                 " title='%3'>%4<sup style='font-size:10px;'>%5</sup></span>")
          .arg(pal.err.name(), errBg,
               L("Typed: %1", "实际按键：%1").arg(htmlEsc(typedList.join(QStringLiteral("·")))),
               c == ' ' ? QStringLiteral("␣") : chDisp, htmlEsc(typedList.join(QStringLiteral("·"))));
    }
    if (auto lit = latAt.find(i); lit != latAt.end()) {
      return QStringLiteral("<span style='border-bottom:2px solid %1;color:%2;' title='%3'>%4</span>")
          .arg(pal.accentText.name(), pal.text.name(),
               L("In-word time %1 ms", "词内耗时 %1 ms").arg(std::round(lit->second), 0, 'f', 0), chDisp);
    }
    if (i < reachedPos) {
      return QStringLiteral("<span style='color:%1;'>%2</span>").arg(pal.text.name(), chDisp);
    }
    return QStringLiteral("<span style='color:%1;'>%2</span>").arg(pal.textFaint.name(), chDisp);
  };

  QString textHtml;
  const bool isZhReplay = v3::capabilities(rec.track).isChinese && !rec.displayText.empty();
  if (isZhReplay) {
    const auto units = core::decodedUnits(rec);
    const QString dispQ = QString::fromStdString(rec.displayText);
    QStringList dispChars;
    for (int ci = 0; ci < dispQ.size(); ++ci) {
      if (!dispQ[ci].isSpace()) dispChars.push_back(dispQ.mid(ci, 1));
    }
    if (!units.empty()) {
      int lastWord = -1;
      for (size_t ui = 0; ui < units.size(); ++ui) {
        const auto& u = units[ui];
        if (u.start >= showEnd) break;
        if (lastWord >= 0 && u.word != lastWord) {
          textHtml += QStringLiteral("&nbsp;&nbsp;");
        }
        lastWord = u.word;
        const int uEnd = std::min(showEnd, u.start + u.length);
        bool unitErr = false;
        for (int idx = u.start; idx < uEnd; ++idx) {
          if (wrongAt.count(idx) > 0) {
            unitErr = true;
            break;
          }
        }
        const bool unitReached = u.start < reachedPos;
        const QString hanziColor = unitErr ? pal.err.name()
                                 : unitReached ? pal.text.name()
                                               : pal.textFaint.name();
        const QString hanziBg = unitErr ? QStringLiteral("background:%1;").arg(errBg) : QString();
        const QString dispGlyph = (ui < static_cast<size_t>(dispChars.size()))
                                      ? dispChars[static_cast<qsizetype>(ui)]
                                      : QString::fromStdString(u.syllable);
        textHtml += QStringLiteral("<span style='color:%1;font-weight:600;%2'>%3</span>")
                        .arg(hanziColor, hanziBg, htmlEsc(dispGlyph));
        textHtml += QStringLiteral("<span style='font-size:11px;color:%1;margin-right:3px;'>(").arg(pal.textMuted.name());
        for (int idx = u.start; idx < uEnd; ++idx) {
          textHtml += renderCodeChar(idx);
        }
        textHtml += QStringLiteral(")</span>");
      }
    }
  }
  if (textHtml.isEmpty()) {
    for (int i = 0; i < showEnd; ++i) {
      textHtml += renderCodeChar(i);
    }
  }

  return QStringLiteral("<div style=\"font-family:%2;font-size:15px;line-height:1.7;letter-spacing:0.5px;"
                        "white-space:pre-wrap;\">%1</div>")
      .arg(textHtml, ThemeManager::monoCss());
}

} // namespace

// Result scroll area that, while the result page is current, reports the real content height as
// its size hint (instead of QScrollArea's 24-line cap) so the practice card grows to fit the
// summary and only scrolls when the window is genuinely too short. On the typing page it keeps
// the stock QScrollArea hint so the original typing layout is untouched.
class ResultScrollArea final : public QScrollArea {
 public:
  using QScrollArea::QScrollArea;

  void setNaturalHeightMode(bool on) {
    if (on == natural_) return;
    natural_ = on;
    updateGeometry();
  }
  // Tallest natural height to ask for; taller content scrolls. QWIDGETSIZE_MAX means no limit.
  void setNaturalHeightCap(int cap) {
    if (cap == cap_) return;
    cap_ = cap;
    updateGeometry();
  }
  // Keeps this widget in view while the area or its content changes size; nullptr stops.
  void setAnchor(QWidget* anchor) {
    anchor_ = anchor;
    showAnchor();
  }
  void setContentChangedCallback(std::function<void()> cb) { onContentChanged_ = std::move(cb); }

  QSize sizeHint() const override {
    QSize s = QScrollArea::sizeHint();
    if (!natural_) return s;
    if (QWidget* w = widget()) {
      const int vw = std::max(240, viewport()->width());
      const int h = w->hasHeightForWidth() ? w->heightForWidth(vw) : w->sizeHint().height();
      s.setHeight(std::min(cap_, std::max(0, h) + 2 * frameWidth()));
    }
    return s;
  }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == widget() && event->type() == QEvent::LayoutRequest) {
      if (natural_) updateGeometry();
      if (onContentChanged_) onContentChanged_();
    }
    const bool handled = QScrollArea::eventFilter(watched, event);
    if (watched == widget() && event->type() == QEvent::Resize) showAnchor();
    return handled;
  }
  void resizeEvent(QResizeEvent* event) override {
    QScrollArea::resizeEvent(event);
    showAnchor();
  }

 private:
  void showAnchor() {
    if (anchor_ && anchor_->isVisible()) ensureWidgetVisible(anchor_, 0, 12);
  }

  QWidget* anchor_ = nullptr;
  bool natural_ = false;
  int cap_ = QWIDGETSIZE_MAX;
  std::function<void()> onContentChanged_;
};

std::vector<RubyWord> buildRubyWords(const core::PreparedText& prep,
                                     const std::vector<bool>& mask,
                                     bool highlightFocus) {
  std::vector<QString> glyphs;
  const QString display = QString::fromStdString(prep.displayText);
  for (int i = 0; i < display.size(); ++i) {
    const QChar c = display[i];
    if (c.isSpace()) continue;
    if (c.isHighSurrogate() && i + 1 < display.size() && display[i + 1].isLowSurrogate()) {
      glyphs.push_back(display.mid(i, 2));
      ++i;
    } else {
      glyphs.push_back(QString(c));
    }
  }
  std::vector<RubyWord> words;
  int currentWord = -1;
  for (std::size_t i = 0; i < prep.units.size(); ++i) {
    const auto& u = prep.units[i];
    if (u.word != currentWord || words.empty()) {
      words.push_back(RubyWord{});
      currentWord = u.word;
    }
    RubyChar rc;
    rc.hanzi = (i < glyphs.size()) ? glyphs[i] : QString::fromStdString(u.syllable);
    if (u.start >= 0 && static_cast<std::size_t>(u.start + u.length) <= prep.targetKeys.size()) {
      rc.pinyin = QString::fromStdString(prep.targetKeys.substr(static_cast<std::size_t>(u.start),
                                                                static_cast<std::size_t>(u.length)));
    } else {
      rc.pinyin = QString::fromStdString(u.syllable);
    }
    rc.keyStart = u.start;
    rc.keyCount = u.length;
    if (highlightFocus) for(int j=u.start;j<u.start+u.length;++j)
      if(static_cast<std::size_t>(j)<mask.size() && mask[static_cast<std::size_t>(j)]) rc.isFocus=true;
    words.back().chars.push_back(std::move(rc));
  }
  return words;
}

double computeChineseCpm(const core::SessionRecord&,const core::SessionSummary& sum) {return sum.speed;}
double computeKeysPerChar(const core::SessionRecord&,const core::SessionSummary& sum) {return sum.keysPerUnit;}

PracticeView::PracticeView(QWidget* parent) : QWidget(parent) {
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_InputMethodEnabled, true);
  setProperty("capsActive", false);

  {
    const QSettings qs;
    const double storedSpeed = qs.value(QString::fromLatin1(kReplaySpeedKey), 1.0).toDouble();
    for (double sp : kReplaySpeeds) {
      if (std::abs(sp - storedSpeed) < 1e-6) {
        replaySpeed_ = sp;
      }
    }
    replayRealtime_ = qs.value(QString::fromLatin1(kReplayRealtimeKey), false).toBool();
  }
  loadShuangpinFadeOverrides();

  setupUi();
  applyThemeStyles();

  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
    applyThemeStyles();
    renderStatusBanner();
    if (stageStack_ && stageStack_->currentIndex() == 1 && lastCompletedRecord_ && lastCompletedSummary_) {
      renderResultPanel(*lastCompletedRecord_, *lastCompletedSummary_, /*preserveReplay=*/true);
    }
    if (canvas_) {
      canvas_->update();
    }
    if (keyboard_) {
      keyboard_->update();
    }
  });
  connect(&I18n::instance(), &I18n::languageChanged, this, &PracticeView::retranslateUi);
  retranslateUi();
}

QString PracticeView::imeSwitchHint() const {
#ifdef Q_OS_MACOS
  return L("A Chinese input method is active — switch to ABC (Control+Space or the Globe key) to practice.",
           "检测到中文输入法：请切换到英文（ABC）输入法再练习（Control+空格 或 地球仪键切换）。");
#elif defined(Q_OS_WIN)
  return L("A Chinese input method is active — press Shift for English mode, or Win+Space to switch keyboards.",
           "检测到中文输入法：按 Shift 切换到英文模式，或 Win+空格 切换到英文键盘后再练习。");
#else
  return L("A Chinese input method is active — switch to an English keyboard to practice.",
           "检测到中文输入法：请切换到英文输入法再练习。");
#endif
}

void PracticeView::setCustomTextRequest(const core::CustomTextRequest& request) {
  customTexts_[settings_.customKey()] = request;
}

void PracticeView::setKeyboardDimmed(bool dimmed) {
  kbDimmed_ = dimmed;
  if (keyboard_) keyboard_->setDimmed(dimmed);
}

core::ScopeKey PracticeView::currentScope() const {
  const v3::Track track = v3::parseTrack(settings_.track).value_or(v3::Track::En);
  auto scheme = v3::parseSchemeId(settings_.schemeId).value_or(v3::defaultSchemeForTrack(track));
  if (!v3::isValidTrackScheme(track, scheme)) scheme = v3::defaultSchemeForTrack(track);
  const auto* bank = activeWordBank();
  return {settings_.layout, std::string(v3::toString(track)), std::string(v3::toString(scheme)),
          !bank || !bank->sandbox ? std::string{} : bank->hash.empty() ? bank->id : bank->hash};
}

int PracticeView::calibrationRoundsDone(const core::ScopeKey& scope) const {
  return static_cast<int>(std::count_if(sessions_.begin(), sessions_.end(), [&](const auto& s) {
    auto own = core::trainingScope(s);
    if (own.track.empty()) own.track = "en";
    if (own.schemeId.empty()) own.schemeId = "none";
    return own == scope && core::trainingPolicy(s).contributesColdStart;
  }));
}

void PracticeView::retranslateUi() {
  if (pendingStartBtn_) pendingStartBtn_->setText(L("Start now", "立即开始"));
  if (pendingCloseBtn_) pendingCloseBtn_->setToolTip(L("Dismiss", "知道了"));
  if (pendingHintText_ && pendingHintLabel_) pendingHintLabel_->setText(pendingHintText_());
  if (backToAutoBtn_) {
    backToAutoBtn_->setText(T("focus.back_to_auto"));
    backToAutoBtn_->setToolTip(L("Clear pinned focus and let WeakKey pick again", "清除手动专练，改回自动选择重点"));
  }
  if (editTextBtn_) editTextBtn_->setText(L("Edit text…", "编辑文本…"));
  if (revealStartBtn_) revealStartBtn_->setText(L("Start focused practice", "开始针对练习"));
  if (revealWhyBtn_) revealWhyBtn_->setText(L("See why →", "查看原因 →"));
  if (drillBtn_) drillBtn_->setText(T("mode.drill"));
  if (replaySpeedBtn_) replaySpeedBtn_->setToolTip(L("Replay speed: 0.5× / 1× / 2× / 4×", "回放倍速：0.5× / 1× / 2× / 4×"));
  if (replayRestartBtn_) replayRestartBtn_->setText(L("Replay", "重播"));
  if (replayToggleBtn_) {
    replayToggleBtn_->setText(replayExpanded_ ? L("Hide replay", "收起逐键回放") : L("Keystroke replay", "逐键回放"));
  }
  syncReplaySpeed();
  updateReplayPlayPauseLabel();
  updateTypingHint();
  renderStatusBanner();
  updateLiveBar();
  if (kbToggleBtn_) {
    kbToggleBtn_->setText(L("Round heatmap", "本组热力图"));
    kbToggleBtn_->setToolTip(L("Show / hide the keyboard heatmap for this round (key colour = this round's error rate)",
                               "展开 / 收起本组热力图键盘（按键颜色 = 本组各键出错率）"));
  }
  updateResultActionLabels();
  if (stageStack_ && stageStack_->currentIndex() == 1 && lastCompletedRecord_ && lastCompletedSummary_) {
    renderResultPanel(*lastCompletedRecord_, *lastCompletedSummary_, /*preserveReplay=*/true);
  }
  updateGeometry();
}

// Shortcut hints live on the buttons (the old footer line is gone).
void PracticeView::updateResultActionLabels() {
  if (!retryBtn_ || !nextBtn_) return;
  if (historyReplay_) {
    retryBtn_->setText(L("Back to practice  Esc", "返回练习  Esc"));
    retryBtn_->setToolTip(L("Leave this past round and return to practice (Esc)", "离开历史记录，返回练习（Esc）"));
    nextBtn_->setText(L("Start a new round  ↵", "开始新一组  ↵"));
    nextBtn_->setToolTip(L("Start a new round (Space / Enter)", "开始新一组（空格 / Enter）"));
  } else {
    retryBtn_->setText(L("Retry round  Esc", "再来同组  Esc"));
    retryBtn_->setToolTip(L("Type this round again (Esc)", "重打本组（Esc）"));
    nextBtn_->setText(L("Next round  ↵", "下一组  ↵"));
    nextBtn_->setToolTip(L("Go to the next round (Space / Enter)", "进入下一组（空格 / Enter）"));
  }
}

void PracticeView::setupUi() {
  auto* outer = new QHBoxLayout(this);
  outer->setContentsMargins(16, 14, 16, 16);
  outer->setSpacing(0);

  // Centered main column, max 1080px wide
  auto* col = new QWidget(this);
  col->setObjectName(QStringLiteral("practiceColumn"));
  col->setMaximumWidth(tokens::kPracticeMaxWidth);
  col->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  auto* root = new QVBoxLayout(col);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(12);

  outer->addStretch(1);
  outer->addWidget(col, 100);
  outer->addStretch(1);

  // One card holds the header row and the typing canvas / result page
  auto* card = new QFrame(col);
  card->setObjectName(QStringLiteral("practiceCard"));
  auto* cardLayout = new QVBoxLayout(card);
  cardLayout->setContentsMargins(24, 16, 24, 16);
  cardLayout->setSpacing(6);

  // Header: status + focus chips (left), live metrics (right)
  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);

  statusLabel_ = new QLabel(card);
  statusLabel_->setTextFormat(Qt::RichText);
  headerRow->addWidget(statusLabel_);

  statusBadgePill_ = new QLabel(card);
  statusBadgePill_->setObjectName(QStringLiteral("statusBadgePill"));
  statusBadgePill_->setAlignment(Qt::AlignCenter);
  statusBadgePill_->setMaximumHeight(20);
  statusBadgePill_->hide();
  headerRow->addWidget(statusBadgePill_);

  calibrationBar_ = new CalibrationBarWidget(card);
  calibrationBar_->setProperty("done", 0);
  calibrationBar_->setProperty("total", core::kColdSessions);
  calibrationBar_->hide();
  headerRow->addWidget(calibrationBar_);

  focusChipBar_ = new QWidget(card);
  auto* chipLayout = new QHBoxLayout(focusChipBar_);
  chipLayout->setContentsMargins(0, 0, 0, 0);
  chipLayout->setSpacing(5);
  headerRow->addWidget(focusChipBar_);

  backToAutoBtn_ = new QPushButton(card);
  backToAutoBtn_->setProperty("variant", QStringLiteral("ghost"));
  backToAutoBtn_->setCursor(Qt::PointingHandCursor);
  backToAutoBtn_->setFocusPolicy(Qt::NoFocus);
  backToAutoBtn_->setMaximumHeight(24);
  backToAutoBtn_->hide();
  repolishWidget(backToAutoBtn_);
  headerRow->addWidget(backToAutoBtn_);
  connect(backToAutoBtn_, &QPushButton::clicked, this, [this]() {
    emit clearManualFocusRequested(controller_.generated().mode, core::trainingScope(controller_.currentRecord()));
    focusTypingArea();
  });

  editTextBtn_ = new QPushButton(card);
  editTextBtn_->setProperty("variant", QStringLiteral("ghost"));
  editTextBtn_->setCursor(Qt::PointingHandCursor);
  editTextBtn_->setFocusPolicy(Qt::NoFocus);
  editTextBtn_->setMaximumHeight(24);
  editTextBtn_->hide();
  repolishWidget(editTextBtn_);
  headerRow->addWidget(editTextBtn_);
  connect(editTextBtn_, &QPushButton::clicked, this, &PracticeView::editCustomTextRequested);

  headerRow->addStretch(1);

  liveStatsLabel_ = new QLabel(card);
  liveStatsLabel_->setTextFormat(Qt::RichText);
  liveStatsLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  headerRow->addWidget(liveStatsLabel_);

  cardLayout->addLayout(headerRow);

  // Gentle "takes effect from the next group" hint for settings changed mid-group
  pendingHintBar_ = new QFrame(card);
  pendingHintBar_->setObjectName(QStringLiteral("pendingHintBar"));
  auto* phLay = new QHBoxLayout(pendingHintBar_);
  phLay->setContentsMargins(10, 4, 6, 4);
  phLay->setSpacing(8);
  pendingHintLabel_ = new QLabel(pendingHintBar_);
  pendingHintLabel_->setObjectName(QStringLiteral("pendingHintLabel"));
  auto* phStart = new QPushButton(pendingHintBar_);
  pendingStartBtn_ = phStart;
  phStart->setObjectName(QStringLiteral("pendingHintStart"));
  phStart->setCursor(Qt::PointingHandCursor);
  phStart->setFocusPolicy(Qt::NoFocus);
  auto* phClose = new QPushButton(QStringLiteral("✕"), pendingHintBar_);
  pendingCloseBtn_ = phClose;
  phClose->setObjectName(QStringLiteral("pendingHintClose"));
  phClose->setCursor(Qt::PointingHandCursor);
  phClose->setFocusPolicy(Qt::NoFocus);
  phLay->addWidget(pendingHintLabel_, 1);
  phLay->addWidget(phStart);
  phLay->addWidget(phClose);
  pendingHintBar_->hide();
  cardLayout->addWidget(pendingHintBar_);
  connect(phStart, &QPushButton::clicked, this, [this]() {
    hidePendingSettingsHint();
    startFreshSession(false);
  });
  connect(phClose, &QPushButton::clicked, this, [this]() {
    hidePendingSettingsHint();
    focusTypingArea();
  });

  // Stage stack: 0 = TypingCanvas, 1 = ResultScroll
  stageStack_ = new QStackedWidget(card);

  // Page 0: Typing canvas snugly inside the card
  auto* typingPage = new QWidget(stageStack_);
  auto* typingLayout = new QVBoxLayout(typingPage);
  typingLayout->setContentsMargins(0, 0, 0, 0);
  typingLayout->setSpacing(0);

  canvas_ = new TypingCanvasWidget([this]() { return controller_.paceVisualPosition(); }, typingPage);
  canvas_->setMinimumHeight(248);
  canvas_->installEventFilter(this);
  typingLayout->addWidget(canvas_);

  stageStack_->addWidget(typingPage);

  // Page 1: result page = scrollable summary (stretch 1) + fixed bottom action bar that never
  // scrolls away.
  auto* resultPage = new QWidget(stageStack_);
  resultPage->setObjectName(QStringLiteral("resultPage"));
  auto* resultPageLay = new QVBoxLayout(resultPage);
  resultPageLay->setContentsMargins(0, 0, 0, 0);
  resultPageLay->setSpacing(0);

  auto* scroll = new ResultScrollArea(resultPage);
  resultScroll_ = scroll;
  resultScroll_->setObjectName(QStringLiteral("resultScroll"));
  resultScroll_->setWidgetResizable(true);
  resultScroll_->setFrameShape(QFrame::NoFrame);
  resultScroll_->setFocusPolicy(Qt::NoFocus);
  resultScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

  resultContainer_ = new QWidget(resultScroll_);
  auto* resLayout = new QVBoxLayout(resultContainer_);
  resLayout->setContentsMargins(2, 2, 2, 6);
  resLayout->setSpacing(8);

  // Reveal card: shown once, right after the third calibration round.
  revealCard_ = new QFrame(resultContainer_);
  revealCard_->setObjectName(QStringLiteral("revealCard"));
  auto* revealLay = new QVBoxLayout(revealCard_);
  revealLay->setContentsMargins(16, 12, 16, 12);
  revealLay->setSpacing(6);
  revealTitle_ = new QLabel(revealCard_);
  revealTitle_->setObjectName(QStringLiteral("revealTitle"));
  revealBody_ = new QLabel(revealCard_);
  revealBody_->setObjectName(QStringLiteral("revealBody"));
  revealBody_->setWordWrap(true);
  revealKeys_ = new QWidget(revealCard_);
  auto* revealKeysRow = new QHBoxLayout(revealKeys_);
  revealKeysRow->setContentsMargins(0, 0, 0, 0);
  revealKeysRow->setSpacing(8);
  auto* revealBtns = new QHBoxLayout();
  revealBtns->setSpacing(10);
  revealStartBtn_ = new QPushButton(revealCard_);
  revealStartBtn_->setProperty("variant", QStringLiteral("primary"));
  revealStartBtn_->setFocusPolicy(Qt::NoFocus);
  revealStartBtn_->setCursor(Qt::PointingHandCursor);
  revealWhyBtn_ = new QPushButton(revealCard_);
  revealWhyBtn_->setProperty("variant", QStringLiteral("link"));
  revealWhyBtn_->setFocusPolicy(Qt::NoFocus);
  revealWhyBtn_->setCursor(Qt::PointingHandCursor);
  repolishWidget(revealStartBtn_);
  repolishWidget(revealWhyBtn_);
  revealBtns->addWidget(revealKeys_);
  revealBtns->addStretch(1);
  revealBtns->addWidget(revealWhyBtn_);
  revealBtns->addWidget(revealStartBtn_);
  revealLay->addWidget(revealTitle_);
  revealLay->addWidget(revealBody_);
  revealLay->addLayout(revealBtns);
  revealCard_->hide();
  resLayout->addWidget(revealCard_);
  connect(revealStartBtn_, &QPushButton::clicked, this, [this]() {
    if (settings_.mode == core::Mode::Letter) {
      startFreshSession(false);
    } else {
      emit switchModeRequested(core::Mode::Letter);
    }
  });
  connect(revealWhyBtn_, &QPushButton::clicked, this, [this]() { emit openStatsTabRequested(2); });

  auto* tileRow = new QHBoxLayout();
  tileRow->setSpacing(8);
  wpmTile_ = new MetricTile(QStringLiteral("WPM"), resultContainer_);
  accTile_ = new MetricTile(QString(), resultContainer_);
  hesTile_ = new MetricTile(QString(), resultContainer_);
  errTile_ = new MetricTile(QString(), resultContainer_);
  for (MetricTile* t : {wpmTile_, accTile_, hesTile_, errTile_}) {
    t->setCompact(true);
    t->setValuePixelSize(30);
    tileRow->addWidget(t, t == accTile_ ? 5 : 4);
  }
  resLayout->addLayout(tileRow);

  // One-line footnote; elided with the full text in the tooltip.
  resultSubLabel_ = new QLabel(resultContainer_);
  resultSubLabel_->setObjectName(QStringLiteral("resultSubLabel"));
  resultSubLabel_->setTextFormat(Qt::PlainText);
  resultSubLabel_->setWordWrap(false);
  resultSubLabel_->setMinimumWidth(1);
  resultSubLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  resultSubLabel_->installEventFilter(this);
  resLayout->addWidget(resultSubLabel_);

  adviceRow_ = new QWidget(resultContainer_);
  auto* adviceLay = new QHBoxLayout(adviceRow_);
  adviceLay->setContentsMargins(0, 0, 0, 0);
  adviceLay->setSpacing(8);
  for (int i = 0; i < 3; ++i) {
    auto* t = new MetricTile(QString(), adviceRow_);
    t->setCompact(true);
    t->setCaptionAbove(true);
    t->setValuePixelSize(18);
    adviceLay->addWidget(t, 1);
    adviceTiles_.push_back(t);
  }
  resLayout->addWidget(adviceRow_);

  auto* summaryBrowser = new QTextBrowser(resultContainer_);
  summaryBrowser->setObjectName(QStringLiteral("resultSummaryBrowser"));
  summaryBrowser->setOpenLinks(false);
  summaryBrowser->setFrameShape(QFrame::NoFrame);
  summaryBrowser->setProperty("borderless", true);
  repolishWidget(summaryBrowser);
  summaryBrowser->setFocusPolicy(Qt::NoFocus);
  summaryBrowser->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  summaryBrowser->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  summaryBrowser->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  summaryBrowser->document()->setDocumentMargin(0);
  summaryBrowser->setFixedHeight(128);  // replaced by the document height in fitSummaryBrowser()
  resLayout->addWidget(summaryBrowser);

  // Compact horizontal inline replay controls (shown/hidden together with replayBrowser_)
  replayControlBar_ = new QWidget(resultContainer_);
  auto* repCtrlRow = new QHBoxLayout(replayControlBar_);
  repCtrlRow->setContentsMargins(0, 0, 0, 0);
  repCtrlRow->setSpacing(8);

  auto makeReplayBtn = [this](const QString& text) {
    auto* b = new QPushButton(text, replayControlBar_);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCursor(Qt::PointingHandCursor);
    b->setMaximumHeight(30);
    return b;
  };
  replayPlayPauseBtn_ = makeReplayBtn(QString());
  replayRestartBtn_ = makeReplayBtn(QString());
  replayModeBtn_ = makeReplayBtn(QString());
  replayModeBtn_->setMinimumWidth(78);
  replaySpeedBtn_ = makeReplayBtn(QStringLiteral("1×"));
  replaySpeedBtn_->setMinimumWidth(46);

  replaySlider_ = new QSlider(Qt::Horizontal, replayControlBar_);
  replaySlider_->setFocusPolicy(Qt::NoFocus);
  replaySlider_->setCursor(Qt::PointingHandCursor);
  replaySlider_->setRange(0, 0);

  repCtrlRow->addWidget(replayPlayPauseBtn_);
  repCtrlRow->addWidget(replayRestartBtn_);
  repCtrlRow->addWidget(replayModeBtn_);
  repCtrlRow->addWidget(replaySpeedBtn_);
  repCtrlRow->addWidget(replaySlider_, 1);
  replayControlBar_->hide();
  resLayout->addWidget(replayControlBar_);

  // Collapsible inline replay browser
  replayBrowser_ = new QTextBrowser(resultContainer_);
  replayBrowser_->setObjectName(QStringLiteral("replayBrowser"));
  replayBrowser_->setOpenLinks(false);
  replayBrowser_->setFrameShape(QFrame::NoFrame);
  replayBrowser_->setFocusPolicy(Qt::NoFocus);
  replayBrowser_->setFixedHeight(kReplayMaxPx);  // replaced by the text height in fitReplayBrowser()
  replayBrowser_->hide();
  resLayout->addWidget(replayBrowser_);
  resLayout->addStretch(1);

  resultScroll_->setWidget(resultContainer_);
  resultPageLay->addWidget(resultScroll_, 1);

  // Fixed bottom action bar (~40 px, 1 px top divider); shortcuts live on the buttons themselves.
  resultActionBar_ = new QFrame(resultPage);
  resultActionBar_->setObjectName(QStringLiteral("resultActionBar"));
  resultActionBar_->setFixedHeight(40);
  auto* actRow = new QHBoxLayout(resultActionBar_);
  actRow->setContentsMargins(0, 8, 0, 0);
  actRow->setSpacing(8);

  auto makeBarBtn = [](QWidget* parent) {
    auto* b = new QPushButton(parent);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCursor(Qt::PointingHandCursor);
    b->setMaximumHeight(30);
    return b;
  };
  replayToggleBtn_ = makeBarBtn(resultActionBar_);
  replayToggleBtn_->setObjectName(QStringLiteral("replayToggleBtn"));
  drillBtn_ = makeBarBtn(resultActionBar_);
  saveCustomBtn_ = makeBarBtn(resultActionBar_);
  saveCustomBtn_->hide();
  kbToggleBtn_ = makeBarBtn(resultActionBar_);
  kbToggleBtn_->setCheckable(true);
  kbToggleBtn_->setProperty("variant", QStringLiteral("ghost"));
  kbToggleBtn_->hide();
  repolishWidget(kbToggleBtn_);
  retryBtn_ = makeBarBtn(resultActionBar_);
  nextBtn_ = makeBarBtn(resultActionBar_);
  nextBtn_->setProperty("variant", QStringLiteral("primary"));
  repolishWidget(nextBtn_);

  actRow->addWidget(replayToggleBtn_);
  actRow->addWidget(drillBtn_);
  actRow->addWidget(saveCustomBtn_);
  actRow->addWidget(kbToggleBtn_);
  actRow->addStretch(1);
  actRow->addWidget(retryBtn_);
  actRow->addWidget(nextBtn_);
  resultPageLay->addWidget(resultActionBar_);

  stageStack_->addWidget(resultPage);
  scroll->setContentChangedCallback([this]() { scheduleKeyboardFit(); });
  connect(stageStack_, &QStackedWidget::currentChanged, this, &PracticeView::onStageChanged);

  cardLayout->addWidget(stageStack_, 1);
  root->addWidget(card);

  // Left-aligned hint bar directly below the card
  auto* typingHint = new QLabel(col);
  typingHint->setObjectName(QStringLiteral("typingHintLabel"));
  typingHint->setTextFormat(Qt::RichText);
  typingHint->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  root->addWidget(typingHint);

  heatmapHintLabel_ = new QLabel(col);
  heatmapHintLabel_->setObjectName(QStringLiteral("heatmapHintLabel"));
  heatmapHintLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  heatmapHintLabel_->hide();
  root->addWidget(heatmapHintLabel_);

  // Full-width keyboard below the hint bar; compresses smoothly and folds away on short windows
  keyboard_ = new KeyboardHeatmapWidget(col);
  keyboard_->setMinimumHeight(kKeyboardMinPx);
  keyboard_->setMaximumHeight(kKeyboardMaxPx);
  root->addWidget(keyboard_);
  root->addStretch(1);

  connect(kbToggleBtn_, &QPushButton::toggled, this, [this](bool on) {
    resultKbManual_ = on;
    updateKeyboardVisibility();
  });
  onStageChanged(stageStack_->currentIndex());

  // Timers
  tickTimer_ = new QTimer(this);
  tickTimer_->setInterval(150);
  connect(tickTimer_, &QTimer::timeout, this, &PracticeView::onTick);

  replayTimer_ = new QTimer(this);
  replayTimer_->setInterval(65);
  connect(replayTimer_, &QTimer::timeout, this, &PracticeView::startReplayStep);

  // Button connections
  connect(replayToggleBtn_, &QPushButton::clicked, this, &PracticeView::toggleInlineReplay);
  connect(replayPlayPauseBtn_, &QPushButton::clicked, this, [this]() {
    if (!lastCompletedRecord_ || !replayExpanded_) {
      return;
    }
    if (replayTimer_->isActive()) {
      replayTimer_->stop();
    } else {
      const int total = static_cast<int>(lastCompletedRecord_->events.size());
      if (replayCursor_ >= total) {
        replayCursor_ = 0;
        renderReplayFrame();
      }
      if (replayRealtime_) {
        scheduleNextRealtimeStep();
      } else {
        syncReplaySpeed();
        replayTimer_->start();
      }
    }
    updateReplayPlayPauseLabel();
  });
  connect(replayRestartBtn_, &QPushButton::clicked, this, [this]() {
    if (!lastCompletedRecord_ || !replayExpanded_) {
      return;
    }
    replayCursor_ = 0;
    renderReplayFrame();
    if (replayRealtime_) {
      scheduleNextRealtimeStep();
    } else {
      syncReplaySpeed();
      replayTimer_->start();
    }
    updateReplayPlayPauseLabel();
  });
  connect(replaySpeedBtn_, &QPushButton::clicked, this, [this]() {
    size_t next = 0;
    for (size_t i = 0; i < std::size(kReplaySpeeds); ++i) {
      if (std::abs(kReplaySpeeds[i] - replaySpeed_) < 1e-6) {
        next = (i + 1) % std::size(kReplaySpeeds);
      }
    }
    replaySpeed_ = kReplaySpeeds[next];
    if (I18n::instance().isPersistEnabled()) {
      QSettings().setValue(QString::fromLatin1(kReplaySpeedKey), replaySpeed_);
    }
    syncReplaySpeed();
    if (replayRealtime_ && replayTimer_->isActive()) {
      scheduleNextRealtimeStep();
    }
  });
  connect(replayModeBtn_, &QPushButton::clicked, this, [this]() {
    replayRealtime_ = !replayRealtime_;
    if (I18n::instance().isPersistEnabled()) {
      QSettings().setValue(QString::fromLatin1(kReplayRealtimeKey), replayRealtime_);
    }
    const bool playing = replayTimer_->isActive();
    syncReplaySpeed();
    if (playing) {
      if (replayRealtime_) {
        scheduleNextRealtimeStep();
      } else {
        replayTimer_->start();
      }
    }
    updateReplayPlayPauseLabel();
  });
  connect(replaySlider_, &QSlider::sliderPressed, this, [this]() {
    replayTimer_->stop();
    updateReplayPlayPauseLabel();
  });
  connect(replaySlider_, &QSlider::valueChanged, this, [this](int val) {
    if (!lastCompletedRecord_ || !replayExpanded_) {
      return;
    }
    replayTimer_->stop();
    updateReplayPlayPauseLabel();
    const int total = static_cast<int>(lastCompletedRecord_->events.size());
    replayCursor_ = std::clamp(val, 0, total);
    renderReplayFrame();
  });
  syncReplaySpeed();
  connect(saveCustomBtn_, &QPushButton::clicked, this, [this]() {
    if (!lastCompletedRecord_ || lastCompletedRecord_->mode != core::Mode::Custom || customSaved_) return;
    customSaved_ = true;
    emit saveCustomSessionRequested(*lastCompletedRecord_);
    saveCustomBtn_->setText(L("Saved to history ✓", "已保存到记录 ✓"));
    saveCustomBtn_->setEnabled(false);
    focusTypingArea();
  });
  connect(drillBtn_, &QPushButton::clicked, this, [this]() {
    if (lastCompletedRecord_ && lastCompletedSummary_) {
      const core::SessionRecord rec = *lastCompletedRecord_;
      const core::SessionSummary sum = *lastCompletedSummary_;
      startDrillForRecord(rec, sum);
    }
  });
  connect(retryBtn_, &QPushButton::clicked, this, [this]() {
    if (historyReplay_) {
      exitHistoryReplay(false);
    } else {
      startFreshSession(true);
    }
  });
  connect(nextBtn_, &QPushButton::clicked, this, [this]() {
    if (historyReplay_) {
      exitHistoryReplay(true);
    } else {
      startFreshSession(false);
    }
  });

  auto onAnchor = [this](const QUrl& url) {
    const QString scheme = url.scheme();
    const QString path = url.path();
    if (scheme == QStringLiteral("detail")) {
      if(auto parsed=fmt::parseDetailPath(path)) {
        if(lastCompletedRecord_ && (lastCompletedRecord_->track!="en" || lastCompletedRecord_->source=="sandbox"))
          emit openUnitRequested(parsed->second,core::trainingScope(*lastCompletedRecord_));
        else emit openDetailRequested(parsed->first,parsed->second,core::trainingScope(lastCompletedRecord_?*lastCompletedRecord_:controller_.currentRecord()));
      }
    } else if (scheme == QStringLiteral("stats")) {
      emit openStatsRequested();
    }
  };
  connect(summaryBrowser, &QTextBrowser::anchorClicked, this, onAnchor);
}

void PracticeView::applyThemeStyles() {
  const auto& pal = ThemeManager::instance().palette();

  if (auto* card = findChild<QFrame*>(QStringLiteral("practiceCard"))) {
    card->setStyleSheet(
        QStringLiteral("QFrame#practiceCard { background: %1; border: 1px solid %2; border-radius: %3px; }")
            .arg(pal.surface.name(), pal.border.name()).arg(tokens::kPracticeCardRadius));
  }
  if (pendingHintBar_) {
    pendingHintBar_->setStyleSheet(
        QStringLiteral("QFrame#pendingHintBar { background: %1; border: 1px solid %2; border-radius: 8px; }"
                       "QLabel#pendingHintLabel { color: %3; font-size: 12px; background: transparent; }"
                       "QPushButton#pendingHintStart { border: none; background: transparent; color: %4;"
                       "  font-size: 12px; font-weight: 600; padding: 2px 6px; min-height: 16px; }"
                       "QPushButton#pendingHintStart:hover { text-decoration: underline; }"
                       "QPushButton#pendingHintClose { border: none; background: transparent; color: %5;"
                       "  font-size: 11px; padding: 2px 6px; min-height: 16px; }"
                       "QPushButton#pendingHintClose:hover { color: %3; }")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(),
                 ThemeManager::blendOver(pal.accentSoft, pal.surface).name(), pal.text.name(),
                 pal.text.name(), pal.textMuted.name()));
  }
  updateTypingHint();
  if (resultActionBar_) {
    resultActionBar_->setStyleSheet(
        QStringLiteral("QFrame#resultActionBar { background: transparent; border: none; border-top: 1px solid %1; }")
            .arg(pal.border.name()));
  }
  if (resultSubLabel_) {
    resultSubLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; padding: 0px 2px;").arg(pal.textMuted.name()));
    elideResultSubLabel();
  }
  if (liveStatsLabel_) {
    liveStatsLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 13px; font-weight: 500;").arg(pal.textMuted.name()));
    enableTabularDigits(liveStatsLabel_);
  }
  if (replayBrowser_) {
    replayBrowser_->setStyleSheet(
        QStringLiteral("QTextBrowser { background: %1; border: none; border-radius: 10px; padding: 10px; }")
            .arg(pal.surfaceAlt.name()));
  }
  if (auto* summaryBrowser = findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"))) {
    repolishWidget(summaryBrowser);
  }
  if (revealCard_) {
    revealCard_->setStyleSheet(
        QStringLiteral("QFrame#revealCard { background: %1; border: none; border-radius: 10px; }"
                       "QLabel#revealTitle { color: %2; font-size: 14px; font-weight: 600; background: transparent; }"
                       "QLabel#revealBody { color: %3; font-size: 12px; background: transparent; }"
                       "QLabel#revealCost { color: %4; font-size: 13px; background: transparent; padding-right: 14px; }"
                       "QPushButton#revealKey { background: %5; color: %2; border: 1px solid %6; border-radius: 7px; "
                       "font-family: %8; font-size: 15px; font-weight: 600; min-width: 14px; min-height: 30px; "
                       "max-height: 30px; padding: 0 8px; }"
                       "QPushButton#revealKey:hover { border-color: %7; }")
            .arg(pal.surfaceAlt.name(), pal.text.name(), pal.textMuted.name(), pal.text2.name(), pal.surface.name(),
                 pal.borderStrong.name(), pal.accent.name(), ThemeManager::monoCss()));
  }
  if (heatmapHintLabel_) {
    heatmapHintLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; padding-left: 2px;").arg(pal.textFaint.name()));
  }
  if (statusBadgePill_) {
    statusBadgePill_->setStyleSheet(
        QStringLiteral("QLabel#statusBadgePill { background: %1; color: %2; border: 1px solid %3; "
                       "border-radius: 9px; padding: 1px 8px; font-size: 11px; font-weight: 500; }")
            .arg(pal.pill.name(), pal.text2.name(), pal.hair.name()));
  }
  repolishWidget(nextBtn_);
  repolishWidget(kbToggleBtn_);
}

void PracticeView::updateHeatmapHint(const std::map<char, core::RawKeyStat>& heat) {
  if (!heatmapHintLabel_) return;
  const bool onTypingStage = stageStack_ && stageStack_->currentIndex() == 0;
  const bool kbVisible = keyboard_ && keyboard_->isVisible();
  if (!onTypingStage || !kbVisible || settings_.heatMode == core::HeatmapMode::Off) {
    heatmapHintLabel_->hide();
    return;
  }
  int qualifiedKeys = 0;
  for (const auto& [ch, st] : heat) {
    (void)ch;
    if (st.n >= 5) ++qualifiedKeys;
  }
  if (qualifiedKeys < 3) {
    heatmapHintLabel_->setText(
        L("Heatmap: not enough samples in this scope yet — keep practicing.",
          "热力图样本不足：当前维度练习几组后将自动着色。"));
    heatmapHintLabel_->show();
  } else {
    heatmapHintLabel_->hide();
  }
}

void PracticeView::refreshHeatmap() {
  core::AggregateStats heat;
  heat.letters = core::heatmapV3(sessions_, core::trainingScope(controller_.currentRecord()));
  keyboard_->setAggregateStats(heat);
  updateHeatmapHint(heat.letters);
}

void PracticeView::updateTypingHint() {
  auto* hint = findChild<QLabel*>(QStringLiteral("typingHintLabel"));
  if (hint == nullptr) {
    return;
  }
  const auto& pal = ThemeManager::instance().palette();
  // First run: a quiet one-line invitation under the card that disappears with the first key.
  const bool firstRun = historyContextReady_ && calibrationRoundsDone(currentScope()) == 0 && !historyReplay_ &&
                        controller_.state() == core::SessionState::Ready && controller_.cursorPos() == 0 &&
                        (!stageStack_ || stageStack_->currentIndex() == 0) &&
                        controller_.generated().mode != core::Mode::Custom;
  lastHintState_ = controller_.state();
  if (firstRun) {
    hint->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; padding-left: 2px;").arg(pal.textMuted.name()));
    hint->setText(L("Just start typing — three short rounds calibrate your weak spots. Mistakes pause the cursor until you hit the right key.",
                    "直接开始打字即可——前 3 组用于校准你的弱点。打错会停住，打对才前进。"));
    return;
  }
  hint->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; padding-left: 2px;").arg(pal.textMuted.name()));
  QString text = L("Mistakes pause the cursor · %1 restart · %2 next round", "打错会停住，打对才前进 · %1 重来 · %2 换一组")
                     .arg(kbdChip(QStringLiteral("Esc"), pal), kbdChip(QStringLiteral("Tab"), pal));
  if (v3::parseTrack(settings_.track) == v3::Track::ZhShuangpin &&
      settings_.layout != core::KeyboardLayoutId::QwertyUs) {
    text += L(" · Shuangpin keycaps follow QWERTY; hold Alt to peek",
              " · 当前为非 QWERTY 布局，双拼码位按 QWERTY 标注（按住 Alt 可临时显码）");
  }
  if (kbCollapsedForSpace_ && settings_.kbMode != core::KeyboardDisplayMode::Hide) {
    text += L(" · window is short, keyboard folded away", " · 窗口较矮，屏幕键盘已自动收起");
  }
  hint->setText(text);
}

void PracticeView::showPendingSettingsHint(std::function<QString()> message) {
  if (!pendingHintBar_) {
    return;
  }
  pendingHintText_ = std::move(message);
  pendingHintLabel_->setText(pendingHintText_ ? pendingHintText_() : QString());
  pendingHintBar_->show();
}

void PracticeView::hidePendingSettingsHint() {
  pendingHintText_ = nullptr;
  if (pendingHintBar_) {
    pendingHintBar_->hide();
  }
}

void PracticeView::updateKeyboardVisibility() {
  if (!keyboard_) {
    return;
  }
  const bool onResultPage = stageStack_ && stageStack_->currentIndex() == 1;
  // The "hide keyboard" preference is honoured everywhere, the result page included.
  const bool userWants = settings_.kbMode != core::KeyboardDisplayMode::Hide;
  bool show = false;
  if (onResultPage) {
    show = userWants && resultKbManual_.value_or(!kbResultCollapsed_);
  } else {
    show = userWants && !kbCollapsedForSpace_;
  }
  keyboard_->setVisible(show);
  if (kbToggleBtn_) {
    // Only offered when the keyboard had to fold away for space (or the user already opened it).
    const bool offer = onResultPage && userWants && kbResultCollapsed_;
    {
      const QSignalBlocker block(kbToggleBtn_);
      kbToggleBtn_->setChecked(show);
    }
    kbToggleBtn_->setVisible(offer);
  }
}

// Typing page: folds the on-screen keyboard away when the window is too short to give it at
// least kKeyboardMinPx without squeezing the typing card (e.g. 1366×768 @125% laptops).
// Result page: measures the natural summary height (tiles, footnote, advice, 5-row details) plus
// the fixed action bar and card chrome; the per-round heatmap keyboard shows only if at least
// kResultKeyboardRoomPx is left, otherwise it folds and the action bar offers a toggle.
void PracticeView::updateKeyboardFit() {
  auto* card = findChild<QFrame*>(QStringLiteral("practiceCard"));
  auto* hint = findChild<QLabel*>(QStringLiteral("typingHintLabel"));
  if (card == nullptr || hint == nullptr) {
    return;
  }
  const QMargins m = layout() ? layout()->contentsMargins() : QMargins();
  const bool onResultPage = stageStack_ && stageStack_->currentIndex() == 1;
  if (onResultPage && resultScroll_) {
    // Card chrome (header, margins) from the live geometry: cached layout size
    // hints can lag one event-loop turn behind a content change.
    const int chrome = card->height() - resultScroll_->height();
    const int cardNeed = chrome + resultSummaryNaturalHeight() + 2 * resultScroll_->frameWidth();
    const int room = height() - m.top() - m.bottom() - cardNeed - 12;
    const bool collapse = (kbResultCollapsed_ && !kbFitFresh_) ? room < kResultKeyboardRoomPx + kKeyboardFitHysteresisPx
                                                               : room < kResultKeyboardRoomPx;
    if (collapse != kbResultCollapsed_) {
      kbResultCollapsed_ = collapse;
    }
    // The heatmap only takes what is left, so it never squeezes the summary into scrolling.
    const int kbMax = std::clamp(room, kKeyboardMinPx, kKeyboardMaxPx);
    keyboard_->setMaximumHeight(kbMax);
    updateKeyboardVisibility();
    fitReplayRoom(cardNeed - chrome, room, kbMax);
    return;
  }
  if (keyboard_) {
    keyboard_->setMaximumHeight(kKeyboardMaxPx);
  }
  const int reserved = m.top() + m.bottom() + card->minimumSizeHint().height() + 12 +
                       hint->sizeHint().height() + 12;
  const int room = height() - reserved;
  // Height left beyond the keyboard goes to extra text lines (4 minimum, 7 maximum). The keyboard may
  // give up a few pixels so that a line that almost fits is not lost.
  {
    const bool kbWanted = settings_.kbMode != core::KeyboardDisplayMode::Hide && room >= kKeyboardMinPx;
    const int kbFull = std::min(kKeyboardMaxPx, keyboard_->sizeHint().height());
    const int hintH = heatmapHintLabel_ && !heatmapHintLabel_->isHidden() ? heatmapHintLabel_->sizeHint().height() + 12 : 0;
    canvas_->setExtraHeight(std::max(0, room - hintH - (kbWanted ? kbFull - kKeyboardGivePx : -12)));
    const int extra = canvas_->sizeHint().height() - canvas_->minimumSizeHint().height();
    if (kbWanted) keyboard_->setMaximumHeight(std::clamp(room - hintH - extra, kKeyboardMinPx, kKeyboardMaxPx));
  }
  // Hysteresis avoids flicker while resizing around the threshold.
  const bool collapse = kbCollapsedForSpace_ ? room < kKeyboardMinPx + kKeyboardFitHysteresisPx : room < kKeyboardMinPx;
  if (collapse != kbCollapsedForSpace_) {
    kbCollapsedForSpace_ = collapse;
    updateKeyboardVisibility();
    updateTypingHint();
  }
}

// An open replay should fit without scrolling. When the window is too short, the keyboard gives exactly
// what is missing. If that would leave it too small, the replay takes the place of the detail table, then
// of the advice tiles, and at last gets shorter itself. Closing it brings everything back.
void PracticeView::fitReplayRoom(int natural, int room, int kbMax) {
  auto* scroll = dynamic_cast<ResultScrollArea*>(resultScroll_);
  auto* details = findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"));
  if (!scroll || !details) return;
  bool foldDetails = false;
  bool foldAdvice = false;
  int cap = QWIDGETSIZE_MAX;
  if (replayExpanded_) {
    const int gap = resultContainer_->layout()->spacing();
    const bool kbShown = !keyboard_->isHidden();
    const int avail = natural + (kbShown ? std::max(0, room - kbMax) : room + 12);
    const int give = kbShown ? std::max(0, kbMax - kReplayKeyboardPx) : 0;
    int need = natural + replayControlBar_->sizeHint().height() + replayTextPx_ + 2 * gap;
    if (revealCard_ && !revealCard_->isHidden()) need += revealCard_->sizeHint().height() + gap;
    if (need > avail + give) {
      foldDetails = true;
      need -= details->height() + gap;
    }
    if (need > avail + give) {
      foldAdvice = true;
      need -= adviceRow_->sizeHint().height() + gap;
    }
    const int over = std::max(0, need - avail - give);
    replayBrowser_->setFixedHeight(std::max(std::min(replayTextPx_, kReplayMinPx), replayTextPx_ - over));
    need -= over;
    if (kbShown) {
      // Folding may free more than the replay needs; the keyboard gets the rest.
      const int shrink = std::clamp(need - avail, kbMax - kKeyboardMaxPx, give);
      keyboard_->setMaximumHeight(kbMax - shrink);
      cap = avail + shrink;
    }
  }
  details->setVisible(!foldDetails);
  adviceRow_->setVisible(!foldAdvice);
  scroll->setNaturalHeightCap(cap);
}

void PracticeView::scheduleKeyboardFit() {
  if (kbFitPending_) {
    return;
  }
  kbFitPending_ = true;
  QTimer::singleShot(0, this, [this]() {
    kbFitPending_ = false;
    updateKeyboardFit();
    kbFitFresh_ = false;  // later resizes use the hysteresis again
  });
}

// Height of the always-present summary (KPI tiles, footnote, advice, detail table) at the current
// viewport width. The reveal card and the inline replay are excluded: when they open, the content
// area scrolls instead of evicting the keyboard.
int PracticeView::resultSummaryNaturalHeight() const {
  QLayout* lay = resultContainer_ ? resultContainer_->layout() : nullptr;
  if (lay == nullptr || resultScroll_ == nullptr) {
    return 0;
  }
  const QMargins lm = lay->contentsMargins();
  const int innerW = std::max(200, resultScroll_->viewport()->width()) - lm.left() - lm.right();
  int h = lm.top() + lm.bottom();
  int items = 0;
  for (int i = 0; i < lay->count(); ++i) {
    QLayoutItem* item = lay->itemAt(i);
    if (item == nullptr || item->spacerItem() != nullptr) {
      continue;
    }
    QWidget* w = item->widget();
    if (w && (w == revealCard_ || w == replayControlBar_ || w == replayBrowser_)) {
      continue;
    }
    if (item->isEmpty()) {
      // Sections folded by an open replay still count, so folding never feeds back into the decision.
      if (replayExpanded_ && (w == adviceRow_ || (w && w->objectName() == QLatin1String("resultSummaryBrowser")))) {
        h += w == adviceRow_ ? w->sizeHint().height() : w->height();
        ++items;
      }
      continue;
    }
    h += item->hasHeightForWidth() ? item->heightForWidth(innerW) : item->sizeHint().height();
    ++items;
  }
  return h + std::max(0, items - 1) * lay->spacing();
}

void PracticeView::onStageChanged(int index) {
  const bool result = index == 1;
  if (stageStack_) {
    // Only the current page drives the stack's height: the result page reports its real content
    // height, the hidden typing canvas no longer props it up (and vice versa on the typing page).
    if (QWidget* typingPage = stageStack_->widget(0)) {
      typingPage->setSizePolicy(QSizePolicy::Preferred, result ? QSizePolicy::Ignored : QSizePolicy::Preferred);
    }
    if (QWidget* resultPage = stageStack_->widget(1)) {
      resultPage->setSizePolicy(QSizePolicy::Preferred, result ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    }
  }
  if (auto* scroll = dynamic_cast<ResultScrollArea*>(resultScroll_)) {
    scroll->setNaturalHeightMode(result);
  }
  if (auto* hint = findChild<QLabel*>(QStringLiteral("typingHintLabel"))) {
    hint->setVisible(!result);  // the action bar carries the shortcuts on the result page
  }
  kbFitFresh_ = result;
  if (!result) {
    resultKbManual_.reset();
    if (resultScroll_) {
      resultScroll_->verticalScrollBar()->setValue(0);
    }
  } else {
    for (QWidget* w : {static_cast<QWidget*>(replayToggleBtn_), static_cast<QWidget*>(drillBtn_),
                       static_cast<QWidget*>(saveCustomBtn_), static_cast<QWidget*>(kbToggleBtn_),
                       static_cast<QWidget*>(retryBtn_), static_cast<QWidget*>(nextBtn_)}) {
      resyncWidgetHover(w);
    }
  }
  updateKeyboardFit();
  updateKeyboardVisibility();
  scheduleKeyboardFit();  // again once the new page has been laid out
}

void PracticeView::elideResultSubLabel() {
  if (!resultSubLabel_) {
    return;
  }
  resultSubLabel_->ensurePolished();
  const int avail = std::max(1, resultSubLabel_->contentsRect().width() - 4);
  const QString shown = QFontMetrics(resultSubLabel_->font()).elidedText(resultSubFull_, Qt::ElideRight, avail);
  resultSubLabel_->setText(shown);
  resultSubLabel_->setToolTip(shown != resultSubFull_ ? resultSubFull_ : QString());
  resultSubLabel_->setVisible(!resultSubFull_.isEmpty());
}

void PracticeView::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (stageStack_ && stageStack_->currentIndex() == 1) {
    fitSummaryBrowser();
    fitReplayBrowser();
  }
  updateKeyboardFit();
}

void PracticeView::focusInEvent(QFocusEvent* event) {
  QWidget::focusInEvent(event);
  syncCapsLockFromSystem();
}

void PracticeView::syncCapsLockFromSystem() {
  if (const auto caps = systemCapsLockOn()) setCapsActive(*caps);
}

// Only tracks the lock. The warning waits until the lock blocks a key: macOS turns the lock on for a
// moment when Caps Lock switches the input source, and warning right away would flash.
void PracticeView::setCapsActive(bool active) {
  setProperty("capsActive", active);
  if (!active && canvas_) canvas_->setCapsLockWarning(false);
}

void PracticeView::showImeWarning() {
  if (canvas_) {
    canvas_->setImeWarning(imeSwitchHint());
  }
}

void PracticeView::fitSummaryBrowser() {
  auto* browser = findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"));
  if (browser == nullptr) {
    return;
  }
  const int w = std::max(200, browser->viewport()->width());
  browser->document()->setTextWidth(w);
  const int h = static_cast<int>(std::ceil(browser->document()->size().height())) + 2;
  browser->setFixedHeight(std::clamp(h, 60, 600));
}

// Measured for the whole round and applied in fitReplayRoom(), so the box neither jumps while the
// replay runs nor leaves a gap below.
void PracticeView::fitReplayBrowser() {
  if (!replayExpanded_ || !replayBrowser_ || !lastCompletedRecord_ || !lastCompletedSummary_) return;
  QTextDocument full;
  full.setDefaultFont(replayBrowser_->document()->defaultFont());
  full.setDocumentMargin(replayBrowser_->document()->documentMargin());
  full.setHtml(buildReplayHtml(*lastCompletedRecord_, *lastCompletedSummary_,
                               static_cast<int>(lastCompletedRecord_->events.size()),
                               ThemeManager::instance().palette()));
  full.setTextWidth(std::max(200, replayBrowser_->viewport()->width()));
  const int chrome = std::max(0, replayBrowser_->height() - replayBrowser_->viewport()->height());
  const int h = static_cast<int>(std::ceil(full.size().height())) + chrome;
  replayTextPx_ = std::min(h, kReplayMaxPx);
}

void PracticeView::setWordBanks(const std::vector<core::WordBankRecord>& banks) {
  const auto* old=activeWordBank();
  const auto config=[](const auto* b){
    return b?std::tuple{b->id,b->hash,b->sandbox,b->freqMode}:std::tuple<std::string,std::string,bool,std::string>{};
  };
  const auto before=config(old);
  wordBanks_ = banks;
  if(historyContextReady_ && !historyReplay_ && before!=config(activeWordBank())) {
    if(controller_.state()==core::SessionState::Ready) startFreshSession(false);
    else if(controller_.state()==core::SessionState::Running)
      showPendingSettingsHint([]{return L("Deck changes apply next round","词库设置从下一组生效");});
  }
}

int PracticeView::regularShuangpinCount(const core::ScopeKey& scope) const {
  int count = 0;
  for (const auto& s : sessions_) {
    if (core::trainingScope(s)==scope && !s.drill && s.mode != core::Mode::Custom) {
      ++count;
    }
  }
  return count;
}

void PracticeView::loadShuangpinFadeOverrides() {
  shuangpinFadeResetSeq_.clear();
  if (!I18n::instance().isPersistEnabled()) return;
  QSettings qs;
  const QVariantMap map = qs.value(QStringLiteral("shuangpin/fadeResetSeqs")).toMap();
  for (auto it = map.cbegin(); it != map.cend(); ++it) {
    bool ok = false;
    const int seq = it.value().toInt(&ok);
    if (ok && !it.key().isEmpty()) {
      shuangpinFadeResetSeq_[it.key().toStdString()] = seq;
    }
  }
}

void PracticeView::saveShuangpinFadeOverrides() const {
  if (!I18n::instance().isPersistEnabled()) return;
  QSettings qs;
  QVariantMap map;
  for (const auto& [slot, seq] : shuangpinFadeResetSeq_) {
    map.insert(QString::fromStdString(slot), seq);
  }
  qs.setValue(QStringLiteral("shuangpin/fadeResetSeqs"), map);
}

void PracticeView::resetShuangpinFadeSlot(const QString& slotKey,const core::ScopeKey& scope) {
  if (!slotKey.isEmpty()) {
    const auto slot=slotKey.startsWith(QStringLiteral("final:"))?slotKey.mid(6,1):slotKey;
    shuangpinFadeResetSeq_[core::clockKey(scope)+"|"+slot.toStdString()] = regularShuangpinCount(scope);
    saveShuangpinFadeOverrides();
  }
  syncShuangpinKeyboard();
}

const core::WordBankRecord* PracticeView::activeWordBank() const {
  if (!v3::capabilities(settings_.track).supportsWordBank || settings_.activeBankId.empty()) return nullptr;
  for (const auto& bank : wordBanks_) {
    if (settings_.selects(bank)) return &bank;
  }
  return nullptr;
}

void PracticeView::clearShuangpinResets() {
  shuangpinFadeResetSeq_.clear();
  saveShuangpinFadeOverrides();
}

std::optional<int> PracticeView::effectiveFade(const core::ScopeKey& scope,const std::string& id,
                                               const core::ImpactV3& impact) const {
  if(scope.track!="zh-shuangpin" || !(id.size()==1 || (id.starts_with("final:") && id.size()>6)))return {};
  const char slot=id.size()==1?id.front():id[6];
  auto it=shuangpinFadeResetSeq_.find(core::clockKey(scope)+"|"+slot);
  if(it!=shuangpinFadeResetSeq_.end() && regularShuangpinCount(scope)-it->second<3)return 0;
  const auto prefs=settings_.trackPrefs.find("zh");
  const auto mode=prefs==settings_.trackPrefs.end()?"always":prefs->second.spKeycapHintMode;
  if(mode=="always")return 0;
  if(mode=="error_only")return 3;
  std::optional<int> level;
  for(const auto& [key,n]:impact.mastery.levels)
    if(key.starts_with("final:") && key.size()>6 && key[6]==slot)level=std::min(level.value_or(3),n);
  return level;
}

void PracticeView::syncShuangpinKeyboard(const core::ScopeKey* overrideScope) {
  if (!keyboard_) return;
  const v3::Track track = v3::parseTrack(overrideScope?overrideScope->track:settings_.track).value_or(v3::Track::En);
  if (track != v3::Track::ZhShuangpin) {
    keyboard_->setShuangpinMode(v3::SchemeId::None);
    keyboard_->setPerKeyFadeOverrides({});
    return;
  }
  v3::SchemeId scheme = v3::parseSchemeId(overrideScope?overrideScope->schemeId:settings_.schemeId).value_or(v3::SchemeId::Xiaohe);
  if (!v3::isShuangpinScheme(scheme)) {
    scheme = v3::SchemeId::Xiaohe;
  }
  keyboard_->setShuangpinMode(scheme);

  const auto* bank=activeWordBank();
  const core::ScopeKey scope=overrideScope?*overrideScope:core::ScopeKey{settings_.layout,settings_.track,std::string(v3::toString(scheme)),
      bank && bank->sandbox?bank->hash:std::string{}};
  const auto prefix=core::clockKey(scope)+"|";
  const int seq=regularShuangpinCount(scope);
  if(std::erase_if(shuangpinFadeResetSeq_,[&](const auto& entry){
    return entry.first.starts_with(prefix) && seq-entry.second>=3;
  })) saveShuangpinFadeOverrides();
  std::unordered_map<char,ShuangpinFadeLevel> levels;
  const auto zh=settings_.trackPrefs.find("zh");
  const auto mode=zh==settings_.trackPrefs.end()?v3::HintMode::Always:
    v3::parseHintMode(zh->second.spKeycapHintMode).value_or(v3::HintMode::Always);
  keyboard_->setShuangpinFadeLevel(mode==v3::HintMode::ErrorOnly?
    ShuangpinFadeLevel::L3_Hidden:ShuangpinFadeLevel::L0_Always);
  if(mode==v3::HintMode::SmartFade) {
    core::TrainingEngineV3 eng(scope);
    for(const auto& row:sessions_)eng.append(row);
    const auto impact=eng.metrics.impact();
    for(const auto& [key,level]:impact.mastery.levels) if(key.starts_with("final:") && key.size()>6) {
      const auto lv=static_cast<ShuangpinFadeLevel>(std::clamp(level,0,3));
      auto [it,added]=levels.emplace(key[6],lv);
      if(!added) it->second=std::min(it->second,lv);
    }
  }
  for(const auto& [key,start]:shuangpinFadeResetSeq_) {
    (void)start;
    if(key.starts_with(prefix)&&key.size()==prefix.size()+1)levels[key.back()]=ShuangpinFadeLevel::L0_Always;
  }
  keyboard_->setPerKeyFadeOverrides(levels);
}

void PracticeView::applyCanvasForSession(const core::GeneratedSession& gen) {
  if (!canvas_) return;
  const v3::Track track = v3::parseTrack(gen.scope.track).value_or(v3::Track::En);
  canvas_->setCodeMode(track == v3::Track::Code);
  if (gen.prepared && v3::capabilities(track).usesRuby && !gen.prepared->units.empty()) {
    const auto rubyWords = buildRubyWords(*gen.prepared, gen.highlightMask, settings_.highlightFocus);
    canvas_->setRubyContent(rubyWords,
                            v3::parseRubyLayout(settings_.rubyLayout).value_or(v3::RubyLayout::PinyinTop),
                            v3::parseHintMode(settings_.hintMode).value_or(v3::HintMode::Always));
  } else {
    canvas_->setSessionData(gen.text, gen.parts, gen.mode, gen.focus, settings_.highlightFocus,gen.highlightMask);
  }
  if (keyboard_) {
    const auto cpIt = settings_.trackPrefs.find("code");
    const bool shiftGuideOn = (cpIt != settings_.trackPrefs.end()) ? cpIt->second.codeShiftGuide : true;
    keyboard_->setShiftGuideEnabled(shiftGuideOn);
  }
}

void PracticeView::refreshSettings(const core::AppSettings& settings) {
  const bool modeChanged = settings_.mode != settings.mode;
  const bool lenChanged = settings_.len != settings.len;
  const bool targetChanged = settings_.targetAcc != settings.targetAcc;
  const bool hlChanged = settings_.highlightFocus != settings.highlightFocus;
  const bool lookChanged = settings_.lookahead != settings.lookahead;
  const bool paceChanged = settings_.paceOn != settings.paceOn || settings_.paceLock != settings.paceLock;
  const bool paceCaretChanged = settings_.paceCaret != settings.paceCaret;
  const bool wrongCharHintChanged = settings_.wrongCharHint != settings.wrongCharHint;
  // Pins of another track, layout or deck do not touch the round on screen.
  const auto pins = [this](core::AppSettings s) {
    return s.manualFor(core::trainingScope(controller_.currentRecord()), controller_.currentRecord().mode);
  };
  const bool pinsChanged = pins(settings_) != pins(settings);
  const bool heatChanged = settings_.heatMode != settings.heatMode;
  const auto skipsIndent = [](const core::AppSettings& s) {
    const auto it = s.trackPrefs.find("code");
    return it != s.trackPrefs.end() && it->second.codeAutoSkipIndent;
  };
  const bool indentChanged = settings.track == "code" && settings.mode == core::Mode::Custom &&
                             skipsIndent(settings_) != skipsIndent(settings);
  const bool kbChanged = settings_.kbMode != settings.kbMode;
  const bool layoutChanged = settings_.layout != settings.layout;
  const bool trackChanged = settings_.track != settings.track ||
                            settings_.schemeId != settings.schemeId ||
                            settings_.activeBankId != settings.activeBankId || settings_.activeBankHash!=settings.activeBankHash;
  const bool rubyLayoutChanged = settings_.rubyLayout != settings.rubyLayout;
  const bool hintModeChanged = settings_.hintMode != settings.hintMode;
  const bool strengthChanged = settings_.focusStrength != settings.focusStrength;
  auto getSpKeycapHint = [](const core::AppSettings& s) -> std::string {
    const auto it = s.trackPrefs.find("zh");
    return (it != s.trackPrefs.end()) ? it->second.spKeycapHintMode : "always";
  };
  const bool spKeycapHintChanged = getSpKeycapHint(settings_) != getSpKeycapHint(settings);

  settings_ = settings;

  if (canvas_) {
    if (hlChanged) {
      canvas_->setHighlightFocus(settings_.highlightFocus);
    }
    if (lookChanged) {
      canvas_->setLookaheadEnabled(settings_.lookahead);
    }
    if (rubyLayoutChanged && canvas_->isRubyMode()) {
      canvas_->setRubyLayout(v3::parseRubyLayout(settings_.rubyLayout).value_or(v3::RubyLayout::PinyinTop));
    }
    if (hintModeChanged && canvas_->isRubyMode()) {
      canvas_->setHintMode(v3::parseHintMode(settings_.hintMode).value_or(v3::HintMode::Always));
    }
  }
  if (keyboard_) {
    keyboard_->setHeatmapMode(settings_.heatMode);
    const auto cpIt = settings_.trackPrefs.find("code");
    const bool shiftGuideOn = (cpIt != settings_.trackPrefs.end()) ? cpIt->second.codeShiftGuide : true;
    keyboard_->setShiftGuideEnabled(shiftGuideOn);
    // The keyboard belongs to the round on screen. A new round brings its own.
    if (controller_.generated().text.empty()) {
      keyboard_->setLayoutId(settings_.layout);
      syncShuangpinKeyboard();
    } else if (spKeycapHintChanged) {
      syncShuangpinKeyboard(&controller_.generated().scope);
    }
    keyboard_->setDimmed(kbDimmed_);
  }
  updateKeyboardVisibility();
  if (kbChanged || trackChanged || layoutChanged) {
    updateTypingHint();
  }

  // Until the first history snapshot arrives there is nothing meaningful to generate from;
  // refreshHistoryContext() creates the first group with these settings.
  if (!historyContextReady_) {
    return;
  }

  const core::SessionState state = controller_.state();
  const auto& gen = controller_.generated();
  // Focus only matters to the modes that follow it. A drill keeps the words it was made for.
  const bool followsFocus = !gen.drill && (gen.mode == core::Mode::Letter || gen.mode == core::Mode::Bigram);
  if (heatChanged && keyboard_ && stageStack_->currentIndex() == 0) refreshHeatmap();

  if (state == core::SessionState::Running) {
    if (trackChanged) {
      const v3::Track tr = v3::parseTrack(settings_.track).value_or(v3::Track::En);
      showPendingSettingsHint([tr] {
        return L("Switched to %1 — starts with the next round", "已切换为「%1」，将从下一组生效").arg(trackLabel(tr));
      });
    } else if (modeChanged) {
      const core::Mode m = settings_.mode;
      const v3::Track tr = v3::parseTrack(settings_.track).value_or(v3::Track::En);
      showPendingSettingsHint([m, tr] {
        return L("Switched to %1 — starts with the next round", "已切换为「%1」，将从下一组生效").arg(fmt::modeForTrack(m, tr));
      });
    } else if (lenChanged && gen.mode != core::Mode::Test && gen.mode != core::Mode::Custom) {
      const int len = settings_.len;
      const bool chars = v3::capabilities(settings_.track).isChinese || settings_.track == "code", keys = settings_.track == "keys";
      showPendingSettingsHint([len, chars, keys] {
        return L("Round length set to %1 — starts with the next round", "每组长度已改为 %1，将从下一组生效")
            .arg(chars ? charsText(len) : keys ? groupsText(len) : wordsText(len));
      });
    } else if (layoutChanged) {
      const auto id = settings_.layout;
      showPendingSettingsHint([id] { return L("Layout set to %1 — starts with the next round", "键位布局已改为 %1，将从下一组生效").arg(fmt::layout(id)); });
    } else if (pinsChanged && followsFocus) {
      showPendingSettingsHint([] { return L("Pinned focus updated — starts with the next round", "手动专练已更新，将从下一组生效"); });
    } else if (indentChanged) {
      showPendingSettingsHint([] { return L("Indent setting changed — starts with the next round", "缩进设置已更改，将从下一组生效"); });
    } else if (paceChanged && controller_.generated().mode != core::Mode::Test && !gen.drill) {
      showPendingSettingsHint([] { return L("Pacer changed — starts with the next round", "领跑设置已更改，将从下一组生效"); });
    } else if (strengthChanged && followsFocus) {
      showPendingSettingsHint([] { return L("Focus strength changed — starts with the next round", "重点强度已更改，将从下一组生效"); });
    }
    if (paceCaretChanged || wrongCharHintChanged) {
      syncTypingUi();
    } else {
      updateLiveBar();
    }
    return;
  }

  if (modeChanged || lenChanged || layoutChanged || trackChanged ||
      (indentChanged && state == core::SessionState::Ready && !gen.drill)) {
    if (!historyReplay_) {
      startFreshSession(false);
      return;
    }
  }
  // Untouched ready group: regenerate so newly pinned / removed manual focus shows up at once.
  if ((pinsChanged || strengthChanged) && followsFocus && state == core::SessionState::Ready && !historyReplay_) {
    startFreshSession(false);
    return;
  }
  if (paceChanged && state == core::SessionState::Ready && !gen.drill && !historyReplay_) {
    startFreshSession(true);
    return;
  }
  if (targetChanged && stageStack_->currentIndex() == 1 && lastCompletedRecord_ && lastCompletedSummary_) {
    renderResultPanel(*lastCompletedRecord_, *lastCompletedSummary_, /*preserveReplay=*/true);
  }
  updateLiveBar();
}

void PracticeView::refreshHistoryContext(
    const std::vector<core::SessionRecord>& sessions,
    const std::unordered_map<std::string, core::SessionSummary>& summaries,
    const core::AggregateStats& agg,
    const core::ImpactModel& impact) {
  sessions_ = sessions;
  summaries_ = summaries;
  agg_ = agg;
  impact_ = impact;
  historyContextReady_ = true;

  if (keyboard_ && stageStack_->currentIndex() == 0) {
    refreshHeatmap();
  }
  if (historyReplay_) {
    return;  // keep the replayed record on screen; the next group is generated on exit
  }
  if (controller_.generated().text.empty() ||
      (controller_.state() == core::SessionState::Ready &&
       controller_.cursorPos() == 0 &&
       !controller_.generated().drill)) {
    startFreshSession(false);
  } else if (controller_.state() == core::SessionState::Ready) {
    renderStatusBanner();
    updateLiveBar();
  }
}

bool PracticeView::isTimedTestRunning() const {
  return controller_.state() == core::SessionState::Running &&
         controller_.generated().mode == core::Mode::Test;
}

bool PracticeView::advanceToFirstShiftedSymbol() {
  // In Code mode, avoid adjacent duplicate lines in the first 3 visible lines.
  if (controller_.generated().scope.track == "code" && controller_.cursorPos() == 0) {
    auto hasAdjacentDupLines = [](const std::string& t) {
      std::vector<std::string> lines;
      std::size_t start = 0;
      while (start < t.size() && lines.size() < 4) {
        const std::size_t nl = t.find('\n', start);
        if (nl == std::string::npos) {
          lines.push_back(t.substr(start));
          break;
        }
        lines.push_back(t.substr(start, nl - start));
        start = nl + 1;
      }
      for (std::size_t i = 1; i < lines.size(); ++i) {
        if (!lines[i].empty() && lines[i] == lines[i - 1]) return true;
      }
      return false;
    };
    for (int attempt = 0; attempt < 8 && hasAdjacentDupLines(controller_.generated().text); ++attempt) {
      startFreshSession(false);
    }
  }

  const auto& text = controller_.generated().text;
  if (text.empty()) return false;
  auto isTarget = [](char32_t ch) {
    return ch == U'{' || ch == U'(' || ch == U'}' || ch == U')';
  };
  auto isAnyShifted = [](char32_t ch) {
    static const std::u32string shifted = U"~!@#$%^&*()_+{}|:\"<>?ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    return shifted.find(ch) != std::u32string::npos;
  };
  int targetPos = -1;
  for (int i = controller_.cursorPos(); i < static_cast<int>(text.size()); ++i) {
    if (isTarget(static_cast<char32_t>(static_cast<unsigned char>(text[static_cast<size_t>(i)])))) {
      targetPos = i;
      break;
    }
  }
  if (targetPos < 0) {
    for (int i = controller_.cursorPos(); i < static_cast<int>(text.size()); ++i) {
      if (isAnyShifted(static_cast<char32_t>(static_cast<unsigned char>(text[static_cast<size_t>(i)])))) {
        targetPos = i;
        break;
      }
    }
  }
  if (targetPos < 0) return false;
  const int startPos = controller_.cursorPos();
  for (int i = startPos; i < targetPos; ++i) {
    if (i > startPos) QThread::msleep(155);
    controller_.handlePrintableKey(static_cast<char32_t>(static_cast<unsigned char>(text[static_cast<size_t>(i)])),
                                   core::ShiftSide::Unknown);
  }
  syncTypingUi();
  if (canvas_) canvas_->snapCaret();
  return true;
}

void PracticeView::resetReplayUi() {
  replayTimer_->stop();
  replayExpanded_ = false;
  replayCursor_ = 0;
  if (replayControlBar_) {
    replayControlBar_->hide();
  }
  if (replayBrowser_) {
    replayBrowser_->hide();
  }
  if (auto* scroll = dynamic_cast<ResultScrollArea*>(resultScroll_)) scroll->setAnchor(nullptr);
  if (keyboard_) fitReplayRoom(0, 0, 0);
  if (replayToggleBtn_) {
    replayToggleBtn_->setText(L("Keystroke replay", "逐键回放"));
  }
  updateReplayPlayPauseLabel();
}

void PracticeView::startFreshSession(bool sameText) {
  tabArmedAt_ = -1;
  tickTimer_->stop();
  resetReplayUi();
  hidePendingSettingsHint();
  historyReplay_ = false;
  imeComposing_ = false;

  core::GeneratedSession gen;
  core::AppSettings genSettings = settings_;
  const auto codePrefIt = genSettings.trackPrefs.find("code");
  const bool codeSkipIndent =
      (codePrefIt != genSettings.trackPrefs.end()) ? codePrefIt->second.codeAutoSkipIndent : false;
  const auto customText = customTexts_.contains(genSettings.customKey()) ? customTexts_.at(genSettings.customKey())
                                                                         : core::CustomTextRequest{};
  if (genSettings.mode == core::Mode::Custom &&
      core::CustomTextGenerator::prepareForTrack(customText, genSettings.track, codeSkipIndent).size() < 10) {
    genSettings.mode = core::Mode::Letter;  // no usable custom text (yet): keep the user typing
  }
  const v3::Track activeTrack = v3::parseTrack(genSettings.track).value_or(v3::Track::En);
  const core::WordBankRecord* bank = activeWordBank();
  const bool useV3 = (activeTrack != v3::Track::En || bank != nullptr) &&
                     genSettings.mode != core::Mode::Custom && genSettings.mode != core::Mode::Affix;

  if (sameText && !controller_.generated().text.empty() &&
      controller_.generated().mode == genSettings.mode &&
      controller_.generated().layout == genSettings.layout &&
      controller_.generated().scope.track == genSettings.track &&
      controller_.generated().scope.schemeId == genSettings.schemeId) {
    gen = controller_.generated();
  } else if (genSettings.mode == core::Mode::Affix) {
    gen = core::generateAffixRound(static_cast<std::uint32_t>(sharedRng()()), genSettings.len, &impact_, sessions_);
    gen.layout = genSettings.layout;
    gen.scope = {gen.layout, genSettings.track, genSettings.schemeId, {}};
  } else if (activeTrack==v3::Track::Code && genSettings.mode==core::Mode::Custom) {
    gen.layout=genSettings.layout;
    gen.mode=core::Mode::Custom;
    gen.scope={gen.layout,genSettings.track,genSettings.schemeId,{}};
    gen.prepared=core::prepareCodeText(customText.text,
                                       genSettings.prefs("code").codeAutoSkipIndent);
    gen.text=gen.prepared->targetKeys;
    gen.parts.assign(gen.text.size(),'c');
  } else if (useV3) {
    v3::SchemeId scheme = v3::parseSchemeId(genSettings.schemeId).value_or(v3::defaultSchemeForTrack(activeTrack));
    if (!v3::isValidTrackScheme(activeTrack, scheme)) {
      scheme = v3::defaultSchemeForTrack(activeTrack);
    }
    core::ScopeKey scope{
        genSettings.layout,
        std::string(v3::toString(activeTrack)),
        std::string(v3::toString(scheme)),
        (bank && bank->sandbox) ? (bank->hash.empty() ? bank->id : bank->hash) : std::string{}};
    core::TrainingEngineV3 eng(scope);
    for (const auto& s : sessions_) eng.append(s);
    if(syncClock)syncClock(eng);
    core::GenerationV3 req;
    req.scope = scope;
    req.seed = static_cast<std::uint32_t>(sharedRng()());
    req.count=genSettings.len;
    req.mode = genSettings.mode;
    req.strength = genSettings.focusStrength;
    req.focus=genSettings.manualFor(req.mode,scope.partitionId);
    auto snapshot=eng.metrics.impact();
    req.impact=&snapshot;
    req.states=eng.capsules();
    gen=bank?core::generateV3(req,*bank):core::generateV3(req);
    if (gen.prepared && !gen.prepared->targetKeys.empty()) {
      gen.text = gen.prepared->targetKeys;
    }
    gen.layout = genSettings.layout;
    gen.mode = genSettings.mode;
  } else {
    auto generator = core::createSessionGenerator(genSettings.mode, customText);
    core::GeneratorContext ctx{genSettings, sessions_, agg_, impact_, sharedRng(), historyCache_};
    gen = generator->generate(ctx);
  }
  customSaved_ = false;

  std::optional<double> paceWpm;
  if (settings_.paceOn && gen.mode != core::Mode::Test && gen.mode != core::Mode::Custom && !gen.drill) {
    if (settings_.paceLock) {
      paceWpm = static_cast<double>(*settings_.paceLock);
    } else {
      const int autoP = core::AdaptiveEngine::computeAutoPace(gen.mode, settings_, sessions_, summaries_);
      if (autoP > 0) {
        paceWpm = static_cast<double>(autoP);
      }
    }
  }

  controller_.startNewSession(gen, paceWpm);
  targetAcc_ = settings_.targetFor(gen.scope.track);

  canvas_->setImeWarning(bank && !gen.warning.empty() ?
    (gen.bankId?L("Skipped untrainable entries","已跳过无法练习的词条"):
                L("No usable entries. Using the built-in deck.","词库没有可练习的词条，已使用内置词库。")):QString());
  setCapsActive(false);
  syncCapsLockFromSystem();
  canvas_->setLookaheadEnabled(settings_.lookahead);
  applyCanvasForSession(gen);

  stageStack_->setCurrentIndex(0);
  if (keyboard_) {
    keyboard_->setSessionLetterStats(nullptr);
    keyboard_->setHeatmapMode(settings_.heatMode);
    keyboard_->setLayoutId(gen.layout);
    syncShuangpinKeyboard(&gen.scope);
    refreshHeatmap();
    keyboard_->setFocusKeys(gen.focus, gen.mode);
  }
  updateKeyboardVisibility();

  renderStatusBanner();
  syncTypingUi();
  updateTypingHint();
  focusTypingArea();
}

void PracticeView::startDrillForRecord(const core::SessionRecord& record,
                                       const core::SessionSummary& summary) {
  if (record.mode == core::Mode::Affix) return;
  tickTimer_->stop();
  resetReplayUi();
  hidePendingSettingsHint();
  historyReplay_ = false;
  imeComposing_ = false;

  const core::Mode drillMode =
      record.mode == core::Mode::Bigram ? core::Mode::Bigram : core::Mode::Letter;
  core::DrillSessionGenerator drillGen(record, summary, drillMode);
  core::GeneratorContext ctx{settings_, sessions_, agg_, impact_, sharedRng(), historyCache_};
  const auto gen = record.track=="en" && !record.bankId?drillGen.generate(ctx):core::generateDrillV3(record,summary);

  if(gen.text.empty())return;
  controller_.startNewSession(gen, std::nullopt);
  targetAcc_ = settings_.targetFor(gen.scope.track);
  canvas_->setImeWarning(QString());
  setCapsActive(false);
  syncCapsLockFromSystem();
  canvas_->setLookaheadEnabled(settings_.lookahead);
  applyCanvasForSession(gen);

  stageStack_->setCurrentIndex(0);
  if (keyboard_) {
    keyboard_->setSessionLetterStats(nullptr);
    keyboard_->setHeatmapMode(settings_.heatMode);
    keyboard_->setLayoutId(gen.layout);
    syncShuangpinKeyboard(&gen.scope);
    refreshHeatmap();
    keyboard_->setFocusKeys(gen.focus, gen.mode);
  }
  updateKeyboardVisibility();

  renderStatusBanner();
  syncTypingUi();
  focusTypingArea();
}

void PracticeView::replayHistoricalSession(const core::SessionRecord& record) {
  if (record.events.empty()) {
    return;
  }
  // A group in progress is abandoned (restarted with the same text on exit).
  tickTimer_->stop();
  hidePendingSettingsHint();
  historyReplay_ = true;

  const auto sum = core::MetricsEngine::computeSummary(record);
  lastCompletedRecord_ = record;
  lastCompletedSummary_ = sum;
  renderResultPanel(record, sum);
  if (!replayExpanded_) {
    toggleInlineReplay();
  }
  focusTypingArea();
}

void PracticeView::exitHistoryReplay(bool startNext) {
  if (!historyReplay_) {
    return;
  }
  historyReplay_ = false;
  resetReplayUi();
  lastCompletedRecord_.reset();
  lastCompletedSummary_.reset();
  syncShuangpinKeyboard();
  const core::SessionState state = controller_.state();
  if (startNext || state == core::SessionState::Done) {
    startFreshSession(false);
    return;
  }
  // Back to the untouched / interrupted group (a running one restarts on the same text).
  startFreshSession(state == core::SessionState::Running || controller_.cursorPos() > 0 ||
                    controller_.generated().drill);
}

void PracticeView::notifySessionDeleted(const QString& sessionId) {
  if (!lastCompletedRecord_ || QString::fromStdString(lastCompletedRecord_->id) != sessionId) {
    return;
  }
  const bool onResult = stageStack_->currentIndex() == 1;
  resetReplayUi();
  lastCompletedRecord_.reset();
  lastCompletedSummary_.reset();
  if (historyReplay_) {
    historyReplay_ = false;
    startFreshSession(controller_.state() == core::SessionState::Running);
  } else if (onResult || controller_.state() == core::SessionState::Done) {
    startFreshSession(false);
  }
}

void PracticeView::focusTypingArea() {
  setFocus(Qt::OtherFocusReason);
}

bool PracticeView::focusNextPrevChild(bool /*next*/) {
  return false;
}

bool PracticeView::eventFilter(QObject* watched, QEvent* event) {
  if (watched == canvas_ && event->type() == QEvent::MouseButtonPress) {
    focusTypingArea();
    return true;
  }
  if (watched == resultSubLabel_ && event->type() == QEvent::Resize) {
    elideResultSubLabel();
  }
  return QWidget::eventFilter(watched, event);
}

void PracticeView::completeSession() {
  syncTypingUi();  // The final key bypasses the normal per-keystroke refresh.
  auto rec = controller_.finalizeRecord();
  rec.utcOffsetMin = QDateTime::currentDateTime().offsetFromUtc() / 60;
  const auto sum = core::MetricsEngine::computeSummary(rec);
  lastCompletedRecord_ = rec;
  lastCompletedSummary_ = sum;
  customSaved_ = false;
  hidePendingSettingsHint();
  if (rec.mode == core::Mode::Custom) {
    emit customSessionFinished(rec);  // memory only until the user saves it explicitly
  } else {
    emit sessionCompleted(rec);
  }
  renderResultPanel(rec, sum);
}

void PracticeView::keyPressEvent(QKeyEvent* event) {
  if(event->key()==Qt::Key_Shift) {
#ifdef Q_OS_MACOS
    const auto k=event->nativeVirtualKey();
    shiftSide_=k==56?core::ShiftSide::L:k==60?core::ShiftSide::R:core::ShiftSide::Unknown;
#elif defined(Q_OS_WIN)
    const auto sc = event->nativeScanCode();
    if (sc == 42) {
      shiftSide_ = core::ShiftSide::L;
    } else if (sc == 54) {
      shiftSide_ = core::ShiftSide::R;
    } else {
      const auto vk = event->nativeVirtualKey();
      shiftSide_ = vk == 0xA0 ? core::ShiftSide::L
                 : vk == 0xA1 ? core::ShiftSide::R
                              : core::ShiftSide::Unknown;
    }
#endif
  }
  if (event->key() == Qt::Key_Alt) {
    if (keyboard_) keyboard_->setAltRevealActive(true);
    event->accept();
    return;
  }
  if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)) {
    QWidget::keyPressEvent(event);
    return;
  }

  const int key = event->key();

  // Held keys never trigger Esc / Tab / advance, and never type repeats.
  if (event->isAutoRepeat() && key != Qt::Key_CapsLock) {
    event->accept();
    return;
  }

  if (key == Qt::Key_CapsLock) {
    setCapsActive(systemCapsLockOn().value_or(!property("capsActive").toBool()));
    event->accept();
    return;
  }

  // An IME composition owns Space / Backspace / Enter until it commits or is cancelled.
  if (imeComposing_ && (key == Qt::Key_Space || key == Qt::Key_Backspace || key == Qt::Key_Return ||
                        key == Qt::Key_Enter)) {
    showImeWarning();
    event->accept();
    return;
  }

  if (historyReplay_) {
    if (key == Qt::Key_Escape) {
      exitHistoryReplay(false);
    } else if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Tab) {
      exitHistoryReplay(true);
    }
    event->accept();
    return;
  }

  if (key == Qt::Key_Escape) {
    startFreshSession(true);
    event->accept();
    return;
  }

  if (key == Qt::Key_Tab) {
    // Tab is an indent reflex in code. Do not throw away a running round on one press.
    const auto typed = static_cast<int>(controller_.currentRecord().events.size());
    if (controller_.state() == core::SessionState::Running && controller_.currentRecord().track == "code" &&
        tabArmedAt_ != typed) {
      tabArmedAt_ = typed;
      canvas_->setImeWarning(L("Press Tab again for a new round. This round will be discarded.",
                               "再按一次 Tab 换一组，本组进度会丢失。"));
      event->accept();
      return;
    }
    startFreshSession(false);
    event->accept();
    return;
  }

  if (controller_.state() == core::SessionState::Done) {
    if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter) {
      if (controller_.canAdvanceAfterDone()) {
        startFreshSession(false);
      }
      event->accept();
      return;
    }
    QWidget::keyPressEvent(event);
    return;
  }

  if (controller_.state() == core::SessionState::Ready &&
      (key == Qt::Key_Backspace || (key == Qt::Key_Space &&
        (controller_.currentRecord().text.empty() || controller_.currentRecord().text.front()!=' ')))) {
    event->accept();
    return;
  }

  auto handleOutcomeCompletion = [this](const core::KeyPressOutcome& outcome) {
    if (!outcome.finished) {
      syncTypingUi();
      return;
    }
    tickTimer_->stop();
    if (outcome.discardedTooShort) {
      startFreshSession(false);
      canvas_->setImeWarning(L("Fewer than 10 characters — not recorded.", "不足 10 字，未计入记录。"));
    } else {
      completeSession();
    }
  };

  if (key == Qt::Key_Backspace) {
    const auto outcome = controller_.handleBackspace();
    handleOutcomeCompletion(outcome);
    event->accept();
    return;
  }

  const bool code=controller_.currentRecord().track=="code";
  const QString text = code && (key==Qt::Key_Return || key==Qt::Key_Enter)?QStringLiteral("\n"):event->text();
  if (text.size() != 1) {
    QWidget::keyPressEvent(event);
    return;
  }

  const QChar qch = text[0];

  // Non-ASCII character suggests active IME
  if (qch.unicode() > 127) {
    showImeWarning();
    event->accept();
    return;
  }

  const unsigned char uch = static_cast<unsigned char>(qch.unicode());
  if ((uch < 0x20 && !(code && uch==10)) || uch > 0x7E) {
    event->accept();
    return;
  }
  const char ch = static_cast<char>(uch);

  const bool shiftHeld = (event->modifiers() & Qt::ShiftModifier) != 0;
  if (const auto caps = systemCapsLockOn()) {
    // Windows: trust the real toggle state instead of inferring it from letter case.
    if (*caps != property("capsActive").toBool()) setCapsActive(*caps);
    if (*caps && ((ch >= 'A' && ch <= 'Z' && !shiftHeld) || ch == ' ' || (ch >= 'a' && ch <= 'z' && shiftHeld))) {
      canvas_->setCapsLockWarning(true);
      event->accept();
      return;
    }
  } else {
    // Detect CapsLock via uppercase ASCII with Shift NOT pressed
    if (ch >= 'A' && ch <= 'Z' && !shiftHeld) {
      setCapsActive(true);
      canvas_->setCapsLockWarning(true);
      event->accept();
      return;
    }

    // While CapsLock warning is active, block space or shifted-lowercase letters;
    // unshifted lowercase clears CapsLock state.
    if (property("capsActive").toBool()) {
      if (ch == ' ' || (ch >= 'a' && ch <= 'z' && shiftHeld)) {
        canvas_->setCapsLockWarning(true);
        event->accept();
        return;
      }
      if (ch >= 'a' && ch <= 'z' && !shiftHeld) setCapsActive(false);
    }
  }

  canvas_->setImeWarning(QString());

  const auto outcome = controller_.handlePrintableKey(static_cast<unsigned char>(ch),code && shiftHeld?std::optional(shiftSide_):std::nullopt);
  if (controller_.state() == core::SessionState::Running && !tickTimer_->isActive()) {
    tickTimer_->start();
  }

  if (outcome.accepted) {
    if (keyboard_) {
      keyboard_->flashKey(static_cast<unsigned char>(ch), outcome.correct);
      keyboard_->notifyShuangpinKeyActivity();
    }
    if (!outcome.correct) {
      canvas_->triggerErrorShake();
    }
  }

  handleOutcomeCompletion(outcome);
  event->accept();
}

void PracticeView::keyReleaseEvent(QKeyEvent* event) {
  if(event->key()==Qt::Key_Shift) shiftSide_=core::ShiftSide::Unknown;
  if (event->key() == Qt::Key_Alt) {
    if (keyboard_) keyboard_->setAltRevealActive(false);
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_CapsLock) {
    // macOS delivers press = on, release = off for the Caps Lock toggle.
    setCapsActive(systemCapsLockOn().value_or(false));
  }
  QWidget::keyReleaseEvent(event);
}

void PracticeView::inputMethodEvent(QInputMethodEvent* event) {
  imeComposing_ = !event->preeditString().isEmpty();
  if (imeComposing_) {
    showImeWarning();
    event->accept();
    return;
  }
  const QString committed = event->commitString();
  if (!committed.isEmpty()) {
    bool hasNonAscii = false;
    for (QChar c : committed) {
      if (c.unicode() > 127) {
        hasNonAscii = true;
        break;
      }
    }
    if (hasNonAscii) {
      showImeWarning();
    }
  }
  event->accept();
}

void PracticeView::syncTypingUi() {
  const auto& gen = controller_.generated();
  const bool running = (controller_.state() == core::SessionState::Running);
  const auto& record = controller_.currentRecord();
  const bool paceEnabled = settings_.paceCaret && record.pace.has_value();
  // Backspace preserves the scored mistake, but dismisses the typed glyph. Reading the
  // latest event also restores the hint immediately when it is re-enabled mid-round.
  QString mistake;
  if (running && settings_.wrongCharHint && controller_.lastKeyWrong() &&
      !record.events.empty() && !record.events.back().isBackspace) {
    const auto typed = record.events.back().typed;
    mistake = typed == U' ' ? QStringLiteral("␣") : fmt::visibleChar(typed);
  }

  if (canvas_->isRubyMode()) {
    char32_t wrongCh = 0;
    if (running && settings_.wrongCharHint && controller_.lastKeyWrong() &&
        !record.events.empty() && !record.events.back().isBackspace) {
      wrongCh = record.events.back().typed;
    }
    canvas_->setRubyFirstTryMarks(controller_.firstTryMarks());
    canvas_->setRubyProgress(controller_.cursorPos(),
                             paceEnabled ? controller_.paceVisualPosition() : -1.0,
                             controller_.lastKeyWrong(),
                             wrongCh);
  } else {
    canvas_->updateProgress(controller_.cursorPos(),
                            controller_.firstTryMarks(),
                            controller_.lastKeyWrong(),
                            mistake,
                            paceEnabled,
                            running);
  }

  if (keyboard_ && controller_.state() != core::SessionState::Done) {
    const int pos = controller_.cursorPos();
    if (pos >= 0 && pos < static_cast<int>(gen.text.size())) {
      keyboard_->setNextExpectedKey(gen.text[static_cast<size_t>(pos)]);
    } else {
      keyboard_->setNextExpectedKey(std::nullopt);
    }
  }

  updateLiveBar();
  if (controller_.state() != lastHintState_) updateTypingHint();
}

void PracticeView::updateLiveBar() {
  if (!liveStatsLabel_) {
    return;
  }
  if (controller_.state() == core::SessionState::Done) {
    liveStatsLabel_->clear();
    return;
  }

  const auto& pal = ThemeManager::instance().palette();
  const auto& rec = controller_.currentRecord();
  const auto& gen = controller_.generated();

  // Code rounds have no pacer target: its settings are hidden there, so the header stays quiet too.
  const bool isCode = v3::parseTrack(gen.scope.track).value_or(v3::Track::En) == v3::Track::Code;
  QString paceTxt;
  if (rec.pace && !isCode) {
    paceTxt = QStringLiteral("%1 %2 WPM%3")
                  .arg(T("metric.pacer"))
                  .arg(std::round(*rec.pace), 0, 'f', 0)
                  .arg(settings_.paceLock ? L(" (locked)", "（锁定）") : QString());
  }

  if (controller_.state() == core::SessionState::Ready) {
    if (gen.mode == core::Mode::Test) {
      liveStatsLabel_->setText(QStringLiteral("60s"));
    } else if (!paceTxt.isEmpty()) {
      liveStatsLabel_->setText(paceTxt);
    } else {
      liveStatsLabel_->clear();
    }
    return;
  }

  const auto lm = controller_.liveMetrics();
  const int validKeys = controller_.cursorPos();
  double elapsedMs = 0.0;
  if (rec.events.size() >= 2) {
    elapsedMs = rec.events.back().tsMs - rec.events.front().tsMs;
  }
  const bool speedReady = validKeys >= 3 && elapsedMs >= 300.0;
  QStringList parts;
  if (gen.mode == core::Mode::Test) {
    parts.push_back(QStringLiteral("<b style='color:%1'>%2s</b>")
                        .arg((lm.remainingSec <= 10 ? pal.accentText : pal.text).name())
                        .arg(lm.remainingSec));
  }
  if (lm.speedUnit == v3::SpeedUnit::CpmHanzi) {
    const QString unit = L("CPM", "字/分");
    if (speedReady) {
      const double cpm = std::clamp(lm.speed, 0.0, 1500.0);
      parts.push_back(QStringLiteral("<b>%1</b> %2").arg(std::round(cpm), 0, 'f', 0).arg(unit));
    } else {
      parts.push_back(QStringLiteral("<b>—</b> %1").arg(unit));
    }
  } else if (lm.speedUnit == v3::SpeedUnit::CpmChars) {
    const QString unit = L("CPM", "字符/分");
    if (speedReady) {
      const double cpm = std::clamp(lm.speed, 0.0, 1500.0);
      parts.push_back(QStringLiteral("<b>%1</b> %2").arg(std::round(cpm), 0, 'f', 0).arg(unit));
    } else {
      parts.push_back(QStringLiteral("<b>—</b> %1").arg(unit));
    }
  } else {
    if (speedReady) {
      const double wpm = std::clamp(lm.wpm, 0.0, 300.0);
      parts.push_back(QStringLiteral("<b>%1</b> WPM").arg(std::round(wpm), 0, 'f', 0));
    } else {
      parts.push_back(QStringLiteral("<b>—</b> WPM"));
    }
  }
  parts.push_back(QStringLiteral("%1").arg(pctStr(lm.acc)));
  parts.push_back(L("streak %1", "连对 %1").arg(lm.streak));

  if (!paceTxt.isEmpty()) {
    parts.push_back(paceTxt);
  }
  if (lm.paceDeltaChars && !isCode) {
    const int d = *lm.paceDeltaChars;
    const QColor col = d >= 0 ? pal.ok : pal.err;
    const QString label = d >= 0 ? L("%1 ahead", "领先 %1 字").arg(d) : L("%1 behind", "落后 %1 字").arg(-d);
    parts.push_back(QStringLiteral("<span style='color:%1;font-weight:600;'>%2</span>")
                        .arg(col.name(), label));
  }

  liveStatsLabel_->setText(parts.join(QStringLiteral(" · ")));
}

void PracticeView::renderStatusBanner() {
  const auto& pal = ThemeManager::instance().palette();
  const auto& gen = controller_.generated();

  // Clear existing focus chips
  if (auto* layout = focusChipBar_->layout()) {
    while (QLayoutItem* item = layout->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->setParent(nullptr);
        w->deleteLater();
      }
      delete item;
    }
  }
  if (backToAutoBtn_) {
    backToAutoBtn_->setVisible(!historyReplay_ && gen.manual && !gen.drill &&
                               (gen.mode == core::Mode::Letter || gen.mode == core::Mode::Bigram));
  }
  if (editTextBtn_) editTextBtn_->setVisible(!historyReplay_ && gen.mode == core::Mode::Custom);
  if (calibrationBar_) calibrationBar_->hide();
  auto setStatusPill = [this, &pal](const QString& text, bool warmAccent = false) {
    if (!statusBadgePill_) return;
    if (text.isEmpty()) {
      statusBadgePill_->hide();
      return;
    }
    const QColor bg = warmAccent ? ThemeManager::blendOver(pal.accentSoft, pal.surface) : pal.pill;
    const QColor fg = warmAccent ? pal.text : pal.text2;
    const QColor bd = warmAccent ? ThemeManager::blendOver(pal.accentSoft, pal.border) : pal.hair;
    statusBadgePill_->setStyleSheet(
        QStringLiteral("QLabel#statusBadgePill { background: %1; color: %2; border: 1px solid %3; "
                       "border-radius: 9px; padding: 1px 8px; font-size: 11px; font-weight: 500; }")
            .arg(bg.name(), fg.name(), bd.name()));
    statusBadgePill_->setText(text);
    statusBadgePill_->show();
  };
  setStatusPill(QString());

  if (historyReplay_ && lastCompletedRecord_) {
    const auto& hr = *lastCompletedRecord_;
    statusLabel_->setText(
        QStringLiteral("<b>%1</b> · %2 · %3%4")
            .arg(L("History replay", "历史回放"),
                 QDateTime::fromMSecsSinceEpoch(hr.startedAtMs).toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                 fmt::mode(hr.mode), hr.drill ? L(" (drill)", "（错词加练）") : QString()));
    return;
  }

  const v3::Track genTrack = v3::parseTrack(gen.scope.track).value_or(v3::Track::En);
  const QString modeName = fmt::modeForTrack(gen.mode, genTrack);
  const bool isSandbox = !gen.scope.partitionId.empty();
  if (gen.mode == core::Mode::Custom) {
    statusLabel_->setText(QStringLiteral("<b>%1</b> · %2")
                              .arg(modeName, charsText(static_cast<long long>(gen.text.size()))));
    setStatusPill(L("memory only", "仅内存"), true);
  } else if (gen.drill) {
    const QString detail = gen.drillWords.empty()
                               ? L("weak-spot boost", "弱点强化")
                               : (genTrack == v3::Track::Keys ? L("%1 missed or slow groups", "含 %1 串错慢字母")
                                                              : L("%1 missed or slow words", "含 %1 个错慢词")).arg(gen.drillWords.size());
    statusLabel_->setText(QStringLiteral("<b>%1</b> · %2").arg(T("mode.drill"), detail));
    setStatusPill(L("not in baseline", "不计入基线对比"), true);
  } else if (gen.mode == core::Mode::Test) {
    statusLabel_->setText(QStringLiteral("<b>%1</b> · %2")
                              .arg(modeName,
                                   genTrack == v3::Track::Code ? L("Code benchmark", "编程标准测试")
                                   : genTrack == v3::Track::En ? L("360 most common words", "最常用 360 词")
                                   : genTrack == v3::Track::Keys ? L("all keys in turn", "26 个键轮流出现")
                                                               : L("Standard Chinese benchmark", "中文常用词标准测试")));
    if (isSandbox) setStatusPill(T("sandbox.badge"), false);
  } else if (gen.cold) {
    const int current = std::min(calibrationRoundsDone(currentScope()) + 1, core::kColdSessions);
    if (calibrationBar_) {
      calibrationBar_->setProperty("done", current);
      calibrationBar_->setProperty("total", core::kColdSessions);
      calibrationBar_->show();
      calibrationBar_->update();
    }
    const QString coldDesc =
        (genTrack == v3::Track::Code)
            ? L("common code snippets to learn your hands", "先用高频代码片段了解你的手感")
        : genTrack == v3::Track::Keys
            ? L("all 26 keys in turn to learn your hands", "先把 26 个键轮流打一遍")
            : L("common words to learn your hands", "先用常用词了解你的手感");
    statusLabel_->setText(QStringLiteral("<b>%1</b> · %2").arg(L("Calibrating", "校准中"), coldDesc));
    if (isSandbox) setStatusPill(T("sandbox.badge"), false);
    statusLabel_->setToolTip(L("Round %1 of %2 — after three rounds WeakKey reveals your weakest keys.",
                               "第 %1 / %2 组——3 组后揭晓你最拖后腿的按键。").arg(current).arg(core::kColdSessions));
    return;
  } else if (!gen.focus.empty()) {
    statusLabel_->setText(
        QStringLiteral("<b>%1</b> · %2%3")
            .arg(modeName, gen.mode == core::Mode::Affix ? L("this round", "本组") : L("focus", "本组重点"),
                 gen.manual ? QStringLiteral(" <span style='color:%1;font-size:11px;'>(%2)</span>")
                                  .arg(pal.textMuted.name(), T("focus.manual"))
                            : QString()));
    if (isSandbox) setStatusPill(T("sandbox.badge"), false);
    auto* layout = qobject_cast<QHBoxLayout*>(focusChipBar_->layout());
    const bool isLetter = (gen.mode == core::Mode::Letter);
    for (const auto& f : gen.focus) {
      const QString fq = QString::fromStdString(f);
      const QString label = fmt::v3UnitLabel(f,genTrack);
      auto* pill = new QPushButton(label, focusChipBar_);
      pill->setCursor(Qt::PointingHandCursor);
      pill->setFocusPolicy(Qt::NoFocus);
      pill->setMaximumHeight(24);
      pill->setFont(ThemeManager::monoFont(12, QFont::Bold));
      pill->setProperty("variant", QStringLiteral("chip"));
      repolishWidget(pill);
      if (auto wit = gen.why.find(f); wit != gen.why.end()) {
        const QString why = fmt::focusExplanation(wit->second);
        pill->setToolTip(why.isEmpty() ? QString() : QStringLiteral("%1 — %2").arg(label, why));
      }
      if (gen.mode == core::Mode::Affix) pill->setEnabled(false);  // An affix has no page of its own.
      connect(pill, &QPushButton::clicked, this, [this, isLetter, fq,scope=gen.scope]() {
        if(scope.track!="en" || !scope.partitionId.empty())emit openUnitRequested(fq,scope);
        else emit openDetailRequested(isLetter, fq, core::trainingScope(controller_.currentRecord()));
      });
      if (layout) {
        layout->addWidget(pill);
      }
    }
  } else {
    QStringList idleParts;
    if (gen.idle) {
      const QString sep = L(", ", "、");
      if (!gen.idle->done.empty()) {
        QStringList d;
        for (const auto& x : gen.idle->done) d.push_back(fmt::v3UnitLabel(x));
        idleParts.push_back(L("%1 just graduated", "%1 刚攻破").arg(d.join(sep)));
      }
      if (!gen.idle->rest.empty()) {
        QStringList r;
        for (const auto& x : gen.idle->rest) r.push_back(fmt::v3UnitLabel(x));
        idleParts.push_back(L("%1 resting", "%1 在休息").arg(r.join(sep)));
      }
    }
    if (!idleParts.isEmpty()) {
      statusLabel_->setText(QStringLiteral("<b>%1</b> · %2")
                                .arg(modeName, (genTrack == v3::Track::Keys
                                                   ? L("no focus this round (%1) — all keys in turn", "本组没有重点（%1），26 个键轮流练")
                                                   : L("no focus this round (%1) — common words only", "本组没有重点（%1），全是常用词"))
                                                   .arg(idleParts.join(L("; ", "，")))));
    } else {
      statusLabel_->setText(QStringLiteral("<b>%1</b> · %2").arg(
          modeName, genTrack == v3::Track::Keys ? L("no clear weak key yet — all keys in turn", "还没找到明显的弱键，这组 26 个键轮流练")
          : gen.mode == core::Mode::Letter ? L("no clear weak letter yet — common words", "还没找到明显的弱字母，这组用常用词")
                                                   : L("no clear weak bigram yet — common words", "还没找到明显的弱组合，这组用常用词")));
    }
  }
  statusLabel_->setToolTip(QString());
}

void PracticeView::renderRevealCard(const core::SessionRecord& rec) {
  if (!revealCard_) return;
  // Exactly the round that completes calibration (and only while it is the latest result).
  const bool reveal = !historyReplay_ && rec.cold && core::trainingPolicy(rec).contributesColdStart &&
                      calibrationRoundsDone(core::trainingScope(rec)) == core::kColdSessions;
  if (!reveal) {
    revealCard_->hide();
    return;
  }
  struct Item { std::string key; double excess; };
  std::vector<Item> items;
  const auto scope = core::trainingScope(rec);
  const bool own = rec.track != "en" || rec.source == "sandbox";
  const bool letters = own ? rec.mode != core::Mode::Bigram : true;
  if (own) {
    core::TrainingEngineV3 eng(scope);
    for (const auto& s : sessions_) eng.append(s);
    const auto impact = eng.metrics.impact();
    for (const auto& k : core::selectFocusV3Filtered(impact, eng.capsules(), letters ? core::Mode::Letter : core::Mode::Bigram)) {
      const auto& u = impact.units.at(k);
      items.push_back({k, std::max(0.0, u.latencyDeltaMs) + u.errorCostMs});
    }
  } else {
    for (const auto& r : core::AdaptiveEngine::rankImpact(core::Mode::Letter,
             rec.layout == settings_.layout ? impact_ : core::MetricsEngine::computeImpact(sessions_, rec.layout))) items.push_back({r.key, r.excess});
  }
  if (items.size() > 3) items.resize(3);

  auto* row = static_cast<QHBoxLayout*>(revealKeys_->layout());
  while (QLayoutItem* old = row->takeAt(0)) {
    if (QWidget* w = old->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete old;
  }
  for (const auto& item : items) {
    const QString key = QString::fromStdString(item.key);
    auto* cap = new QPushButton(fmt::v3UnitLabel(item.key, v3::parseTrack(scope.track).value_or(v3::Track::En)), revealKeys_);
    cap->setObjectName(QStringLiteral("revealKey"));
    cap->setCursor(Qt::PointingHandCursor);
    cap->setFocusPolicy(Qt::NoFocus);
    connect(cap, &QPushButton::clicked, this, [this, key, scope, own, letters]() {
      if (own) emit openUnitRequested(key, scope);
      else emit openDetailRequested(letters, key, scope);
    });
    auto* cost = new QLabel(QStringLiteral("+%1 ms").arg(std::round(item.excess), 0, 'f', 0), revealKeys_);
    cost->setObjectName(QStringLiteral("revealCost"));
    row->addWidget(cap);
    row->addWidget(cost);
  }
  revealKeys_->setVisible(!items.empty());
  revealTitle_->setText(items.empty() ? L("Calibration done", "校准完成")
                                      : L("Calibration done. Start with these", "校准完成，先练这几个"));
  revealBody_->setText(items.empty()
      ? L("No clear weak key stood out yet. Keep going and WeakKey will keep looking.",
          "暂时没有明显的弱键。继续练，WeakKey 会接着找。")
      : L("How much slower they are than your similar keys, errors included. The next round focuses on them.",
          "数字表示比你打同类按键慢多少，出错也折算在内。下一组会重点练它们。"));
  revealCard_->show();
}

void PracticeView::renderResultPanel(const core::SessionRecord& rec,
                                     const core::SessionSummary& sum,
                                     bool preserveReplay) {
  const auto& pal = ThemeManager::instance().palette();
  const bool isKeysTrack = rec.track == "keys";
  // The history aggregate leaves out letter groups and isolated decks. This page is about one round.
  auto plain = isKeysTrack || (rec.track == "en" && rec.source == "sandbox") ? core::asPlainRounds(std::span(&rec, 1))
                                                                         : std::vector{rec};
  if (rec.mode == core::Mode::Affix) plain.front().mode = core::Mode::Letter;
  auto one = core::MetricsEngine::aggregate(plain);
  const auto base=rec.track=="code"?core::computeTrackBaseStats(std::span(&rec,1)):core::TrackBaseStats{};
  if(rec.track=="code")one.confusions=base.confusions;
  const auto layoutId = rec.layout;

  const int targetAcc = rec.id == controller_.currentRecord().id ? targetAcc_ : settings_.targetFor(rec.track);
  const bool accOk = core::isAccOk(sum.acc, targetAcc);
  const bool accHigh = core::accTenths(sum.acc) >= (targetAcc + 1) * 10;

  const std::string recTrack = rec.track.empty() ? "en" : rec.track;
  const v3::Track recTr = v3::parseTrack(recTrack).value_or(v3::Track::En);
  const bool isZhTrack = v3::capabilities(recTrack).isChinese;
  const bool isCodeTrack = (recTr == v3::Track::Code);
  const bool isZhRec = v3::capabilities(recTrack).speedUnit != v3::SpeedUnit::Wpm;
  const double curSpeed = isZhRec ? computeChineseCpm(rec, sum) : sum.wpm;
  const auto cpIt = settings_.trackPrefs.find("code");
  const bool codeSameHandWarnOn = (cpIt != settings_.trackPrefs.end()) ? cpIt->second.codeSameHandWarn : true;

  // Code-specific per-session metrics (symbol accuracy, Shift/bracket errors, same-hand Shift ratio)
  int codeSymAttempts = 0;
  int codeSymOk = 0;
  const int codeMissingShift=base.shiftMissed,codeExtraShift=base.shiftExtra,codeBracketMismatch=base.bracketMismatch;
  const int codeShiftedKnown=base.leftShift+base.rightShift,codeSameHandShiftCount=base.sameHandShift;
  struct SymLat { double sum = 0.0; int n = 0; };
  std::map<char, SymLat> codeSymLat;
  if (isCodeTrack) {
    for (const auto& ev : rec.events) {
      if (ev.isBackspace) continue;
      const unsigned char uc = static_cast<unsigned char>(ev.target);
      const bool isSym = uc>32 && uc<=126 && !std::isalpha(uc);
      if (ev.firstTry && isSym) {
        ++codeSymAttempts;
        if (ev.ok) ++codeSymOk;
      }
      if (ev.ok && ev.firstTry && isSym && ev.latMs && *ev.latMs > 0.0 && *ev.latMs < core::kLatencyCapMs) {
        auto& sl = codeSymLat[ev.target];
        sl.sum += *ev.latMs;
        ++sl.n;
      }
    }
  }

  // Recent-5 baseline delta (same track & mode, non-drill, prior to this session)
  struct PriorEntry {
    double speed = 0.0;
    double acc = 0.0;
  };
  std::vector<PriorEntry> prior;
  std::optional<double> bestTestSpeed;
  if (!rec.drill) {
    for (const auto& s : sessions_) {
      const std::string sTrack = s.track.empty() ? "en" : s.track;
      if (s.drill || s.id == rec.id || s.mode != rec.mode || sTrack != recTrack || core::trainingScope(s)!=core::trainingScope(rec) || s.startedAtMs > rec.startedAtMs) {
        continue;
      }
      if (auto it = summaries_.find(s.id); it != summaries_.end()) {
        const double sp = isZhRec ? computeChineseCpm(s, it->second) : it->second.wpm;
        prior.push_back({sp, it->second.acc});
        if (rec.mode == core::Mode::Test) bestTestSpeed = std::max(bestTestSpeed.value_or(0.0), sp);
      }
    }
  }
  QString deltaWpmHtml;
  QString deltaAccHtml;
  if (prior.size() >= 2) {
    const size_t n = std::min<size_t>(5, prior.size());
    double sumW = 0.0;
    double sumA = 0.0;
    for (size_t i = prior.size() - n; i < prior.size(); ++i) {
      sumW += prior[i].speed;
      sumA += prior[i].acc;
    }
    const double dW = curSpeed - sumW / static_cast<double>(n);
    const double dA = (sum.acc - sumA / static_cast<double>(n)) * 100.0;
    const QColor cW = dW > 2.0 ? pal.ok : (dW < -2.0 ? pal.err : pal.textMuted);
    const QColor cA = dA > 0.5 ? pal.ok : (dA < -0.5 ? pal.err : pal.textMuted);
    deltaWpmHtml = QStringLiteral("<span style='color:%1;'>%2</span>")
                       .arg(cW.name(), L("%1 vs last %2", "比近 %2 组 %1").arg(signedDelta(dW)).arg(n));
    deltaAccHtml = QStringLiteral("<span style='color:%1;'>%2</span>")
                       .arg(cA.name(), L("%1 pts vs last %2", "比近 %2 组 %1 百分点").arg(signedDelta(dA)).arg(n));
  }
  // 60 s test: personal best comparison (isolated by track).
  if (rec.mode == core::Mode::Test && !rec.drill) {
    QString pb;
    if (!bestTestSpeed) {
      pb = QStringLiteral("<span style='color:%1;font-weight:600;'>%2</span>").arg(pal.ok.name(), L("First 60s test", "首次标准测试"));
    } else if (curSpeed > *bestTestSpeed + 0.05) {
      pb = QStringLiteral("<span style='color:%1;font-weight:600;'>%2</span>")
               .arg(pal.ok.name(), L("New personal best! (was %1)", "刷新个人最佳！（原 %1）").arg(std::round(*bestTestSpeed), 0, 'f', 0));
    } else {
      pb = QStringLiteral("<span style='color:%1;'>%2</span>")
               .arg(pal.textMuted.name(), L("Personal best %1 (%2)", "个人最佳 %1（%2）")
                                              .arg(std::round(*bestTestSpeed), 0, 'f', 0)
                                              .arg(signedDelta(curSpeed - *bestTestSpeed)));
    }
    deltaWpmHtml = deltaWpmHtml.isEmpty() ? pb : deltaWpmHtml + QStringLiteral(" · ") + pb;
  }

  // Advice cards (plain text, at most 2 lines; the accuracy figure already sits on its own tile).
  struct AdviceCard {
    QString title;
    QString headline;
    QString desc;
  };
  std::vector<AdviceCard> advice;
  const QString nextTitle = L("Next round", "下一组");
  if (rec.pace && settings_.paceOn && !rec.drill) {
    const int nextP = settings_.paceLock
                          ? *settings_.paceLock
                          : core::AdaptiveEngine::computeAutoPace(rec.mode, settings_, sessions_, summaries_);
    QString paceDesc;
    if (rec.paceKeep) {
      paceDesc = L("%1% of characters kept up with the pacer", "有 %1% 的字是跟上领跑时打完的")
                     .arg(std::round(*rec.paceKeep * 100.0), 0, 'f', 0);
    } else {
      paceDesc = settings_.paceLock ? L("Locked in settings", "已在设置中锁定")
                                    : L("Follows your recent speed", "按最近几组的速度自动调整");
    }
    if (!accOk) {
      paceDesc += L(" · get every key right first", " · 先保证每个键都打对");
    }
    advice.push_back({nextTitle,
                      settings_.paceLock ? L("Pacer locked at %1 WPM", "领跑锁定 %1 WPM").arg(nextP)
                                         : L("Pacer %1 → %2 WPM", "领跑 %1 → %2 WPM")
                                               .arg(std::round(*rec.pace), 0, 'f', 0)
                                               .arg(nextP),
                      paceDesc});
  } else if (!accOk) {
    advice.push_back({nextTitle, L("Slow down a little", "放慢一点"),
                      L("Get every key right first, then speed up", "先保证每个键都打对，再提速")});
  } else if (accHigh) {
    advice.push_back({nextTitle, L("Push the speed a bit", "稍微提速"),
                      L("Accuracy has room to spare — try a slightly faster rhythm", "准确率有余量，可以把节奏稍微加快")});
  } else {
    advice.push_back({nextTitle, L("Hold this pace", "保持速度"),
                      L("Right on target — keep this rhythm steady", "刚好达标，先把这个节奏稳住")});
  }

  // Primary error kind (track-aware)
  std::vector<std::pair<core::ErrorKind, int>> kinds(sum.kinds.begin(), sum.kinds.end());
  std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  int totalFirstErr = 0;
  for (const auto& [k, c] : kinds) totalFirstErr += c;
  const QString mainErrTitle = L("Main slip", "主要错误");
  if (isCodeTrack) {
    const int codeShiftErrs = codeMissingShift + codeExtraShift;
    if (codeShiftErrs >= 2 || codeBracketMismatch >= 2) {
      if (codeShiftErrs >= codeBracketMismatch) {
        advice.push_back({mainErrTitle,
                          codeMissingShift >= codeExtraShift ? L("Missing Shift", "漏按 Shift")
                                                             : L("Extra Shift", "多按 Shift"),
                          L("%1 Shift slips · use opposite-hand Shift so symbols stay crisp.",
                            "共 %1 次 Shift 失误 · 建议采用异手 Shift 保持符号击键稳定。").arg(codeShiftErrs)});
      } else {
        advice.push_back({mainErrTitle, L("Bracket mismatch", "括号错配"),
                          L("%1 bracket errors · anchor pinky reach on () [] {} before speeding up.",
                            "共 %1 次括号误击 · 提速前先稳住小指在 () [] {} 的落点。").arg(codeBracketMismatch)});
      }
    } else if (!kinds.empty() && totalFirstErr >= 3) {
      const QString share = (kinds[0].second == totalFirstErr)
                                ? L("All %1 misses were this kind. ", "%1 处出错全是这一类。").arg(totalFirstErr)
                                : L("%2 of %1 misses. ", "%1 处出错里占 %2 处。").arg(totalFirstErr).arg(kinds[0].second);
      advice.push_back({mainErrTitle, fmt::errorKind(kinds[0].first), share + fmt::errorKindTip(kinds[0].first)});
    } else {
      advice.push_back({mainErrTitle,
                        totalFirstErr > 0 ? L("Barely any", "几乎没错") : L("No misses", "没有出错"),
                        totalFirstErr > 0 ? L("Only %1 this round — too few to classify", "本组只错了 %1 处，暂不归类").arg(totalFirstErr)
                                          : L("Keep it up", "保持住")});
    }
    if (codeSameHandWarnOn && codeShiftedKnown >= 3) {
      const double sameRatio = static_cast<double>(codeSameHandShiftCount) / static_cast<double>(codeShiftedKnown);
      advice.push_back({L("Shift posture", "Shift 手法"),
                        pctStr(sameRatio),
                        sameRatio > 0.25
                            ? L("Same-hand Shift %1 (%2/%3) — switch to opposite-hand Shift.",
                                "同手 Shift 占 %1（%2/%3）— 建议改用异手 Shift 降低手腕负担。")
                                  .arg(pctStr(sameRatio)).arg(codeSameHandShiftCount).arg(codeShiftedKnown)
                            : L("Same-hand Shift %1 (%2/%3) — solid opposite-hand habit.",
                                "同手 Shift 仅 %1（%2/%3）— 异手 Shift 习惯很好。")
                                  .arg(pctStr(sameRatio)).arg(codeSameHandShiftCount).arg(codeShiftedKnown)});
    }
  } else if (isZhTrack) {
    if (!kinds.empty() && totalFirstErr >= 3) {
      const QString share = (kinds[0].second == totalFirstErr)
                                ? L("All %1 misses were this kind. ", "%1 处出错全是这一类。").arg(totalFirstErr)
                                : L("%2 of %1 misses. ", "%1 处出错里占 %2 处。").arg(totalFirstErr).arg(kinds[0].second);
      advice.push_back({mainErrTitle, fmt::errorKind(kinds[0].first), share + fmt::errorKindTip(kinds[0].first)});
    } else {
      advice.push_back({mainErrTitle,
                        totalFirstErr > 0 ? L("Barely any", "几乎没错") : L("No misses", "没有出错"),
                        totalFirstErr > 0 ? L("Only %1 this round — too few to classify", "本组只错了 %1 处，暂不归类").arg(totalFirstErr)
                                          : L("Keep it up", "保持住")});
    }
    const double kpcAdv = computeKeysPerChar(rec, sum);
    const int doneHanzi = core::completedUnits(rec);
    advice.push_back({L("Code length & rhythm", "码长与停顿"),
                      kpcAdv > 0.0 ? L("%1 keys/char", "%1 码/字").arg(kpcAdv, 0, 'f', 2)
                                   : L("%1 pauses", "%1 次停顿").arg(sum.hesitations),
                      L("Completed %1 hanzi · %2 pauses · rhythm IQR %3%.",
                        "完成 %1 个汉字 · 明显停顿 %2 次 · 节奏波动 %3%。")
                          .arg(doneHanzi)
                          .arg(sum.hesitations)
                          .arg(std::round(sum.rhythmIqr * 100.0), 0, 'f', 0)});
  } else {
    if (!kinds.empty() && totalFirstErr >= 3) {
      const QString share = (kinds[0].second == totalFirstErr)
                                ? L("All %1 misses were this kind. ", "%1 处出错全是这一类。").arg(totalFirstErr)
                                : L("%2 of %1 misses. ", "%1 处出错里占 %2 处。").arg(totalFirstErr).arg(kinds[0].second);
      advice.push_back({mainErrTitle, fmt::errorKind(kinds[0].first), share + fmt::errorKindTip(kinds[0].first)});
    } else {
      advice.push_back({mainErrTitle,
                        totalFirstErr > 0 ? L("Barely any", "几乎没错") : L("No misses", "没有出错"),
                        totalFirstErr > 0 ? L("Only %1 this round — too few to classify", "本组只错了 %1 处，暂不归类").arg(totalFirstErr)
                                          : L("Keep it up", "保持住")});
    }

    if (sum.startLat && sum.inLat && sum.startN >= 10) {
      const double gap = *sum.startLat - *sum.inLat;
      advice.push_back(
          {isKeysTrack ? L("Group starts", "串首停顿") : T("metric.word_initial"),
           gap > 40.0 ? QStringLiteral("+%1 ms").arg(std::round(gap), 0, 'f', 0) : L("Not noticeable", "不明显"),
           (isKeysTrack ? L("Group starts %1 ms, inside %2 ms. %3", "串首字母 %1 ms，串内 %2 ms。%3")
                        : L("Word starts %1 ms, in-word %2 ms. %3", "词首字母 %1 ms，词内 %2 ms。%3"))
               .arg(std::round(*sum.startLat), 0, 'f', 0)
               .arg(std::round(*sum.inLat), 0, 'f', 0)
               .arg(gap > 40.0 ? (isKeysTrack ? L("Read the next group while finishing this one.", "打当前串时，眼睛先看下一串")
                                                      : L("Read the next word while finishing this one.", "打当前词时，眼睛先看下一个词"))
                               : L("Keep it up", "保持住"))});
    }
  }

  // Sub-line (track-native units)
  QStringList subs;
  if (!isZhTrack && !isCodeTrack) {
    if (rec.mode == core::Mode::Test && sum.activeWpm - sum.wpm > 3.0) {
      subs.push_back(L("≈%1 WPM excluding pauses", "剔除停顿净击键约 %1 WPM").arg(std::round(sum.activeWpm), 0, 'f', 0));
    }
    if (!rec.cold && !rec.drill && !rec.focus.empty() && sum.probeWpm && sum.probeAcc) {
      subs.push_back((isKeysTrack ? L("Without the focus: %1 WPM · accuracy %2", "只算不加重点的部分：%1 WPM · 准确率 %2")
                                  : L("Random common words only: %1 WPM · accuracy %2", "只算随机常用词部分：%1 WPM · 准确率 %2"))
                         .arg(std::round(*sum.probeWpm), 0, 'f', 0)
                         .arg(pctStr(*sum.probeAcc)));
    }
  } else if (isZhTrack) {
    subs.push_back(L("Completed %1 hanzi", "完成 %1 个汉字").arg(core::completedUnits(rec)));
  } else if (isCodeTrack && codeSymAttempts > 0) {
    const double symAcc = static_cast<double>(codeSymOk) / static_cast<double>(codeSymAttempts);
    subs.push_back(L("Symbol accuracy %1 (%2/%3)", "符号准确率 %1（%2/%3）")
                       .arg(pctStr(symAcc)).arg(codeSymOk).arg(codeSymAttempts));
  }
  subs.push_back(L("Longest streak %1", "最长连对 %1").arg(charsText(sum.maxStreak)));
  if (rec.mode == core::Mode::Affix) {
    subs.push_back(L("Affixes are kept out of your weak-key model", "词缀练习不计入弱点模型"));
  } else if (rec.mode == core::Mode::Custom) {
    subs.push_back(L("Custom text is kept out of your weak-key model", "自定义文本不计入弱点模型"));
  }

  // Focus progress rows (uses updated sessions_/impact_ emitted before renderResultPanel)
  QString focusSection;
  if (!rec.focus.empty() && rec.mode != core::Mode::Test && rec.mode != core::Mode::Custom && !rec.drill) {
    std::map<std::string,core::FocusItemStatus> fs;
    if(recTrack=="en" && rec.source!="sandbox") {
      core::HistoryCache other(rec.layout);
      const bool own=rec.layout==settings_.layout;
      fs=core::AdaptiveEngine::computeFocusStatus(rec.mode,sessions_,own?impact_:core::MetricsEngine::computeImpact(sessions_,rec.layout),
                                                  own?historyCache_:&other);
    }
    core::TrainingEngineV3 eng(core::trainingScope(rec));
    core::ImpactV3 progress;
    if(recTrack!="en" || rec.source=="sandbox") {
      for(const auto& s:sessions_)eng.append(s);
      progress=eng.metrics.impact();
    }
    QString rows;
    for (const auto& fk : rec.focus) {
      const QString fkQ = QString::fromStdString(fk);
      const auto href=fmt::detailHref(rec.mode==core::Mode::Letter,fkQ);
      QString val = QStringLiteral("—");
      if (auto it = fs.find(fk); it != fs.end()) {
        const QString startStr = it->second.startExcess
                                     ? QStringLiteral("%1 → ").arg(std::round(*it->second.startExcess), 0, 'f', 0)
                                     : QString();
        val = QStringLiteral("%1%2 ms %3")
                  .arg(startStr)
                  .arg(std::round(it->second.excess), 0, 'f', 0)
                  .arg(focusStatePill(it->second.status, pal, pal.surface));
      }
      if(auto it=progress.units.find(fk);it!=progress.units.end() && it->second.hasSamples) {
        const auto& u=it->second;
        const auto p=eng.progress(fk);
        val=(p?QStringLiteral("%1 → %2").arg(p->from,0,'f',0).arg(p->to,0,'f',0):QString::number(core::unitExcess(u),'f',0))+QStringLiteral(" ms");
        if(eng.capsules().contains(fk))val+=QStringLiteral(" · ")+fmt::capsuleState(eng.capsules().at(fk));
      }
      const QString fkLabel = fmt::v3UnitLabel(fk,recTr);
      rows += QStringLiteral("<tr><td><a href='%1' style=\"font-family:%4;font-weight:700;color:%2;text-decoration:none;\">%5</a></td>"
                             "<td align='right'>%3</td></tr>")
                  .arg(href, pal.text.name(), val, ThemeManager::monoCss(), htmlEsc(fkLabel));
    }
    focusSection = QStringLiteral("<td valign='top' width='25%'><h4>%2</h4><table width='100%' class='mini-tbl'>%1</table></td>")
                       .arg(rows, L("Focus progress", "本组重点进度"));
  }

  if (rec.mode == core::Mode::Affix) {
    QString rows;
    for (const auto& [id, st] : core::affixStats(rec)) {
      const QString speed = st.latN > 0 ? QStringLiteral("%1 ms").arg(std::round(st.latSum / st.latN), 0, 'f', 0) : QStringLiteral("—");
      rows += QStringLiteral("<tr><td class='mono'>%1</td><td align='right'>%2 · %3</td></tr>")
                  .arg(htmlEsc(fmt::v3UnitLabel(id, recTr)), speed, L("%1 missed", "错 %1 次").arg(st.err));
    }
    focusSection = QStringLiteral("<td valign='top' width='25%'><h4>%2</h4><table width='100%' class='mini-tbl'>%1</table></td>")
                       .arg(rows, L("Affixes this round", "本组词缀"));
  }

  // Confusions (top 5)
  std::vector<std::pair<core::ConfusionKey, int>> confs(one.confusions.begin(), one.confusions.end());
  std::sort(confs.begin(), confs.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  if (confs.size() > 5) confs.resize(5);

  QString confRows;
  if (confs.empty()) {
    confRows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("No wrong keys", "没有错键"));
  } else {
    for (const auto& [ck, cnt] : confs) {
      std::optional<core::ConfusionMeta> meta;
      if (auto it = one.confMeta.find(ck); it != one.confMeta.end()) meta = it->second;
      const QString rel = fmt::relationForPair(static_cast<unsigned char>(ck.target), ck.typed, layoutId, meta);
      // Relation ("left/right hand mix-up · mostly rushed") goes to the tooltip so rows never wrap.
      const QString tip = rel.isEmpty() ? QString() : QStringLiteral(" title='%1'").arg(htmlEsc(rel));
      confRows += QStringLiteral("<tr><td class='mono'><span%4>%1 → %2</span></td>"
                                 "<td align='right'><span%4>%3</span></td></tr>")
                      .arg(htmlEsc(fmt::visibleChar(static_cast<unsigned char>(ck.target))), htmlEsc(fmt::visibleChar(ck.typed)),
                           timesText(cnt), tip);
    }
  }

  // Slowest bigrams (top 5) and most error-prone bigrams (top 5)
  struct SlowBg { std::string key; double ms; int n; };
  std::vector<SlowBg> slowBgs;
  struct ErrBg { std::string key; int err; int n; };
  std::vector<ErrBg> errBgs;
  for (const auto& [bk, st] : one.bigrams) {
    if (st.latN >= 2) {
      slowBgs.push_back({bk, st.latSum / st.latN, st.latN});
    }
    if (st.err > 0) errBgs.push_back({bk, st.err, st.n});
  }
  std::sort(slowBgs.begin(), slowBgs.end(), [](const auto& a, const auto& b) { return a.ms > b.ms; });
  if (slowBgs.size() > 5) slowBgs.resize(5);
  std::sort(errBgs.begin(), errBgs.end(), [](const auto& a, const auto& b) {
    return a.err != b.err ? a.err > b.err : a.n < b.n;
  });
  if (errBgs.size() > 5) errBgs.resize(5);

  QString slowRows;
  if (slowBgs.empty()) {
    slowRows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("Not enough data", "数据不足"));
  } else {
    for (const auto& sb : slowBgs) {
      slowRows += QStringLiteral("<tr><td class='mono'>%1</td><td align='right'>%2 ms · %3</td></tr>")
                      .arg(htmlEsc(QString::fromStdString(sb.key)))
                      .arg(std::round(sb.ms), 0, 'f', 0)
                      .arg(timesText(sb.n));
    }
  }
  QString errBgRows;
  if (errBgs.empty()) {
    errBgRows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("No slips in pairs", "组合里没有出错"));
  } else {
    for (const auto& eb : errBgs) {
      errBgRows += QStringLiteral("<tr><td class='mono'>%1</td><td align='right'>%2 / %3</td></tr>")
                       .arg(htmlEsc(QString::fromStdString(eb.key)))
                       .arg(eb.err)
                       .arg(timesText(eb.n));
    }
  }

  // Metric tiles (track-native)
  if (isZhTrack) {
    const double cpm = curSpeed;
    const double kpc = computeKeysPerChar(rec, sum);
    const int doneHanzi = core::completedUnits(rec);
    wpmTile_->setValue(QString::number(std::round(cpm), 'f', 0));
    wpmTile_->setTitle(rec.mode == core::Mode::Test ? L("Net CPM (60s)", "净字/分（60s）")
                                                    : L("Net CPM", "净字/分 (CPM)"));
    QStringList subParts;
    if (doneHanzi > 0) subParts << L("%1 hanzi", "完成 %1 字").arg(doneHanzi);
    if (kpc > 0.0) subParts << L("%1 keys/char", "%1 码/字").arg(kpc, 0, 'f', 2);
    if (!deltaWpmHtml.isEmpty()) subParts << deltaWpmHtml;
    wpmTile_->setSubtitle(subParts.join(QStringLiteral(" · ")));
  } else if (isCodeTrack) {
    const double cpm = curSpeed;
    wpmTile_->setValue(QString::number(std::round(cpm), 'f', 0));
    wpmTile_->setTitle(rec.mode == core::Mode::Test ? L("Net CPM (60s)", "字符/分（60s）")
                                                    : L("Chars/min (CPM)", "字符/分 (CPM)"));
    wpmTile_->setSubtitle(deltaWpmHtml);
  } else {
    wpmTile_->setValue(QString::number(std::round(sum.wpm), 'f', 0));
    wpmTile_->setTitle(rec.mode == core::Mode::Test ? L("WPM (60s net)", "WPM（60s 净速）") : QStringLiteral("WPM"));
    wpmTile_->setSubtitle(deltaWpmHtml);
  }
  accTile_->setValue(pctStr(sum.acc), accOk ? MetricTile::Tone::Ok : MetricTile::Tone::Err);
  accTile_->setInlineBadge(!accOk ? L("Below target", "未达标")
                                  : accHigh ? L("On target", "达标") : L("Just on target", "刚好达标"),
                           !accOk ? MetricTile::Tone::Err : accHigh ? MetricTile::Tone::Ok : MetricTile::Tone::Accent);
  accTile_->setTitle(L("Accuracy · target %1%", "准确率 · 目标 %1%").arg(targetAcc));
  if (isCodeTrack && codeSymAttempts > 0) {
    const double symAcc = static_cast<double>(codeSymOk) / static_cast<double>(codeSymAttempts);
    const QString symStr = L("Symbols %1", "符号 %1").arg(pctStr(symAcc));
    accTile_->setSubtitle(deltaAccHtml.isEmpty() ? symStr : symStr + QStringLiteral(" · ") + deltaAccHtml);
  } else {
    accTile_->setSubtitle(deltaAccHtml);
  }
  if (isCodeTrack && codeShiftedKnown >= 3) {
    const double sameRatio = static_cast<double>(codeSameHandShiftCount) / static_cast<double>(codeShiftedKnown);
    hesTile_->setValue(pctStr(sameRatio), sameRatio > 0.25 ? MetricTile::Tone::Accent : MetricTile::Tone::Ok);
    hesTile_->setTitle(L("Same-hand Shift", "同手 Shift 占比"),
                       L("Share of shifted symbols typed with Shift on the same hand as the key.",
                         "按下 Shift 与目标符号位于同一只手的比例（越低越省力）。"));
    hesTile_->setSubtitle(L("%1/%2 shifted · %3 pauses", "%1/%2 次 · 停顿 %3 次")
                              .arg(codeSameHandShiftCount).arg(codeShiftedKnown).arg(sum.hesitations));
  } else {
    hesTile_->setValue(QString::number(sum.hesitations));
    hesTile_->setTitle(isZhTrack ? L("Input pauses", "输入停顿") : T("metric.hesitations"),
                       L("Pauses inside words longer than your usual rhythm",
                         "明显长于平时节奏的停顿"));
    hesTile_->setSubtitle(L("rhythm IQR %1%", "稳健波动 %1%").arg(std::round(sum.rhythmIqr * 100.0), 0, 'f', 0));
  }
  errTile_->setValue(QString::number(sum.errors));
  errTile_->setTitle(L("Wrong keys", "错键"), L("Wrong keystrokes, including repeats at the same spot",
                                                 "错误击键数（含同一位置连错）"));
  errTile_->setSubtitle(QString());

  resultSubFull_ = subs.join(QStringLiteral(" · "));
  elideResultSubLabel();
  for (size_t i = 0; i < adviceTiles_.size(); ++i) {
    MetricTile* t = adviceTiles_[i];
    if (i < advice.size()) {
      t->setTitle(advice[i].title);
      t->setValue(advice[i].headline);
      t->setSubtitleText(advice[i].desc, 2);
      t->show();
    } else {
      t->hide();
    }
  }

  // Remaining detail tables stay rich text (track-native 3 columns; height follows the document).
  QString col1Title = L("Slowest bigrams", "最慢的组合");
  QString col1Rows = slowRows;
  QString col2Title = L("Wrong keys", "常见错键");
  QString col2Rows = confRows;
  QString col3Title = L("Error-prone pairs", "最易错组合");
  QString col3Rows = errBgRows;

  if (isKeysTrack) {
    // This track is about single keys, so the pairs make way for the keys themselves.
    col1Title = L("Slowest keys", "最慢的键");
    col3Title = L("Error-prone keys", "最易错的键");
    std::vector<std::pair<char, core::RawKeyStat>> slow, missed;
    for (const auto& [k, st] : one.letters) {
      if (!core::isLowerLetter(k)) continue;
      if (st.latN > 0) slow.emplace_back(k, st);
      if (st.err > 0) missed.emplace_back(k, st);
    }
    std::stable_sort(slow.begin(), slow.end(), [](const auto& a, const auto& b) {
      return a.second.latSum / a.second.latN > b.second.latSum / b.second.latN;
    });
    std::stable_sort(missed.begin(), missed.end(), [](const auto& a, const auto& b) { return a.second.err > b.second.err; });
    const auto row = [&pal](char k, const QString& value) {
      const QString key(QChar::fromLatin1(k));
      return QStringLiteral("<tr><td class='mono'><a href='%1' style='color:%4;text-decoration:none;'>%2</a></td>"
                            "<td align='right'>%3</td></tr>").arg(fmt::detailHref(true, key), key, value, pal.text.name());
    };
    if (!slow.empty()) col1Rows.clear();
    for (std::size_t i = 0; i < std::min<std::size_t>(5, slow.size()); ++i) {
      const auto& [k, st] = slow[i];
      col1Rows += row(k, QStringLiteral("%1 ms · %2").arg(std::round(st.latSum / st.latN), 0, 'f', 0).arg(timesText(st.latN)));
    }
    if (missed.empty()) col3Rows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("No wrong keys", "没有错键"));
    else col3Rows.clear();
    for (std::size_t i = 0; i < std::min<std::size_t>(5, missed.size()); ++i) {
      const auto& [k, st] = missed[i];
      col3Rows += row(k, QStringLiteral("%1 / %2").arg(st.err).arg(timesText(st.n)));
    }
  } else if (isZhTrack) {
    col1Title = L("Slowest syllables", "本组最慢音节");
    col2Title = L("Missed Words", "本组错词");
    col3Title = L("Code length & pauses", "码长与停顿");

    // Column 1: slowest syllables in this round
    const auto units = core::decodedUnits(rec);
    struct SylAgg { double sum = 0.0; int n = 0; };
    std::map<std::string, SylAgg> sylLat;
    for (const auto& ev : rec.events) {
      if (ev.isBackspace || !ev.ok || !ev.firstTry || !ev.latMs || *ev.latMs <= 0.0 || *ev.latMs >= core::kLatencyCapMs) {
        continue;
      }
      for (const auto& u : units) {
        if (u.start <= ev.pos && ev.pos < u.start + u.length && !u.syllable.empty()) {
          auto& sa = sylLat[u.syllable];
          sa.sum += *ev.latMs;
          ++sa.n;
          break;
        }
      }
    }
    struct SylRow { std::string code; double ms; int n; };
    std::vector<SylRow> slowSyls;
    for (const auto& [code, sa] : sylLat) {
      if (sa.n >= 1) slowSyls.push_back({code, sa.sum / sa.n, sa.n});
    }
    std::sort(slowSyls.begin(), slowSyls.end(), [](const auto& a, const auto& b) { return a.ms > b.ms; });
    if (slowSyls.size() > 5) slowSyls.resize(5);
    col1Rows.clear();
    if (slowSyls.empty()) {
      col1Rows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("Not enough data", "数据不足"));
    } else {
      for (const auto& s : slowSyls) {
        col1Rows += QStringLiteral("<tr><td class='mono'>%1</td><td align='right'>%2 ms · %3</td></tr>")
                        .arg(htmlEsc(QString::fromStdString(s.code)))
                        .arg(std::round(s.ms), 0, 'f', 0)
                        .arg(timesText(s.n));
      }
    }

    // Column 2: phonetic confusion + real missed Chinese words via zhErrorCounts
    const auto zhCounts = core::zhErrorCounts(std::span(&rec, 1), "", core::trainingScope(rec));
    std::vector<std::pair<std::string, int>> zhWords(zhCounts.begin(), zhCounts.end());
    std::sort(zhWords.begin(), zhWords.end(), [](const auto& a, const auto& b) {
      return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    if (zhWords.size() > 5) zhWords.resize(5);
    col2Rows.clear();
    if (zhWords.empty()) {
      col2Rows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("No missed hanzi words", "本组没有打错的汉字"));
    } else {
      for (const auto& [w, c] : zhWords) {
        col2Rows += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                        .arg(htmlEsc(QString::fromStdString(w)), timesText(c));
      }
    }

    // Column 3: code length & pause summary
    const double kpc = computeKeysPerChar(rec, sum);
    const int doneHanzi = core::completedUnits(rec);
    col3Rows = QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>"
                              "<tr><td>%3</td><td align='right'>%4</td></tr>"
                              "<tr><td>%5</td><td align='right'>%6</td></tr>"
                              "<tr><td>%7</td><td align='right'>%8%</td></tr>")
                   .arg(L("Completed hanzi", "完成汉字"), QString::number(doneHanzi),
                        L("Avg keys/char", "平均码长"),
                        kpc > 0.0 ? QString::number(kpc, 'f', 2) : QStringLiteral("—"),
                        L("Pauses", "明显停顿"), timesText(sum.hesitations),
                        L("Rhythm IQR", "节奏波动"),
                        QString::number(std::round(sum.rhythmIqr * 100.0), 'f', 0));
  } else if (isCodeTrack) {
    col1Title = L("Slowest symbols", "最慢符号 / 运算符");
    col2Title = L("Shift & brackets", "Shift 与括号错误");
    col3Title = L("Wrong keys", "常见错键");

    struct SymRow { char ch; double ms; int n; };
    std::vector<SymRow> slowSyms;
    for (const auto& [ch, sl] : codeSymLat) {
      if (sl.n >= 1) slowSyms.push_back({ch, sl.sum / sl.n, sl.n});
    }
    std::sort(slowSyms.begin(), slowSyms.end(), [](const auto& a, const auto& b) { return a.ms > b.ms; });
    if (slowSyms.size() > 5) slowSyms.resize(5);
    col1Rows.clear();
    if (slowSyms.empty()) {
      col1Rows = QStringLiteral("<tr><td class='muted'>%1</td></tr>").arg(L("Not enough symbol data", "符号样本不足"));
    } else {
      for (const auto& sr : slowSyms) {
        col1Rows += QStringLiteral("<tr><td class='mono'>%1</td><td align='right'>%2 ms · %3</td></tr>")
                        .arg(htmlEsc(fmt::visibleChar(static_cast<unsigned char>(sr.ch))))
                        .arg(std::round(sr.ms), 0, 'f', 0)
                        .arg(timesText(sr.n));
      }
    }

    col2Rows.clear();
    if (codeMissingShift == 0 && codeExtraShift == 0 && codeBracketMismatch == 0 && codeSameHandShiftCount == 0) {
      col2Rows = QStringLiteral("<tr><td class='muted'>%1</td></tr>")
                     .arg(L("No Shift or bracket errors", "没有 Shift 或括号错误"));
    } else {
      if (codeMissingShift > 0) {
        col2Rows += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                        .arg(L("Missing Shift", "漏按 Shift"), timesText(codeMissingShift));
      }
      if (codeExtraShift > 0) {
        col2Rows += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                        .arg(L("Extra Shift", "多按 Shift"), timesText(codeExtraShift));
      }
      if (codeBracketMismatch > 0) {
        col2Rows += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                        .arg(L("Bracket mismatch", "括号错配"), timesText(codeBracketMismatch));
      }
      if (codeShiftedKnown > 0) {
        const double sameRatio = static_cast<double>(codeSameHandShiftCount) / static_cast<double>(codeShiftedKnown);
        col2Rows += QStringLiteral("<tr><td>%1</td><td align='right'>%2 (%3/%4)</td></tr>")
                        .arg(L("Same-hand Shift", "同手 Shift"), pctStr(sameRatio))
                        .arg(codeSameHandShiftCount).arg(codeShiftedKnown);
      }
    }
    col3Rows = confRows;
  }

  const QString colW = focusSection.isEmpty() ? QStringLiteral("33%") : QStringLiteral("25%");
  const QString html = QStringLiteral(
      "<style>"
      "body { color:%1; font-size:13px; margin:0; }"
      "h4 { margin:0px 0 3px 0; font-size:12px; color:%2; }"
      "table.mini-tbl { width:100%; border-collapse:collapse; }"
      "table.mini-tbl td { padding:2px 2px; border-top:1px solid %3; font-size:12px; white-space:nowrap; }"
      ".mono { font-family:%7; font-weight:600; }"
      ".muted { color:%2; font-size:12px; }"
      "</style>"
      "<table width='100%' cellspacing='0' cellpadding='0'><tr>"
      "<td valign='top' width='%8' style='padding-right:12px;'><h4>%9</h4><table width='100%' class='mini-tbl'>%4</table></td>"
      "<td valign='top' width='%8' style='padding-right:12px;'><h4>%10</h4><table width='100%' class='mini-tbl'>%5</table></td>"
      "<td valign='top' width='%8'%13><h4>%11</h4><table width='100%' class='mini-tbl'>%12</table></td>"
      "%6"
      "</tr></table>")
      .arg(pal.text.name(), pal.textMuted.name(), pal.hair.name())
      .arg(col1Rows, col2Rows, focusSection, ThemeManager::monoCss(), colW, col1Title)
      .arg(col2Title, col3Title,
           col3Rows, focusSection.isEmpty() ? QString() : QStringLiteral(" style='padding-right:12px;'"));

  if (auto* summaryBrowser = findChild<QTextBrowser*>(QStringLiteral("resultSummaryBrowser"))) {
    summaryBrowser->setHtml(html);
  }

  // Drill / save buttons (use Wave A generateDrillV3 for ZH / Code / custom lexicons)
  bool hasDrill = false;
  if (rec.mode != core::Mode::Custom && rec.mode != core::Mode::Affix) {
    if (recTrack == "en" && !rec.bankId) {
      hasDrill = !core::MetricsEngine::extractDrillWords(rec, sum).empty();
    } else {
      hasDrill = !core::generateDrillV3(rec, sum).drillWords.empty();
    }
  }
  drillBtn_->setVisible(hasDrill);
  if (heatmapHintLabel_) heatmapHintLabel_->hide();
  const bool customResult = rec.mode == core::Mode::Custom && !historyReplay_;
  saveCustomBtn_->setVisible(customResult);
  if (customResult) {
    saveCustomBtn_->setEnabled(!customSaved_);
    saveCustomBtn_->setText(customSaved_ ? L("Saved to history ✓", "已保存到记录 ✓") : L("Save to history", "保存到本地记录"));
    saveCustomBtn_->setToolTip(L("Custom rounds stay in memory unless you save them. Saved rounds still don't affect your weak-key model.",
                                 "自定义文本默认只在内存中；保存后也不会影响弱点模型。"));
  }
  renderRevealCard(rec);

  // History replay re-labels the actions; a fresh result keeps the usual ones.
  updateResultActionLabels();

  // Inline replay state: preserve across theme/target refresh, reset on new session completion
  const int total = static_cast<int>(rec.events.size());
  if (preserveReplay) {
    if (replayExpanded_) {
      if (replayControlBar_) {
        replayControlBar_->show();
      }
      if (replaySlider_) {
        const QSignalBlocker blocker(replaySlider_);
        replaySlider_->setRange(0, total);
      }
      replayCursor_ = std::clamp(replayCursor_, 0, total);
      replayBrowser_->show();
      renderReplayFrame();
      if (replayToggleBtn_) {
        replayToggleBtn_->setText(L("Hide replay", "收起逐键回放"));
      }
      updateReplayPlayPauseLabel();
    }
  } else {
    resetReplayUi();
    if (replaySlider_) {
      const QSignalBlocker blocker(replaySlider_);
      replaySlider_->setRange(0, total);
      replaySlider_->setValue(0);
    }
    // A new result starts at the top, with the automatic keyboard decision.
    resultKbManual_.reset();
    kbFitFresh_ = true;
    if (resultScroll_) {
      resultScroll_->verticalScrollBar()->setValue(0);
    }
  }

  // Switch stage to result view
  stageStack_->setCurrentIndex(1);
  liveStatsLabel_->clear();
  renderStatusBanner();
  fitSummaryBrowser();
  QTimer::singleShot(0, this, [this]() {  // after the first layout pass
    fitSummaryBrowser();
    if (resultScroll_) resultScroll_->updateGeometry();
    updateKeyboardFit();
  });

  // Show single-session error heatmap on keyboard (bound to the session's own layout).
  // Custom sessions are excluded from global adaptive aggregate(), so compute standalone
  // per-letter display stats directly from the session's events without touching adaptive models.
  if (keyboard_) {
    keyboard_->setLayoutId(rec.layout);
    const v3::Track recTr = v3::parseTrack(recTrack).value_or(v3::Track::En);
    if (recTr == v3::Track::ZhShuangpin) {
      v3::SchemeId sc = v3::parseSchemeId(rec.schemeId).value_or(v3::SchemeId::Xiaohe);
      if (!v3::isShuangpinScheme(sc)) sc = v3::SchemeId::Xiaohe;
      keyboard_->setShuangpinMode(sc);
    } else {
      keyboard_->setShuangpinMode(v3::SchemeId::None);
    }
    keyboard_->setNextExpectedKey(std::nullopt);
    if (rec.mode == core::Mode::Custom && recTrack == "en") {
      std::map<char, core::RawKeyStat> customLetters;
      for (const auto& ev : rec.events) {
        if (ev.isBackspace) continue;
        const unsigned char uc = static_cast<unsigned char>(ev.target);
        const char low = static_cast<char>(std::tolower(uc));
        if (!core::isLowerLetter(low)) continue;
        auto& st = customLetters[low];
        if (ev.firstTry) {
          ++st.n;
          if (!ev.ok) ++st.err;
        }
        if (ev.ok && ev.latMs.has_value() && *ev.latMs < core::kLatencyCapMs) {
          st.latSum += *ev.latMs;
          ++st.latN;
        }
      }
      keyboard_->setSessionLetterStats(&customLetters);
    } else {
      auto heat=core::heatmapV3(std::span(&rec,1),core::trainingScope(rec));
      keyboard_->setSessionLetterStats(&heat);
    }
  }
  if (resultScroll_) resultScroll_->updateGeometry();
  updateKeyboardFit();
}

void PracticeView::onTick() {
  if (controller_.state() != core::SessionState::Running) {
    tickTimer_->stop();
    return;
  }

  if (controller_.checkTestTimeout()) {
    tickTimer_->stop();
    if (controller_.state() == core::SessionState::Done) {
      if (historyReplay_) {
        // The 60 s window closed while a history replay was on screen: still persist the result.
        historyReplay_ = false;
        resetReplayUi();
      }
      completeSession();
    } else {
      startFreshSession(false);
      canvas_->setImeWarning(L("Fewer than 10 characters — not recorded.", "不足 10 字，未计入记录。"));
    }
    return;
  }

  syncTypingUi();
}

void PracticeView::toggleInlineReplay() {
  if (!lastCompletedRecord_) {
    return;
  }
  replayExpanded_ = !replayExpanded_;
  if (replayExpanded_) {
    const int total = static_cast<int>(lastCompletedRecord_->events.size());
    replayToggleBtn_->setText(L("Hide replay", "收起逐键回放"));
    replayCursor_ = 0;
    if (replaySlider_) {
      const QSignalBlocker blocker(replaySlider_);
      replaySlider_->setRange(0, total);
      replaySlider_->setValue(0);
    }
    if (replayControlBar_) {
      replayControlBar_->show();
    }
    replayBrowser_->show();
    renderReplayFrame();
    syncReplaySpeed();
    if (total > 0) {
      if (replayRealtime_) {
        scheduleNextRealtimeStep();
      } else {
        replayTimer_->start();
      }
    } else {
      replayTimer_->stop();
    }
    updateReplayPlayPauseLabel();
    fitReplayBrowser();
    updateKeyboardFit();
    if (auto* scroll = dynamic_cast<ResultScrollArea*>(resultScroll_)) scroll->setAnchor(replayBrowser_);
    QTimer::singleShot(0, this, [this]() {  // after the first layout pass
      fitReplayBrowser();
      updateKeyboardFit();
    });
  } else {
    replayTimer_->stop();
    replayToggleBtn_->setText(L("Keystroke replay", "逐键回放"));
    if (replayControlBar_) {
      replayControlBar_->hide();
    }
    replayBrowser_->hide();
    if (auto* scroll = dynamic_cast<ResultScrollArea*>(resultScroll_)) scroll->setAnchor(nullptr);
    updateReplayPlayPauseLabel();
    updateKeyboardFit();
    fitSummaryBrowser();  // the window may have been resized while the table was folded
  }
}

void PracticeView::renderReplayFrame() {
  if (!lastCompletedRecord_ || !lastCompletedSummary_ || !replayBrowser_) {
    return;
  }
  const int total = static_cast<int>(lastCompletedRecord_->events.size());
  replayCursor_ = std::clamp(replayCursor_, 0, total);
  if (replaySlider_) {
    const QSignalBlocker blocker(replaySlider_);
    replaySlider_->setValue(replayCursor_);
  }
  replayBrowser_->setHtml(buildReplayHtml(*lastCompletedRecord_, *lastCompletedSummary_,
                                          replayCursor_, ThemeManager::instance().palette()));
  // Follow the newest key when the round is taller than the box.
  auto* bar = replayBrowser_->verticalScrollBar();
  bar->setValue(bar->maximum());
}

// Real-rhythm mode: wait exactly as long as the recorded gap to the next keystroke
// (scaled by the speed factor, very long pauses compressed to kRealtimeMaxGapMs).
void PracticeView::scheduleNextRealtimeStep() {
  if (!lastCompletedRecord_) {
    replayTimer_->stop();
    return;
  }
  const auto& ev = lastCompletedRecord_->events;
  const int total = static_cast<int>(ev.size());
  if (replayCursor_ >= total) {
    replayTimer_->stop();
    updateReplayPlayPauseLabel();
    return;
  }
  double gapMs = 120.0;
  if (replayCursor_ > 0) {
    gapMs = ev[static_cast<size_t>(replayCursor_)].tsMs - ev[static_cast<size_t>(replayCursor_ - 1)].tsMs;
  }
  if (!std::isfinite(gapMs) || gapMs < 0.0) {
    gapMs = 0.0;
  }
  gapMs = std::min(gapMs, kRealtimeMaxGapMs) / std::max(0.25, replaySpeed_);
  replayTimer_->start(std::clamp(static_cast<int>(std::lround(gapMs)), 4, 60000));
}

void PracticeView::startReplayStep() {
  if (!lastCompletedRecord_ || !replayExpanded_) {
    replayTimer_->stop();
    updateReplayPlayPauseLabel();
    return;
  }
  const auto& ev = lastCompletedRecord_->events;
  const int total = static_cast<int>(ev.size());
  const int before = replayCursor_;
  const int step = replayRealtime_ ? 1 : std::max(1, total / 80);
  replayCursor_ = std::min(total, replayCursor_ + step);
  renderReplayFrame();

  // Mirror the newest replayed keystroke on the on-screen keyboard.
  if (keyboard_ && replayCursor_ > before) {
    const auto& e = ev[static_cast<size_t>(replayCursor_ - 1)];
    if (!e.isBackspace && e.typed != '\0') {
      keyboard_->flashKey(e.typed, e.ok);
    }
  }

  if (replayCursor_ >= total) {
    replayTimer_->stop();
    updateReplayPlayPauseLabel();
    return;
  }
  if (replayRealtime_) {
    scheduleNextRealtimeStep();
  }
}

void PracticeView::syncReplaySpeed() {
  QString label = QStringLiteral("1×");
  if (replaySpeed_ < 0.75) {
    label = QStringLiteral("0.5×");
  } else if (replaySpeed_ > 3.0) {
    label = QStringLiteral("4×");
  } else if (replaySpeed_ > 1.5) {
    label = QStringLiteral("2×");
  }
  // Fast mode: fixed 80-frame sweep, 65 ms per frame at 1×.
  const int intervalMs = std::clamp(static_cast<int>(std::lround(65.0 / std::max(0.25, replaySpeed_))), 8, 400);
  if (replayTimer_ && !replayRealtime_) {
    replayTimer_->setInterval(intervalMs);
  }
  if (replaySpeedBtn_) {
    replaySpeedBtn_->setText(label);
  }
  if (replayModeBtn_) {
    replayModeBtn_->setText(replayRealtime_ ? T("replay.realtime") : T("replay.fast"));
    replayModeBtn_->setToolTip(replayRealtime_
                                   ? L("Replays the recorded gaps (pauses over 2.5 s are compressed) · click for fast sweep",
                                       "按实际击键间隔回放（超过 2.5 秒的停顿会压缩）· 点击切换为匀速快览")
                                   : L("Sweeps the whole round at an even pace · click for real rhythm",
                                       "匀速快速扫完整组 · 点击切换为真实节奏"));
  }
}

void PracticeView::updateReplayPlayPauseLabel() {
  if (!replayPlayPauseBtn_) {
    return;
  }
  const bool playing = replayTimer_ && replayTimer_->isActive();
  replayPlayPauseBtn_->setText(playing ? L("Pause", "暂停") : L("Play", "继续"));
}

} // namespace weakkey::ui
