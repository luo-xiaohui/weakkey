#pragma once

#include "core/types.hpp"
#include "storage/session_repository.hpp"

#include <QMainWindow>
#include <QPointer>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QAction;
class QComboBox;
class QFrame;
class QLabel;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QMenu;
class QTimer;

namespace weakkey::ui {

class DataDialog;
class PracticeView;
class StatsView;

class MainWindow : public QMainWindow {
  Q_OBJECT

 public:
  explicit MainWindow(std::unique_ptr<storage::ISessionRepository> repo,
                      const QString& dbPath,
                      QWidget* parent = nullptr);

  void setStorageWarning(const QString& message);
  void switchToStatsTab(int tabIndex);
  void switchToPracticeView();
  bool importBackupFile(const QString& filePath, QString* messageOut = nullptr);
  void openDetailDialogFor(bool isLetter, const QString& key, const QStringList& nearby = {});

 protected:
  void closeEvent(QCloseEvent* event) override;

 private:
  void setupUi();
  void setupActionsAndMenus();
  void restoreWindowState();
  void saveWindowState();
  void loadFromRepository();
  void recomputeDerivedStats();
  void syncToolbarControls();
  void updatePracticeControlsVisibility();
  void updateBackupCountBadge();
  void openDisplayMenu();
  void openDataDialog();
  void refreshDataDialog();
  void showAboutDialog();
  void onSessionCompleted(const core::SessionRecord& record);
  void onDeleteSession(const QString& sessionId);
  void onToggleManualFocus(bool isLetter, const QString& key, bool allowUndo);
  void undoManualFocus(const QString& key);
  void applyManualFocus();
  void replayRecord(const QString& sessionId);
  bool blockDuringTimedTest();

  // Stats are rebuilt lazily: only while visible, otherwise flagged dirty until shown.
  void refreshStatsView();
  void saveSettingsOrWarn(const QString& context);

  bool retryPendingSaves();
  std::unordered_set<std::string> unbackedPendingIds() const;
  void updateUnsavedBanner();
  void showNotice(const QString& message, int msec = 4000);

  std::unique_ptr<storage::ISessionRepository> repo_;
  const bool memoryOnly_;
  QString dbPath_;
  core::AppSettings settings_;
  struct FocusUndo {
    QString key;
    std::vector<std::string> before;
  };
  FocusUndo letterUndo_;
  FocusUndo bigramUndo_;
  std::vector<core::SessionRecord> sessions_;
  std::vector<core::SessionRecord> pendingUnsaved_;
  std::unordered_set<std::string> exportedPendingIds_;
  QPointer<DataDialog> activeDataDialog_;
  QString lastSaveError_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  bool statsDirty_ = true;

  QWidget* practiceToolbarGroup_ = nullptr;
  QComboBox* modeCombo_ = nullptr;
  QSpinBox* lenSpin_ = nullptr;
  QComboBox* targetAccCombo_ = nullptr;
  QPushButton* displayBtn_ = nullptr;
  QPushButton* brandBtn_ = nullptr;
  QPushButton* practiceNavBtn_ = nullptr;
  QPushButton* statsNavBtn_ = nullptr;
  QPushButton* dataBtn_ = nullptr;
  QLabel* storageBanner_ = nullptr;
  QFrame* unsavedBanner_ = nullptr;
  QLabel* unsavedLabel_ = nullptr;
  QLabel* noticeLabel_ = nullptr;
  QTimer* noticeTimer_ = nullptr;

  QAction* practiceAct_ = nullptr;
  QAction* statsAct_ = nullptr;
  QAction* dataAct_ = nullptr;
  QAction* displayAct_ = nullptr;
  QAction* aboutAct_ = nullptr;

  QStackedWidget* mainStack_ = nullptr;
  PracticeView* practiceView_ = nullptr;
  StatsView* statsView_ = nullptr;
};

} // namespace weakkey::ui
