#pragma once

#include "core/types.hpp"

#include <QDialog>
#include <QString>
#include <array>
#include <functional>
#include <vector>

class QAbstractButton;
class QAction;
class QFrame;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QStackedWidget;
class QWidget;

namespace weakkey::ui {

class LexiconManagerDialog : public QDialog {
  Q_OBJECT

 public:
  using SaveHandler = std::function<bool(const core::WordBankRecord&, QString* errorOut)>;
  using DeleteHandler = std::function<bool(const QString& bankId, QString* errorOut)>;
  using ImportHandler = std::function<bool(const core::WordBankRecord&, bool practiceNow, QString* errorOut)>;

  explicit LexiconManagerDialog(QWidget* parent = nullptr);

  void setWordBanks(const std::vector<core::WordBankRecord>& customBanks,
                    const QString& activeBankId);
  void selectBankById(const QString& bankId);
  void setPersistenceHandlers(SaveHandler onSave, DeleteHandler onDelete, ImportHandler onImport);

 signals:
  void activeBankChanged(const QString& bankId);
  void bankUpdated(const weakkey::core::WordBankRecord& bank);
  void bankDeleted(const QString& bankId);
  void bankImported(const weakkey::core::WordBankRecord& bank, bool practiceNow);
  void importRequested();

 private:
  void setupUi();
  void retranslateUi();
  void refreshTheme();
  void rebuildList();
  void onSelectionChanged(QListWidgetItem* current, QListWidgetItem* previous);
  void refreshDetailPane();

  core::WordBankRecord* selectedCustomBank();
  const core::WordBankRecord* selectedCustomBank() const;

  void onExportBuiltinTemplate(bool csvBom);
  void onSetCurrentBank();
  void onRenameCustomBank();
  void onDeleteCustomBank();
  void onCustomFreqModeClicked(const std::string& mode);
  void onCustomSandboxToggled(bool checked);
  void onExportCustomBank();
  void onOpenImportWizard();
  void showStatusMessage(bool ok, const QString& text);

  std::vector<core::WordBankRecord> customBanks_;
  QString activeBankId_;
  QString selectedBankId_;
  bool updatingUi_ = false;
  bool lastStatusOk_ = true;
  bool detailsExpanded_ = false;
  SaveHandler saveHandler_;
  DeleteHandler deleteHandler_;
  ImportHandler importHandler_;

  // Left pane
  QListWidget* bankList_ = nullptr;
  QPushButton* importBtn_ = nullptr;

  // Right pane card
  QFrame* detailCard_ = nullptr;
  QStackedWidget* detailStack_ = nullptr;

  // Built-in detail page (index 0)
  QLabel* builtinTitleLabel_ = nullptr;
  QLabel* builtinMetaLabel_ = nullptr;
  QLabel* builtinDescLabel_ = nullptr;
  QLabel* builtinPreviewHeading_ = nullptr;
  QFrame* builtinPreviewBox_ = nullptr;
  QLabel* builtinPreviewLabel_ = nullptr;
  QPushButton* exportTemplateBtn_ = nullptr;
  QMenu* exportTemplateMenu_ = nullptr;
  QAction* exportTsvAction_ = nullptr;
  QAction* exportCsvAction_ = nullptr;
  QPushButton* setBuiltinActiveBtn_ = nullptr;
  QLabel* builtinActiveBadge_ = nullptr;

  // Custom detail page (index 1)
  QLabel* customTitleLabel_ = nullptr;
  QLabel* customMetaLabel_ = nullptr;
  QPushButton* renameBtn_ = nullptr;
  QPushButton* deleteBtn_ = nullptr;
  QLabel* customPreviewHeading_ = nullptr;
  QFrame* customPreviewBox_ = nullptr;
  QLabel* customPreviewLabel_ = nullptr;
  QLabel* freqHeadingLabel_ = nullptr;
  QFrame* freqSegFrame_ = nullptr;
  std::array<QPushButton*, 3> freqBtns_{};
  QLabel* sandboxTitleLabel_ = nullptr;
  QLabel* sandboxSubLabel_ = nullptr;
  QAbstractButton* sandboxSwitch_ = nullptr;
  QPushButton* detailsToggleBtn_ = nullptr;
  QLabel* detailsBodyLabel_ = nullptr;
  QPushButton* setCustomActiveBtn_ = nullptr;
  QLabel* customActiveBadge_ = nullptr;
  QPushButton* exportCustomBtn_ = nullptr;

  QLabel* statusLabel_ = nullptr;
  QPushButton* closeBtn_ = nullptr;
};

} // namespace weakkey::ui
