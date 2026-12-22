#include "ui/dialogs/lexicon_import_dialog.hpp"

#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/text_decoding.hpp"
#include "ui/theme_manager.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace weakkey::ui {

namespace {

constexpr std::array<const char*, 3> kFreqKeys = {"general", "auto", "bank_only"};

QString polyphoneKey(const core::AmbiguousPolyphoneItem& item) {
  return QStringLiteral("%1@%2").arg(QString::fromStdString(item.word)).arg(item.charIndex);
}

QString formatNameFromEnum(core::WordlistFormat fmt) {
  switch (fmt) {
    case core::WordlistFormat::WeakkeyPackJson: return QStringLiteral("WeakKey Pack JSON");
    case core::WordlistFormat::QwertyLearnerJson: return QStringLiteral("Qwerty Learner JSON");
    case core::WordlistFormat::WeakkeyTsv: return QStringLiteral("WeakKey TSV");
    case core::WordlistFormat::AnkiText: return QStringLiteral("Anki Text");
    case core::WordlistFormat::Csv: return QStringLiteral("CSV");
    case core::WordlistFormat::Txt: return QStringLiteral("TXT");
    case core::WordlistFormat::Unknown: break;
  }
  return L("Unknown", "未识别");
}

QString translateImportReason(const std::string& code) {
  if (code == "invalid_en_word") {
    return L("Not a valid English word (use letters, hyphens, or apostrophes)",
             "非有效英文单词（仅支持英文字母、连字符与撇号）");
  }
  if (code == "no_cjk_chars") {
    return L("No Chinese characters found (try switching language to English)",
             "未检测到汉字（若为英文词库请将语言切换为「英文」）");
  }
  if (code == "empty_entry") {
    return L("Empty entry", "空白词条");
  }
  if (code == "exceeds_max_codepoints") {
    return L("Exceeds 64-character limit", "词条超过 64 字符上限");
  }
  if (code == "exceeds_max_entries") {
    return L("Exceeds 50,000-entry limit", "超过 50,000 条词库上限");
  }
  if (code == "unmapped_hanzi") {
    return L("Contains unmapped rare Chinese characters", "包含离线词表未收录的生僻汉字");
  }
  if (code == "invalid_json_entry") {
    return L("Malformed JSON entry", "JSON 词条格式无效");
  }
  if (code == "missing_name") {
    return L("JSON entry missing word/name field", "JSON 词条缺少词条名称字段");
  }
  if (code == "input_exceeds_max_bytes") {
    return L("Input exceeds the 5 MB limit — split into smaller files",
             "输入内容超过 5 MB 上限，请拆分为较小文件后重试");
  }
  return QString::fromStdString(code);
}

QString stripPinyinTonesLocal(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  for (const QChar ch : raw) {
    if (ch >= QLatin1Char('1') && ch <= QLatin1Char('5')) continue;
    out.append(ch);
  }
  return out.trimmed();
}

QString buildPreviewSnippet(const core::WordBankRecord& bank) {
  QStringList parts;
  const std::size_t n = std::min<std::size_t>(10, bank.entries.size());
  for (std::size_t i = 0; i < n; ++i) {
    const auto& e = bank.entries[i];
    QString w;
    QString rawPy;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(e.json));
    if (doc.isObject()) {
      const QJsonObject obj = doc.object();
      w = obj.value(QStringLiteral("word")).toString();
      if (w.isEmpty()) w = obj.value(QStringLiteral("text")).toString();
      if (w.isEmpty()) w = obj.value(QStringLiteral("surface")).toString();
      rawPy = obj.value(QStringLiteral("pinyin")).toString();
    } else {
      w = QString::fromStdString(e.json).trimmed();
    }
    if (w.isEmpty()) continue;
    if (bank.lang == "zh" && !rawPy.isEmpty()) {
      const QString py = stripPinyinTonesLocal(rawPy);
      parts.append(py.isEmpty() ? w : QStringLiteral("%1 (%2)").arg(w, py));
    } else {
      parts.append(w);
    }
  }
  if (parts.isEmpty()) return L("No preview entries", "暂无可预览词条");
  if (bank.entries.size() > n) {
    parts.append(QStringLiteral("…"));
  }
  return parts.join(QStringLiteral("  ·  "));
}

} // namespace

LexiconImportDialog::LexiconImportDialog(QWidget* parent) : QDialog(parent) {
  setAcceptDrops(true);
  QScreen* scr = parent ? parent->screen() : nullptr;
  if (!scr) scr = QGuiApplication::primaryScreen();
  const int availH = scr ? scr->availableGeometry().height() : 800;
  const int maxH = std::max(460, std::min(580, availH - 48));
  setMinimumSize(660, std::min(480, maxH));
  resize(740, maxH);

  setupUi();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &LexiconImportDialog::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &LexiconImportDialog::retranslateUi);
  retranslateUi();
  refreshTheme();
  goToStep(0);
}

void LexiconImportDialog::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(22, 18, 22, 18);
  root->setSpacing(12);

  titleLabel_ = new QLabel(this);
  titleLabel_->setProperty("role", QStringLiteral("headline"));
  root->addWidget(titleLabel_);

  // Centered 4-step capsule chain with connectors
  auto* stepRow = new QHBoxLayout();
  stepRow->setSpacing(6);
  stepRow->addStretch(1);
  for (std::size_t i = 0; i < stepBadges_.size(); ++i) {
    auto* badge = new QLabel(this);
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedHeight(26);
    stepRow->addWidget(badge);
    stepBadges_[i] = badge;
    if (i < stepConnectors_.size()) {
      auto* conn = new QLabel(QStringLiteral("›"), this);
      conn->setAlignment(Qt::AlignCenter);
      conn->setFixedWidth(14);
      stepRow->addWidget(conn);
      stepConnectors_[i] = conn;
    }
  }
  stepRow->addStretch(1);
  root->addLayout(stepRow);

  stack_ = new QStackedWidget(this);

  // ---- Step 1: Source (Drop / File / Paste) ----
  {
    auto* page = new QWidget(stack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 4, 0, 0);
    ly->setSpacing(10);

    dropZone_ = new QFrame(page);
    dropZone_->setMinimumHeight(64);
    auto* dzLayout = new QVBoxLayout(dropZone_);
    dzLayout->setContentsMargins(16, 12, 16, 12);
    dzLayout->setSpacing(8);
    dzLayout->setAlignment(Qt::AlignCenter);
    dropHintLabel_ = new QLabel(dropZone_);
    dropHintLabel_->setWordWrap(true);
    dropHintLabel_->setAlignment(Qt::AlignCenter);
    chooseFileBtn_ = new QPushButton(dropZone_);
    chooseFileBtn_->setAutoDefault(false);
    chooseFileBtn_->setCursor(Qt::PointingHandCursor);
    chooseFileBtn_->setFixedHeight(28);
    connect(chooseFileBtn_, &QPushButton::clicked, this, &LexiconImportDialog::onChooseFile);
    dzLayout->addWidget(dropHintLabel_);
    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    btnRow->addWidget(chooseFileBtn_);
    btnRow->addStretch(1);
    dzLayout->addLayout(btnRow);
    ly->addWidget(dropZone_);

    fileStatusLabel_ = new QLabel(page);
    fileStatusLabel_->setProperty("role", QStringLiteral("muted"));
    fileStatusLabel_->hide();
    ly->addWidget(fileStatusLabel_);

    auto* nameRow = new QHBoxLayout();
    nameRow->setSpacing(8);
    nameLabel_ = new QLabel(page);
    nameEdit_ = new QLineEdit(page);
    nameRow->addWidget(nameLabel_);
    nameRow->addWidget(nameEdit_, 1);
    ly->addLayout(nameRow);

    pasteLabel_ = new QLabel(page);
    pasteLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(pasteLabel_);

    pasteEdit_ = new QPlainTextEdit(page);
    pasteEdit_->setFont(ThemeManager::monoFont(12));
    pasteEdit_->setTabChangesFocus(false);
    connect(pasteEdit_, &QPlainTextEdit::textChanged, this, &LexiconImportDialog::updateNavButtons);
    ly->addWidget(pasteEdit_, 1);

    stack_->addWidget(page);
  }

  // ---- Step 2: 4-card Preflight Report + Lang/Kind Override ----
  {
    auto* page = new QWidget(stack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 4, 0, 0);
    ly->setSpacing(12);

    auto* grid = new QGridLayout();
    grid->setSpacing(10);
    for (int i = 0; i < 4; ++i) {
      auto* card = new QFrame(page);
      auto* cl = new QVBoxLayout(card);
      cl->setContentsMargins(12, 10, 12, 10);
      cl->setSpacing(4);
      auto* t = new QLabel(card);
      auto* v = new QLabel(card);
      auto* s = new QLabel(card);
      s->setWordWrap(true);
      cl->addWidget(t);
      cl->addWidget(v);
      cl->addWidget(s);
      kpiCards_[static_cast<std::size_t>(i)] = card;
      kpiTitles_[static_cast<std::size_t>(i)] = t;
      kpiValues_[static_cast<std::size_t>(i)] = v;
      kpiSubs_[static_cast<std::size_t>(i)] = s;
      grid->addWidget(card, i / 2, i % 2);
    }
    ly->addLayout(grid);

    auto* overrideRow = new QHBoxLayout();
    overrideRow->setSpacing(10);

    langOverrideLabel_ = new QLabel(page);
    langOverrideCombo_ = new QComboBox(page);
    langOverrideCombo_->setCursor(Qt::PointingHandCursor);
    langOverrideCombo_->setFixedHeight(28);
    langOverrideCombo_->addItem(QString(), QString());
    langOverrideCombo_->addItem(QString(), QStringLiteral("en"));
    langOverrideCombo_->addItem(QString(), QStringLiteral("zh"));
    connect(langOverrideCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
      overrideLang_ = langOverrideCombo_->itemData(idx).toString().toStdString();
      polyphoneOverrides_.clear();
      runPreflight();
    });

    kindDetectLabel_ = new QLabel(page);
    kindListBtn_ = new QPushButton(page);
    kindListBtn_->setCheckable(true);
    kindListBtn_->setAutoDefault(false);
    kindListBtn_->setCursor(Qt::PointingHandCursor);
    kindCorpusBtn_ = new QPushButton(page);
    kindCorpusBtn_->setCheckable(true);
    kindCorpusBtn_->setAutoDefault(false);
    kindCorpusBtn_->setCursor(Qt::PointingHandCursor);
    connect(kindListBtn_, &QPushButton::clicked, this, [this]() {
      overrideKind_ = "list";
      runPreflight();
    });
    connect(kindCorpusBtn_, &QPushButton::clicked, this, [this]() {
      overrideKind_ = "corpus";
      runPreflight();
    });

    overrideRow->addWidget(langOverrideLabel_);
    overrideRow->addWidget(langOverrideCombo_);
    overrideRow->addSpacing(10);
    overrideRow->addWidget(kindDetectLabel_);
    overrideRow->addWidget(kindListBtn_);
    overrideRow->addWidget(kindCorpusBtn_);
    overrideRow->addStretch(1);
    ly->addLayout(overrideRow);

    preflightWarningLabel_ = new QLabel(page);
    preflightWarningLabel_->setWordWrap(true);
    preflightWarningLabel_->setTextFormat(Qt::PlainText);
    preflightWarningLabel_->hide();
    ly->addWidget(preflightWarningLabel_);
    ly->addStretch(1);

    stack_->addWidget(page);
  }

  // ---- Step 3: Offline Polyphone Disambiguation ----
  {
    auto* page = new QWidget(stack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 4, 0, 0);
    ly->setSpacing(10);

    auto* topRow = new QHBoxLayout();
    polyHintLabel_ = new QLabel(page);
    polyHintLabel_->setWordWrap(true);
    acceptAllPolyBtn_ = new QPushButton(page);
    acceptAllPolyBtn_->setAutoDefault(false);
    acceptAllPolyBtn_->setCursor(Qt::PointingHandCursor);
    connect(acceptAllPolyBtn_, &QPushButton::clicked, this, &LexiconImportDialog::acceptAllRecommendedPolyphones);
    topRow->addWidget(polyHintLabel_, 1);
    topRow->addWidget(acceptAllPolyBtn_);
    ly->addLayout(topRow);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    polyListContainer_ = new QWidget(scroll);
    polyListLayout_ = new QVBoxLayout(polyListContainer_);
    polyListLayout_->setContentsMargins(0, 0, 4, 0);
    polyListLayout_->setSpacing(8);
    scroll->setWidget(polyListContainer_);
    ly->addWidget(scroll, 1);

    stack_->addWidget(page);
  }

  // ---- Step 4: Confirm & Save / Practice ----
  {
    auto* page = new QWidget(stack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 4, 0, 0);
    ly->setSpacing(10);

    confirmSummaryLabel_ = new QLabel(page);
    confirmSummaryLabel_->setWordWrap(true);
    confirmSummaryLabel_->setTextFormat(Qt::PlainText);
    ly->addWidget(confirmSummaryLabel_);

    confirmPreviewBox_ = new QFrame(page);
    auto* pvLy = new QVBoxLayout(confirmPreviewBox_);
    pvLy->setContentsMargins(12, 9, 12, 9);
    confirmPreviewLabel_ = new QLabel(confirmPreviewBox_);
    confirmPreviewLabel_->setWordWrap(true);
    confirmPreviewLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pvLy->addWidget(confirmPreviewLabel_);
    ly->addWidget(confirmPreviewBox_);

    auto* freqRow = new QHBoxLayout();
    freqRow->setSpacing(8);
    freqLabel_ = new QLabel(page);
    freqRow->addWidget(freqLabel_);
    for (std::size_t i = 0; i < freqBtns_.size(); ++i) {
      auto* btn = new QPushButton(page);
      btn->setCheckable(true);
      btn->setAutoDefault(false);
      btn->setCursor(Qt::PointingHandCursor);
      const std::string modeKey = kFreqKeys[i];
      connect(btn, &QPushButton::clicked, this, [this, modeKey]() {
        selectedFreqMode_ = modeKey;
        populateConfirmStep();
      });
      freqRow->addWidget(btn);
      freqBtns_[i] = btn;
    }
    freqRow->addStretch(1);
    ly->addLayout(freqRow);

    sandboxCheck_ = new QCheckBox(page);
    ly->addWidget(sandboxCheck_);

    confirmDetailsToggleBtn_ = new QPushButton(page);
    confirmDetailsToggleBtn_->setObjectName(QStringLiteral("importDetailsToggle"));
    confirmDetailsToggleBtn_->setFlat(true);
    confirmDetailsToggleBtn_->setAutoDefault(false);
    confirmDetailsToggleBtn_->setCursor(Qt::PointingHandCursor);
    connect(confirmDetailsToggleBtn_, &QPushButton::clicked, this, [this]() {
      confirmDetailsExpanded_ = !confirmDetailsExpanded_;
      populateConfirmStep();
    });
    auto* detHdr = new QHBoxLayout();
    detHdr->addWidget(confirmDetailsToggleBtn_);
    detHdr->addStretch(1);
    ly->addLayout(detHdr);

    confirmDetailsBodyLabel_ = new QLabel(page);
    confirmDetailsBodyLabel_->setWordWrap(true);
    confirmDetailsBodyLabel_->setTextFormat(Qt::PlainText);
    confirmDetailsBodyLabel_->hide();
    ly->addWidget(confirmDetailsBodyLabel_);

    ly->addStretch(1);

    stack_->addWidget(page);
  }

  root->addWidget(stack_, 1);

  // Footer buttons
  auto* footer = new QHBoxLayout();
  footer->setSpacing(8);
  cancelBtn_ = new QPushButton(this);
  cancelBtn_->setAutoDefault(false);
  backBtn_ = new QPushButton(this);
  backBtn_->setAutoDefault(false);
  nextBtn_ = new QPushButton(this);
  nextBtn_->setAutoDefault(false);
  nextBtn_->setProperty("variant", QStringLiteral("primary"));
  saveOnlyBtn_ = new QPushButton(this);
  saveOnlyBtn_->setAutoDefault(false);
  savePracticeBtn_ = new QPushButton(this);
  savePracticeBtn_->setAutoDefault(false);
  savePracticeBtn_->setProperty("variant", QStringLiteral("primary"));

  for (auto* b : {cancelBtn_, backBtn_, nextBtn_, saveOnlyBtn_, savePracticeBtn_}) {
    b->setCursor(Qt::PointingHandCursor);
  }

  footer->addWidget(cancelBtn_);
  footer->addStretch(1);
  footer->addWidget(backBtn_);
  footer->addWidget(nextBtn_);
  footer->addWidget(saveOnlyBtn_);
  footer->addWidget(savePracticeBtn_);
  root->addLayout(footer);

  connect(cancelBtn_, &QPushButton::clicked, this, &QDialog::reject);
  connect(backBtn_, &QPushButton::clicked, this, [this]() {
    if (currentStep_ == 3 && shouldSkipPolyphoneStep()) {
      goToStep(1);
    } else {
      goToStep(std::max(0, currentStep_ - 1));
    }
  });
  connect(nextBtn_, &QPushButton::clicked, this, [this]() {
    if (currentStep_ == 0) {
      runPreflight();
      goToStep(1);
    } else if (currentStep_ == 1) {
      if (shouldSkipPolyphoneStep()) {
        populateConfirmStep();
        goToStep(3);
      } else {
        rebuildPolyphoneStep();
        goToStep(2);
      }
    } else if (currentStep_ == 2) {
      if (hasInvalidPolyphoneInput()) return;
      runPreflight();
      populateConfirmStep();
      goToStep(3);
    }
  });
  connect(saveOnlyBtn_, &QPushButton::clicked, this, [this]() { finalizeImport(false); });
  connect(savePracticeBtn_, &QPushButton::clicked, this, [this]() { finalizeImport(true); });
}

bool LexiconImportDialog::shouldSkipPolyphoneStep() const {
  return preview_.detectedLang != "zh" || preview_.ambiguousItems.empty();
}

bool LexiconImportDialog::hasInvalidPolyphoneInput() const {
  for (const auto& row : polyRows_) {
    if (row.invalid) return true;
  }
  return false;
}

void LexiconImportDialog::dragEnterEvent(QDragEnterEvent* event) {
  if (currentStep_ == 0 && event->mimeData()->hasUrls()) {
    event->acceptProposedAction();
    return;
  }
  QDialog::dragEnterEvent(event);
}

void LexiconImportDialog::dropEvent(QDropEvent* event) {
  if (currentStep_ == 0 && event->mimeData()->hasUrls()) {
    const auto urls = event->mimeData()->urls();
    if (!urls.isEmpty() && urls.first().isLocalFile()) {
      loadFileFromPath(urls.first().toLocalFile());
      event->acceptProposedAction();
      return;
    }
  }
  QDialog::dropEvent(event);
}

void LexiconImportDialog::onChooseFile() {
  const QString path = QFileDialog::getOpenFileName(
      this, L("Choose lexicon file", "选择词库文件"), QString(),
      L("Wordlists (*.tsv *.csv *.txt *.json);;All files (*)",
        "词库文件 (*.tsv *.csv *.txt *.json);;所有文件 (*)"));
  if (!path.isEmpty()) {
    loadFileFromPath(path);
  }
}

void LexiconImportDialog::loadFileFromPath(const QString& filePath) {
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    fileStatusLabel_->setText(L("Could not read file: %1", "无法读取文件：%1").arg(file.errorString()));
    fileStatusLabel_->show();
    return;
  }
  if (file.size() > static_cast<qint64>(core::kMaxWordlistBytes)) {
    fileStatusLabel_->setText(L("File exceeds the 5 MB limit.", "文件大小超过 5 MB 上限。"));
    fileStatusLabel_->show();
    return;
  }
  const QByteArray bytes = file.readAll();
  const auto text = decodeTextFile(bytes);
  if (!text) {
    fileStatusLabel_->setText(L("Unrecognised text encoding. Save the file as UTF-8 and try again.",
                                "无法识别文件编码，请另存为 UTF-8 后重试。"));
    fileStatusLabel_->show();
    return;
  }
  pasteEdit_->setPlainText(*text);
  const QFileInfo fi(filePath);
  if (nameEdit_->text().trimmed().isEmpty()) {
    nameEdit_->setText(fi.completeBaseName());
  }
  fileStatusLabel_->setText(
      L("Loaded: %1 (%2 bytes)", "已载入：%1（%2 字节）").arg(fi.fileName(), groupedNumber(bytes.size())));
  fileStatusLabel_->show();
  updateNavButtons();
}

void LexiconImportDialog::runPreflight() {
  core::ParseOptions opts;
  const QString rawName = nameEdit_->text().trimmed();
  opts.name = rawName.isEmpty() ? L("Custom Lexicon", "自定义词库").toStdString() : rawName.toStdString();
  opts.overrideLang = overrideLang_;
  opts.overrideKind = overrideKind_;
  opts.freqMode = selectedFreqMode_;
  opts.sandbox = sandboxCheck_ && sandboxCheck_->isChecked();
  opts.createdAtMs = QDateTime::currentMSecsSinceEpoch();
  opts.polyphoneOverrides = polyphoneOverrides_;

  const std::string rawUtf8 = pasteEdit_->toPlainText().toUtf8().toStdString();
  preview_ = core::parseWordlistPreview(rawUtf8, opts);

  // Update 4-card preflight KPIs
  kpiValues_[0]->setText(groupedNumber(static_cast<long long>(preview_.validEntries)));
  kpiSubs_[0]->setText(
      L("Total lines: %1", "总行数：%1").arg(groupedNumber(static_cast<long long>(preview_.totalLines))));

  kpiValues_[1]->setText(groupedNumber(static_cast<long long>(preview_.deduplicatedCount)));
  kpiSubs_[1]->setText(
      preview_.hasExplicitWeights ? L("Explicit weights detected", "检测到显式词频权重")
                                  : L("Unweighted entries", "无显式权重"));

  kpiValues_[2]->setText(groupedNumber(static_cast<long long>(preview_.skippedCount)));
  if (preview_.skippedReasons.empty()) {
    kpiSubs_[2]->setText(L("No skipped lines", "无跳过行"));
  } else {
    const auto& first = preview_.skippedReasons.front();
    const QString reasonText = translateImportReason(first.reason);
    if (first.lineNo > 0) {
      kpiSubs_[2]->setText(L("Line %1: %2", "第 %1 行：%2").arg(first.lineNo).arg(reasonText));
    } else {
      kpiSubs_[2]->setText(reasonText);
    }
  }

  const int pct = static_cast<int>(std::lround(preview_.coverageRatio * 100.0));
  kpiValues_[3]->setText(QStringLiteral("%1%").arg(pct));
  const QString langTxt = (preview_.detectedLang == "zh") ? L("Chinese", "中文") : L("English", "英文");
  kpiSubs_[3]->setText(QStringLiteral("%1 · %2").arg(formatNameFromEnum(preview_.detectedFormat), langTxt));

  const bool isCorpus = preview_.detectedKind == "corpus";
  kindListBtn_->setChecked(!isCorpus);
  kindCorpusBtn_->setChecked(isCorpus);

  if (!preview_.error.empty()) {
    preflightWarningLabel_->setText(translateImportReason(preview_.error));
    preflightWarningLabel_->show();
  } else if (preview_.validEntries == 0) {
    QString msg = L("No valid entries were recognized. Check your input or switch language override above.",
                    "未识别到有效词条，请返回检查输入内容或在上方切换语言。");
    if (!preview_.skippedReasons.empty()) {
      const auto& first = preview_.skippedReasons.front();
      msg += QStringLiteral("\n") +
             (first.lineNo > 0
                  ? L("First issue (line %1): %2", "首个问题（第 %1 行）：%2")
                        .arg(first.lineNo)
                        .arg(translateImportReason(first.reason))
                  : translateImportReason(first.reason));
    }
    preflightWarningLabel_->setText(msg);
    preflightWarningLabel_->show();
  } else if (!preview_.unmappedLines.empty()) {
    preflightWarningLabel_->setText(
        L("%1 entries contain unmapped CJK characters and were safely skipped.",
          "有 %1 条词条包含离线词表未收录的生僻汉字，已自动跳过。")
            .arg(preview_.unmappedLines.size()));
    preflightWarningLabel_->show();
  } else {
    preflightWarningLabel_->hide();
  }

  updateStepHeader();
  updateNavButtons();
}

void LexiconImportDialog::rebuildPolyphoneStep() {
  polyRows_.clear();
  while (QLayoutItem* item = polyListLayout_->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }

  const auto& pal = ThemeManager::instance().palette();
  if (preview_.ambiguousItems.empty()) {
    acceptAllPolyBtn_->setEnabled(false);
    auto* okLbl = new QLabel(
        L("No ambiguous polyphones detected — all readings are resolved offline. Click Next to continue.",
          "未检测到需要校对的多音字，所有读音已离线自动注音。点击「下一步」继续。"),
        polyListContainer_);
    okLbl->setWordWrap(true);
    okLbl->setStyleSheet(QStringLiteral("color: %1; padding: 12px; font-size: 13px;").arg(pal.text2.name()));
    polyListLayout_->addWidget(okLbl);
    polyListLayout_->addStretch(1);
    updateNavButtons();
    return;
  }

  acceptAllPolyBtn_->setEnabled(true);
  polyRows_.reserve(preview_.ambiguousItems.size());

  for (std::size_t idx = 0; idx < preview_.ambiguousItems.size(); ++idx) {
    const auto& item = preview_.ambiguousItems[idx];
    const QString keyStr = polyphoneKey(item);
    const std::string keyStd = keyStr.toStdString();
    const std::string currentVal = polyphoneOverrides_.contains(keyStd)
                                       ? polyphoneOverrides_.at(keyStd)
                                       : item.recommendedPinyin;
    polyphoneOverrides_[keyStd] = currentVal;

    auto* rowFrame = new QFrame(polyListContainer_);
    rowFrame->setStyleSheet(
        QStringLiteral("QFrame { background: %1; border: 1px solid %2; border-radius: 8px; }")
            .arg(pal.surfaceAlt.name(), pal.border.name()));
    auto* outerLy = new QVBoxLayout(rowFrame);
    outerLy->setContentsMargins(10, 8, 10, 8);
    outerLy->setSpacing(4);

    auto* rl = new QHBoxLayout();
    rl->setSpacing(8);

    auto* wordLbl = new QLabel(
        L("%1  (pos %2 · ×%3)", "%1（第 %2 字 · 出现 %3 次）")
            .arg(QString::fromStdString(item.word))
            .arg(item.charIndex + 1)
            .arg(item.occurrenceCount),
        rowFrame);
    wordLbl->setStyleSheet(QStringLiteral("border: none; background: transparent; font-weight: 600; color: %1;")
                               .arg(pal.text.name()));
    rl->addWidget(wordLbl);

    auto* customInput = new QLineEdit(rowFrame);
    customInput->setFixedWidth(92);
    customInput->setPlaceholderText(L("Custom", "自定义"));

    auto* errLbl = new QLabel(rowFrame);
    errLbl->setStyleSheet(QStringLiteral("border: none; background: transparent; color: %1; font-size: 11px;")
                              .arg(pal.err.name()));
    errLbl->hide();

    PolyphoneRow rowState;
    rowState.key = keyStd;
    rowState.recommended = item.recommendedPinyin;
    rowState.customInput = customInput;
    rowState.errorLabel = errLbl;
    rowState.invalid = false;
    const std::size_t rowIdx = polyRows_.size();
    polyRows_.push_back(rowState);

    auto* group = new QButtonGroup(rowFrame);
    group->setExclusive(true);
    QPushButton* recommendedBtn = nullptr;
    for (const auto& cand : item.candidates) {
      auto* pill = new QPushButton(QString::fromStdString(cand), rowFrame);
      pill->setCheckable(true);
      pill->setAutoDefault(false);
      pill->setCursor(Qt::PointingHandCursor);
      pill->setFixedHeight(24);
      pill->setChecked(cand == currentVal);
      if (cand == item.recommendedPinyin) {
        recommendedBtn = pill;
      }
      pill->setStyleSheet(
          QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; "
                         "padding: 0 8px; font-size: 12px; } "
                         "QPushButton:checked { background: %4; color: %5; border-color: %6; font-weight: 600; }")
              .arg(pal.surface.name(), pal.text2.name(), pal.border.name(),
                   ThemeManager::cssColor(pal.accentSoft), pal.text.name(), pal.accent.name()));
      group->addButton(pill);
      connect(pill, &QPushButton::clicked, this, [this, rowIdx, keyStd, cand, customInput, errLbl]() {
        // Clicking a candidate pill sets the single authoritative reading and clears any custom text.
        {
          const QSignalBlocker blocker(customInput);
          customInput->clear();
        }
        polyphoneOverrides_[keyStd] = cand;
        if (rowIdx < polyRows_.size()) {
          polyRows_[rowIdx].invalid = false;
        }
        errLbl->hide();
        updateNavButtons();
      });
      rl->addWidget(pill);
    }

    const bool inCandidates =
        std::find(item.candidates.begin(), item.candidates.end(), currentVal) != item.candidates.end();
    if (!inCandidates && !currentVal.empty()) {
      const QSignalBlocker blocker(customInput);
      customInput->setText(QString::fromStdString(currentVal));
    }

    const std::string recPinyin = item.recommendedPinyin;
    connect(customInput, &QLineEdit::textChanged, this,
            [this, rowIdx, keyStd, recPinyin, group, recommendedBtn, errLbl](const QString& text) {
              const QString trimmed = text.trimmed();
              if (trimmed.isEmpty()) {
                // Restoring recommended reading when custom input is cleared.
                polyphoneOverrides_[keyStd] = recPinyin;
                if (rowIdx < polyRows_.size()) {
                  polyRows_[rowIdx].invalid = false;
                }
                errLbl->hide();
                if (recommendedBtn) {
                  recommendedBtn->setChecked(true);
                }
                updateNavButtons();
                return;
              }
              const std::string norm = core::normalizePinyinReading(trimmed.toUtf8().toStdString());
              if (norm.empty()) {
                if (rowIdx < polyRows_.size()) {
                  polyRows_[rowIdx].invalid = true;
                }
                errLbl->setText(
                    L("Invalid pinyin (use toneless letters, e.g. zhong, lv)",
                      "无效拼音（请输入合法无声调拼音，如 zhong、lv）"));
                errLbl->show();
                updateNavButtons();
                return;
              }
              polyphoneOverrides_[keyStd] = norm;
              if (rowIdx < polyRows_.size()) {
                polyRows_[rowIdx].invalid = false;
              }
              errLbl->hide();
              group->setExclusive(false);
              for (auto* b : group->buttons()) b->setChecked(false);
              group->setExclusive(true);
              updateNavButtons();
            });
    rl->addWidget(customInput);
    rl->addStretch(1);

    outerLy->addLayout(rl);
    outerLy->addWidget(errLbl);

    polyListLayout_->addWidget(rowFrame);
  }
  polyListLayout_->addStretch(1);
  updateNavButtons();
}

void LexiconImportDialog::acceptAllRecommendedPolyphones() {
  for (const auto& item : preview_.ambiguousItems) {
    polyphoneOverrides_[polyphoneKey(item).toStdString()] = item.recommendedPinyin;
  }
  rebuildPolyphoneStep();
}

void LexiconImportDialog::populateConfirmStep() {
  const auto& bank = preview_.wordBankRecord;
  const auto eff = core::computeEffectiveFrequencies(bank, selectedFreqMode_, preview_.hasExplicitWeights);
  if (!eff.provenance.bankOnlyAllowed && selectedFreqMode_ == "bank_only") {
    selectedFreqMode_ = "general";
  }

  for (std::size_t i = 0; i < freqBtns_.size(); ++i) {
    const bool isBankOnly = (i == 2);
    freqBtns_[i]->setEnabled(!isBankOnly || eff.provenance.bankOnlyAllowed);
    freqBtns_[i]->setChecked(selectedFreqMode_ == kFreqKeys[i]);
    if (isBankOnly && !eff.provenance.bankOnlyAllowed) {
      freqBtns_[i]->setToolTip(
          L("Disabled for unweighted word lists — only weighted lists or corpus articles can use This Only.",
            "无显式权重的词表不支持「仅此词库」，仅带权重词表或语料文章可启用。"));
    } else {
      freqBtns_[i]->setToolTip(QString());
    }
  }

  const QString kindTxt =
      (bank.kind == "corpus") ? T("lexicon.kind.corpus") : T("lexicon.kind.list");
  const QString langTxt = (bank.lang == "zh") ? L("Chinese", "中文") : L("English", "英文");
  confirmSummaryLabel_->setText(
      L("%1\n%2  ·  %3  ·  %4  ·  Skipped %5",
        "%1\n%2  ·  %3  ·  %4  ·  跳过 %5 行")
          .arg(QString::fromStdString(bank.name), langTxt, kindTxt,
               wordsText(static_cast<long long>(preview_.validEntries)),
               groupedNumber(static_cast<long long>(preview_.skippedCount))));

  confirmPreviewLabel_->setText(buildPreviewSnippet(bank));

  const QString hashShort = QString::fromStdString(preview_.bankHash).left(18);
  const int shrinkPct = static_cast<int>(std::lround(eff.provenance.shrinkagePct));
  confirmDetailsToggleBtn_->setText(
      confirmDetailsExpanded_ ? L("▾ Details", "▾ 详细信息")
                              : L("▸ Details", "▸ 详细信息"));
  confirmDetailsBodyLabel_->setText(
      L("Format: %1  ·  Fingerprint: %2…\nFrequency provenance: %3 · %4 tokens · blend %5%",
        "来源格式：%1  ·  内容指纹：%2…\n频度溯源：%3 · %4 词次 · 词库占比 %5%")
          .arg(formatNameFromEnum(preview_.detectedFormat), hashShort,
               QString::fromStdString(eff.provenance.sourceName),
               groupedNumber(eff.provenance.tokenCount))
          .arg(shrinkPct));
  confirmDetailsBodyLabel_->setVisible(confirmDetailsExpanded_);
}

void LexiconImportDialog::finalizeImport(bool practiceNow) {
  runPreflight();
  finalBank_ = preview_.wordBankRecord;
  finalBank_.freqMode = selectedFreqMode_;
  finalBank_.sandbox = sandboxCheck_->isChecked();
  practiceNow_ = practiceNow;
  emit importCompleted(finalBank_, practiceNow_);
  accept();
}

void LexiconImportDialog::goToStep(int step) {
  currentStep_ = std::clamp(step, 0, 3);
  stack_->setCurrentIndex(currentStep_);
  updateStepHeader();
  updateNavButtons();
}

void LexiconImportDialog::updateStepHeader() {
  const auto& pal = ThemeManager::instance().palette();
  const std::array<QString, 4> names = {
      L("Source", "选择来源"),
      L("Preflight", "预检报告"),
      L("Readings", "校对读音"),
      L("Confirm", "确认入库"),
  };
  for (int i = 0; i < 4; ++i) {
    const bool active = (i == currentStep_);
    const bool done = (i < currentStep_);
    const QString marker = done ? QStringLiteral("✓") : QString::number(i + 1);
    stepBadges_[static_cast<std::size_t>(i)]->setText(
        QStringLiteral("%1  %2").arg(marker, names[static_cast<std::size_t>(i)]));

    const QColor bg = active ? ThemeManager::blendOver(pal.accentSoft, pal.surface)
                             : (done ? ThemeManager::blendOver(pal.okSoft, pal.surface) : pal.surfaceAlt);
    const QColor fg = active ? pal.text : (done ? pal.ok : pal.textMuted);
    const QColor bd = active ? pal.accent : (done ? pal.ok : pal.hair);
    stepBadges_[static_cast<std::size_t>(i)]->setStyleSheet(
        QStringLiteral("QLabel { background: %1; color: %2; border: 1px solid %3; border-radius: 13px; "
                       "font-size: 12px; font-weight: %4; padding: 0 11px; }")
            .arg(bg.name(), fg.name(), bd.name(), active ? QStringLiteral("600") : QStringLiteral("500")));
  }
  for (auto* conn : stepConnectors_) {
    if (conn) {
      conn->setStyleSheet(QStringLiteral("color: %1; font-size: 13px;").arg(pal.textFaint.name()));
    }
  }
}

void LexiconImportDialog::updateNavButtons() {
  const bool hasInput = !pasteEdit_->toPlainText().trimmed().isEmpty();
  const bool preflightOk = preview_.error.empty() && preview_.validEntries > 0;

  backBtn_->setVisible(currentStep_ > 0);
  nextBtn_->setVisible(currentStep_ < 3);
  saveOnlyBtn_->setVisible(currentStep_ == 3);
  savePracticeBtn_->setVisible(currentStep_ == 3);

  if (currentStep_ == 0) {
    nextBtn_->setEnabled(hasInput);
  } else if (currentStep_ == 1) {
    nextBtn_->setEnabled(preflightOk);
  } else if (currentStep_ == 2) {
    nextBtn_->setEnabled(preflightOk && !hasInvalidPolyphoneInput());
  } else {
    saveOnlyBtn_->setEnabled(preflightOk);
    savePracticeBtn_->setEnabled(preflightOk);
  }
}

void LexiconImportDialog::retranslateUi() {
  setWindowTitle(L("Import Custom Lexicon", "导入自定义词库"));
  titleLabel_->setText(L("Import Custom Lexicon", "导入自定义词库"));
  updateStepHeader();

  dropHintLabel_->setText(
      L("Drop a .tsv / .csv / .txt / .wkpack.json file here, or choose from disk",
        "拖放 .tsv / .csv / .txt / .wkpack.json 文件到此处，或从本地选择"));
  chooseFileBtn_->setText(L("Choose file…", "选择文件…"));
  nameLabel_->setText(L("Lexicon name:", "词库名称："));
  nameEdit_->setPlaceholderText(L("e.g. Medical Terms / Exam Vocab", "例如：专业术语 / 考研高频词"));
  pasteLabel_->setText(
      L("Or paste words / Excel selection directly below:", "或直接在下方粘贴词表 / Excel 选区文本："));
  pasteEdit_->setPlaceholderText(L("One word per line, TSV/CSV rows, or a paragraph…",
                                   "每行一个词、TSV/CSV 表格行或一段语料文章…"));

  kpiTitles_[0]->setText(L("Valid entries", "有效词条"));
  kpiTitles_[1]->setText(L("Deduplicated", "自动去重"));
  kpiTitles_[2]->setText(L("Skipped lines", "跳过行数"));
  kpiTitles_[3]->setText(L("Coverage & Format", "覆盖率与格式"));

  langOverrideLabel_->setText(L("Language:", "语言："));
  {
    const QSignalBlocker blocker(langOverrideCombo_);
    langOverrideCombo_->setItemText(0, L("Auto-detect", "自动检测"));
    langOverrideCombo_->setItemText(1, L("English", "英文"));
    langOverrideCombo_->setItemText(2, L("Chinese", "中文"));
  }
  kindDetectLabel_->setText(L("Type:", "词库类型："));
  kindListBtn_->setText(T("lexicon.kind.list"));
  kindCorpusBtn_->setText(T("lexicon.kind.corpus"));

  polyHintLabel_->setText(
      L("Review polyphone readings below, or accept all recommended readings.",
        "核对多音字读音，点击候选拼音切换或输入自定义拼音。"));
  acceptAllPolyBtn_->setText(L("Accept all recommended", "全部采纳推荐"));

  freqLabel_->setText(L("Word Weighting:", "选词依据："));
  freqBtns_[0]->setText(L("General", "通用"));
  freqBtns_[1]->setText(L("Blend", "混合"));
  freqBtns_[2]->setText(L("This Only", "仅此词库"));
  sandboxCheck_->setText(
      L("Isolated Stats (practice does not affect your daily weakness analysis)",
        "独立统计（本词库练习不影响日常弱点分析）"));

  cancelBtn_->setText(L("Cancel", "取消"));
  backBtn_->setText(L("Back", "上一步"));
  nextBtn_->setText(L("Next", "下一步"));
  saveOnlyBtn_->setText(L("Save lexicon", "仅保存词库"));
  savePracticeBtn_->setText(L("Save & practice now", "保存并立即练习"));

  if (currentStep_ >= 1) runPreflight();
  if (currentStep_ == 2) rebuildPolyphoneStep();
  if (currentStep_ == 3) populateConfirmStep();
}

void LexiconImportDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  dropZone_->setStyleSheet(
      QStringLiteral("QFrame { background: %1; border: 1px dashed %2; border-radius: 10px; }")
          .arg(pal.surfaceAlt.name(), pal.borderStrong.name()));
  dropHintLabel_->setStyleSheet(
      QStringLiteral("color: %1; font-size: 12px; border: none; background: transparent;").arg(pal.text2.name()));

  for (int i = 0; i < 4; ++i) {
    kpiCards_[static_cast<std::size_t>(i)]->setStyleSheet(
        QStringLiteral("QFrame { background: %1; border: 1px solid %2; border-radius: 10px; }")
            .arg(pal.surfaceAlt.name(), pal.border.name()));
    kpiTitles_[static_cast<std::size_t>(i)]->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; border: none; background: transparent;").arg(pal.textMuted.name()));
    kpiValues_[static_cast<std::size_t>(i)]->setStyleSheet(
        QStringLiteral("color: %1; font-size: 20px; font-weight: 700; border: none; background: transparent;")
            .arg(pal.text.name()));
    kpiSubs_[static_cast<std::size_t>(i)]->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; border: none; background: transparent;").arg(pal.text2.name()));
  }

  const QString toggleStyle =
      QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; "
                     "padding: 4px 10px; font-size: 12px; } "
                     "QPushButton:checked { background: %4; color: %5; border-color: %6; font-weight: 600; } "
                     "QPushButton:disabled { background: %7; color: %8; border-color: %9; }")
          .arg(pal.surfaceAlt.name(), pal.text2.name(), pal.border.name(),
               ThemeManager::cssColor(pal.accentSoft), pal.text.name(), pal.accent.name(),
               pal.bg.name(), pal.textFaint.name(), pal.hair.name());
  kindListBtn_->setStyleSheet(toggleStyle);
  kindCorpusBtn_->setStyleSheet(toggleStyle);
  for (auto* b : freqBtns_) b->setStyleSheet(toggleStyle);

  preflightWarningLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; padding: 8px 10px; font-size: 12px; }")
          .arg(ThemeManager::cssColor(pal.reviewSoft), pal.reviewText.name()));

  confirmSummaryLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; "
                     "padding: 12px; font-size: 13px; }")
          .arg(pal.surfaceAlt.name(), pal.text.name(), pal.border.name()));

  confirmPreviewBox_->setStyleSheet(
      QStringLiteral("QFrame { background: %1; border: 1px solid %2; border-radius: 8px; }")
          .arg(pal.surfaceAlt.name(), pal.hair.name()));
  confirmPreviewLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 12px; border: none; background: transparent; }")
          .arg(pal.text2.name()));

  confirmDetailsToggleBtn_->setStyleSheet(
      QStringLiteral("QPushButton#importDetailsToggle { background: transparent; border: none; "
                     "color: %1; font-size: 12px; font-weight: 500; padding: 2px 0; } "
                     "QPushButton#importDetailsToggle:hover { color: %2; }")
          .arg(pal.textMuted.name(), pal.text.name()));
  confirmDetailsBodyLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 11px; background: %2; border-radius: 6px; padding: 8px 10px; }")
          .arg(pal.textMuted.name(), pal.surfaceAlt.name()));

  updateStepHeader();
  if (currentStep_ == 2) rebuildPolyphoneStep();
  update();
}

} // namespace weakkey::ui
