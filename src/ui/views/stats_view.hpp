#pragma once

#include "core/types.hpp"

#include <QStringList>
#include <QWidget>
#include <array>
#include <map>
#include <unordered_map>
#include <vector>

class QBoxLayout;
class QButtonGroup;
class QComboBox;
class QFrame;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QStackedWidget;
class QTableView;
class QTableWidget;

namespace weakkey::core {
class HistoryCache;
}

namespace weakkey::ui {

class MetricTile;
class RecordsTableModel;
class ScatterPlotWidget;
class TrendChartWidget;

struct LatencyTrend {
  double change = 0.0;
  double deltaMs = 0.0;
};

class StatsView : public QWidget {
  Q_OBJECT

 public:
  explicit StatsView(QWidget* parent = nullptr);

  void refreshData(const core::AppSettings& settings,
                   const std::vector<core::SessionRecord>& allSessions,
                   const std::unordered_map<std::string, core::SessionSummary>& summaries,
                   const core::AggregateStats& globalAgg,
                   const core::ImpactModel& globalImpact);
  void refreshManualFocus(const core::AppSettings& settings);
  void jumpToRecord(const QString& sessionId);
  std::vector<core::SessionRecord> activeFilteredSessions() const;
  void setCurrentTab(int index);
  int currentTab() const;
  // Shared cache; only ever synced against the full (unfiltered) history.
  void setHistoryCache(core::HistoryCache* cache) { historyCache_ = cache; }
  void setDemoMode(bool demo);
  void retranslateUi();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 signals:
  void filterSettingsChanged(core::StatsRange range, const QString& statsMode,
                             const QString& statsTab, int minBigramN);
  void exploreDemoRequested();
  void settingsChanged(const core::AppSettings& settings);
  void openDetailRequested(bool isLetter, const QString& key, const QStringList& nearbyKeys);
  void toggleManualFocusRequested(bool isLetter, const QString& key);
  void clearManualFocusRequested(bool isLetter);
  void deleteSessionRequested(const QString& sessionId);
  void startDrillRequested(const QString& sessionId);
  void replaySessionRequested(const QString& sessionId);
  void basisChanged(const QString& basis);
  void startPracticeRequested();

 private:
  static constexpr int kTabCount = 6;

  void setupUi();
  QWidget* buildOverviewPage();
  QWidget* buildTrendPage();
  QWidget* buildLettersPage();
  QWidget* buildBigramsPage();
  QWidget* buildErrorsPage();
  QWidget* buildRecordsPage();

  void rebuildFilteredViews();
  void repopulateViews();
  // Per-tab dirty flags: only the visible page is rebuilt eagerly; the rest on first show.
  void markAllTabsDirty();
  void refreshTabIfDirty(int index);
  void populateTab(int index);
  void selectTab(int index, bool silent);
  void syncNavFonts();
  void emitFilterChanges();

  void populateOverviewTab(const std::vector<core::SessionRecord>& filtered,
                           const core::AggregateStats& agg,
                           const core::ImpactModel& imp);
  void populateTrendTab(const std::vector<core::SessionRecord>& filtered);
  void populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly = false);
  void populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly = false);
  void populateErrorsTab(const core::AggregateStats& agg);
  void populateRecordsTab(const std::vector<core::SessionRecord>& filtered);
  void restyleForTheme();
  void updateTrendHint();
  void positionMatrixCorner();
  void updateRecordActions();
  QString selectedRecordId() const;
  void confirmDeleteRecord(const QString& sessionId);
  void handleOverviewLink(const QString& link);

  // Layout helpers
  void refitFilterControls();
  void updateNavWidth();
  void updateNavHint();
  void refreshNavIcons();
  void updateScatterHeights();
  void fitTableHeight(QTableWidget* table);
  void applyBigramRowLimit();
  void updateErrorsLayoutDirection();
  void rebuildFocusChips(bool isLetter, const std::vector<std::string>& recommended);
  void forwardWheelToOuterScroll(QTableWidget* table, QScrollArea* outer);

  std::vector<core::SessionRecord> filterSessions() const;

  core::AppSettings settings_;
  core::HistoryCache* historyCache_ = nullptr;
  bool demoMode_ = false;
  std::vector<core::SessionRecord> allSessions_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats globalAgg_;
  core::ImpactModel globalImpact_;

  // Last filtered snapshot, reused for theme-only restyling (no data recomputation).
  std::vector<core::SessionRecord> cachedFiltered_;
  core::AggregateStats cachedAgg_;
  core::ImpactModel cachedImp_;
  std::map<std::string, LatencyTrend> letterTrends_;
  std::map<std::string, LatencyTrend> bigramTrends_;
  std::array<bool, kTabCount> tabDirty_{};

  bool resetRecordScroll_ = false;
  static constexpr int kBigramRowLimit = 60;
  bool bigramShowAll_ = false;

  QStackedWidget* rootStack_ = nullptr;
  QLabel* firstRunTitle_ = nullptr;
  QLabel* firstRunBody_ = nullptr;
  QLabel* firstRunProgress_ = nullptr;
  QPushButton* firstRunStartBtn_ = nullptr;
  QPushButton* firstRunDemoBtn_ = nullptr;

  // Filter bar + left navigation
  QComboBox* rangeCombo_ = nullptr;
  QComboBox* modeCombo_ = nullptr;
  QLabel* filterCountLabel_ = nullptr;
  QPushButton* resetFilterBtn_ = nullptr;
  QListWidget* statsNav_ = nullptr;
  QLabel* navHint_ = nullptr;
  QStackedWidget* pages_ = nullptr;

  // Overview tab
  QStackedWidget* overviewStack_ = nullptr;
  QLabel* emptyTitle_ = nullptr;
  QLabel* emptyBody_ = nullptr;
  QPushButton* emptyActionBtn_ = nullptr;
  std::vector<MetricTile*> overviewTiles_;
  QFrame* progressCard_ = nullptr;
  QLabel* progressTitle_ = nullptr;
  QLabel* progressBody_ = nullptr;
  QLabel* progressNote_ = nullptr;
  QLabel* focusTitle_ = nullptr;
  QLabel* focusLetterBody_ = nullptr;
  QLabel* focusBigramBody_ = nullptr;
  QLabel* bnLetterTitle_ = nullptr;
  QLabel* bnLetterBody_ = nullptr;
  QLabel* bnLetterLink_ = nullptr;
  QLabel* bnBigramTitle_ = nullptr;
  QLabel* bnBigramBody_ = nullptr;
  QLabel* bnBigramLink_ = nullptr;
  QLabel* errMixTitle_ = nullptr;
  QLabel* errMixBody_ = nullptr;
  QLabel* errMixLink_ = nullptr;

  // Trend tab
  QButtonGroup* trendMetricGroup_ = nullptr;
  QButtonGroup* trendBasisGroup_ = nullptr;
  QLabel* trendHintLabel_ = nullptr;
  QLabel* trendRangeLabel_ = nullptr;
  QPushButton* trendResetZoomBtn_ = nullptr;
  TrendChartWidget* trendChart_ = nullptr;

  // Letters tab
  QScrollArea* lettersScroll_ = nullptr;
  QLabel* letterMapTitle_ = nullptr;
  QLabel* letterTableTitle_ = nullptr;
  QStackedWidget* letterChipsStack_ = nullptr;
  ScatterPlotWidget* letterScatter_ = nullptr;
  QTableWidget* letterTable_ = nullptr;

  // Bigrams tab
  QScrollArea* bigramsScroll_ = nullptr;
  QLabel* bigramMapTitle_ = nullptr;
  QLabel* bigramTableTitle_ = nullptr;
  QLabel* minBigramLabel_ = nullptr;
  QSpinBox* minBigramNSpin_ = nullptr;
  QStackedWidget* bigramChipsStack_ = nullptr;
  ScatterPlotWidget* bigramScatter_ = nullptr;
  QTableWidget* bigramTable_ = nullptr;
  QPushButton* bigramShowAllBtn_ = nullptr;

  // Errors tab
  QScrollArea* errorsScroll_ = nullptr;
  QLabel* errorKindsTitle_ = nullptr;
  QLabel* errorKindsNote_ = nullptr;
  QGridLayout* errorKindsGrid_ = nullptr;
  QBoxLayout* errorsPairLayout_ = nullptr;
  QLabel* matrixTitle_ = nullptr;
  QLabel* pairsTitle_ = nullptr;
  QTableWidget* confusionMatrixTable_ = nullptr;
  QLabel* matrixCornerLabel_ = nullptr;
  QTableWidget* confusionPairsTable_ = nullptr;

  // Records tab
  QTableView* recordsTable_ = nullptr;
  RecordsTableModel* recordsModel_ = nullptr;
  QLabel* recordsHint_ = nullptr;
  QPushButton* recordReplayBtn_ = nullptr;
  QPushButton* recordDrillBtn_ = nullptr;
  QPushButton* recordDeleteBtn_ = nullptr;
  QLabel* recordsCountLabel_ = nullptr;
};

} // namespace weakkey::ui
