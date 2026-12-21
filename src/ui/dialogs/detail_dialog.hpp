#pragma once

#include "core/canonical_v3.hpp"
#include "core/metrics_engine.hpp"
#include "core/types.hpp"

#include <QDialog>
#include <QStringList>
#include <optional>
#include <string>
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

  struct V3Context {
    core::ScopeKey scope{};
    v3::Track track = v3::Track::En;
    v3::SchemeId scheme = v3::SchemeId::None;
    QString displayLabel;
    std::optional<core::FocusCapsuleVM> capsule;
    std::optional<core::CausalReasonVM> causal;
    std::vector<std::pair<QString, int>> zhErrorExamples;  // (hanzi/word, count)
    std::optional<int> shuangpinFadeLevel;                 // 0..3 (L0..L3)
    QString shuangpinSlotKey;
  };

  void setV3Context(const V3Context& ctx);

 signals:
  void toggleManualFocusRequested(bool isLetter, const QString& key);
  void switchKeyRequested(bool isLetter, const QString& newKey);
  void resetShuangpinFadeRequested(const QString& slotKey);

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
  std::optional<V3Context> v3Ctx_;

  QLabel* keyBadgeLabel_ = nullptr;
  QLabel* titleTextLabel_ = nullptr;
  QLabel* metaLabel_ = nullptr;
  QLabel* stateBadgeLabel_ = nullptr;
  QLabel* summaryLabel_ = nullptr;
  QLabel* evictionNotice_ = nullptr;
  QTimer* evictionTimer_ = nullptr;
  QPushButton* backBtn_ = nullptr;
  QPushButton* focusToggleBtn_ = nullptr;
  QPushButton* resetFadeBtn_ = nullptr;
  QPushButton* closeBtn_ = nullptr;
  QWidget* nearbyContainer_ = nullptr;
  QHBoxLayout* nearbyLayout_ = nullptr;
  MiniSparklineWidget* latSpark_ = nullptr;
  MiniSparklineWidget* errSpark_ = nullptr;
  QTextBrowser* detailsBrowser_ = nullptr;
};

} // namespace weakkey::ui
