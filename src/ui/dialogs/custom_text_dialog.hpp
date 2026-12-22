#pragma once

#include "core/session_generator.hpp"

#include <QDialog>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace weakkey::ui {

// Paste any English passage and practice it verbatim. The text lives in memory only; finished
// rounds are kept out of the adaptive model and saved to history only on explicit request.
class CustomTextDialog : public QDialog {
  Q_OBJECT

 public:
  explicit CustomTextDialog(const core::CustomTextRequest& initial, QWidget* parent = nullptr, bool code = false,
                            bool skipIndent = false, bool zhTrack = false);
  core::CustomTextRequest request() const;
  bool importLexiconRequested() const { return importLexiconRequested_; }

 private:
  void retranslateUi();
  void refreshTheme();
  void refreshPreview();

  bool code_ = false;
  bool skipIndent_ = false;
  bool zhTrack_ = false;
  bool importLexiconRequested_ = false;
  QLabel* titleLabel_ = nullptr;
  QLabel* hintLabel_ = nullptr;
  QPlainTextEdit* editor_ = nullptr;
  QCheckBox* keepCase_ = nullptr;
  QCheckBox* keepPunct_ = nullptr;
  QLabel* previewTitle_ = nullptr;
  QPlainTextEdit* preview_ = nullptr;
  QLabel* countLabel_ = nullptr;
  QLabel* privacyLabel_ = nullptr;
  QPushButton* importLexiconBtn_ = nullptr;
  QPushButton* cancelBtn_ = nullptr;
  QPushButton* startBtn_ = nullptr;
};

} // namespace weakkey::ui
