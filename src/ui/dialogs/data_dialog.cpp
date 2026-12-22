#include "ui/dialogs/data_dialog.hpp"

#include "core/metrics_engine.hpp"
#include "storage/backup_codec.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QByteArray>
#include <QColor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIODevice>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>

#include <QLocale>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <limits>
#include <unordered_set>
#include <utility>

namespace weakkey::ui {

namespace {

QString timestampSlug() {
  return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HH-mm"));
}

QString defaultSavePath(const QString& fileName) {
  QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  if (dir.isEmpty()) {
    dir = QDir::homePath();
  }
  return QDir(dir).filePath(fileName);
}

bool writeUtf8FileAtomic(const QString& path, const std::string& content, QString* errorOut) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    if (errorOut) {
      *errorOut = file.errorString();
    }
    return false;
  }
  const QByteArray bytes(content.data(), static_cast<qsizetype>(content.size()));
  if (file.write(bytes) != bytes.size()) {
    if (errorOut) {
      *errorOut = file.errorString();
    }
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    if (errorOut) {
      *errorOut = file.errorString();
    }
    return false;
  }
  return true;
}

void applyVariant(QPushButton* btn, const QString& variant) {
  btn->setProperty("variant", variant);
  if (QStyle* st = btn->style()) {
    st->unpolish(btn);
    st->polish(btn);
  }
}

} // namespace

DataDialog::DataDialog(const core::AppSettings& settings, const QString& dbPath, QWidget* parent)
    : QDialog(parent), settings_(settings), dbPath_(dbPath) {
  setupUi();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &DataDialog::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &DataDialog::retranslateUi);
  retranslateUi();
}

void DataDialog::refreshSessions(
    const std::vector<core::SessionRecord>& sessions,
    const std::unordered_map<std::string, core::SessionSummary>& summaries,
    const core::AggregateStats& agg, const core::ImpactModel& impact,
    std::unordered_set<std::string> unbackedPendingIds,
    storage::BackupExtras extras,
    bool wordBanksDirty) {
  sessions_ = sessions;
  summaries_ = summaries;
  agg_ = agg;
  impact_ = impact;
  unbackedPendingIds_ = std::move(unbackedPendingIds);
  extras_ = std::move(extras);
  wordBanksDirty_ = wordBanksDirty;
  refreshInfo();
}

void DataDialog::setupUi() {
  setMinimumWidth(540);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(22, 20, 22, 20);
  root->setSpacing(14);

  titleLabel_ = new QLabel(this);
  titleLabel_->setProperty("role", QStringLiteral("headline"));
  root->addWidget(titleLabel_);

  infoLabel_ = new QLabel(this);
  infoLabel_->setTextFormat(Qt::PlainText);
  infoLabel_->setWordWrap(true);
  infoLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  infoLabel_->setProperty("role", QStringLiteral("muted"));
  root->addWidget(infoLabel_);

  auto addDivider = [this, root]() {
    auto* line = new QFrame(this);
    line->setFrameShape(QFrame::HLine);
    root->addWidget(line);
  };
  addDivider();

  // Backup & restore comes first: it protects the user's data; analysis exports are secondary.
  backupTitle_ = new QLabel(this);
  backupTitle_->setProperty("role", QStringLiteral("title"));
  root->addWidget(backupTitle_);
  backupDesc_ = new QLabel(this);
  backupDesc_->setWordWrap(true);
  backupDesc_->setProperty("role", QStringLiteral("muted"));
  root->addWidget(backupDesc_);

  auto* bkRow = new QHBoxLayout();
  bkRow->setSpacing(10);
  exportBackupBtn_ = new QPushButton(this);
  importBackupBtn_ = new QPushButton(this);
  bkRow->addWidget(exportBackupBtn_);
  bkRow->addWidget(importBackupBtn_);
  bkRow->addStretch(1);
  root->addLayout(bkRow);

  auto* v2Row = new QHBoxLayout();
  v2Row->setContentsMargins(0, 0, 0, 0);
  v2Row->setSpacing(8);
  exportV2BackupBtn_ = new QPushButton(this);
  exportV2BackupBtn_->setProperty("variant", QStringLiteral("link"));
  exportV2BackupBtn_->setAutoDefault(false);
  exportV2HintLabel_ = new QLabel(this);
  exportV2HintLabel_->setProperty("role", QStringLiteral("muted"));
  v2Row->addWidget(exportV2BackupBtn_);
  v2Row->addWidget(exportV2HintLabel_);
  v2Row->addStretch(1);
  root->addLayout(v2Row);

  v2ConfirmBar_ = new QFrame(this);
  v2ConfirmBar_->setFrameShape(QFrame::NoFrame);
  auto* v2BarLayout = new QVBoxLayout(v2ConfirmBar_);
  v2BarLayout->setContentsMargins(12, 10, 12, 10);
  v2BarLayout->setSpacing(8);
  v2PreviewLabel_ = new QLabel(v2ConfirmBar_);
  v2PreviewLabel_->setTextFormat(Qt::PlainText);
  v2PreviewLabel_->setWordWrap(true);
  v2BarLayout->addWidget(v2PreviewLabel_);
  auto* v2ActionRow = new QHBoxLayout();
  v2ActionRow->setSpacing(8);
  v2ConfirmExportBtn_ = new QPushButton(v2ConfirmBar_);
  v2ConfirmExportBtn_->setAutoDefault(false);
  v2CancelBtn_ = new QPushButton(v2ConfirmBar_);
  v2CancelBtn_->setAutoDefault(false);
  v2ActionRow->addWidget(v2ConfirmExportBtn_);
  v2ActionRow->addWidget(v2CancelBtn_);
  v2ActionRow->addStretch(1);
  v2BarLayout->addLayout(v2ActionRow);
  v2ConfirmBar_->hide();
  root->addWidget(v2ConfirmBar_);

  addDivider();

  analysisTitle_ = new QLabel(this);
  analysisTitle_->setProperty("role", QStringLiteral("title"));
  root->addWidget(analysisTitle_);
  analysisDesc_ = new QLabel(this);
  analysisDesc_->setWordWrap(true);
  analysisDesc_->setProperty("role", QStringLiteral("muted"));
  root->addWidget(analysisDesc_);

  auto* analysisRow = new QHBoxLayout();
  analysisRow->setSpacing(10);
  exportCsvBtn_ = new QPushButton(this);
  exportSummaryBtn_ = new QPushButton(this);
  analysisRow->addWidget(exportCsvBtn_);
  analysisRow->addWidget(exportSummaryBtn_);
  analysisRow->addStretch(1);
  root->addLayout(analysisRow);


  statusLabel_ = new QLabel(this);
  statusLabel_->setTextFormat(Qt::PlainText);
  statusLabel_->setWordWrap(true);
  statusLabel_->hide();
  root->addWidget(statusLabel_);

  auto* footerRow = new QHBoxLayout();
  clearDataBtn_ = new QPushButton(this);
  clearDataBtn_->setObjectName(QStringLiteral("clearLocalDataBtn"));
  clearDataBtn_->setAutoDefault(false);
  clearDataBtn_->setProperty("variant", QStringLiteral("danger"));
  footerRow->addWidget(clearDataBtn_);
  revealExportBtn_ = new QPushButton(this);
  revealExportBtn_->setProperty("variant", QStringLiteral("link"));
  revealExportBtn_->hide();
  footerRow->addWidget(revealExportBtn_);
  footerRow->addStretch(1);
  closeBtn_ = new QPushButton(this);
  closeBtn_->setAutoDefault(false);
  footerRow->addWidget(closeBtn_);
  root->addLayout(footerRow);

  for (auto* button : {exportCsvBtn_, exportSummaryBtn_, exportBackupBtn_, exportV2BackupBtn_,
                       v2ConfirmExportBtn_, v2CancelBtn_, importBackupBtn_, clearDataBtn_,
                       revealExportBtn_, closeBtn_}) {
    button->setCursor(Qt::PointingHandCursor);
  }

  connect(exportCsvBtn_, &QPushButton::clicked, this, &DataDialog::onExportCsv);
  connect(exportSummaryBtn_, &QPushButton::clicked, this, &DataDialog::onExportSummary);
  connect(exportBackupBtn_, &QPushButton::clicked, this, &DataDialog::onExportBackup);
  connect(exportV2BackupBtn_, &QPushButton::clicked, this, &DataDialog::onToggleV2CompatPreview);
  connect(v2ConfirmExportBtn_, &QPushButton::clicked, this, &DataDialog::onConfirmExportV2Compat);
  connect(v2CancelBtn_, &QPushButton::clicked, this, [this]() { v2ConfirmBar_->hide(); });
  connect(importBackupBtn_, &QPushButton::clicked, this, &DataDialog::onImportBackup);
  connect(clearDataBtn_, &QPushButton::clicked, this, &DataDialog::onClearLocalData);
  connect(revealExportBtn_, &QPushButton::clicked, this, [this]() {
    const QFileInfo file(exportPath_);
#ifdef Q_OS_MACOS
    if (QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-R"), file.absoluteFilePath()})) return;
#elif defined(Q_OS_WIN)
    QProcess explorer;
    explorer.setProgram(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("explorer.exe")));
    explorer.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(file.absoluteFilePath())));
    if (explorer.startDetached()) return;
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()));
  });
  connect(closeBtn_, &QPushButton::clicked, this, &QDialog::accept);
}

void DataDialog::retranslateUi() {
  setWindowTitle(L("Export / Import Data", "导出 / 导入数据"));
  titleLabel_->setText(L("Export / Import", "导出 / 导入"));
  analysisTitle_->setText(L("Analysis exports", "数据分析导出"));
  analysisDesc_->setText(L("keystrokes.csv: one row per keystroke (UTF-8 BOM with spreadsheet formula-injection protection). "
                           "summary.json: per-round summaries, letter and bigram stats, error types and a field guide.",
                           "keystrokes.csv：每次击键一行（UTF-8-BOM 编码并内置防电子表格公式注入转义）。"
                           "summary.json：各组汇总、字母和组合统计、错误类型和字段说明。"));
  exportCsvBtn_->setText(L("Export keystrokes CSV", "导出逐键 CSV"));
  exportSummaryBtn_->setText(L("Export summary JSON", "导出分析摘要 JSON"));
  backupTitle_->setText(L("Backup & restore", "备份与恢复"));
  backupDesc_->setText(L("A full backup keeps every raw keystroke and your preferences. Importing merges by round and "
                         "skips rounds you already have.",
                         "完整备份包含全部原始击键和偏好设置。导入时按练习组合并，并跳过已有记录。"));
  exportBackupBtn_->setText(L("Export full backup…", "导出完整备份…"));
  exportV2BackupBtn_->setText(L("Export v2 backup…", "导出 v2 兼容备份…"));
  exportV2HintLabel_->setText(L("English records only, for legacy v2 import", "仅含英文基础记录，供旧版导入"));
  v2ConfirmExportBtn_->setText(L("Confirm v2 export…", "确认导出 v2 兼容备份…"));
  v2CancelBtn_->setText(L("Cancel", "取消"));
  importBackupBtn_->setText(L("Import backup…", "导入完整备份…"));
  clearDataBtn_->setText(L("Clear local data…", "清空本地数据…"));
#ifdef Q_OS_MACOS
  revealExportBtn_->setText(L("Show in Finder", "在访达中显示"));
#elif defined(Q_OS_WIN)
  revealExportBtn_->setText(L("Show in Explorer", "在资源管理器中显示"));
#else
  revealExportBtn_->setText(L("Open folder", "打开所在文件夹"));
#endif
  closeBtn_->setText(L("Close", "关闭"));
  if (statusText_ && statusLabel_->isVisible()) statusLabel_->setText(statusText_());
  refreshInfo();
  if (v2ConfirmBar_->isVisible()) refreshV2CompatPreview();
}

void DataDialog::refreshInfo() {
  constexpr int64_t kBackupNudgeMs = 7LL * 24 * 60 * 60 * 1000;
  int64_t totalKeys = 0;
  int unbacked = 0;
  int64_t oldestUnbacked = std::numeric_limits<int64_t>::max();
  for (const auto& s : sessions_) {
    totalKeys += static_cast<int64_t>(s.events.size());
    if (s.startedAtMs > settings_.backupTsMs || unbackedPendingIds_.contains(s.id)) {
      ++unbacked;
      oldestUnbacked = std::min(oldestUnbacked, s.startedAtMs);
    }
  }
  const auto n = static_cast<long long>(sessions_.size());
  QString summaryText;
  if (sessions_.empty()) {
    summaryText = extras_.wordBanks.empty()
                      ? L("No practice rounds yet.", "当前还没有练习记录。")
                      : L("No practice rounds yet · %1 custom lexicons", "暂无练习记录 · %1 个自定义词库")
                            .arg(extras_.wordBanks.size());
    if (wordBanksDirty_) {
      summaryText += L(" (lexicon changes not backed up)", "（词库变动尚未备份）");
    }
  } else {
    // backupTsMs is a watermark: every round started on or before it is inside a backup.
    const QString totals = L("%1 · %2", "共 %1、%2").arg(sessionsText(n), keysText(totalKeys));
    QString backupPart;
    if (settings_.backupTsMs <= 0) {
      backupPart = L("not backed up yet", "尚未备份");
    } else {
      const QDate d = QDateTime::fromMSecsSinceEpoch(settings_.backupTsMs).date();
      const bool sameYear = d.year() == QDate::currentDate().year();
      const QString dateStr =
          I18n::instance().isChinese()
              ? (sameYear ? QStringLiteral("%1 月 %2 日").arg(d.month()).arg(d.day())
                          : QStringLiteral("%1 年 %2 月 %3 日").arg(d.year()).arg(d.month()).arg(d.day()))
              : QLocale(QLocale::English).toString(d, sameYear ? QStringLiteral("MMM d") : QStringLiteral("MMM d, yyyy"));
      backupPart = L("backed up through %1", "已备份至 %1").arg(dateStr);
      if (unbacked > 0 && wordBanksDirty_) {
        backupPart += L(" (%1 & lexicon changes not yet)", "（其中 %1及词库变动未备份）").arg(sessionsText(unbacked));
      } else if (unbacked > 0) {
        backupPart += L(" (%1 not yet)", "（其中 %1未备份）").arg(sessionsText(unbacked));
      } else if (wordBanksDirty_) {
        backupPart += L(" (lexicon changes not yet)", "（词库变动未备份）");
      }
    }
    summaryText = totals + QStringLiteral(" · ") + backupPart;
  }
  const QString where = dbPath_.isEmpty()
                            ? L("Stored in memory only for this session.", "本次会话仅保存在内存中。")
                            : L("Local database: %1", "本地数据库：%1").arg(QDir::toNativeSeparators(dbPath_));
  infoLabel_->setText(summaryText + QLatin1Char('\n') + where);

  const bool canExportSessions = !sessions_.empty();
  const bool canExportFull = !sessions_.empty() || !extras_.wordBanks.empty();
  for (auto* button : {exportCsvBtn_, exportSummaryBtn_, exportV2BackupBtn_}) {
    button->setEnabled(canExportSessions);
    button->setToolTip(canExportSessions ? QString() : L("Nothing to export yet", "暂无练习记录可导出"));
  }
  exportBackupBtn_->setEnabled(canExportFull);
  exportBackupBtn_->setToolTip(canExportFull ? QString() : L("Nothing to export yet", "暂无可导出的数据"));
  if (clearDataBtn_) {
    clearDataBtn_->setVisible(static_cast<bool>(clearDataHandler_));
    clearDataBtn_->setEnabled(canExportFull);
  }
  if (!canExportSessions && v2ConfirmBar_->isVisible()) {
    v2ConfirmBar_->hide();
  } else if (v2ConfirmBar_->isVisible()) {
    refreshV2CompatPreview();
  }
  // Primary emphasis only when it really matters: rounds not written to the database, or rounds
  // left unbacked for more than 7 days (same rule as the toolbar backup dot).
  const bool stale = unbacked > 0 && QDateTime::currentMSecsSinceEpoch() - oldestUnbacked > kBackupNudgeMs;
  const bool urgent = (canExportSessions && (!unbackedPendingIds_.empty() || stale)) || wordBanksDirty_;
  applyVariant(exportBackupBtn_, urgent ? QStringLiteral("primary") : QString());
}

void DataDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  const bool ok = statusLabel_->property("role").toString() == QStringLiteral("ok");
  const QColor bg = ThemeManager::blendOver(ok ? pal.okSoft : pal.errSoft, pal.bg);
  statusLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; padding: 7px 12px; font-size: 12px; }")
          .arg(bg.name(), (ok ? pal.ok : pal.err).name()));
  if (v2ConfirmBar_) {
    const QColor barBg = ThemeManager::blendOver(pal.surfaceAlt, pal.bg);
    v2ConfirmBar_->setStyleSheet(
        QStringLiteral("QFrame { background: %1; border: 1px solid %2; border-radius: 8px; }")
            .arg(barBg.name(), pal.border.name()));
    v2PreviewLabel_->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; background: transparent; border: none; }")
                                       .arg(pal.text2.name()));
  }
}

void DataDialog::showStatus(Status status, std::function<QString()> message, const QString& exportPath) {
  exportPath_ = exportPath;
  statusText_ = std::move(message);
  statusLabel_->setProperty("role", status == Status::Ok ? QStringLiteral("ok") : QStringLiteral("error"));
  statusLabel_->setText(statusText_ ? statusText_() : QString());
  refreshTheme();
  statusLabel_->show();
  revealExportBtn_->setVisible(!exportPath_.isEmpty());
}

void DataDialog::onImportBackup() {
  const QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  const QStringList paths = QFileDialog::getOpenFileNames(
      this, L("Choose a WeakKey backup (select every part of a split one)", "选择 WeakKey 完整备份 JSON（分卷备份请全部选中）"),
      startDir, L("JSON files (*.json);;All files (*)", "JSON 文件 (*.json);;所有文件 (*)"));
  if (paths.isEmpty()) return;
  if (!importer_) {
    showStatus(Status::Error, [] { return L("Import isn't available right now.", "当前无法导入。"); });
    return;
  }
  QString message;
  const bool ok = importer_(paths, &message);
  showStatus(ok ? Status::Ok : Status::Error, [message] { return message; });
  refreshInfo();
}

void DataDialog::onExportBackup() {
  const QString defaultName = defaultSavePath(QStringLiteral("weakkey-backup-%1.json").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(this, L("Export full backup", "导出完整备份 JSON"), defaultName,
                                                    L("JSON files (*.json)", "JSON 文件 (*.json)"));
  if (path.isEmpty()) return;

  exportBackupTo(path);
}

bool DataDialog::exportBackupTo(const QString& path) {
  const auto preferences = storage::BackupPreferences::fromSettings(settings_);
  QStringList written;
  // A backup is all or nothing: never leave some volumes behind as if they were complete.
  const auto abort = [&](std::function<QString()> message) {
    for (const auto& file : written) QFile::remove(file);
    showStatus(Status::Error, std::move(message));
    return false;
  };
  try {
    const auto volumes = storage::BackupCodec::planVolumes(sessions_, preferences, extras_);
    const auto volumePath = [&](std::size_t i) {
      if (volumes.size() == 1) return path;
      const QFileInfo info(path);
      const QString suffix = info.suffix().isEmpty() ? QStringLiteral("json") : info.suffix();
      return info.dir().filePath(QStringLiteral("%1-%2of%3.%4").arg(info.completeBaseName()).arg(i + 1)
                                     .arg(volumes.size()).arg(suffix));
    };
    // The save dialog only confirmed replacing `path` itself.
    for (std::size_t i = 0; volumes.size() > 1 && i < volumes.size(); ++i) {
      if (const QString file = volumePath(i); QFileInfo::exists(file)) {
        const QString shown = QDir::toNativeSeparators(file);
        return abort([shown] { return L("%1 already exists — choose another name.", "%1 已存在，请换一个文件名。").arg(shown); });
      }
    }
    for (std::size_t i = 0; i < volumes.size(); ++i) {
      const auto begin = sessions_.begin() + static_cast<std::ptrdiff_t>(volumes[i].first);
      const auto end = sessions_.begin() + static_cast<std::ptrdiff_t>(volumes[i].second);
      const QString file = volumePath(i);
      QString err;
      if (!writeUtf8FileAtomic(file, storage::BackupCodec::exportBackupJson({begin, end}, preferences, extras_), &err)) {
        return abort([err] { return L("Export failed: %1", "导出失败：%1").arg(err); });
      }
      written.push_back(file);
    }
  } catch (const std::exception& ex) {
    const QString err = QString::fromUtf8(ex.what());
    return abort([err] { return L("Couldn't build the backup: %1", "序列化备份失败：%1").arg(err); });
  }

  int64_t maxTs = settings_.backupTsMs;
  for (const auto& s : sessions_) maxTs = std::max(maxTs, s.startedAtMs);
  settings_.backupTsMs = maxTs;
  wordBanksDirty_ = false;
  const auto exportedIds = std::exchange(unbackedPendingIds_, {});
  refreshInfo();
  const QString shown = QDir::toNativeSeparators(written.front());
  const auto parts = written.size();
  showStatus(Status::Ok, [shown, parts] {
    return parts > 1 ? L("Large history: saved as %1 files starting at %2. Keep all of them and select them together to restore.",
                         "记录较多，已分成 %1 个文件保存，从 %2 开始。请全部保留，恢复时一次选中所有文件。").arg(parts).arg(shown)
                     : L("Full backup saved to %1", "已导出完整备份到：%1").arg(shown);
  }, written.front());
  emit backupExported(maxTs, exportedIds);
  return true;
}

void DataDialog::onToggleV2CompatPreview() {
  if (v2ConfirmBar_->isVisible()) {
    v2ConfirmBar_->hide();
    return;
  }
  refreshV2CompatPreview();
  refreshTheme();
  v2ConfirmBar_->show();
}

void DataDialog::refreshV2CompatPreview() {
  const storage::V2CompatExport preview = storage::BackupCodec::previewV2CompatExport(sessions_);
  QStringList excludedParts;
  if (preview.excludedZh > 0) {
    excludedParts << L("%1 Chinese", "%1 组中文").arg(preview.excludedZh);
  }
  if (preview.excludedCustom > 0) {
    excludedParts << L("%1 custom lexicon", "%1 组自定义词库").arg(preview.excludedCustom);
  }
  if (preview.excludedSandbox > 0) {
    excludedParts << L("%1 sandbox", "%1 组沙盒").arg(preview.excludedSandbox);
  }
  if (preview.excludedOther > 0) {
    excludedParts << L("%1 other", "%1 组其他").arg(preview.excludedOther);
  }
  const QString detail = excludedParts.isEmpty()
                             ? QString()
                             : L(" (%1)", "（含 %1）").arg(excludedParts.join(L(", ", "、")));
  const QString msg = L("v2 compatibility preflight: %1 will be included; %2 will be excluded%3.",
                        "v2 兼容导出预检：将包含 %1 组英文基础记录；将排除 %2 组%3。")
                          .arg(preview.included)
                          .arg(preview.excluded)
                          .arg(detail);
  v2PreviewLabel_->setText(msg);
  v2ConfirmExportBtn_->setEnabled(preview.included > 0);
  v2ConfirmExportBtn_->setToolTip(
      preview.included > 0 ? QString()
                           : L("No v2-compatible English sessions to export", "没有可导出的 v2 兼容英文基础记录"));
}

void DataDialog::onConfirmExportV2Compat() {
  const QString defaultName = defaultSavePath(QStringLiteral("weakkey-v2-compat-%1.json").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(this, L("Export v2 compatible backup", "导出 v2 兼容备份 JSON"),
                                                    defaultName, L("JSON files (*.json)", "JSON 文件 (*.json)"));
  if (path.isEmpty()) return;

  storage::V2CompatExport result;
  try {
    result = storage::BackupCodec::encodeV2CompatBackup(sessions_);
  } catch (const std::exception& ex) {
    const QString err = QString::fromUtf8(ex.what());
    showStatus(Status::Error,
               [err] { return L("Couldn't build the v2 backup: %1", "序列化 v2 兼容备份失败：%1").arg(err); });
    return;
  }

  QString err;
  if (!writeUtf8FileAtomic(path, result.payload, &err)) {
    showStatus(Status::Error, [err] { return L("Export failed: %1", "导出失败：%1").arg(err); });
    return;
  }

  v2ConfirmBar_->hide();
  const QString shown = QDir::toNativeSeparators(path);
  const int inc = result.included;
  const int exc = result.excluded;
  showStatus(Status::Ok,
             [shown, inc, exc] {
               return L("v2 compatible backup saved (%1 included, %2 excluded) to %3",
                        "已导出 v2 兼容备份（包含 %1 组，排除 %2 组）到：%3")
                   .arg(inc)
                   .arg(exc)
                   .arg(shown);
             },
             path);
}

void DataDialog::onExportSummary() {
  const QString defaultName = defaultSavePath(QStringLiteral("weakkey-summary-%1.json").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(this, L("Export summary JSON", "导出分析摘要 JSON"), defaultName,
                                                    L("JSON files (*.json)", "JSON 文件 (*.json)"));
  if (path.isEmpty()) return;

  std::string payload;
  try {
    payload = storage::BackupCodec::exportSummaryJson(settings_, sessions_, summaries_, agg_, impact_);
  } catch (const std::exception& ex) {
    const QString err = QString::fromUtf8(ex.what());
    showStatus(Status::Error, [err] { return L("Couldn't build the summary: %1", "生成分析摘要失败：%1").arg(err); });
    return;
  }
  QString err;
  if (!writeUtf8FileAtomic(path, payload, &err)) {
    showStatus(Status::Error, [err] { return L("Export failed: %1", "导出失败：%1").arg(err); });
    return;
  }
  const QString shown = QDir::toNativeSeparators(path);
  showStatus(Status::Ok, [shown] { return L("Summary saved to %1", "已导出分析摘要到：%1").arg(shown); }, path);
}

void DataDialog::onExportCsv() {
  const QString defaultName = defaultSavePath(QStringLiteral("weakkey-keystrokes-%1.csv").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(this, L("Export keystrokes CSV", "导出逐键 CSV"), defaultName,
                                                    L("CSV files (*.csv)", "CSV 文件 (*.csv)"));
  if (path.isEmpty()) return;

  std::string payload;
  try {
    payload = storage::BackupCodec::exportKeystrokesCsv(sessions_);
  } catch (const std::exception& ex) {
    const QString err = QString::fromUtf8(ex.what());
    showStatus(Status::Error, [err] { return L("Couldn't build the CSV: %1", "生成 CSV 失败：%1").arg(err); });
    return;
  }
  QString err;
  if (!writeUtf8FileAtomic(path, payload, &err)) {
    showStatus(Status::Error, [err] { return L("Export failed: %1", "导出失败：%1").arg(err); });
    return;
  }
  const QString shown = QDir::toNativeSeparators(path);
  showStatus(Status::Ok, [shown] { return L("Keystrokes saved to %1", "已导出逐键 CSV 到：%1").arg(shown); }, path);
}

void DataDialog::onClearLocalData() {
  if (!clearDataHandler_) return;
  const auto sessionCount = static_cast<long long>(sessions_.size());
  const auto bankCount = static_cast<long long>(extras_.wordBanks.size());
  QMessageBox box(this);
  box.setIcon(QMessageBox::Warning);
  box.setWindowTitle(L("Clear Local Data", "清空本地数据"));
  box.setText(L("Permanently clear all local practice data?", "确定要永久清空全部本地数据吗？"));
  box.setInformativeText(
      L("This will permanently remove %1 practice rounds and %2 custom lexicons. "
        "This action cannot be undone — export a full backup first if you want to keep them.",
        "此操作将永久清除 %1 组练习记录和 %2 个自定义词库，且无法撤销。建议先导出完整备份。")
          .arg(groupedNumber(sessionCount), groupedNumber(bankCount)));
  auto* confirmBtn = box.addButton(L("Clear all data", "确认清空"), QMessageBox::DestructiveRole);
  box.addButton(L("Cancel", "取消"), QMessageBox::RejectRole);
  box.setDefaultButton(QMessageBox::Cancel);
  box.exec();
  if (box.clickedButton() != confirmBtn) return;

  QString message;
  const bool ok = clearDataHandler_(&message);
  if (ok) {
    wordBanksDirty_ = false;
  }
  showStatus(ok ? Status::Ok : Status::Error, [message] { return message; });
  refreshInfo();
}

} // namespace weakkey::ui
