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
  explicit CustomTextDialog(const core::CustomTextRequest& initial, QWidget* parent = nullptr);
  core::CustomTextRequest request() const;

 private:
  void retranslateUi();
  void refreshTheme();
  void refreshPreview();

  QLabel* titleLabel_ = nullptr;
  QLabel* hintLabel_ = nullptr;
  QPlainTextEdit* editor_ = nullptr;
  QCheckBox* keepCase_ = nullptr;
  QCheckBox* keepPunct_ = nullptr;
  QLabel* previewTitle_ = nullptr;
  QPlainTextEdit* preview_ = nullptr;
  QLabel* countLabel_ = nullptr;
  QLabel* privacyLabel_ = nullptr;
  QPushButton* cancelBtn_ = nullptr;
  QPushButton* startBtn_ = nullptr;
};

} // namespace weakkey::ui
