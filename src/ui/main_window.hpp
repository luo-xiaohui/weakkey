#pragma once

#include "core/canonical_v3.hpp"
#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "core/types.hpp"
#include "storage/session_repository.hpp"
#include "ui/dialogs/detail_dialog.hpp"

#include <QMainWindow>
#include <QPointer>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QAction;
class QActionGroup;
class QComboBox;
class QFrame;
class QLabel;
class QMenu;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTimer;

namespace weakkey::ui {

class DataDialog;
class DeckPickerPopover;
class PracticeView;
class StatsView;

class MainWindow : public QMainWindow {
  Q_OBJECT

 public:
  // dbPath: SQLite file path, or empty for an in-memory database (never shown to users then).
  explicit MainWindow(std::unique_ptr<storage::ISessionRepository> repo,
                      const QString& dbPath,
                      QWidget* parent = nullptr);

  // The requested SQLite file could not be opened; the app runs on an in-memory fallback.
  void setDatabaseOpenFailure(const QString& error);
  void switchToStatsTab(int tabIndex);
  void switchToPracticeView();
  bool importBackupFile(const QString& filePath, QString* messageOut = nullptr) {
    return importBackupFiles({filePath}, messageOut);
  }
  // Volumes of one split backup are read completely before the first write.
  bool importBackupFiles(const QStringList& paths, QString* messageOut = nullptr);
  void openDetailDialogFor(bool isLetter, const QString& key, const QStringList& nearby = {}, const core::ScopeKey& scope = {});
  void openV3DetailDialogFor(const QString& unitKey, const DetailDialog::V3Context& ctx);
  void openLexiconManager();

  // Automation / screenshot-capture helpers (used by --capture-v3-samples).
  void selectTrackForAutomation(v3::Track track);
  void selectSchemeForAutomation(v3::SchemeId scheme);
  QWidget* openDeckPickerForAutomation();
  QWidget* openDisplayPopoverForAutomation();
  bool advancePracticeToShiftedSymbol();
  void scrollStatsWeaknessToTable();
  void injectDemoCustomBankForAutomation(const core::WordBankRecord& bank);

  // Demo Mode: synthetic history in a throw-away InMemorySessionRepository. Nothing reaches the
  // real repository while it is active; leaving restores the real history and settings.
  void enterDemoMode();
  void exitDemoMode();
  bool isDemoMode() const { return demoMode_; }
  bool hasHistory() const { return !sessions_.empty(); }

 protected:
  void closeEvent(QCloseEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void changeEvent(QEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  void setupUi();
  void setupActionsAndMenus();
  void retranslateUi();
  void restoreWindowState();
  void saveWindowState();
  void loadFromRepository();
  void recomputeDerivedStats();
  void syncToolbarControls();
  void updatePracticeControlsVisibility();
  void updateBackupIndicator();
  void updateCompactToolbar();
  void fitToolbarControls();
  void resetDisplayButton();
  void openDisplayMenu();
  void openDeckPicker();
  void resetDeckButton();
  void updateDeckCapsuleLabel();
  void selectTrack(v3::Track track);
  void selectScheme(v3::SchemeId scheme);
  void selectDeck(const QString& bankId);
  void resolveBank();
  std::vector<core::ClockWatermark> clockMarks_;
  void pushWordBanksToViews();
  void openDataDialog();
  void refreshDataDialog();
  void showAboutDialog();
  void openCustomTextDialog(bool fromModePicker);
  void selectMode(core::Mode mode);
  void setLanguage(int languageValue);
  void setKeyboardVisual(int visual);  // 0 = show, 1 = dim, 2 = hide
  int keyboardVisual() const;
  void onSessionCompleted(const core::SessionRecord& record);
  void onDeleteSession(const QString& sessionId);
  void onToggleManualFocus(bool isLetter, const QString& key, bool allowUndo,
                           const std::optional<core::ScopeKey>& scopeOverride = std::nullopt);
  void undoManualFocus(const QString& key);
  void clearManualFocus(core::Mode mode,
                        const std::optional<core::ScopeKey>& scopeOverride = std::nullopt);
  std::vector<std::string>& scopedManual(bool isLetter);
  void applyManualFocus();
  void replayRecord(const QString& sessionId);
  bool blockDuringTimedTest();
  void pushHistoryToViews();

  storage::ISessionRepository* activeRepo() const;
  // Stats are rebuilt lazily: only while visible, otherwise flagged dirty until shown.
  void refreshStatsView();
  void saveSettingsOrWarn();
  // Error banners keep a text generator so a language switch re-renders them.
  void setStorageWarning(std::function<QString()> message);

  bool retryPendingSaves();
  std::unordered_set<std::string> unbackedPendingIds() const;
  void updateUnsavedBanner();
  void showNotice(std::function<QString()> message, int msec = 4000);

  std::unique_ptr<storage::ISessionRepository> repo_;
  bool memoryOnly_;
  QString dbPath_;
  core::AppSettings settings_;
  struct FocusUndo {
    QString key;
    std::vector<std::string> before;
    std::optional<core::ScopeKey> scope;
  };
  FocusUndo letterUndo_;
  FocusUndo bigramUndo_;
  std::vector<core::SessionRecord> sessions_;
  std::vector<core::WordBankRecord> wordBanks_;
  bool wordBanksDirtySinceBackup_ = false;
  std::vector<core::SessionRecord> pendingUnsaved_;
  std::unordered_set<std::string> exportedPendingIds_;
  QPointer<DataDialog> activeDataDialog_;
  QString lastSaveError_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  core::HistoryCache historyCache_;
  bool statsDirty_ = true;
  std::map<std::string, core::CustomTextRequest> customTexts_;
  bool customTextReady() const;

  // Demo mode
  bool demoMode_ = false;
  bool demoKeyboardDim_ = false;
  std::unique_ptr<storage::ISessionRepository> demoRepo_;
  std::vector<core::SessionRecord> realSessions_;
  std::vector<core::WordBankRecord> realWordBanks_;
  core::AppSettings realSettings_;
  std::vector<core::SessionRecord> realPendingUnsaved_;
  std::unordered_set<std::string> realExportedPendingIds_;
  QString realLastSaveError_;
  std::map<std::string, core::CustomTextRequest> realCustomTexts_;
  int realLanguage_ = 0;

  std::function<QString()> storageWarningText_;
  std::function<QString()> noticeText_;

  QWidget* practiceToolbarGroup_ = nullptr;
  QPushButton* deckPickerBtn_ = nullptr;
  QPointer<DeckPickerPopover> deckPopover_;
  QComboBox* modeCombo_ = nullptr;
  QSpinBox* lenSpin_ = nullptr;
  QComboBox* targetAccCombo_ = nullptr;
  QPushButton* retryTbBtn_ = nullptr;
  QPushButton* nextTbBtn_ = nullptr;
  QPointer<QWidget> displayPopup_;
  QPushButton* displayBtn_ = nullptr;
  QPushButton* brandBtn_ = nullptr;
  QPushButton* practiceNavBtn_ = nullptr;
  QPushButton* statsNavBtn_ = nullptr;
  QPushButton* dataBtn_ = nullptr;
  QLabel* storageBanner_ = nullptr;
  QFrame* unsavedBanner_ = nullptr;
  QLabel* unsavedLabel_ = nullptr;
  QPushButton* unsavedRetryBtn_ = nullptr;
  QPushButton* unsavedExportBtn_ = nullptr;
  QFrame* demoBanner_ = nullptr;
  QLabel* demoLabel_ = nullptr;
  QPushButton* demoExitBtn_ = nullptr;
  QLabel* noticeLabel_ = nullptr;
  QTimer* noticeTimer_ = nullptr;

  QAction* practiceAct_ = nullptr;
  QAction* statsAct_ = nullptr;
  QAction* dataAct_ = nullptr;
  QAction* displayAct_ = nullptr;
  QAction* aboutAct_ = nullptr;
  QAction* demoAct_ = nullptr;
  QAction* restartAct_ = nullptr;
  QAction* nextAct_ = nullptr;
  QAction* backToAutoAct_ = nullptr;
  QAction* customEditAct_ = nullptr;
  QAction* undoAct_ = nullptr;
  QAction* redoAct_ = nullptr;
  QAction* cutAct_ = nullptr;
  QAction* copyAct_ = nullptr;
  QAction* pasteAct_ = nullptr;
  QAction* selectAllAct_ = nullptr;
  QAction* minimizeAct_ = nullptr;
  QAction* zoomAct_ = nullptr;
  QAction* fullScreenAct_ = nullptr;
  QAction* githubAct_ = nullptr;
  QAction* issuesAct_ = nullptr;
  QActionGroup* modeActGroup_ = nullptr;
  QActionGroup* langActGroup_ = nullptr;
  QActionGroup* themeActGroup_ = nullptr;
  std::vector<QAction*> modeActs_;
  std::vector<QAction*> tabActs_;
  std::vector<QAction*> langActs_;
  std::vector<QAction*> themeActs_;
  QMenu* practiceMenu_ = nullptr;
  QMenu* editMenu_ = nullptr;
  QMenu* viewMenu_ = nullptr;
  QMenu* languageMenu_ = nullptr;
  QMenu* themeMenu_ = nullptr;
  QMenu* dataMenu_ = nullptr;
  QMenu* windowMenu_ = nullptr;
  QMenu* helpMenu_ = nullptr;

  QStackedWidget* mainStack_ = nullptr;
  PracticeView* practiceView_ = nullptr;
  StatsView* statsView_ = nullptr;
};

} // namespace weakkey::ui
