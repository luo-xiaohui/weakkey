#pragma once

#include "core/types.hpp"

#include <QStringList>
#include <QWidget>
#include <unordered_map>
#include <vector>

class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTextBrowser;

namespace weakkey::core {
class HistoryCache;
}

namespace weakkey::ui {

class MetricTile;
class ScatterPlotWidget;
class TrendChartWidget;

class StatsView : public QWidget {
  Q_OBJECT

 public:
  explicit StatsView(QWidget* parent = nullptr);

  void refreshData(const core::AppSettings& settings,
                   const std::vector<core::SessionRecord>& allSessions,
                   const std::unordered_map<std::string, core::SessionSummary>& summaries,
                   const core::AggregateStats& globalAgg,
                   const core::ImpactModel& globalImpact);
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
  void deleteSessionRequested(const QString& sessionId);
  void startDrillRequested(const QString& sessionId);
  void replaySessionRequested(const QString& sessionId);
  void basisChanged(const QString& basis);
  void startPracticeRequested();

 private:
  void setupUi();
  void rebuildFilteredViews();
  void repopulateViews();
  void populateOverviewTab(const std::vector<core::SessionRecord>& filtered,
                           const core::AggregateStats& agg,
                           const core::ImpactModel& imp);
  void populateTrendTab(const std::vector<core::SessionRecord>& filtered);
  void populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp);
  void populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp);
  void populateErrorsTab(const core::AggregateStats& agg);
  void populateRecordsTab(const std::vector<core::SessionRecord>& filtered);
  void restyleForTheme();
  void updateTrendHint();
  void positionMatrixCorner();
  void updateRecordActions();
  QString selectedRecordId() const;
  void confirmDeleteRecord(const QString& sessionId);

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

  int recordsPage_ = 0;
  static constexpr int kRecordsPerPage = 15;
  QString highlightedSessionId_;

  QStackedWidget* rootStack_ = nullptr;
  QLabel* firstRunTitle_ = nullptr;
  QLabel* firstRunBody_ = nullptr;
  QLabel* firstRunProgress_ = nullptr;
  QPushButton* firstRunStartBtn_ = nullptr;
  QPushButton* firstRunDemoBtn_ = nullptr;
  QLabel* rangeLabel_ = nullptr;
  QLabel* modeLabel_ = nullptr;
  QLabel* trendMetricLabel_ = nullptr;
  QLabel* trendBasisLabel_ = nullptr;
  QLabel* trendHelpIcon_ = nullptr;
  QLabel* minBigramLabel_ = nullptr;
  QLabel* matrixTitle_ = nullptr;
  QLabel* pairsTitle_ = nullptr;
  QLabel* recordsHint_ = nullptr;
  QComboBox* rangeCombo_ = nullptr;
  QComboBox* modeCombo_ = nullptr;
  QLabel* filterCountLabel_ = nullptr;
  QPushButton* resetFilterBtn_ = nullptr;
  QTabWidget* tabs_ = nullptr;

  // Overview tab
  QStackedWidget* overviewStack_ = nullptr;
  QLabel* emptyTitle_ = nullptr;
  QLabel* emptyBody_ = nullptr;
  QPushButton* emptyActionBtn_ = nullptr;
  std::vector<MetricTile*> overviewTiles_;
  QTextBrowser* overviewBrowser_ = nullptr;

  // Trend tab
  QComboBox* trendMetricCombo_ = nullptr;
  QComboBox* trendBasisCombo_ = nullptr;
  QLabel* trendHintLabel_ = nullptr;
  QLabel* trendRangeLabel_ = nullptr;
  QPushButton* trendResetZoomBtn_ = nullptr;
  TrendChartWidget* trendChart_ = nullptr;

  // Letters tab
  ScatterPlotWidget* letterScatter_ = nullptr;
  QTableWidget* letterTable_ = nullptr;

  // Bigrams tab
  QSpinBox* minBigramNSpin_ = nullptr;
  ScatterPlotWidget* bigramScatter_ = nullptr;
  QTableWidget* bigramTable_ = nullptr;

  // Errors tab
  QTextBrowser* errorsSummaryBrowser_ = nullptr;
  QTableWidget* confusionMatrixTable_ = nullptr;
  QLabel* matrixCornerLabel_ = nullptr;
  QTableWidget* confusionPairsTable_ = nullptr;

  // Records tab
  QTableWidget* recordsTable_ = nullptr;
  QPushButton* recordReplayBtn_ = nullptr;
  QPushButton* recordDrillBtn_ = nullptr;
  QPushButton* recordDeleteBtn_ = nullptr;
  QSplitter* lettersSplit_ = nullptr;
  QSplitter* bigramsSplit_ = nullptr;
  QSplitter* errorsSplit_ = nullptr;
  QSplitter* errorsBottomSplit_ = nullptr;
  QLabel* recordsPageLabel_ = nullptr;
  QPushButton* recordsPrevBtn_ = nullptr;
  QPushButton* recordsNextBtn_ = nullptr;
};

} // namespace weakkey::ui
