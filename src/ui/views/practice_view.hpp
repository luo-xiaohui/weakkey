#pragma once

#include "core/types.hpp"
#include "core/typing_controller.hpp"

#include <QWidget>
#include <unordered_map>
#include <vector>

class QFrame;
class QLabel;
class QPushButton;
class QScrollArea;
class QSlider;
class QStackedWidget;
class QTextBrowser;
class QTimer;

namespace weakkey::ui {

class TypingCanvasWidget;
class KeyboardHeatmapWidget;
class MetricTile;

class PracticeView : public QWidget {
  Q_OBJECT

 public:
  explicit PracticeView(QWidget* parent = nullptr);

  void refreshSettings(const core::AppSettings& settings);
  void refreshHistoryContext(const std::vector<core::SessionRecord>& sessions,
                             const std::unordered_map<std::string, core::SessionSummary>& summaries,
                             const core::AggregateStats& agg,
                             const core::ImpactModel& impact);
  void startFreshSession(bool sameText = false);
  void startDrillForRecord(const core::SessionRecord& record, const core::SessionSummary& summary);
  void focusTypingArea();

  // Show any stored session on the result page and start its keystroke replay.
  void replayHistoricalSession(const core::SessionRecord& record);
  // A record was deleted elsewhere: drop cached result / replay state if it was on screen.
  void notifySessionDeleted(const QString& sessionId);
  // True while a 60 s standard test is counting down.
  bool isTimedTestRunning() const;

 signals:
  void sessionCompleted(const core::SessionRecord& record);
  void openDetailRequested(bool isLetter, const QString& key);
  void openStatsRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  bool focusNextPrevChild(bool next) override;
  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;
  void inputMethodEvent(QInputMethodEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;

 private:
  void setupUi();
  void applyThemeStyles();
  void syncTypingUi();
  void updateLiveBar();
  void renderStatusBanner();
  void renderResultPanel(const core::SessionRecord& rec, const core::SessionSummary& sum,
                         bool preserveReplay = false);
  void onTick();
  void toggleInlineReplay();
  void startReplayStep();
  void syncReplaySpeed();
  void updateReplayPlayPauseLabel();
  void resetReplayUi();
  void renderReplayFrame();
  void scheduleNextRealtimeStep();
  void exitHistoryReplay(bool startNext);
  void updateKeyboardVisibility();
  void updateKeyboardFit();
  void updateTypingHint();
  void showPendingSettingsHint(const QString& message);
  void hidePendingSettingsHint();
  void syncCapsLockFromSystem();
  void showImeWarning();
  void completeSession();
  void fitSummaryBrowser();

  core::AppSettings settings_;
  std::vector<core::SessionRecord> sessions_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  core::TypingController controller_;

  std::optional<core::SessionRecord> lastCompletedRecord_;
  std::optional<core::SessionSummary> lastCompletedSummary_;
  bool replayExpanded_ = false;
  int replayCursor_ = 0;
  double replaySpeed_ = 1.0;
  bool replayRealtime_ = false;    // true = honour recorded tsMs pauses
  bool historyReplay_ = false;     // result page shows a stored (historical) record
  bool historyContextReady_ = false;
  bool imeComposing_ = false;
  bool kbCollapsedForSpace_ = false;

  QLabel* statusLabel_ = nullptr;
  QLabel* liveStatsLabel_ = nullptr;
  QWidget* focusChipBar_ = nullptr;
  QStackedWidget* stageStack_ = nullptr;
  QFrame* pendingHintBar_ = nullptr;
  QLabel* pendingHintLabel_ = nullptr;
  QLabel* resultSubLabel_ = nullptr;
  QWidget* adviceRow_ = nullptr;
  MetricTile* wpmTile_ = nullptr;
  MetricTile* accTile_ = nullptr;
  MetricTile* hesTile_ = nullptr;
  MetricTile* errTile_ = nullptr;
  std::vector<MetricTile*> adviceTiles_;
  TypingCanvasWidget* canvas_ = nullptr;
  QScrollArea* resultScroll_ = nullptr;
  QWidget* resultContainer_ = nullptr;
  QWidget* replayControlBar_ = nullptr;
  QPushButton* replayPlayPauseBtn_ = nullptr;
  QPushButton* replayRestartBtn_ = nullptr;
  QPushButton* replaySpeedBtn_ = nullptr;
  QPushButton* replayModeBtn_ = nullptr;
  QSlider* replaySlider_ = nullptr;
  QTextBrowser* replayBrowser_ = nullptr;
  QPushButton* replayToggleBtn_ = nullptr;
  QPushButton* drillBtn_ = nullptr;
  QPushButton* nextBtn_ = nullptr;
  QPushButton* retryBtn_ = nullptr;
  KeyboardHeatmapWidget* keyboard_ = nullptr;
  QTimer* tickTimer_ = nullptr;
  QTimer* replayTimer_ = nullptr;
};

} // namespace weakkey::ui
