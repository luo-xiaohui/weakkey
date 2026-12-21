#include "ui/dialogs/lexicon_import_dialog.hpp"

#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QButtonGroup>
#include <QCheckBox>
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
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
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

} // namespace

LexiconImportDialog::LexiconImportDialog(QWidget* parent) : QDialog(parent) {
  setAcceptDrops(true);
  QScreen* scr = parent ? parent->screen() : nullptr;
  if (!scr) scr = QGuiApplication::primaryScreen();
  const int availH = scr ? scr->availableGeometry().height() : 800;
  const int maxH = std::max(440, std::min(560, availH - 48));
  setMinimumSize(640, std::min(480, maxH));
  resize(720, maxH);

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

  // 4-step progress strip
  auto* stepRow = new QHBoxLayout();
  stepRow->setSpacing(8);
  for (std::size_t i = 0; i < stepBadges_.size(); ++i) {
    auto* badge = new QLabel(this);
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedHeight(26);
    stepRow->addWidget(badge, 1);
    stepBadges_[i] = badge;
  }
  root->addLayout(stepRow);

  stack_ = new QStackedWidget(this);

  // ---- Step 1: Source (Drop / File / Paste) ----
  {
    auto* page = new QWidget(stack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 4, 0, 0);
    ly->setSpacing(10);

    dropZone_ = new QFrame(page);
    auto* dzLayout = new QHBoxLayout(dropZone_);
    dzLayout->setContentsMargins(14, 12, 14, 12);
    dzLayout->setSpacing(10);
    dropHintLabel_ = new QLabel(dropZone_);
    dropHintLabel_->setWordWrap(true);
    chooseFileBtn_ = new QPushButton(dropZone_);
    chooseFileBtn_->setAutoDefault(false);
    chooseFileBtn_->setCursor(Qt::PointingHandCursor);
    connect(chooseFileBtn_, &QPushButton::clicked, this, &LexiconImportDialog::onChooseFile);
    dzLayout->addWidget(dropHintLabel_, 1);
    dzLayout->addWidget(chooseFileBtn_);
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

  // ---- Step 2: 4-card Preflight Report + list/corpus Override ----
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

    auto* kindRow = new QHBoxLayout();
    kindRow->setSpacing(8);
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
    kindRow->addWidget(kindDetectLabel_);
    kindRow->addWidget(kindListBtn_);
    kindRow->addWidget(kindCorpusBtn_);
    kindRow->addStretch(1);
    ly->addLayout(kindRow);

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
    ly->setSpacing(12);

    confirmSummaryLabel_ = new QLabel(page);
    confirmSummaryLabel_->setWordWrap(true);
    confirmSummaryLabel_->setTextFormat(Qt::PlainText);
    ly->addWidget(confirmSummaryLabel_);

    freqLabel_ = new QLabel(page);
    ly->addWidget(freqLabel_);

    auto* freqRow = new QHBoxLayout();
    freqRow->setSpacing(8);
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

    provenanceLabel_ = new QLabel(page);
    provenanceLabel_->setWordWrap(true);
    provenanceLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(provenanceLabel_);

    sandboxCheck_ = new QCheckBox(page);
    ly->addWidget(sandboxCheck_);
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
  connect(backBtn_, &QPushButton::clicked, this, [this]() { goToStep(std::max(0, currentStep_ - 1)); });
  connect(nextBtn_, &QPushButton::clicked, this, [this]() {
    if (currentStep_ == 0) {
      runPreflight();
      goToStep(1);
    } else if (currentStep_ == 1) {
      rebuildPolyphoneStep();
      goToStep(2);
    } else if (currentStep_ == 2) {
      syncPolyphoneCustomInputs();
      runPreflight();
      populateConfirmStep();
      goToStep(3);
    }
  });
  connect(saveOnlyBtn_, &QPushButton::clicked, this, [this]() { finalizeImport(false); });
  connect(savePracticeBtn_, &QPushButton::clicked, this, [this]() { finalizeImport(true); });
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
  pasteEdit_->setPlainText(QString::fromUtf8(bytes));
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
    kpiSubs_[2]->setText(L("e.g. line %1: %2", "例如第 %1 行：%2")
                             .arg(first.lineNo)
                             .arg(QString::fromStdString(first.reason)));
  }

  const int pct = static_cast<int>(std::lround(preview_.coverageRatio * 100.0));
  kpiValues_[3]->setText(QStringLiteral("%1%").arg(pct));
  const QString langTxt = (preview_.detectedLang == "zh") ? L("Chinese", "中文") : L("English", "英文");
  kpiSubs_[3]->setText(QStringLiteral("%1 · %2").arg(formatNameFromEnum(preview_.detectedFormat), langTxt));

  const bool isCorpus = preview_.detectedKind == "corpus";
  kindListBtn_->setChecked(!isCorpus);
  kindCorpusBtn_->setChecked(isCorpus);

  if (!preview_.error.empty()) {
    preflightWarningLabel_->setText(QString::fromStdString(preview_.error));
    preflightWarningLabel_->show();
  } else if (preview_.validEntries == 0) {
    preflightWarningLabel_->setText(
        L("No valid entries were recognized. Go back and check your input.", "未识别到有效词条，请返回检查输入内容。"));
    preflightWarningLabel_->show();
  } else if (!preview_.unmappedLines.empty()) {
    preflightWarningLabel_->setText(
        L("%1 entries contain unmapped CJK characters and were partially skipped.",
          "有 %1 条词条包含离线词表未收录汉字，已做安全降级处理。")
            .arg(preview_.unmappedLines.size()));
    preflightWarningLabel_->show();
  } else {
    preflightWarningLabel_->hide();
  }

  updateNavButtons();
}

void LexiconImportDialog::rebuildPolyphoneStep() {
  polyCustomInputs_.clear();
  while (QLayoutItem* item = polyListLayout_->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }

  const auto& pal = ThemeManager::instance().palette();
  if (preview_.ambiguousItems.empty()) {
    acceptAllPolyBtn_->setEnabled(false);
    auto* okLbl = new QLabel(
        L("No ambiguous polyphones detected — all readings are resolved offline. Click Next to continue.",
          "未检测到需要消歧的多音字，所有读音已离线自动注音。点击「下一步」继续。"),
        polyListContainer_);
    okLbl->setWordWrap(true);
    okLbl->setStyleSheet(QStringLiteral("color: %1; padding: 12px; font-size: 13px;").arg(pal.text2.name()));
    polyListLayout_->addWidget(okLbl);
    polyListLayout_->addStretch(1);
    return;
  }

  acceptAllPolyBtn_->setEnabled(true);
  for (const auto& item : preview_.ambiguousItems) {
    const QString keyStr = polyphoneKey(item);
    const std::string keyStd = keyStr.toStdString();
    const std::string currentVal = polyphoneOverrides_.contains(keyStd)
                                       ? polyphoneOverrides_.at(keyStd)
                                       : item.recommendedPinyin;

    auto* rowFrame = new QFrame(polyListContainer_);
    rowFrame->setStyleSheet(
        QStringLiteral("QFrame { background: %1; border: 1px solid %2; border-radius: 8px; }")
            .arg(pal.surfaceAlt.name(), pal.border.name()));
    auto* rl = new QHBoxLayout(rowFrame);
    rl->setContentsMargins(10, 8, 10, 8);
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

    auto* group = new QButtonGroup(rowFrame);
    group->setExclusive(true);
    for (const auto& cand : item.candidates) {
      auto* pill = new QPushButton(QString::fromStdString(cand), rowFrame);
      pill->setCheckable(true);
      pill->setAutoDefault(false);
      pill->setCursor(Qt::PointingHandCursor);
      pill->setFixedHeight(24);
      pill->setChecked(cand == currentVal);
      pill->setStyleSheet(
          QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; "
                         "padding: 0 8px; font-size: 12px; } "
                         "QPushButton:checked { background: %4; color: %5; border-color: %6; font-weight: 600; }")
              .arg(pal.surface.name(), pal.text2.name(), pal.border.name(),
                   ThemeManager::cssColor(pal.accentSoft), pal.accentText.name(), pal.accent.name()));
      group->addButton(pill);
      connect(pill, &QPushButton::clicked, this, [this, keyStd, cand]() {
        polyphoneOverrides_[keyStd] = cand;
      });
      rl->addWidget(pill);
    }

    auto* customInput = new QLineEdit(rowFrame);
    customInput->setFixedWidth(88);
    customInput->setPlaceholderText(L("Custom", "自定义"));
    const bool inCandidates =
        std::find(item.candidates.begin(), item.candidates.end(), currentVal) != item.candidates.end();
    if (!inCandidates && !currentVal.empty()) {
      customInput->setText(QString::fromStdString(currentVal));
    }
    polyCustomInputs_.emplace_back(keyStd, customInput);
    connect(customInput, &QLineEdit::textChanged, this, [this, keyStd, group](const QString& text) {
      const std::string norm = core::normalizePinyinReading(text.toUtf8().toStdString());
      if (!norm.empty()) {
        polyphoneOverrides_[keyStd] = norm;
        group->setExclusive(false);
        for (auto* b : group->buttons()) b->setChecked(false);
        group->setExclusive(true);
      }
    });
    rl->addWidget(customInput);
    rl->addStretch(1);

    polyListLayout_->addWidget(rowFrame);
  }
  polyListLayout_->addStretch(1);
}

void LexiconImportDialog::syncPolyphoneCustomInputs() {
  for (const auto& [keyStd, edit] : polyCustomInputs_) {
    if (!edit) continue;
    const std::string norm = core::normalizePinyinReading(edit->text().toUtf8().toStdString());
    if (!norm.empty()) {
      polyphoneOverrides_[keyStd] = norm;
    }
  }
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
          L("Deck Only requires explicit word weights or a corpus article.",
            "「仅词库内频度」仅适用于带显式权重的词表或语料文章。"));
    } else {
      freqBtns_[i]->setToolTip(QString());
    }
  }

  const QString kindTxt =
      (bank.kind == "corpus") ? T("lexicon.kind.corpus") : T("lexicon.kind.list");
  const QString langTxt = (bank.lang == "zh") ? L("Chinese", "中文") : L("English", "英文");
  const QString hashShort = QString::fromStdString(preview_.bankHash).left(18);
  confirmSummaryLabel_->setText(
      L("Lexicon: %1\nLanguage: %2  ·  Kind: %3  ·  Valid entries: %4\nFingerprint: %5…",
        "词库名称：%1\n语言：%2  ·  类型：%3  ·  有效词条：%4\n内容指纹：%5…")
          .arg(QString::fromStdString(bank.name), langTxt, kindTxt,
               groupedNumber(static_cast<long long>(preview_.validEntries)), hashShort));

  const int shrinkPct = static_cast<int>(std::lround(eff.provenance.shrinkagePct));
  provenanceLabel_->setText(
      L("Frequency provenance: %1 · %2 tokens · blend weight %3%",
        "频度溯源：%1 · %2 词次 · 词库融合权重 %3%")
          .arg(QString::fromStdString(eff.provenance.sourceName))
          .arg(groupedNumber(eff.provenance.tokenCount))
          .arg(shrinkPct));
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
  for (int i = 0; i < 4; ++i) {
    const bool active = (i == currentStep_);
    const bool done = (i < currentStep_);
    QColor bg = active ? pal.accentSoft : (done ? pal.okSoft : pal.surfaceAlt);
    QColor fg = active ? pal.accentText : (done ? pal.ok : pal.textMuted);
    stepBadges_[static_cast<std::size_t>(i)]->setStyleSheet(
        QStringLiteral("QLabel { background: %1; color: %2; border-radius: 6px; "
                       "font-size: 12px; font-weight: %3; padding: 2px 6px; }")
            .arg(ThemeManager::cssColor(bg), fg.name(), active ? QStringLiteral("600") : QStringLiteral("500")));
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
    nextBtn_->setEnabled(preflightOk);
  } else {
    saveOnlyBtn_->setEnabled(preflightOk);
    savePracticeBtn_->setEnabled(preflightOk);
  }
}

void LexiconImportDialog::retranslateUi() {
  setWindowTitle(L("Import Custom Lexicon", "导入自定义词库"));
  titleLabel_->setText(L("Import Custom Lexicon", "导入自定义词库"));
  stepBadges_[0]->setText(L("1. Source", "1. 选择来源"));
  stepBadges_[1]->setText(L("2. Preflight", "2. 预检报告"));
  stepBadges_[2]->setText(L("3. Polyphones", "3. 多音字消歧"));
  stepBadges_[3]->setText(L("4. Confirm", "4. 确认入库"));

  dropHintLabel_->setText(
      L("Drop a .tsv / .csv / .txt / .wkpack.json file here, or choose from disk.",
        "拖放 .tsv / .csv / .txt / .wkpack.json 文件到此处，或从本地选择文件。"));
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
  kindDetectLabel_->setText(L("Detected type (override):", "词库类型判定（可一键覆写）："));
  kindListBtn_->setText(T("lexicon.kind.list"));
  kindCorpusBtn_->setText(T("lexicon.kind.corpus"));

  polyHintLabel_->setText(
      L("Review offline polyphone readings below or accept all recommended readings.",
        "核对离线检测到的多音字读音，点击胶囊切换或输入自定义拼音。"));
  acceptAllPolyBtn_->setText(L("Accept all recommended", "全部采纳推荐"));

  freqLabel_->setText(L("Frequency weighting:", "词频统计方式："));
  freqBtns_[0]->setText(T("lexicon.freq.general"));
  freqBtns_[1]->setText(T("lexicon.freq.auto"));
  freqBtns_[2]->setText(T("lexicon.freq.bank_only"));
  sandboxCheck_->setText(
      L("Full sandbox isolation (excluded from long-term weakness model)",
        "完全沙盒隔离（练习数据不计入长期弱点模型）"));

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
                     "QPushButton:disabled { opacity: 0.45; }")
          .arg(pal.surfaceAlt.name(), pal.text2.name(), pal.border.name(),
               ThemeManager::cssColor(pal.accentSoft), pal.accentText.name(), pal.accent.name());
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

  updateStepHeader();
  if (currentStep_ == 2) rebuildPolyphoneStep();
  update();
}

} // namespace weakkey::ui
