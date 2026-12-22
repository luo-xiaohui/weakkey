#pragma once

#include "core/types.hpp"
#include "storage/backup_codec.hpp"

#include <QDialog>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class QFrame;
class QLabel;
class QPushButton;

namespace weakkey::ui {

class DataDialog : public QDialog {
  Q_OBJECT

 public:
  // Runs an import through the owner (ImportService on the active repository). Returns success
  // and a user-facing message.
  using Importer = std::function<bool(const QStringList& paths, QString* message)>;
  using ClearDataHandler = std::function<bool(QString* message)>;

  // dbPath: database file, or empty for an in-memory session (the path is then never shown).
  DataDialog(const core::AppSettings& settings, const QString& dbPath, QWidget* parent = nullptr);
  void setImporter(Importer importer) { importer_ = std::move(importer); }
  void setClearDataHandler(ClearDataHandler handler) { clearDataHandler_ = std::move(handler); }
  // Writes one file, or `name-1ofN.json` volumes when the history exceeds a single backup.
  bool exportBackupTo(const QString& path);
  void refreshSessions(const std::vector<core::SessionRecord>& sessions,
                       const std::unordered_map<std::string, core::SessionSummary>& summaries,
                       const core::AggregateStats& agg, const core::ImpactModel& impact,
                       std::unordered_set<std::string> unbackedPendingIds,
                       storage::BackupExtras extras = {},
                       bool wordBanksDirty = false);

 signals:
  void backupExported(int64_t backupTs, const std::unordered_set<std::string>& pendingIds);

 private:
  enum class Status { Ok, Error };

  void setupUi();
  void retranslateUi();
  void refreshInfo();
  void refreshTheme();
  // The message is a generator so a language switch can re-render it.
  void showStatus(Status status, std::function<QString()> message, const QString& exportPath = {});
  void onImportBackup();
  void onExportBackup();
  void onToggleV2CompatPreview();
  void onConfirmExportV2Compat();
  void refreshV2CompatPreview();
  void onExportSummary();
  void onExportCsv();
  void onClearLocalData();

  core::AppSettings settings_;
  std::vector<core::SessionRecord> sessions_;
  std::unordered_set<std::string> unbackedPendingIds_;
  std::unordered_map<std::string, core::SessionSummary> summaries_;
  core::AggregateStats agg_;
  core::ImpactModel impact_;
  storage::BackupExtras extras_;
  bool wordBanksDirty_ = false;
  QString dbPath_;
  QString exportPath_;
  Importer importer_;
  ClearDataHandler clearDataHandler_;
  std::function<QString()> statusText_;

  QLabel* infoLabel_ = nullptr;
  QLabel* statusLabel_ = nullptr;
  QPushButton* exportCsvBtn_ = nullptr;
  QPushButton* exportSummaryBtn_ = nullptr;
  QPushButton* exportBackupBtn_ = nullptr;
  QPushButton* exportV2BackupBtn_ = nullptr;
  QLabel* exportV2HintLabel_ = nullptr;
  QFrame* v2ConfirmBar_ = nullptr;
  QLabel* v2PreviewLabel_ = nullptr;
  QPushButton* v2ConfirmExportBtn_ = nullptr;
  QPushButton* v2CancelBtn_ = nullptr;
  QPushButton* revealExportBtn_ = nullptr;
  QPushButton* importBackupBtn_ = nullptr;
  QPushButton* clearDataBtn_ = nullptr;
  QPushButton* closeBtn_ = nullptr;
  QLabel* titleLabel_ = nullptr;
  QLabel* analysisTitle_ = nullptr;
  QLabel* analysisDesc_ = nullptr;
  QLabel* backupTitle_ = nullptr;
  QLabel* backupDesc_ = nullptr;
};

} // namespace weakkey::ui
