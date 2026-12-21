#pragma once

#include "core/metrics_engine.hpp"
#include "core/types.hpp"

#include <QDialog>
#include <QStringList>
#include <vector>

class QLabel;
class QPushButton;
class QTextBrowser;
class QHBoxLayout;
class QTimer;

namespace weakkey::ui {

class MiniSparklineWidget;

class DetailDialog : public QDialog {
  Q_OBJECT

 public:
  using FocusMap = std::map<std::string, core::FocusItemStatus>;
  DetailDialog(bool isLetter,
               const QString& key,
               const QStringList& nearbyKeys,
               const std::vector<core::SessionRecord>& sessions,
               const core::AggregateStats& agg,
               const core::ImpactModel& impact,
               const core::AppSettings& settings,
               FocusMap globalFocus,
               QWidget* parent = nullptr);

 signals:
  void toggleManualFocusRequested(bool isLetter, const QString& key);
  void switchKeyRequested(bool isLetter, const QString& newKey);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

 private:
  struct NavEntry {
    bool isLetter;
    QString key;
    QStringList nearby;
  };

  void setupUi();
  void retranslateUi();
  void refreshTheme();
  void refreshFocusButton();
  void refreshNearby();
  void navigateTo(NavEntry entry);
  bool goBack();
  void showEntry(NavEntry entry);
  void loadKey();

  bool isLetter_ = true;
  QString currentKey_;
  QStringList nearbyKeys_;
  std::vector<NavEntry> history_;
  std::vector<core::SessionRecord> sessions_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  core::AppSettings settings_;
  FocusMap globalFocus_;

  QLabel* titleLabel_ = nullptr;
  QLabel* summaryLabel_ = nullptr;
  QLabel* evictionNotice_ = nullptr;
  QTimer* evictionTimer_ = nullptr;
  QPushButton* backBtn_ = nullptr;
  QPushButton* focusToggleBtn_ = nullptr;
  QPushButton* closeBtn_ = nullptr;
  QWidget* nearbyContainer_ = nullptr;
  QHBoxLayout* nearbyLayout_ = nullptr;
  MiniSparklineWidget* latSpark_ = nullptr;
  MiniSparklineWidget* errSpark_ = nullptr;
  QTextBrowser* detailsBrowser_ = nullptr;
};

} // namespace weakkey::ui
