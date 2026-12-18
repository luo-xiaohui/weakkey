#include "ui/dialogs/data_dialog.hpp"

#include "core/metrics_engine.hpp"
#include "storage/backup_codec.hpp"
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
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>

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
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          &DataDialog::refreshTheme);
}

void DataDialog::refreshSessions(
    const std::vector<core::SessionRecord>& sessions,
    const std::unordered_map<std::string, core::SessionSummary>& summaries,
    const core::AggregateStats& agg, const core::ImpactModel& impact,
    std::unordered_set<std::string> unbackedPendingIds) {
  sessions_ = sessions;
  summaries_ = summaries;
  agg_ = agg;
  impact_ = impact;
  unbackedPendingIds_ = std::move(unbackedPendingIds);
  refreshInfo();
}

void DataDialog::setupUi() {
  setWindowTitle(QStringLiteral("导出 / 导入数据"));
  setMinimumWidth(520);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(22, 20, 22, 20);
  root->setSpacing(14);

  auto* title = new QLabel(QStringLiteral("导出 / 导入"), this);
  title->setProperty("role", QStringLiteral("headline"));
  root->addWidget(title);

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

  auto* analysisTitle = new QLabel(QStringLiteral("数据分析导出"), this);
  analysisTitle->setProperty("role", QStringLiteral("title"));
  root->addWidget(analysisTitle);

  auto* analysisDesc = new QLabel(
      QStringLiteral("<b>keystrokes.csv</b>：每次击键一行。<b>summary.json</b>：各组汇总、字母和组合统计、错误类型和字段说明。"),
      this);
  analysisDesc->setWordWrap(true);
  analysisDesc->setProperty("role", QStringLiteral("muted"));
  root->addWidget(analysisDesc);

  auto* analysisRow = new QHBoxLayout();
  analysisRow->setSpacing(10);
  exportCsvBtn_ = new QPushButton(QStringLiteral("导出逐键 CSV"), this);
  exportSummaryBtn_ = new QPushButton(QStringLiteral("导出分析摘要 JSON"), this);
  analysisRow->addWidget(exportCsvBtn_);
  analysisRow->addWidget(exportSummaryBtn_);
  analysisRow->addStretch(1);
  root->addLayout(analysisRow);

  addDivider();

  // Section 2: Backup & Restore
  auto* bkTitle = new QLabel(QStringLiteral("备份与恢复"), this);
  bkTitle->setProperty("role", QStringLiteral("title"));
  root->addWidget(bkTitle);

  auto* bkDesc = new QLabel(
      QStringLiteral("完整备份含全部原始击键，支持导入 WeakKey 标准格式完整备份。导入时按练习组合并，并跳过已有记录。"),
      this);
  bkDesc->setWordWrap(true);
  bkDesc->setProperty("role", QStringLiteral("muted"));
  root->addWidget(bkDesc);

  auto* bkRow = new QHBoxLayout();
  bkRow->setSpacing(10);
  exportBackupBtn_ = new QPushButton(QStringLiteral("导出完整备份 JSON"), this);
  auto* importBkBtn = new QPushButton(QStringLiteral("导入完整备份 JSON"), this);
  bkRow->addWidget(exportBackupBtn_);
  bkRow->addWidget(importBkBtn);
  bkRow->addStretch(1);
  root->addLayout(bkRow);

  statusLabel_ = new QLabel(this);
  statusLabel_->setTextFormat(Qt::PlainText);
  statusLabel_->setWordWrap(true);
  statusLabel_->hide();
  root->addWidget(statusLabel_);

  auto* footerRow = new QHBoxLayout();
#ifdef Q_OS_MACOS
  revealExportBtn_ = new QPushButton(QStringLiteral("在访达中显示"), this);
#elif defined(Q_OS_WIN)
  revealExportBtn_ = new QPushButton(QStringLiteral("在资源管理器中显示"), this);
#else
  revealExportBtn_ = new QPushButton(QStringLiteral("打开所在文件夹"), this);
#endif
  revealExportBtn_->setProperty("variant", QStringLiteral("link"));
  revealExportBtn_->hide();
  footerRow->addWidget(revealExportBtn_);
  footerRow->addStretch(1);
  auto* closeBtn = new QPushButton(QStringLiteral("关闭"), this);
  closeBtn->setAutoDefault(false);
  footerRow->addWidget(closeBtn);
  root->addLayout(footerRow);

  for (auto* button : {exportCsvBtn_, exportSummaryBtn_, exportBackupBtn_,
                       importBkBtn, revealExportBtn_, closeBtn}) {
    button->setCursor(Qt::PointingHandCursor);
  }

  connect(exportCsvBtn_, &QPushButton::clicked, this, &DataDialog::onExportCsv);
  connect(exportSummaryBtn_, &QPushButton::clicked, this, &DataDialog::onExportSummary);
  connect(exportBackupBtn_, &QPushButton::clicked, this, &DataDialog::onExportBackup);
  connect(importBkBtn, &QPushButton::clicked, this, &DataDialog::onImportBackup);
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
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
}

void DataDialog::refreshInfo() {
  int64_t totalKeys = 0;
  int unbacked = 0;
  for (const auto& s : sessions_) {
    totalKeys += static_cast<int64_t>(s.events.size());
    if (s.startedAtMs > settings_.backupTsMs || unbackedPendingIds_.contains(s.id)) {
      ++unbacked;
    }
  }

  QString summaryText;
  if (sessions_.empty()) {
    summaryText = QStringLiteral("当前共 0 组、0 次击键。");
  } else if (unbacked > 0) {
    summaryText = QStringLiteral("当前共 %1 组、%2 次击键，其中 %3 组尚未备份。")
                      .arg(sessions_.size())
                      .arg(totalKeys)
                      .arg(unbacked);
  } else {
    summaryText = QStringLiteral("当前共 %1 组、%2 次击键，均已备份。")
                      .arg(sessions_.size())
                      .arg(totalKeys);
  }

  infoLabel_->setText(QStringLiteral("%1\n本地数据库：%2").arg(summaryText, dbPath_));

  const bool canExport = !sessions_.empty();
  for (auto* button : {exportCsvBtn_, exportSummaryBtn_, exportBackupBtn_}) {
    button->setEnabled(canExport);
    button->setToolTip(canExport ? QString() : QStringLiteral("暂无练习记录可导出"));
  }
  applyVariant(exportBackupBtn_, unbacked > 0 ? QStringLiteral("primary") : QString());
}

void DataDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  const bool ok = statusLabel_->property("role").toString() == QStringLiteral("ok");
  const QColor bg = ThemeManager::blendOver(ok ? pal.okSoft : pal.errSoft, pal.bg);
  statusLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; padding: 7px 12px; font-size: 12px; }")
          .arg(bg.name(), (ok ? pal.ok : pal.err).name()));
}

void DataDialog::showStatus(Status status, const QString& message, const QString& exportPath) {
  exportPath_ = exportPath;
  statusLabel_->setProperty("role", status == Status::Ok ? QStringLiteral("ok") : QStringLiteral("error"));
  statusLabel_->setText(message);
  refreshTheme();
  statusLabel_->show();
  revealExportBtn_->setVisible(!exportPath_.isEmpty());
}

void DataDialog::recomputeSnapshots() {
  summaries_.clear();
  summaries_.reserve(sessions_.size());
  for (const auto& s : sessions_) {
    summaries_.emplace(s.id, core::MetricsEngine::computeSummary(s));
  }
  agg_ = core::MetricsEngine::aggregate(sessions_);
  impact_ = core::MetricsEngine::computeImpact(sessions_);
}

void DataDialog::onImportBackup() {
  const QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  const QString path = QFileDialog::getOpenFileName(
      this,
      QStringLiteral("选择 WeakKey 完整备份 JSON"),
      startDir,
      QStringLiteral("JSON 文件 (*.json);;所有文件 (*)"));
  if (path.isEmpty()) {
    return;
  }

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    showStatus(Status::Error, QStringLiteral("读取失败：%1").arg(file.errorString()));
    return;
  }

  const QByteArray raw = file.readAll();
  file.close();

  storage::ImportResult res;
  try {
    const std::string jsonStr(raw.constData(), static_cast<std::size_t>(raw.size()));
    res = storage::BackupCodec::parseBackupJson(jsonStr);
  } catch (const std::exception& ex) {
    showStatus(Status::Error, QStringLiteral("解析失败：%1").arg(QString::fromUtf8(ex.what())));
    return;
  }

  if (!res.ok()) {
    showStatus(Status::Error, QStringLiteral("解析失败：%1").arg(QString::fromStdString(res.errorMessage)));
    return;
  }
  if (res.sessions.empty()) {
    showStatus(Status::Error, QStringLiteral("文件里没有可导入的练习记录，请选择完整备份 JSON。"));
    return;
  }

  std::unordered_set<std::string> haveIds;
  haveIds.reserve(sessions_.size());
  for (const auto& s : sessions_) {
    haveIds.insert(s.id);
  }

  std::unordered_set<std::string> fileIds;
  fileIds.reserve(res.sessions.size());
  int64_t fileMaxTs = 0;

  std::vector<core::SessionRecord> added;
  for (const auto& s : res.sessions) {
    fileIds.insert(s.id);
    if (s.startedAtMs > fileMaxTs) {
      fileMaxTs = s.startedAtMs;
    }
    if (!haveIds.count(s.id)) {
      haveIds.insert(s.id);
      added.push_back(s);
    }
  }

  // Compute new watermark before emitting
  int64_t minMissingTs = std::numeric_limits<int64_t>::max();
  for (const auto& s : sessions_) {
    if (!fileIds.count(s.id) && s.startedAtMs < minMissingTs) {
      minMissingTs = s.startedAtMs;
    }
  }
  int64_t watermark = fileMaxTs;
  if (minMissingTs != std::numeric_limits<int64_t>::max()) {
    watermark = std::min(fileMaxTs, minMissingTs - 1);
  }
  const int64_t newBackupTs = std::max(settings_.backupTsMs, watermark);

  // Emit synchronously so MainWindow persists to SQLite first; check property for persistence failure
  setProperty("importPersistError", QString());
  emit sessionsImported(added, newBackupTs);
  const QString persistErr = property("importPersistError").toString();
  if (!persistErr.isEmpty()) {
    showStatus(Status::Error, QStringLiteral("导入写入数据库失败：%1").arg(persistErr));
    return;
  }

  for (const auto& s : added) {
    sessions_.push_back(s);
  }
  std::stable_sort(sessions_.begin(), sessions_.end(),
                   [](const core::SessionRecord& a, const core::SessionRecord& b) {
                     return a.startedAtMs < b.startedAtMs;
                   });
  settings_.backupTsMs = newBackupTs;
  recomputeSnapshots();

  const int skipped = static_cast<int>(res.sessions.size()) - static_cast<int>(added.size());
  showStatus(Status::Ok, QStringLiteral("已导入 %1 组，跳过已有记录 %2 组、异常记录 %3 组。")
                             .arg(added.size()).arg(skipped).arg(res.invalidSkipped));
  refreshInfo();
}

void DataDialog::onExportBackup() {
  const QString defaultName =
      defaultSavePath(QStringLiteral("weakkey-backup-%1.json").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(
      this,
      QStringLiteral("导出完整备份 JSON"),
      defaultName,
      QStringLiteral("JSON 文件 (*.json)"));
  if (path.isEmpty()) {
    return;
  }

  std::string payload;
  try {
    payload = storage::BackupCodec::exportBackupJson(sessions_);
  } catch (const std::exception& ex) {
    showStatus(Status::Error, QStringLiteral("序列化备份失败：%1").arg(QString::fromUtf8(ex.what())));
    return;
  }

  QString err;
  if (!writeUtf8FileAtomic(path, payload, &err)) {
    showStatus(Status::Error, QStringLiteral("导出失败：%1").arg(err));
    return;
  }

  int64_t maxTs = settings_.backupTsMs;
  for (const auto& s : sessions_) {
    if (s.startedAtMs > maxTs) {
      maxTs = s.startedAtMs;
    }
  }
  settings_.backupTsMs = maxTs;
  const auto exportedIds = std::exchange(unbackedPendingIds_, {});
  refreshInfo();

  showStatus(Status::Ok, QStringLiteral("已导出完整备份到：%1").arg(path), path);
  emit backupExported(maxTs, exportedIds);
}

void DataDialog::onExportSummary() {
  const QString defaultName =
      defaultSavePath(QStringLiteral("weakkey-summary-%1.json").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(
      this,
      QStringLiteral("导出分析摘要 JSON"),
      defaultName,
      QStringLiteral("JSON 文件 (*.json)"));
  if (path.isEmpty()) {
    return;
  }

  std::string payload;
  try {
    payload =
        storage::BackupCodec::exportSummaryJson(settings_, sessions_, summaries_, agg_, impact_);
  } catch (const std::exception& ex) {
    showStatus(Status::Error, QStringLiteral("生成分析摘要失败：%1").arg(QString::fromUtf8(ex.what())));
    return;
  }

  QString err;
  if (!writeUtf8FileAtomic(path, payload, &err)) {
    showStatus(Status::Error, QStringLiteral("导出失败：%1").arg(err));
    return;
  }

  showStatus(Status::Ok, QStringLiteral("已导出分析摘要到：%1").arg(path), path);
}

void DataDialog::onExportCsv() {
  const QString defaultName =
      defaultSavePath(QStringLiteral("weakkey-keystrokes-%1.csv").arg(timestampSlug()));
  const QString path = QFileDialog::getSaveFileName(
      this,
      QStringLiteral("导出逐键 CSV"),
      defaultName,
      QStringLiteral("CSV 文件 (*.csv)"));
  if (path.isEmpty()) {
    return;
  }

  std::string payload;
  try {
    payload = storage::BackupCodec::exportKeystrokesCsv(sessions_);
  } catch (const std::exception& ex) {
    showStatus(Status::Error, QStringLiteral("生成 CSV 失败：%1").arg(QString::fromUtf8(ex.what())));
    return;
  }

  QString err;
  if (!writeUtf8FileAtomic(path, payload, &err)) {
    showStatus(Status::Error, QStringLiteral("导出失败：%1").arg(err));
    return;
  }

  showStatus(Status::Ok, QStringLiteral("已导出逐键 CSV 到：%1").arg(path), path);
}

} // namespace weakkey::ui
