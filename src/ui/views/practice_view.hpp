#pragma once

#include "core/types.hpp"
#include "core/session_generator.hpp"
#include "core/typing_controller.hpp"

#include <QWidget>
#include <functional>
#include <optional>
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

namespace weakkey::core {
class HistoryCache;
class TrainingEngineV3;
}

namespace weakkey::ui {

class TypingCanvasWidget;
class KeyboardHeatmapWidget;
class MetricTile;

class PracticeView : public QWidget {
  Q_OBJECT

 public:
  explicit PracticeView(QWidget* parent = nullptr);

  void refreshSettings(const core::AppSettings& settings);
  std::function<void(core::TrainingEngineV3&)> syncClock;
  void setWordBanks(const std::vector<core::WordBankRecord>& banks);
  void clearShuangpinResets();
  std::optional<int> effectiveFade(const core::ScopeKey&,const std::string& id,const core::ImpactV3&) const;
  void resetShuangpinFadeSlot(const QString& slotKey,const core::ScopeKey& scope);
  void refreshHistoryContext(const std::vector<core::SessionRecord>& sessions,
                             const std::unordered_map<std::string, core::SessionSummary>& summaries,
                             const core::AggregateStats& agg,
                             const core::ImpactModel& impact);
  void startFreshSession(bool sameText = false);
  const std::string& currentRoundId() const { return controller_.currentRecord().id; }
  const std::string& currentRoundText() const { return controller_.currentRecord().text; }
  // Shared with MainWindow; synced against the same history snapshot passed to refreshHistoryContext().
  void setHistoryCache(core::HistoryCache* cache) { historyCache_ = cache; }
  // Text for Mode::Custom (memory only). Applies from the next round.
  void setCustomTextRequest(const core::CustomTextRequest& request);
  // One text for each track and scheme.
  void setCustomTexts(const std::map<std::string, core::CustomTextRequest>& texts) { customTexts_ = texts; }
  void setKeyboardDimmed(bool dimmed);
  // Re-renders every visible string in the current language without touching the typing state,
  // timers or replay position.
  void retranslateUi();
  void startDrillForRecord(const core::SessionRecord& record, const core::SessionSummary& summary);
  void focusTypingArea();

  // Show any stored session on the result page and start its keystroke replay.
  void replayHistoricalSession(const core::SessionRecord& record);
  // A record was deleted elsewhere: drop cached result / replay state if it was on screen.
  void notifySessionDeleted(const QString& sessionId);
  // True while a 60 s standard test is counting down.
  bool isTimedTestRunning() const;
  // Advances the current practice session cursor to the first shifted symbol (preferring '{' or '(')
  // for deterministic screenshot capture / UI verification.
  bool advanceToFirstShiftedSymbol();

 signals:
  void sessionCompleted(const core::SessionRecord& record);
  void openUnitRequested(const QString& key,const core::ScopeKey& scope);
  void openDetailRequested(bool isLetter, const QString& key, const core::ScopeKey& scope);
  void openStatsRequested();
  void openStatsTabRequested(int tabIndex);
  void clearManualFocusRequested(core::Mode mode, const core::ScopeKey& scope);
  void switchModeRequested(core::Mode mode);
  void editCustomTextRequested();
  // A Custom Text round finished: shown on the result page but never persisted automatically.
  void customSessionFinished(const core::SessionRecord& record);
  void saveCustomSessionRequested(const core::SessionRecord& record);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  bool focusNextPrevChild(bool next) override;
  core::ShiftSide shiftSide_=core::ShiftSide::Unknown;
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
  void scheduleKeyboardFit();
  void onStageChanged(int index);
  int resultSummaryNaturalHeight() const;
  void elideResultSubLabel();
  void updateResultActionLabels();
  void updateTypingHint();
  void showPendingSettingsHint(std::function<QString()> message);
  void hidePendingSettingsHint();
  void syncCapsLockFromSystem();
  void setCapsActive(bool active);
  void showImeWarning();
  void completeSession();
  void fitSummaryBrowser();
  void fitReplayBrowser();
  void fitReplayRoom(int natural, int room, int kbMax);
  void renderRevealCard(const core::SessionRecord& rec);
  core::ScopeKey currentScope() const;
  int calibrationRoundsDone(const core::ScopeKey& scope) const;
  QString imeSwitchHint() const;
  const core::WordBankRecord* activeWordBank() const;
  void syncShuangpinKeyboard(const core::ScopeKey* overrideScope=nullptr);
  void applyCanvasForSession(const core::GeneratedSession& gen);
  void updateHeatmapHint(const std::map<char, core::RawKeyStat>& heat);
  void refreshHeatmap();

  core::AppSettings settings_;
  int targetAcc_ = 96;  // The goal belongs to the round, like its layout and pace.
  std::vector<core::WordBankRecord> wordBanks_;
  int regularShuangpinCount(const core::ScopeKey& scope) const;
  void loadShuangpinFadeOverrides();
  void saveShuangpinFadeOverrides() const;
  std::unordered_map<std::string, int> shuangpinFadeResetSeq_;
  std::vector<core::SessionRecord> sessions_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  core::TypingController controller_;
  core::HistoryCache* historyCache_ = nullptr;
  std::map<std::string, core::CustomTextRequest> customTexts_;
  bool kbDimmed_ = false;
  bool customSaved_ = false;
  std::function<QString()> pendingHintText_;
  core::SessionState lastHintState_ = core::SessionState::Ready;

  std::optional<core::SessionRecord> lastCompletedRecord_;
  std::optional<core::SessionSummary> lastCompletedSummary_;
  bool replayExpanded_ = false;
  int replayTextPx_ = 0;  // height the whole round needs in the replay box
  int replayCursor_ = 0;
  double replaySpeed_ = 1.0;
  bool replayRealtime_ = false;    // true = honour recorded tsMs pauses
  bool historyReplay_ = false;     // result page shows a stored (historical) record
  bool historyContextReady_ = false;
  bool imeComposing_ = false;
  int tabArmedAt_ = -1;  // Event count when Tab asked for a second press.
  bool kbCollapsedForSpace_ = false;
  // Result page: keyboard folded because summary + action bar leave < 160 px (with hysteresis).
  bool kbResultCollapsed_ = false;
  // Result page: the user toggled the "this round's heatmap" button (reset per result).
  std::optional<bool> resultKbManual_;
  bool kbFitPending_ = false;
  // Set when the result page (re)appears: the next settled fit decides without hysteresis.
  bool kbFitFresh_ = false;
  QString resultSubFull_;

  QPushButton* backToAutoBtn_ = nullptr;
  QPushButton* editTextBtn_ = nullptr;
  QPushButton* pendingStartBtn_ = nullptr;
  QPushButton* pendingCloseBtn_ = nullptr;
  QFrame* revealCard_ = nullptr;
  QLabel* revealTitle_ = nullptr;
  QLabel* revealBody_ = nullptr;
  QWidget* revealKeys_ = nullptr;
  QPushButton* revealStartBtn_ = nullptr;
  QPushButton* revealWhyBtn_ = nullptr;
  QPushButton* saveCustomBtn_ = nullptr;
  QLabel* statusLabel_ = nullptr;
  QLabel* statusBadgePill_ = nullptr;
  QLabel* heatmapHintLabel_ = nullptr;
  QWidget* calibrationBar_ = nullptr;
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
  QFrame* resultActionBar_ = nullptr;
  QPushButton* kbToggleBtn_ = nullptr;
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
