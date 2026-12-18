#pragma once

#include "core/types.hpp"

#include <QDialog>
#include <QString>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QLabel;
class QPushButton;

namespace weakkey::ui {

class DataDialog : public QDialog {
  Q_OBJECT

 public:
  DataDialog(const core::AppSettings& settings, const QString& dbPath, QWidget* parent = nullptr);
  void refreshSessions(const std::vector<core::SessionRecord>& sessions,
                       const std::unordered_map<std::string, core::SessionSummary>& summaries,
                       const core::AggregateStats& agg, const core::ImpactModel& impact,
                       std::unordered_set<std::string> unbackedPendingIds);

 signals:
  void sessionsImported(const std::vector<core::SessionRecord>& imported, int64_t newBackupTs);
  void backupExported(int64_t backupTs, const std::unordered_set<std::string>& pendingIds);

 private:
  enum class Status { Ok, Error };

  void setupUi();
  void refreshInfo();
  void refreshTheme();
  void showStatus(Status status, const QString& message, const QString& exportPath = {});
  void recomputeSnapshots();
  void onImportBackup();
  void onExportBackup();
  void onExportSummary();
  void onExportCsv();

  core::AppSettings settings_;
  std::vector<core::SessionRecord> sessions_;
  std::unordered_set<std::string> unbackedPendingIds_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  QString dbPath_;
  QString exportPath_;

  QLabel* infoLabel_ = nullptr;
  QLabel* statusLabel_ = nullptr;
  QPushButton* exportCsvBtn_ = nullptr;
  QPushButton* exportSummaryBtn_ = nullptr;
  QPushButton* exportBackupBtn_ = nullptr;
  QPushButton* revealExportBtn_ = nullptr;
};

} // namespace weakkey::ui
