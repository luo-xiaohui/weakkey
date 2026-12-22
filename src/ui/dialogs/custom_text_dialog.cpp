#include "ui/dialogs/custom_text_dialog.hpp"

#include "core/custom_text_generator.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QCheckBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>

namespace weakkey::ui {

CustomTextDialog::CustomTextDialog(const core::CustomTextRequest& initial, QWidget* parent, bool code, bool skipIndent,
                                   bool zhTrack)
    : QDialog(parent), code_(code), skipIndent_(skipIndent), zhTrack_(zhTrack) {
  // Fit short laptop screens (e.g. 1366×768 @125% ≈ 574 px usable height) without clipping.
  QScreen* scr = parent ? parent->screen() : nullptr;
  if (scr == nullptr) scr = QGuiApplication::primaryScreen();
  const int availH = scr ? scr->availableGeometry().height() : 800;
  const int maxH = std::max(360, availH - 48);
  setMinimumSize(560, std::min(460, maxH));
  resize(640, std::min(600, maxH));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(22, 20, 22, 18);
  root->setSpacing(10);

  titleLabel_ = new QLabel(this);
  titleLabel_->setProperty("role", QStringLiteral("headline"));
  root->addWidget(titleLabel_);
  hintLabel_ = new QLabel(this);
  hintLabel_->setWordWrap(true);
  hintLabel_->setProperty("role", QStringLiteral("muted"));
  root->addWidget(hintLabel_);

  editor_ = new QPlainTextEdit(this);
  editor_->setPlainText(QString::fromStdString(initial.text));
  editor_->setTabChangesFocus(true);
  root->addWidget(editor_, 3);

  auto* options = new QHBoxLayout();
  keepCase_ = new QCheckBox(this);
  keepCase_->setChecked(initial.preserveCase);
  keepPunct_ = new QCheckBox(this);
  keepPunct_->setChecked(initial.preservePunctuation);
  options->addWidget(keepCase_);
  options->addSpacing(12);
  options->addWidget(keepPunct_);
  options->addStretch(1);
  countLabel_ = new QLabel(this);
  options->addWidget(countLabel_);
  root->addLayout(options);

  previewTitle_ = new QLabel(this);
  previewTitle_->setProperty("role", QStringLiteral("muted"));
  root->addWidget(previewTitle_);
  preview_ = new QPlainTextEdit(this);
  preview_->setReadOnly(true);
  preview_->setFont(ThemeManager::monoFont(13));
  preview_->setFocusPolicy(Qt::NoFocus);
  root->addWidget(preview_, 2);

  privacyLabel_ = new QLabel(this);
  privacyLabel_->setWordWrap(true);
  privacyLabel_->setProperty("role", QStringLiteral("muted"));
  root->addWidget(privacyLabel_);

  auto* buttons = new QHBoxLayout();
  importLexiconBtn_ = new QPushButton(this);
  importLexiconBtn_->setAutoDefault(false);
  importLexiconBtn_->setVisible(zhTrack_);
  buttons->addWidget(importLexiconBtn_);
  buttons->addStretch(1);
  cancelBtn_ = new QPushButton(this);
  cancelBtn_->setAutoDefault(false);
  startBtn_ = new QPushButton(this);
  startBtn_->setDefault(true);
  startBtn_->setProperty("variant", QStringLiteral("primary"));
  buttons->addWidget(cancelBtn_);
  buttons->addWidget(startBtn_);
  root->addLayout(buttons);

  connect(editor_, &QPlainTextEdit::textChanged, this, &CustomTextDialog::refreshPreview);
  connect(keepCase_, &QCheckBox::toggled, this, &CustomTextDialog::refreshPreview);
  connect(keepPunct_, &QCheckBox::toggled, this, &CustomTextDialog::refreshPreview);
  connect(importLexiconBtn_, &QPushButton::clicked, this, [this]() {
    importLexiconRequested_ = true;
    reject();
  });
  connect(cancelBtn_, &QPushButton::clicked, this, &QDialog::reject);
  connect(startBtn_, &QPushButton::clicked, this, &QDialog::accept);
  connect(&I18n::instance(), &I18n::languageChanged, this, &CustomTextDialog::retranslateUi);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &CustomTextDialog::refreshTheme);
  retranslateUi();
  refreshTheme();
  editor_->setFocus();
}

core::CustomTextRequest CustomTextDialog::request() const {
  core::CustomTextRequest req;
  // Typographic punctuation from pasted articles maps to its plain US-keyboard form instead of
  // being dropped ("don’t" stays "don't").
  QString text = editor_->toPlainText().normalized(QString::NormalizationForm_D);
  // Accented letters keep their base letter: "café" becomes "cafe", not "caf".
  text.removeIf([](QChar c) { return c.unicode() >= 0x300 && c.unicode() <= 0x36f; });
  for (const auto& [letter, plain] : {std::pair{u'ß', "ss"}, {u'æ', "ae"}, {u'Æ', "AE"}, {u'œ', "oe"}, {u'Œ', "OE"},
                                      {u'ø', "o"}, {u'Ø', "O"}, {u'đ', "d"}, {u'Đ', "D"}, {u'ł', "l"}, {u'Ł', "L"}, {u'ı', "i"}}) {
    text.replace(QChar(letter), QLatin1String(plain));
  }
  text.replace(QChar(0x2018), QLatin1Char('\'')).replace(QChar(0x2019), QLatin1Char('\''));
  text.replace(QChar(0x201C), QLatin1Char('"')).replace(QChar(0x201D), QLatin1Char('"'));
  text.replace(QChar(0x2013), QLatin1Char('-')).replace(QChar(0x2014), QLatin1Char('-'));
  text.replace(QChar(0x2026), QStringLiteral("...")).replace(QChar(0x00A0), QLatin1Char(' '));
  req.text = text.toStdString();
  req.preserveCase = keepCase_->isChecked();
  req.preservePunctuation = keepPunct_->isChecked();
  req.normalizeWhitespace = true;
  return req;
}

void CustomTextDialog::retranslateUi() {
  setWindowTitle(T("mode.custom"));
  titleLabel_->setText(T("mode.custom"));
  hintLabel_->setText(L("Paste an English passage — an article, code comments, your own notes. "
                        "For Chinese, use wordlist import to review the readings.",
                        "普通粘贴按英文练习。中文材料请从词库菜单导入，"
                        "并在导入向导中审校多音字。"));
  if(code_) {
    hintLabel_->setText(L("Paste ASCII code. Case, punctuation and line breaks are preserved.",
                         "粘贴 ASCII 代码，保留大小写、标点和换行。"));
    keepCase_->hide(); keepPunct_->hide();
  }
  editor_->setPlaceholderText(L("Paste or type text here…", "在此粘贴或输入文本…"));
  keepCase_->setText(L("Keep capitals", "保留大小写"));
  keepPunct_->setText(L("Keep punctuation", "保留标点"));
  previewTitle_->setText(L("Preview (what you will type)", "预览（实际要打的内容）"));
  privacyLabel_->setText(L("Practiced in memory only and excluded from your weak-key model. "
                           "After a round you can choose to save it to your history.",
                           "仅在内存中练习，不计入弱点模型。练完一组后，可自行选择是否保存到本地记录。"));
  importLexiconBtn_->setText(L("Import Chinese Deck…", "导入中文词库…"));
  cancelBtn_->setText(L("Cancel", "取消"));
  startBtn_->setText(L("Start practicing", "开始练习"));
  refreshPreview();
}

void CustomTextDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  preview_->setStyleSheet(QStringLiteral("QPlainTextEdit { background: %1; color: %2; }")
                              .arg(pal.surfaceAlt.name(), pal.text.name()));
  refreshPreview();
}

void CustomTextDialog::refreshPreview() {
  const auto req = request();
  const std::string normalized = core::CustomTextGenerator::prepareForTrack(req, code_ ? "code" : "en", skipIndent_);
  preview_->setPlainText(QString::fromStdString(normalized));
  const auto count = static_cast<long long>(normalized.size());
  const bool truncated = req.text.size() > 0 && count >= static_cast<long long>(core::kMaxCustomChars);
  const auto& pal = ThemeManager::instance().palette();
  countLabel_->setText(QStringLiteral("%1 / %2").arg(groupedNumber(count),
                                                     groupedNumber(static_cast<long long>(core::kMaxCustomChars))) +
                       (truncated ? L(" · trimmed", " · 已截断") : QString()));
  countLabel_->setToolTip(L("Characters after normalization (limit 10,000)", "规范化后的字符数（上限 10,000）"));
  countLabel_->setStyleSheet(QStringLiteral("color: %1; font-size: 12px;")
                                 .arg((truncated ? pal.err : pal.textMuted).name()));
  startBtn_->setEnabled(count >= 10);
  startBtn_->setToolTip(count >= 10 ? QString() : L("Needs at least 10 characters", "至少需要 10 个字符"));
}

} // namespace weakkey::ui
