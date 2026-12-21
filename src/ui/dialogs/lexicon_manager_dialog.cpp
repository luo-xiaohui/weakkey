#include "ui/dialogs/lexicon_manager_dialog.hpp"

#include "core/wordlist_codec.hpp"
#include "ui/dialogs/lexicon_import_dialog.hpp"
#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace weakkey::ui {

namespace {

constexpr std::array<const char*, 3> kFreqModeKeys = {"general", "auto", "bank_only"};
constexpr int kRoleBankId = Qt::UserRole + 1;
constexpr int kRoleIsHeader = Qt::UserRole + 2;

QString defaultExportPath(const QString& fileName) {
  QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  if (dir.isEmpty()) dir = QDir::homePath();
  return QDir(dir).filePath(fileName);
}

bool writeUtf8Atomic(const QString& path, const std::string& content, QString* errOut) {
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly)) {
    if (errOut) *errOut = f.errorString();
    return false;
  }
  const QByteArray bytes(content.data(), static_cast<qsizetype>(content.size()));
  if (f.write(bytes) != bytes.size()) {
    if (errOut) *errOut = f.errorString();
    f.cancelWriting();
    return false;
  }
  if (!f.commit()) {
    if (errOut) *errOut = f.errorString();
    return false;
  }
  return true;
}

bool isBuiltinId(const QString& id) {
  return id == QStringLiteral("builtin:en") || id == QStringLiteral("builtin:zh");
}

} // namespace

LexiconManagerDialog::LexiconManagerDialog(QWidget* parent) : QDialog(parent) {
  // Fit 760x520 while respecting short 1366x768@125% screens (540px ceiling).
  QScreen* scr = parent ? parent->screen() : nullptr;
  if (!scr) scr = QGuiApplication::primaryScreen();
  const int availH = scr ? scr->availableGeometry().height() : 800;
  const int maxH = std::max(420, std::min(540, availH - 48));
  setMinimumSize(680, std::min(460, maxH));
  resize(760, std::min(520, maxH));

  setupUi();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &LexiconManagerDialog::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &LexiconManagerDialog::retranslateUi);
  retranslateUi();
  refreshTheme();
  rebuildList();
}

void LexiconManagerDialog::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 18, 20, 16);
  root->setSpacing(12);

  auto* split = new QHBoxLayout();
  split->setSpacing(16);

  // Left sidebar: grouped Built-in + Custom list + Import button
  auto* leftCol = new QVBoxLayout();
  leftCol->setSpacing(8);
  bankList_ = new QListWidget(this);
  bankList_->setFixedWidth(230);
  bankList_->setSelectionMode(QAbstractItemView::SingleSelection);
  connect(bankList_, &QListWidget::currentItemChanged, this, &LexiconManagerDialog::onSelectionChanged);
  leftCol->addWidget(bankList_, 1);

  importBtn_ = new QPushButton(this);
  importBtn_->setAutoDefault(false);
  importBtn_->setCursor(Qt::PointingHandCursor);
  importBtn_->setProperty("variant", QStringLiteral("primary"));
  connect(importBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onOpenImportWizard);
  leftCol->addWidget(importBtn_);
  split->addLayout(leftCol);

  // Right detail pane
  auto* rightCol = new QVBoxLayout();
  rightCol->setSpacing(10);
  detailStack_ = new QStackedWidget(this);

  // Page 0: Built-in bank detail
  {
    auto* page = new QWidget(detailStack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(8, 4, 4, 4);
    ly->setSpacing(12);

    auto* hdrRow = new QHBoxLayout();
    hdrRow->setSpacing(8);
    builtinTitleLabel_ = new QLabel(page);
    builtinTitleLabel_->setProperty("role", QStringLiteral("headline"));
    builtinReadonlyBadge_ = new QLabel(page);
    hdrRow->addWidget(builtinTitleLabel_);
    hdrRow->addWidget(builtinReadonlyBadge_);
    hdrRow->addStretch(1);
    ly->addLayout(hdrRow);

    builtinMetaLabel_ = new QLabel(page);
    builtinMetaLabel_->setWordWrap(true);
    builtinMetaLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(builtinMetaLabel_);

    auto* tplRow = new QHBoxLayout();
    tplRow->setSpacing(8);
    exportTsvTemplateBtn_ = new QPushButton(page);
    exportTsvTemplateBtn_->setAutoDefault(false);
    exportTsvTemplateBtn_->setCursor(Qt::PointingHandCursor);
    exportCsvTemplateBtn_ = new QPushButton(page);
    exportCsvTemplateBtn_->setAutoDefault(false);
    exportCsvTemplateBtn_->setCursor(Qt::PointingHandCursor);
    connect(exportTsvTemplateBtn_, &QPushButton::clicked, this, [this]() { onExportBuiltinTemplate(false); });
    connect(exportCsvTemplateBtn_, &QPushButton::clicked, this, [this]() { onExportBuiltinTemplate(true); });
    tplRow->addWidget(exportTsvTemplateBtn_);
    tplRow->addWidget(exportCsvTemplateBtn_);
    tplRow->addStretch(1);
    ly->addLayout(tplRow);

    auto* actRow = new QHBoxLayout();
    setBuiltinActiveBtn_ = new QPushButton(page);
    setBuiltinActiveBtn_->setAutoDefault(false);
    setBuiltinActiveBtn_->setCursor(Qt::PointingHandCursor);
    setBuiltinActiveBtn_->setProperty("variant", QStringLiteral("primary"));
    connect(setBuiltinActiveBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onSetCurrentBank);
    actRow->addWidget(setBuiltinActiveBtn_);
    actRow->addStretch(1);
    ly->addLayout(actRow);
    ly->addStretch(1);

    detailStack_->addWidget(page);
  }

  // Page 1: Custom bank detail
  {
    auto* page = new QWidget(detailStack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(8, 4, 4, 4);
    ly->setSpacing(10);

    auto* hdrRow = new QHBoxLayout();
    hdrRow->setSpacing(8);
    customTitleLabel_ = new QLabel(page);
    customTitleLabel_->setProperty("role", QStringLiteral("headline"));
    renameBtn_ = new QPushButton(page);
    renameBtn_->setAutoDefault(false);
    renameBtn_->setCursor(Qt::PointingHandCursor);
    deleteBtn_ = new QPushButton(page);
    deleteBtn_->setAutoDefault(false);
    deleteBtn_->setCursor(Qt::PointingHandCursor);
    connect(renameBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onRenameCustomBank);
    connect(deleteBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onDeleteCustomBank);
    hdrRow->addWidget(customTitleLabel_, 1);
    hdrRow->addWidget(renameBtn_);
    hdrRow->addWidget(deleteBtn_);
    ly->addLayout(hdrRow);

    customMetaLabel_ = new QLabel(page);
    customMetaLabel_->setWordWrap(true);
    customMetaLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(customMetaLabel_);

    freqHeadingLabel_ = new QLabel(page);
    ly->addWidget(freqHeadingLabel_);

    auto* freqRow = new QHBoxLayout();
    freqRow->setSpacing(6);
    for (std::size_t i = 0; i < freqBtns_.size(); ++i) {
      auto* btn = new QPushButton(page);
      btn->setCheckable(true);
      btn->setAutoDefault(false);
      btn->setCursor(Qt::PointingHandCursor);
      const std::string modeKey = kFreqModeKeys[i];
      connect(btn, &QPushButton::clicked, this, [this, modeKey]() { onCustomFreqModeClicked(modeKey); });
      freqRow->addWidget(btn);
      freqBtns_[i] = btn;
    }
    freqRow->addStretch(1);
    ly->addLayout(freqRow);

    provenanceLabel_ = new QLabel(page);
    provenanceLabel_->setWordWrap(true);
    provenanceLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(provenanceLabel_);

    sandboxCheck_ = new QCheckBox(page);
    connect(sandboxCheck_, &QCheckBox::toggled, this, &LexiconManagerDialog::onCustomSandboxToggled);
    ly->addWidget(sandboxCheck_);

    auto* actRow = new QHBoxLayout();
    actRow->setSpacing(8);
    setCustomActiveBtn_ = new QPushButton(page);
    setCustomActiveBtn_->setAutoDefault(false);
    setCustomActiveBtn_->setCursor(Qt::PointingHandCursor);
    setCustomActiveBtn_->setProperty("variant", QStringLiteral("primary"));
    exportCustomBtn_ = new QPushButton(page);
    exportCustomBtn_->setAutoDefault(false);
    exportCustomBtn_->setCursor(Qt::PointingHandCursor);
    connect(setCustomActiveBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onSetCurrentBank);
    connect(exportCustomBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onExportCustomBank);
    actRow->addWidget(setCustomActiveBtn_);
    actRow->addWidget(exportCustomBtn_);
    actRow->addStretch(1);
    ly->addLayout(actRow);
    ly->addStretch(1);

    detailStack_->addWidget(page);
  }

  rightCol->addWidget(detailStack_, 1);

  statusLabel_ = new QLabel(this);
  statusLabel_->setWordWrap(true);
  statusLabel_->setTextFormat(Qt::PlainText);
  statusLabel_->hide();
  rightCol->addWidget(statusLabel_);

  split->addLayout(rightCol, 1);
  root->addLayout(split, 1);

  auto* footer = new QHBoxLayout();
  footer->addStretch(1);
  closeBtn_ = new QPushButton(this);
  closeBtn_->setAutoDefault(false);
  closeBtn_->setCursor(Qt::PointingHandCursor);
  connect(closeBtn_, &QPushButton::clicked, this, &QDialog::accept);
  footer->addWidget(closeBtn_);
  root->addLayout(footer);
}

void LexiconManagerDialog::setWordBanks(const std::vector<core::WordBankRecord>& customBanks,
                                        const QString& activeBankId) {
  customBanks_ = customBanks;
  activeBankId_ = activeBankId;
  if (selectedBankId_.isEmpty()) {
    selectedBankId_ = activeBankId_.isEmpty() ? QStringLiteral("builtin:en") : activeBankId_;
  }
  rebuildList();
}

void LexiconManagerDialog::rebuildList() {
  updatingUi_ = true;
  bankList_->clear();

  auto addGroupHeader = [this](const QString& title) {
    auto* item = new QListWidgetItem(title, bankList_);
    item->setFlags(Qt::NoItemFlags);
    item->setData(kRoleIsHeader, true);
    QFont f = item->font();
    f.setBold(true);
    f.setPixelSize(11);
    item->setFont(f);
  };

  auto addBankItem = [this](const QString& id, const QString& label) {
    auto* item = new QListWidgetItem(label, bankList_);
    item->setData(kRoleBankId, id);
    item->setData(kRoleIsHeader, false);
    if (id == selectedBankId_) {
      bankList_->setCurrentItem(item);
    }
  };

  addGroupHeader(T("source.builtin"));
  const QString enPrefix = activeBankId_ == QStringLiteral("builtin:en") ? QStringLiteral("● ") : QString();
  const QString zhPrefix = activeBankId_ == QStringLiteral("builtin:zh") ? QStringLiteral("● ") : QString();
  addBankItem(QStringLiteral("builtin:en"), enPrefix + L("English Common (3,300)", "英文常用词 (3,300)"));
  addBankItem(QStringLiteral("builtin:zh"), zhPrefix + L("Chinese Common (3,000)", "中文常用词 (3,000)"));

  addGroupHeader(L("Custom Lexicons", "自定义词库"));
  for (const auto& bank : customBanks_) {
    const QString id = QString::fromStdString(bank.id);
    const QString prefix = (id == activeBankId_) ? QStringLiteral("● ") : QString();
    const QString suffix = bank.sandbox ? L(" [Sandbox]", " [沙盒]") : QString();
    addBankItem(id, prefix + QString::fromStdString(bank.name) + suffix);
  }

  if (!bankList_->currentItem() && bankList_->count() > 1) {
    bankList_->setCurrentRow(1);
    selectedBankId_ = bankList_->currentItem()->data(kRoleBankId).toString();
  }
  updatingUi_ = false;
  refreshDetailPane();
}

void LexiconManagerDialog::onSelectionChanged(QListWidgetItem* current, QListWidgetItem* /*previous*/) {
  if (updatingUi_ || !current) return;
  if (current->data(kRoleIsHeader).toBool()) return;
  selectedBankId_ = current->data(kRoleBankId).toString();
  refreshDetailPane();
}

core::WordBankRecord* LexiconManagerDialog::selectedCustomBank() {
  const std::string target = selectedBankId_.toStdString();
  for (auto& b : customBanks_) {
    if (b.id == target) return &b;
  }
  return nullptr;
}

const core::WordBankRecord* LexiconManagerDialog::selectedCustomBank() const {
  const std::string target = selectedBankId_.toStdString();
  for (const auto& b : customBanks_) {
    if (b.id == target) return &b;
  }
  return nullptr;
}

void LexiconManagerDialog::refreshDetailPane() {
  if (isBuiltinId(selectedBankId_) || !selectedCustomBank()) {
    detailStack_->setCurrentIndex(0);
    const bool isZh = selectedBankId_ == QStringLiteral("builtin:zh");
    builtinTitleLabel_->setText(isZh ? L("Chinese Common Words", "中文常用词库")
                                     : L("English Common Words", "英文常用词库"));
    builtinReadonlyBadge_->setText(L("Built-in · Read-only", "内置词库 · 只读"));
    builtinMetaLabel_->setText(
        isZh ? L("Built-in offline Chinese lexicon (~3,000 high-frequency words with FMM pinyin). "
                 "Export as a template to edit and re-import as a custom lexicon.",
                 "内置离线中文高频词库（约 3,000 词，含离线拼音标注）。可导出为模板编辑后再导入为自定义词库。")
             : L("Built-in offline English lexicon (~3,300 frequency-ranked words). "
                 "Export as a template to edit and re-import as a custom lexicon.",
                 "内置离线英文高频词库（约 3,300 词，按语言频率排序）。可导出为模板编辑后再导入为自定义词库。"));
    const bool alreadyActive = selectedBankId_ == activeBankId_;
    setBuiltinActiveBtn_->setEnabled(!alreadyActive);
    setBuiltinActiveBtn_->setText(
        alreadyActive ? L("Current Active Lexicon", "当前正在使用") : L("Set as Current Lexicon", "设为当前词库"));
    return;
  }

  detailStack_->setCurrentIndex(1);
  const auto* bank = selectedCustomBank();
  if (!bank) return;

  updatingUi_ = true;
  customTitleLabel_->setText(QString::fromStdString(bank->name));
  const QString langTxt = (bank->lang == "zh") ? L("Chinese", "中文") : L("English", "英文");
  const QString kindTxt =
      (bank->kind == "corpus") ? T("lexicon.kind.corpus") : T("lexicon.kind.list");
  customMetaLabel_->setText(
      L("%1 · %2 · %3 · rev %4", "%1 · %2 · %3 · 版本 %4")
          .arg(langTxt, kindTxt, wordsText(static_cast<long long>(bank->entries.size())))
          .arg(bank->revision));

  const auto eff = core::computeEffectiveFrequencies(*bank, bank->freqMode);
  for (std::size_t i = 0; i < freqBtns_.size(); ++i) {
    const bool isBankOnly = (i == 2);
    freqBtns_[i]->setEnabled(!isBankOnly || eff.provenance.bankOnlyAllowed);
    freqBtns_[i]->setChecked(eff.provenance.effectiveMode == kFreqModeKeys[i]);
    if (isBankOnly && !eff.provenance.bankOnlyAllowed) {
      freqBtns_[i]->setToolTip(
          L("Disabled for unweighted word lists — only weighted lists or corpus articles can use Deck Only frequency.",
            "无显式权重的词表不支持「仅按此词库」，仅带权重词表或语料文章可启用。"));
    } else {
      freqBtns_[i]->setToolTip(QString());
    }
  }

  const int shrinkPct = static_cast<int>(std::lround(eff.provenance.shrinkagePct));
  provenanceLabel_->setText(
      L("Provenance: %1 · %2 tokens · deck blend %3%",
        "频度溯源：%1 · %2 词次 · 词库融合占比 %3%")
          .arg(QString::fromStdString(eff.provenance.sourceName))
          .arg(groupedNumber(eff.provenance.tokenCount))
          .arg(shrinkPct));

  sandboxCheck_->setChecked(bank->sandbox);
  const bool alreadyActive = QString::fromStdString(bank->id) == activeBankId_;
  setCustomActiveBtn_->setEnabled(!alreadyActive);
  setCustomActiveBtn_->setText(
      alreadyActive ? L("Current Active Lexicon", "当前正在使用") : L("Set as Current Lexicon", "设为当前词库"));
  updatingUi_ = false;
}

void LexiconManagerDialog::onExportBuiltinTemplate(bool csvBom) {
  const bool isZh = selectedBankId_ == QStringLiteral("builtin:zh");
  const std::string lang = isZh ? "zh" : "en";
  const QString ext = csvBom ? QStringLiteral("csv") : QStringLiteral("tsv");
  const QString defName = defaultExportPath(
      QStringLiteral("weakkey-builtin-%1-template.%2").arg(QString::fromStdString(lang), ext));
  const QString filter = csvBom ? L("CSV files (*.csv)", "CSV 文件 (*.csv)")
                                : L("TSV files (*.tsv)", "TSV 文件 (*.tsv)");
  const QString path = QFileDialog::getSaveFileName(
      this, L("Export built-in template", "导出内置词库模板"), defName, filter);
  if (path.isEmpty()) return;

  const std::string payload = core::exportBuiltinTemplate(
      lang, csvBom ? core::ExportFormat::CsvBom : core::ExportFormat::Tsv);
  QString err;
  if (!writeUtf8Atomic(path, payload, &err)) {
    showStatusMessage(false, L("Export failed: %1", "导出失败：%1").arg(err));
    return;
  }
  showStatusMessage(true, L("Template saved to %1", "模板已导出到：%1").arg(QDir::toNativeSeparators(path)));
}

void LexiconManagerDialog::onSetCurrentBank() {
  if (selectedBankId_.isEmpty()) return;
  activeBankId_ = selectedBankId_;
  rebuildList();
  emit activeBankChanged(activeBankId_);
  showStatusMessage(true, L("Active lexicon updated.", "已设为当前练习词库。"));
}

void LexiconManagerDialog::onRenameCustomBank() {
  auto* bank = selectedCustomBank();
  if (!bank) return;
  bool ok = false;
  const QString next = QInputDialog::getText(
      this, L("Rename Lexicon", "重命名词库"), L("New lexicon name:", "新的词库名称："),
      QLineEdit::Normal, QString::fromStdString(bank->name), &ok);
  const QString trimmed = next.trimmed();
  if (!ok || trimmed.isEmpty() || trimmed.toStdString() == bank->name) return;
  bank->name = trimmed.toStdString();
  ++bank->revision;
  emit bankUpdated(*bank);
  rebuildList();
  showStatusMessage(true, L("Lexicon renamed.", "已重命名词库。"));
}

void LexiconManagerDialog::onDeleteCustomBank() {
  const auto* bank = selectedCustomBank();
  if (!bank) return;
  const QString name = QString::fromStdString(bank->name);
  const auto reply = QMessageBox::question(
      this, L("Delete Lexicon", "删除自定义词库"),
      L("Delete custom lexicon \"%1\"? Existing history records are kept.",
        "确认删除自定义词库「%1」？已有历史练习记录不会被删除。").arg(name),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
  if (reply != QMessageBox::Yes) return;

  const QString deletedId = QString::fromStdString(bank->id);
  const bool wasZh = (bank->lang == "zh");
  customBanks_.erase(
      std::remove_if(customBanks_.begin(), customBanks_.end(),
                     [&](const core::WordBankRecord& b) { return b.id == deletedId.toStdString(); }),
      customBanks_.end());
  if (activeBankId_ == deletedId) {
    activeBankId_ = wasZh ? QStringLiteral("builtin:zh") : QStringLiteral("builtin:en");
  }
  selectedBankId_ = activeBankId_;
  emit bankDeleted(deletedId);
  rebuildList();
  showStatusMessage(true, L("Deleted \"%1\".", "已删除「%1」。").arg(name));
}

void LexiconManagerDialog::onCustomFreqModeClicked(const std::string& mode) {
  if (updatingUi_) return;
  auto* bank = selectedCustomBank();
  if (!bank || bank->freqMode == mode) return;
  bank->freqMode = mode;
  ++bank->revision;
  emit bankUpdated(*bank);
  refreshDetailPane();
}

void LexiconManagerDialog::onCustomSandboxToggled(bool checked) {
  if (updatingUi_) return;
  auto* bank = selectedCustomBank();
  if (!bank || bank->sandbox == checked) return;
  bank->sandbox = checked;
  ++bank->revision;
  emit bankUpdated(*bank);
  rebuildList();
}

void LexiconManagerDialog::onExportCustomBank() {
  const auto* bank = selectedCustomBank();
  if (!bank) return;
  const QString safeName = QString::fromStdString(bank->name).simplified().replace(QLatin1Char(' '), QLatin1Char('-'));
  const QString defPath = defaultExportPath(safeName + QStringLiteral(".tsv"));
  QString selectedFilter;
  const QString filter = L("WeakKey TSV (*.tsv);;Excel CSV UTF-8 BOM (*.csv);;WeakKey Pack JSON (*.wkpack.json)",
                           "WeakKey TSV (*.tsv);;Excel CSV UTF-8-BOM (*.csv);;WeakKey 词库包 (*.wkpack.json)");
  const QString path = QFileDialog::getSaveFileName(
      this, L("Export Custom Lexicon", "导出自定义词库"), defPath, filter, &selectedFilter);
  if (path.isEmpty()) return;

  std::string payload;
  if (path.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive) || selectedFilter.contains(QStringLiteral("CSV"))) {
    payload = core::exportWordBankCsvBom(*bank);
  } else if (path.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive) ||
             selectedFilter.contains(QStringLiteral("JSON"))) {
    payload = core::exportWordBankPackJson(*bank);
  } else {
    payload = core::exportWordBankTsv(*bank);
  }

  QString err;
  if (!writeUtf8Atomic(path, payload, &err)) {
    showStatusMessage(false, L("Export failed: %1", "导出失败：%1").arg(err));
    return;
  }
  showStatusMessage(true, L("Lexicon exported to %1", "词库已导出到：%1").arg(QDir::toNativeSeparators(path)));
}

void LexiconManagerDialog::onOpenImportWizard() {
  emit importRequested();
  LexiconImportDialog wizard(this);
  if (wizard.exec() == QDialog::Accepted) {
    const auto imported = wizard.importedBank();
    if (!imported.id.empty()) {
      bool replaced = false;
      for (auto& existing : customBanks_) {
        if (existing.id == imported.id) {
          existing = imported;
          replaced = true;
          break;
        }
      }
      if (!replaced) {
        customBanks_.push_back(imported);
      }
      selectedBankId_ = QString::fromStdString(imported.id);
      if (wizard.practiceImmediately()) {
        activeBankId_ = selectedBankId_;
      }
      rebuildList();
      emit bankImported(imported, wizard.practiceImmediately());
      showStatusMessage(true, L("Imported \"%1\".", "已导入词库「%1」。")
                                  .arg(QString::fromStdString(imported.name)));
    }
  }
}

void LexiconManagerDialog::showStatusMessage(bool ok, const QString& text) {
  lastStatusOk_ = ok;
  const auto& pal = ThemeManager::instance().palette();
  const QColor bg = ThemeManager::blendOver(ok ? pal.okSoft : pal.errSoft, pal.bg);
  statusLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; padding: 6px 10px; font-size: 12px; }")
          .arg(bg.name(), (ok ? pal.ok : pal.err).name()));
  statusLabel_->setText(text);
  statusLabel_->show();
}

void LexiconManagerDialog::retranslateUi() {
  setWindowTitle(L("Custom Lexicon Manager", "自定义词库管理"));
  importBtn_->setText(L("+ Import New Lexicon…", "+ 导入新词库…"));
  exportTsvTemplateBtn_->setText(L("Export Template (TSV)", "导出模板 (TSV)"));
  exportCsvTemplateBtn_->setText(L("Export Template (CSV · Excel)", "导出模板 (CSV · Excel)"));
  renameBtn_->setText(L("Rename", "重命名"));
  deleteBtn_->setText(L("Delete", "删除"));
  freqHeadingLabel_->setText(L("Frequency weighting", "词频统计模式"));
  freqBtns_[0]->setText(L("General Language", "通用语言频率"));
  freqBtns_[1]->setText(L("Auto Blend", "自动混合"));
  freqBtns_[2]->setText(L("This Lexicon Only", "仅按此词库"));
  sandboxCheck_->setText(L("Full sandbox isolation (excluded from long-term weakness model)",
                           "完全沙盒隔离（不计入长期弱点模型）"));
  exportCustomBtn_->setText(L("Export Lexicon…", "导出词库…"));
  closeBtn_->setText(L("Close", "关闭"));
  rebuildList();
}

void LexiconManagerDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  builtinReadonlyBadge_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 6px; padding: 2px 8px; "
                     "font-size: 11px; font-weight: 600; }")
          .arg(pal.pill.name(), pal.textMuted.name()));

  const QString freqStyle =
      QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; "
                     "padding: 4px 10px; font-size: 12px; } "
                     "QPushButton:checked { background: %4; color: %5; border-color: %6; font-weight: 600; }")
          .arg(pal.surfaceAlt.name(), pal.text2.name(), pal.border.name(),
               ThemeManager::cssColor(pal.accentSoft), pal.accentText.name(), pal.accent.name());
  for (auto* b : freqBtns_) b->setStyleSheet(freqStyle);
  if (statusLabel_ && statusLabel_->isVisible()) {
    const QColor bg = ThemeManager::blendOver(lastStatusOk_ ? pal.okSoft : pal.errSoft, pal.bg);
    statusLabel_->setStyleSheet(
        QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; padding: 6px 10px; font-size: 12px; }")
            .arg(bg.name(), (lastStatusOk_ ? pal.ok : pal.err).name()));
  }
  update();
}

} // namespace weakkey::ui
