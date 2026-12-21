#pragma once

#include "core/types.hpp"

#include <QDialog>
#include <QString>
#include <array>
#include <vector>

class QCheckBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QStackedWidget;
class QWidget;

namespace weakkey::ui {

class LexiconManagerDialog : public QDialog {
  Q_OBJECT

 public:
  explicit LexiconManagerDialog(QWidget* parent = nullptr);

  void setWordBanks(const std::vector<core::WordBankRecord>& customBanks,
                    const QString& activeBankId);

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

  // Left pane
  QListWidget* bankList_ = nullptr;
  QPushButton* importBtn_ = nullptr;

  // Right pane
  QStackedWidget* detailStack_ = nullptr;

  // Built-in detail page (index 0)
  QLabel* builtinTitleLabel_ = nullptr;
  QLabel* builtinReadonlyBadge_ = nullptr;
  QLabel* builtinMetaLabel_ = nullptr;
  QPushButton* exportTsvTemplateBtn_ = nullptr;
  QPushButton* exportCsvTemplateBtn_ = nullptr;
  QPushButton* setBuiltinActiveBtn_ = nullptr;

  // Custom detail page (index 1)
  QLabel* customTitleLabel_ = nullptr;
  QLabel* customMetaLabel_ = nullptr;
  QPushButton* renameBtn_ = nullptr;
  QPushButton* deleteBtn_ = nullptr;
  QLabel* freqHeadingLabel_ = nullptr;
  std::array<QPushButton*, 3> freqBtns_{};
  QLabel* provenanceLabel_ = nullptr;
  QCheckBox* sandboxCheck_ = nullptr;
  QPushButton* setCustomActiveBtn_ = nullptr;
  QPushButton* exportCustomBtn_ = nullptr;

  QLabel* statusLabel_ = nullptr;
  QPushButton* closeBtn_ = nullptr;
};

} // namespace weakkey::ui
