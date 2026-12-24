#pragma once

#include "core/canonical_v3.hpp"
#include "core/types.hpp"
#include "ui/dialogs/detail_dialog.hpp"

#include <QStringList>
#include <QWidget>
#include <functional>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QBoxLayout;
class QButtonGroup;
class QCheckBox;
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
class TrainingEngineV3;
}

namespace weakkey::ui {

class MetricTile;
class RecordsTableModel;
class ScatterPlotWidget;
class ShiftDiagnosticsCard;
class TrendChartWidget;
class FocusProgressGroupWidget;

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
  std::function<void(core::TrainingEngineV3&)> syncClock;
  void setWordBanks(const std::vector<core::WordBankRecord>& banks);
  void setDemoMode(bool demo);
  void retranslateUi();
  void scrollWeaknessToTable();
  core::ScopeKey currentStatsScope() const;

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 signals:
  void filterSettingsChanged(core::StatsRange range, const QString& statsMode,
                             const QString& statsTab, int minBigramN);
  void exploreDemoRequested();
  void settingsChanged(const core::AppSettings& settings);
  void openDetailRequested(bool isLetter, const QString& key, const QStringList& nearbyKeys);
  void openV3DetailRequested(const QString& unitKey, const DetailDialog::V3Context& ctx);
  void toggleManualFocusRequested(bool isLetter, const QString& key, const core::ScopeKey& scope);
  void clearManualFocusRequested(bool isLetter, const core::ScopeKey& scope);
  void deleteSessionRequested(const QString& sessionId);
  void startDrillRequested(const QString& sessionId);
  void replaySessionRequested(const QString& sessionId);
  void basisChanged(const QString& basis);
  void startPracticeRequested();

 private:
  static constexpr int kTabCount = 5, kWeaknessTab = 2;

  void setupUi();
  QWidget* buildOverviewPage();
  QWidget* buildTrendPage();
  QWidget* buildWeaknessPage();
  QWidget* buildLettersPage();
  QWidget* buildBigramsPage();
  QWidget* buildV3WeaknessPage();
  QWidget* buildErrorsPage();
  QWidget* buildRecordsPage();

  void rebuildFilteredViews();
  void repopulateViews();
  void syncScopeCombos();
  void syncSourceCombos();
  void updateWeaknessSubTabs();
  v3::Track effectiveStatsTrack() const;
  v3::SchemeId effectiveStatsScheme() const;
  core::ScopeKey effectiveV3ScopeKey(v3::Track tr, v3::SchemeId sc) const;
  std::vector<core::SessionRecord> applyStatsModeFilter(const std::vector<core::SessionRecord>& in) const;
  // Per-tab dirty flags: only the visible page is rebuilt eagerly; the rest on first show.
  void markAllTabsDirty();
  void refreshTabIfDirty(int index);
  void populateTab(int index);
  void selectTab(int index, bool silent);
  void syncTabLayout(int index);
  bool oneLayoutPage_ = false;
  bool pickedLayout_ = false;  // The weakness page picks a layout for as long as it is open.
  void syncNavFonts();
  void emitFilterChanges();

  void populateOverviewTab(const std::vector<core::SessionRecord>& filtered,
                           const core::AggregateStats& agg,
                           const core::ImpactModel& imp);
  void populateTrendTab(const std::vector<core::SessionRecord>& filtered);
  void populateWeaknessTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly = false);
  void populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly = false);
  void populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly = false);
  void populateV3WeaknessTab(v3::Track track, int subTab, bool focusOnly = false);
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
  void applyV3RowLimit();
  void updateErrorsLayoutDirection();
  void rebuildFocusChips(bool isLetter, const std::vector<std::string>& recommended);
  void rebuildV3FocusBar(v3::Track track, int subTab, const core::ScopeKey& scope,
                         const std::vector<std::string>& recommended);
  void updateV3FocusCells(v3::Track track, core::Mode subMode, const std::unordered_set<std::string>& manual);
  void forwardWheelToOuterScroll(QTableWidget* table, QScrollArea* outer);

  std::vector<core::SessionRecord> filterSessions() const;
  std::vector<core::SessionRecord> filterSessionsForScope(bool applyRange) const;

  core::AppSettings settings_;
  core::HistoryCache* historyCache_ = nullptr;
  std::vector<core::WordBankRecord> wordBanks_;
  bool demoMode_ = false;
  std::string scopeTrack_;
  std::string lastSettingsTrack_;
  std::string scopeScheme_;
  std::string lastSettingsScheme_;
  std::string scopeLayout_ = "all";
  std::string scopeBank_ = "default";
  std::string bankBase_, bankPartition_;
  std::map<std::string,std::pair<std::string,std::string>> bankScopes_;
  std::shared_ptr<core::TrainingEngineV3> cachedEngine_;
  std::shared_ptr<core::TrainingEngineV3> cachedFullEngine_;
  const core::TrainingEngineV3& filteredEngine(const core::ScopeKey& scope);
  const core::TrainingEngineV3& fullHistoryEngine(const core::ScopeKey& scope);
  // The English model of the layout on view. The shared cache only knows the layout being practised.
  std::pair<const core::ImpactModel&, core::HistoryCache*> englishModel();
  std::unique_ptr<core::HistoryCache> viewCache_;
  core::ImpactModel viewImpact_;
  // An isolated deck has a model of its own, like every track but English.
  bool ownModel(v3::Track track) const { return track != v3::Track::En || !bankPartition_.empty(); }
  void openScopedDetail(const QString& key);
  int weaknessSubIdx_ = 0;
  std::vector<core::SessionRecord> allSessions_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats globalAgg_;
  core::ImpactModel globalImpact_;

  // Last filtered snapshot, reused for theme-only restyling (no data recomputation).
  std::vector<core::SessionRecord> cachedFiltered_;
  std::size_t cachedScopeTotal_ = 0;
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
  QComboBox* trackCombo_ = nullptr;
  QComboBox* schemeCombo_ = nullptr;
  QComboBox* layoutCombo_ = nullptr;
  QComboBox* bankCombo_ = nullptr;
  QLabel* sandboxBadge_ = nullptr;
  QComboBox* rangeCombo_ = nullptr;
  QLabel* filterCountLabel_ = nullptr;
  QPushButton* resetFilterBtn_ = nullptr;
  QListWidget* statsNav_ = nullptr;
  QWidget* navHint_ = nullptr;
  QLabel* navHintKey_ = nullptr;
  QLabel* navHintText_ = nullptr;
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
  FocusProgressGroupWidget* focusLetterWidget_ = nullptr;
  FocusProgressGroupWidget* focusBigramWidget_ = nullptr;
  QLabel* bnLetterTitle_ = nullptr;
  QLabel* bnLetterBody_ = nullptr;
  QLabel* bnLetterLink_ = nullptr;
  QLabel* bnBigramTitle_ = nullptr;
  QLabel* bnBigramBody_ = nullptr;
  QLabel* bnBigramLink_ = nullptr;
  QLabel* errMixTitle_ = nullptr;
  QLabel* errMixBody_ = nullptr;
  QLabel* errMixLink_ = nullptr;
  QFrame* crossTrackCard_ = nullptr;
  QHBoxLayout* crossTrackLayout_ = nullptr;
  QLabel* crossTrackTitle_ = nullptr;
  QLabel* crossTrackBody_ = nullptr;

  // Trend tab
  QButtonGroup* trendMetricGroup_ = nullptr;
  QButtonGroup* trendBasisGroup_ = nullptr;
  QComboBox* trendSourceCombo_ = nullptr;
  QLabel* trendHintLabel_ = nullptr;
  QLabel* trendRangeLabel_ = nullptr;
  QPushButton* trendResetZoomBtn_ = nullptr;
  TrendChartWidget* trendChart_ = nullptr;

  // Weakness tab (unified Letters + Bigrams + v3 diagnostics)
  QFrame* weaknessSegFrame_ = nullptr;
  QButtonGroup* weaknessSubGroup_ = nullptr;
  std::array<QPushButton*, 3> weaknessSubBtns_{};
  QLabel* weaknessLimitedBadge_ = nullptr;
  QLabel* weaknessSummaryLabel_ = nullptr;
  QStackedWidget* weaknessStack_ = nullptr;
  QScrollArea* v3WeaknessScroll_ = nullptr;
  QFrame* v3FocusBarCard_ = nullptr;
  QWidget* v3FocusChipsHost_ = nullptr;
  QLabel* v3ShiftNoticeLabel_ = nullptr;
  QFrame* v3ScatterCard_ = nullptr;
  QLabel* v3ScatterSubtitle_ = nullptr;
  QPushButton* v3ScatterTopToggleBtn_ = nullptr;
  ScatterPlotWidget* v3Scatter_ = nullptr;
  ShiftDiagnosticsCard* v3ShiftCard_ = nullptr;
  QFrame* v3TableCard_ = nullptr;
  QLabel* v3TableTitle_ = nullptr;
  QCheckBox* v3HideLowSampleCheck_ = nullptr;
  QTableWidget* v3WeaknessTable_ = nullptr;
  QPushButton* v3ShowAllBtn_ = nullptr;
  static constexpr int kV3RowLimit = 30;
  bool v3ShowAll_ = false;
  bool v3HideLowSamples_ = false;
  bool v3ScatterShowAll_ = false;
  int v3SortCol_ = 5;
  Qt::SortOrder v3SortOrder_ = Qt::DescendingOrder;
  std::map<std::string, DetailDialog::V3Context> cachedV3Details_;

  // Letters sub-view (inside Weakness tab)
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
  QFrame* zhPhoneticCard_ = nullptr;
  QLabel* zhPhoneticTitle_ = nullptr;
  QGridLayout* zhPhoneticGrid_ = nullptr;
  QFrame* spTransferCard_ = nullptr;
  QLabel* spTransferTitle_ = nullptr;
  QLabel* spTransferBody_ = nullptr;
  QFrame* errorKindsCard_ = nullptr;
  QLabel* errorKindsTitle_ = nullptr;
  QLabel* errorKindsNote_ = nullptr;
  QGridLayout* errorKindsGrid_ = nullptr;
  QFrame* errorsPairCard_ = nullptr;
  QBoxLayout* errorsPairLayout_ = nullptr;
  QLabel* matrixTitle_ = nullptr;
  QLabel* pairsTitle_ = nullptr;
  QTableWidget* confusionMatrixTable_ = nullptr;
  QLabel* matrixCornerLabel_ = nullptr;
  QTableWidget* confusionPairsTable_ = nullptr;

  // Records tab
  QComboBox* recordsSourceCombo_ = nullptr;
  QTableView* recordsTable_ = nullptr;
  RecordsTableModel* recordsModel_ = nullptr;
  QLabel* recordsHint_ = nullptr;
  QPushButton* recordReplayBtn_ = nullptr;
  QPushButton* recordDrillBtn_ = nullptr;
  QPushButton* recordDeleteBtn_ = nullptr;
  QLabel* recordsCountLabel_ = nullptr;
};

} // namespace weakkey::ui
