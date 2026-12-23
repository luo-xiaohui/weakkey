#pragma once

#include "core/canonical_v3.hpp"
#include "core/types.hpp"

#include <QFrame>
#include <QString>
#include <array>
#include <vector>

class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class QWidget;

namespace weakkey::ui {

struct DeckItem {
  QString bankId;
  QString name;
  QString lang;  // "en" | "zh" | "code"
  int wordCount = 0;
  bool isBuiltin = false;
  bool sandbox = false;
};

class DeckRowWidget;

class DeckPickerPopover : public QFrame {
  Q_OBJECT

 public:
  explicit DeckPickerPopover(QWidget* parent = nullptr);

  void setState(weakkey::v3::Track track,
                weakkey::v3::SchemeId scheme,
                core::KeyboardLayoutId layout,
                const QString& activeBankId,
                const std::vector<DeckItem>& customDecks);

  void showBelow(QWidget* anchor);

 signals:
  void trackSelected(weakkey::v3::Track track);
  void schemeSelected(weakkey::v3::SchemeId scheme);
  void deckSelected(const QString& bankId);
  void manageLexiconsRequested();

 protected:
  void keyPressEvent(QKeyEvent* event) override;

 private:
  void setupUi();
  void retranslateUi();
  void refreshTheme();
  void applyThemeStyles();
  void rebuildDynamicSections();
  void updateTrackSelection();
  void updateSchemeSelection();

  weakkey::v3::Track track_ = weakkey::v3::Track::En;
  weakkey::v3::SchemeId scheme_ = weakkey::v3::SchemeId::None;
  core::KeyboardLayoutId layout_ = core::KeyboardLayoutId::QwertyUs;
  QString activeBankId_;
  std::vector<DeckItem> customDecks_;

  QWidget* card_ = nullptr;
  std::array<QPushButton*, 4> modeBtns_{};       // En | Zh | Code | Letter groups
  QWidget* zhSchemeSection_ = nullptr;
  std::array<QPushButton*, 6> zhSchemeBtns_{};   // Quanpin + 5 Shuangpin (3+3)
  QLabel* layoutHintBanner_ = nullptr;
  QWidget* codeSchemeSection_ = nullptr;
  std::array<QPushButton*, 5> codeSchemeBtns_{}; // 5 Code packs (3+2)

  QWidget* keysSchemeSection_ = nullptr;
  std::array<QPushButton*, 2> keysSchemeBtns_{}; // Random | Natural
  QLabel* keysNoteLabel_ = nullptr;

  QLabel* builtinHeaderLabel_ = nullptr;
  DeckRowWidget* builtinRow_ = nullptr;
  QLabel* customHeaderLabel_ = nullptr;
  QScrollArea* customScroll_ = nullptr;
  QWidget* customListContainer_ = nullptr;
  QVBoxLayout* customListLayout_ = nullptr;
  QPushButton* manageBtn_ = nullptr;
};

} // namespace weakkey::ui
