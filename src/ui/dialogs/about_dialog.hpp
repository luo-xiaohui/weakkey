#pragma once

#include <QDialog>
#include <QIcon>
#include <QPixmap>
#include <QString>

class QLabel;
class QPushButton;

namespace weakkey::ui {

// Application icon: resources/AppIcon.png from the macOS bundle Resources folder or next to the
// executable, falling back to a vector rendering of the WeakKey "W" mark.
QPixmap appIconPixmap(int logicalPx, qreal devicePixelRatio = 2.0);
QIcon appIcon();

class AboutDialog : public QDialog {
  Q_OBJECT

 public:
  // dataLocation: database file path, or empty for in-memory / demo sessions (never shown then).
  explicit AboutDialog(const QString& dataLocation, QWidget* parent = nullptr);

 private:
  void retranslateUi();
  void refreshTheme();

  QString dataLocation_;
  QLabel* iconLabel_ = nullptr;
  QLabel* nameLabel_ = nullptr;
  QLabel* versionLabel_ = nullptr;
  QLabel* taglineLabel_ = nullptr;
  QLabel* linksLabel_ = nullptr;
  QWidget* dataRowWidget_ = nullptr;
  QLabel* dataLabel_ = nullptr;
  QPushButton* copyPathBtn_ = nullptr;
  QPushButton* revealPathBtn_ = nullptr;
  QLabel* creditsLabel_ = nullptr;
  QPushButton* aboutQtBtn_ = nullptr;
  QPushButton* closeBtn_ = nullptr;
};

} // namespace weakkey::ui
