#pragma once

#include "core/types.hpp"
#include "core/wordlist_codec.hpp"

#include <QDialog>
#include <QString>
#include <array>
#include <string>
#include <unordered_map>
#include <vector>

class QCheckBox;
class QComboBox;
class QDragEnterEvent;
class QDropEvent;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;
class QWidget;

namespace weakkey::ui {

class LexiconImportDialog : public QDialog {
  Q_OBJECT

 public:
  explicit LexiconImportDialog(QWidget* parent = nullptr);

  const core::WordBankRecord& importedBank() const { return finalBank_; }
  bool practiceImmediately() const { return practiceNow_; }

 signals:
  void importCompleted(const weakkey::core::WordBankRecord& bank, bool practiceNow);

 protected:
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;

 private:
  struct PolyphoneRow {
    std::string key;
    std::string recommended;
    QLineEdit* customInput = nullptr;
    QLabel* errorLabel = nullptr;
    bool invalid = false;
  };

  void setupUi();
  void retranslateUi();
  void refreshTheme();
  void goToStep(int step);
  void updateStepHeader();
  void updateNavButtons();
  bool shouldSkipPolyphoneStep() const;
  bool hasInvalidPolyphoneInput() const;

  void loadFileFromPath(const QString& filePath);
  void onChooseFile();
  void runPreflight();
  void rebuildPolyphoneStep();
  void acceptAllRecommendedPolyphones();
  void populateConfirmStep();
  void finalizeImport(bool practiceNow);

  int currentStep_ = 0;
  std::string overrideLang_;  // "", "en", or "zh"
  std::string overrideKind_;  // "", "list", or "corpus"
  std::string selectedFreqMode_ = "auto";
  std::unordered_map<std::string, std::string> polyphoneOverrides_;
  core::WordlistPreview preview_;
  core::WordBankRecord finalBank_;
  bool practiceNow_ = false;
  bool confirmDetailsExpanded_ = false;

  QLabel* titleLabel_ = nullptr;
  std::array<QLabel*, 4> stepBadges_{};
  std::array<QLabel*, 3> stepConnectors_{};
  QStackedWidget* stack_ = nullptr;

  // Step 1: Source input
  QFrame* dropZone_ = nullptr;
  QLabel* dropHintLabel_ = nullptr;
  QPushButton* chooseFileBtn_ = nullptr;
  QLabel* fileStatusLabel_ = nullptr;
  QLabel* nameLabel_ = nullptr;
  QLineEdit* nameEdit_ = nullptr;
  QLabel* pasteLabel_ = nullptr;
  QPlainTextEdit* pasteEdit_ = nullptr;

  // Step 2: 4-card preflight report + lang/kind override
  std::array<QFrame*, 4> kpiCards_{};
  std::array<QLabel*, 4> kpiTitles_{};
  std::array<QLabel*, 4> kpiValues_{};
  std::array<QLabel*, 4> kpiSubs_{};
  QLabel* langOverrideLabel_ = nullptr;
  QComboBox* langOverrideCombo_ = nullptr;
  QLabel* kindDetectLabel_ = nullptr;
  QPushButton* kindListBtn_ = nullptr;
  QPushButton* kindCorpusBtn_ = nullptr;
  QLabel* preflightWarningLabel_ = nullptr;

  // Step 3: Offline polyphone disambiguation
  QLabel* polyHintLabel_ = nullptr;
  QPushButton* acceptAllPolyBtn_ = nullptr;
  QWidget* polyListContainer_ = nullptr;
  QVBoxLayout* polyListLayout_ = nullptr;
  std::vector<PolyphoneRow> polyRows_;

  // Step 4: Confirm & save / practice
  QLabel* confirmSummaryLabel_ = nullptr;
  QFrame* confirmPreviewBox_ = nullptr;
  QLabel* confirmPreviewLabel_ = nullptr;
  QLabel* freqLabel_ = nullptr;
  std::array<QPushButton*, 3> freqBtns_{};
  QCheckBox* sandboxCheck_ = nullptr;
  QPushButton* confirmDetailsToggleBtn_ = nullptr;
  QLabel* confirmDetailsBodyLabel_ = nullptr;

  // Footer navigation
  QPushButton* cancelBtn_ = nullptr;
  QPushButton* backBtn_ = nullptr;
  QPushButton* nextBtn_ = nullptr;
  QPushButton* saveOnlyBtn_ = nullptr;
  QPushButton* savePracticeBtn_ = nullptr;
};

} // namespace weakkey::ui
