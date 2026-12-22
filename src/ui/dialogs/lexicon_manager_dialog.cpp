#include <limits>
#include "ui/dialogs/lexicon_manager_dialog.hpp"

#include "core/generated_code_packs.hpp"
#include "core/word_bank.hpp"
#include "core/wordlist_codec.hpp"
#include "core/zh_word_bank.hpp"
#include "ui/dialogs/lexicon_import_dialog.hpp"
#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QDir>
#include <QFileDialog>
#include <QFontMetricsF>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <string>

namespace weakkey::ui {

namespace {

constexpr std::array<const char*, 3> kFreqModeKeys = {"general", "auto", "bank_only"};

enum ItemKind {
  kKindHeader = 0,
  kKindBank = 1,
  kKindEmptyGuide = 2,
};

constexpr int kRoleBankId = Qt::UserRole + 1;
constexpr int kRoleKind = Qt::UserRole + 2;
constexpr int kRoleWordCount = Qt::UserRole + 3;
constexpr int kRoleIsActive = Qt::UserRole + 4;
constexpr int kRoleIsSecondGroup = Qt::UserRole + 5;
constexpr int kRoleSubtext = Qt::UserRole + 6;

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
  return id == QStringLiteral("builtin:en") || id == QStringLiteral("builtin:zh") ||
         id == QStringLiteral("builtin:code");
}

constexpr std::array<const char*, 5> kCodePackIds = {"code_symbols", "code_cpp", "code_python", "code_jsts",
                                                     "code_java"};

int codeCorpusLineCount() {
  std::size_t n = 0;
  for (const char* id : kCodePackIds) n += core::codePack(id).size();
  return static_cast<int>(n);
}

// Two sample lines from each built-in pack.
QString buildCodePreviewText() {
  QStringList parts;
  for (const char* id : kCodePackIds) {
    const auto pack = core::codePack(id);
    for (std::size_t i = 0; i < std::min<std::size_t>(2, pack.size()); ++i) {
      parts.append(QString::fromUtf8(pack[i].data(), static_cast<qsizetype>(pack[i].size())));
    }
  }
  return parts.join(QStringLiteral("  ·  "));
}

QString stripPinyinTones(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  for (const QChar ch : raw) {
    if (ch >= QLatin1Char('1') && ch <= QLatin1Char('5')) continue;
    out.append(ch);
  }
  return out.trimmed();
}

QString buildBuiltinPreviewText(bool isZh) {
  QStringList parts;
  if (isZh) {
    const auto& entries = core::ZhWordBank::instance().entries();
    const std::size_t n = std::min<std::size_t>(10, entries.size());
    for (std::size_t i = 0; i < n; ++i) {
      const QString w = QString::fromStdString(entries[i].word);
      const QString py = stripPinyinTones(QString::fromStdString(entries[i].pinyin));
      parts.append(py.isEmpty() ? w : QStringLiteral("%1 (%2)").arg(w, py));
    }
  } else {
    const auto& words = core::WordBank::instance().words();
    const std::size_t n = std::min<std::size_t>(10, words.size());
    for (std::size_t i = 0; i < n; ++i) {
      parts.append(QString::fromStdString(words[i]));
    }
  }
  return parts.join(QStringLiteral("  ·  "));
}

QString buildCustomPreviewText(const core::WordBankRecord& bank) {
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
      const QString py = stripPinyinTones(rawPy);
      parts.append(py.isEmpty() ? w : QStringLiteral("%1 (%2)").arg(w, py));
    } else {
      parts.append(w);
    }
  }
  return parts.isEmpty() ? L("No entries", "暂无词条") : parts.join(QStringLiteral("  ·  "));
}

class LexiconSwitchButton final : public QAbstractButton {
 public:
  explicit LexiconSwitchButton(QWidget* parent = nullptr) : QAbstractButton(parent) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setFixedSize(38, 22);
    anim_ = new QVariantAnimation(this);
    anim_->setDuration(140);
    anim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
      pos_ = v.toReal();
      update();
    });
    connect(this, &QAbstractButton::toggled, this, [this](bool on) {
      anim_->stop();
      anim_->setStartValue(pos_);
      anim_->setEndValue(on ? 1.0 : 0.0);
      anim_->start();
    });
  }

  void setCheckedImmediate(bool on) {
    const QSignalBlocker block(this);
    setChecked(on);
    pos_ = on ? 1.0 : 0.0;
    update();
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    const ThemePalette& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF track = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
    const QColor off = pal.dark ? QColor("#3a3b40") : QColor("#dcdce0");
    QColor fill = off;
    const double t = std::clamp(pos_, 0.0, 1.0);
    fill.setRgbF(static_cast<float>(off.redF() + (pal.accent.redF() - off.redF()) * t),
                 static_cast<float>(off.greenF() + (pal.accent.greenF() - off.greenF()) * t),
                 static_cast<float>(off.blueF() + (pal.accent.blueF() - off.blueF()) * t));
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(track, track.height() / 2.0, track.height() / 2.0);
    const double d = track.height() - 4.0;
    const double x = track.left() + 2.0 + (track.width() - d - 4.0) * t;
    const QRectF knob(x, track.top() + 2.0, d, d);
    p.setBrush(Qt::white);
    p.drawEllipse(knob);
  }

 private:
  QVariantAnimation* anim_ = nullptr;
  double pos_ = 0.0;
};

class LexiconListDelegate final : public QStyledItemDelegate {
 public:
  explicit LexiconListDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    const int kind = index.data(kRoleKind).toInt();
    const int w = option.rect.width() > 0 ? option.rect.width() : 216;
    if (kind == kKindHeader) {
      const bool second = index.data(kRoleIsSecondGroup).toBool();
      return QSize(w, second ? 34 : 24);
    }
    if (kind == kKindEmptyGuide) {
      return QSize(w, 84);
    }
    return QSize(w, 40);
  }

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const auto& pal = ThemeManager::instance().palette();
    const int kind = index.data(kRoleKind).toInt();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    if (kind == kKindHeader) {
      const bool second = index.data(kRoleIsSecondGroup).toBool();
      QRectF r = option.rect;
      if (second) {
        painter->setPen(QPen(pal.hair, 1.0));
        painter->drawLine(QPointF(r.left() + 8, r.top() + 5.5),
                          QPointF(r.right() - 8, r.top() + 5.5));
        r.setTop(r.top() + 10);
      }
      QFont f = option.font;
      f.setPixelSize(11);
      f.setWeight(QFont::DemiBold);
      painter->setFont(f);
      painter->setPen(pal.textMuted);
      painter->drawText(r.adjusted(10, 2, -8, -2), Qt::AlignLeft | Qt::AlignVCenter,
                        index.data(Qt::DisplayRole).toString());
      painter->restore();
      return;
    }

    if (kind == kKindEmptyGuide) {
      const QRectF box = QRectF(option.rect).adjusted(6, 6, -6, -4);
      QPen dashPen(pal.borderStrong, 1.0, Qt::DashLine);
      painter->setPen(dashPen);
      painter->setBrush(pal.surfaceAlt);
      painter->drawRoundedRect(box, 8.0, 8.0);

      QFont titleF = option.font;
      titleF.setPixelSize(12);
      titleF.setWeight(QFont::Medium);
      painter->setFont(titleF);
      painter->setPen(pal.text2);
      painter->drawText(box.adjusted(10, 12, -10, -34), Qt::AlignHCenter | Qt::AlignBottom,
                        index.data(Qt::DisplayRole).toString());

      QFont subF = option.font;
      subF.setPixelSize(11);
      subF.setWeight(QFont::Normal);
      painter->setFont(subF);
      painter->setPen(pal.textMuted);
      painter->drawText(box.adjusted(10, 42, -10, -10), Qt::AlignHCenter | Qt::AlignTop,
                        index.data(kRoleSubtext).toString());

      painter->restore();
      return;
    }

    // Bank item row (height 38px inside 40px slot, 8px radius)
    const bool selected = (option.state & QStyle::State_Selected) != 0;
    const bool hovered = (option.state & QStyle::State_MouseOver) != 0;
    const bool isActive = index.data(kRoleIsActive).toBool();
    const int wordCount = index.data(kRoleWordCount).toInt();

    const QRectF rowRect = QRectF(option.rect).adjusted(4, 1, -4, -1);
    if (selected) {
      painter->setBrush(pal.pill);
      painter->setPen(Qt::NoPen);
      painter->drawRoundedRect(rowRect, 7.0, 7.0);
    } else if (hovered) {
      painter->setBrush(pal.surfaceAlt);
      painter->setPen(Qt::NoPen);
      painter->drawRoundedRect(rowRect, 7.0, 7.0);
    }

    int rightEdge = static_cast<int>(rowRect.right()) - 10;

    // Right-aligned monospace word count
    const QString countStr = groupedNumber(wordCount);
    const QFont monoF = ThemeManager::monoFont(11);
    painter->setFont(monoF);
    const QFontMetricsF mfm(monoF);
    const int cw = static_cast<int>(std::ceil(mfm.horizontalAdvance(countStr))) + 2;
    painter->setPen(pal.textMuted);
    painter->drawText(QRectF(rightEdge - cw, rowRect.top(), cw, rowRect.height()),
                      Qt::AlignRight | Qt::AlignVCenter, countStr);
    rightEdge -= cw + 6;

    // Accent checkmark on the right when this bank is the active lexicon
    if (isActive) {
      const qreal cx = rightEdge - 6.0;
      const qreal cy = rowRect.center().y();
      QPainterPath check;
      check.moveTo(cx - 4.0, cy + 0.3);
      check.lineTo(cx - 1.2, cy + 3.2);
      check.lineTo(cx + 4.4, cy - 3.0);
      QPen pen(pal.accent, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
      painter->setPen(pen);
      painter->setBrush(Qt::NoBrush);
      painter->drawPath(check);
      rightEdge -= 16;
    }

    // Title left-aligned, elided
    const int leftX = static_cast<int>(rowRect.left()) + 10;
    const int titleW = std::max(24, rightEdge - leftX);
    QFont titleF = option.font;
    titleF.setPixelSize(13);
    titleF.setWeight((selected || isActive) ? QFont::DemiBold : QFont::Normal);
    painter->setFont(titleF);
    const QFontMetricsF tfm(titleF);
    const QString title = tfm.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, titleW);
    painter->setPen(pal.text);
    painter->drawText(QRectF(leftX, rowRect.top(), titleW, rowRect.height()),
                      Qt::AlignLeft | Qt::AlignVCenter, title);

    painter->restore();
  }
};

} // namespace

LexiconManagerDialog::LexiconManagerDialog(QWidget* parent) : QDialog(parent) {
  QScreen* scr = parent ? parent->screen() : nullptr;
  if (!scr) scr = QGuiApplication::primaryScreen();
  const int availH = scr ? scr->availableGeometry().height() : 800;
  const int maxH = std::max(460, std::min(560, availH - 48));
  setMinimumSize(720, std::min(480, maxH));
  resize(780, std::min(530, maxH));

  setupUi();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &LexiconManagerDialog::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &LexiconManagerDialog::retranslateUi);
  retranslateUi();
  refreshTheme();
  rebuildList();
  // The placeholder row picked above is not a user choice: setWordBanks() opens on the active bank.
  selectedBankId_.clear();
}

void LexiconManagerDialog::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 18, 20, 16);
  root->setSpacing(14);

  auto* split = new QHBoxLayout();
  split->setSpacing(16);

  // Left sidebar: custom-painted grouped list + Import button
  auto* leftCol = new QVBoxLayout();
  leftCol->setSpacing(10);

  bankList_ = new QListWidget(this);
  bankList_->setObjectName(QStringLiteral("lexiconBankList"));
  bankList_->setFixedWidth(244);
  bankList_->setSelectionMode(QAbstractItemView::SingleSelection);
  bankList_->setMouseTracking(true);
  bankList_->setFrameShape(QFrame::NoFrame);
  bankList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  bankList_->setItemDelegate(new LexiconListDelegate(bankList_));
  connect(bankList_, &QListWidget::currentItemChanged, this, &LexiconManagerDialog::onSelectionChanged);
  leftCol->addWidget(bankList_, 1);

  importBtn_ = new QPushButton(this);
  importBtn_->setAutoDefault(false);
  importBtn_->setCursor(Qt::PointingHandCursor);
  importBtn_->setFixedHeight(34);
  importBtn_->setProperty("variant", QStringLiteral("primary"));
  connect(importBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onOpenImportWizard);
  leftCol->addWidget(importBtn_);
  split->addLayout(leftCol);

  // Right detail pane wrapped in a rounded card
  auto* rightCol = new QVBoxLayout();
  rightCol->setSpacing(10);

  detailCard_ = new QFrame(this);
  detailCard_->setObjectName(QStringLiteral("lexiconDetailCard"));
  auto* cardLayout = new QVBoxLayout(detailCard_);
  cardLayout->setContentsMargins(20, 20, 20, 20);
  cardLayout->setSpacing(0);

  detailStack_ = new QStackedWidget(detailCard_);

  // Page 0: Built-in bank detail
  {
    auto* page = new QWidget(detailStack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 0, 0, 0);
    ly->setSpacing(12);

    builtinTitleLabel_ = new QLabel(page);
    builtinTitleLabel_->setProperty("role", QStringLiteral("headline"));
    ly->addWidget(builtinTitleLabel_);

    builtinMetaLabel_ = new QLabel(page);
    builtinMetaLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(builtinMetaLabel_);

    builtinDescLabel_ = new QLabel(page);
    builtinDescLabel_->setWordWrap(true);
    ly->addWidget(builtinDescLabel_);

    builtinPreviewHeading_ = new QLabel(page);
    ly->addWidget(builtinPreviewHeading_);

    builtinPreviewBox_ = new QFrame(page);
    builtinPreviewBox_->setObjectName(QStringLiteral("lexiconPreviewBox"));
    auto* pvLy = new QVBoxLayout(builtinPreviewBox_);
    pvLy->setContentsMargins(12, 10, 12, 10);
    builtinPreviewLabel_ = new QLabel(builtinPreviewBox_);
    builtinPreviewLabel_->setWordWrap(true);
    builtinPreviewLabel_->setTextFormat(Qt::PlainText);  // code samples contain < and >
    builtinPreviewLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pvLy->addWidget(builtinPreviewLabel_);
    ly->addWidget(builtinPreviewBox_);
    ly->addSpacing(8);

    auto* actRow = new QHBoxLayout();
    actRow->setSpacing(10);

    setBuiltinActiveBtn_ = new QPushButton(page);
    setBuiltinActiveBtn_->setAutoDefault(false);
    setBuiltinActiveBtn_->setCursor(Qt::PointingHandCursor);
    setBuiltinActiveBtn_->setFixedHeight(32);
    setBuiltinActiveBtn_->setProperty("variant", QStringLiteral("primary"));
    connect(setBuiltinActiveBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onSetCurrentBank);

    builtinActiveBadge_ = new QLabel(page);
    builtinActiveBadge_->setObjectName(QStringLiteral("lexiconActiveBadge"));
    builtinActiveBadge_->setAlignment(Qt::AlignCenter);
    builtinActiveBadge_->setFixedHeight(22);

    exportTemplateBtn_ = new QPushButton(page);
    exportTemplateBtn_->setObjectName(QStringLiteral("lexiconExportBtn"));
    exportTemplateBtn_->setAutoDefault(false);
    exportTemplateBtn_->setCursor(Qt::PointingHandCursor);
    exportTemplateBtn_->setFixedHeight(32);
    exportTemplateMenu_ = new QMenu(exportTemplateBtn_);
    exportTsvAction_ = exportTemplateMenu_->addAction(QString());
    exportCsvAction_ = exportTemplateMenu_->addAction(QString());
    connect(exportTsvAction_, &QAction::triggered, this, [this]() { onExportBuiltinTemplate(false); });
    connect(exportCsvAction_, &QAction::triggered, this, [this]() { onExportBuiltinTemplate(true); });
    exportTemplateBtn_->setMenu(exportTemplateMenu_);

    actRow->addWidget(setBuiltinActiveBtn_);
    actRow->addWidget(builtinActiveBadge_, 0, Qt::AlignVCenter);
    actRow->addWidget(exportTemplateBtn_);
    actRow->addStretch(1);
    ly->addLayout(actRow);
    ly->addStretch(1);

    detailStack_->addWidget(page);
  }

  // Page 1: Custom bank detail
  {
    auto* page = new QWidget(detailStack_);
    auto* ly = new QVBoxLayout(page);
    ly->setContentsMargins(0, 0, 0, 0);
    ly->setSpacing(12);

    auto* hdrRow = new QHBoxLayout();
    hdrRow->setSpacing(8);
    customTitleLabel_ = new QLabel(page);
    customTitleLabel_->setProperty("role", QStringLiteral("headline"));
    renameBtn_ = new QPushButton(page);
    renameBtn_->setAutoDefault(false);
    renameBtn_->setCursor(Qt::PointingHandCursor);
    renameBtn_->setFixedHeight(28);
    deleteBtn_ = new QPushButton(page);
    deleteBtn_->setAutoDefault(false);
    deleteBtn_->setCursor(Qt::PointingHandCursor);
    deleteBtn_->setFixedHeight(28);
    deleteBtn_->setProperty("variant", QStringLiteral("danger"));
    connect(renameBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onRenameCustomBank);
    connect(deleteBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onDeleteCustomBank);
    hdrRow->addWidget(customTitleLabel_, 1);
    hdrRow->addWidget(renameBtn_);
    hdrRow->addWidget(deleteBtn_);
    ly->addLayout(hdrRow);

    customMetaLabel_ = new QLabel(page);
    customMetaLabel_->setProperty("role", QStringLiteral("muted"));
    ly->addWidget(customMetaLabel_);

    customPreviewHeading_ = new QLabel(page);
    ly->addWidget(customPreviewHeading_);

    customPreviewBox_ = new QFrame(page);
    customPreviewBox_->setObjectName(QStringLiteral("lexiconPreviewBox"));
    auto* pvLy = new QVBoxLayout(customPreviewBox_);
    pvLy->setContentsMargins(12, 10, 12, 10);
    customPreviewLabel_ = new QLabel(customPreviewBox_);
    customPreviewLabel_->setWordWrap(true);
    customPreviewLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pvLy->addWidget(customPreviewLabel_);
    ly->addWidget(customPreviewBox_);

    // Human-friendly "选词依据" segmented control
    auto* freqBlock = new QHBoxLayout();
    freqBlock->setSpacing(12);
    freqHeadingLabel_ = new QLabel(page);
    freqBlock->addWidget(freqHeadingLabel_);
    freqBlock->addStretch(1);

    freqSegFrame_ = new QFrame(page);
    freqSegFrame_->setObjectName(QStringLiteral("lexiconFreqSeg"));
    auto* freqSegLy = new QHBoxLayout(freqSegFrame_);
    freqSegLy->setContentsMargins(3, 3, 3, 3);
    freqSegLy->setSpacing(3);
    for (std::size_t i = 0; i < freqBtns_.size(); ++i) {
      auto* btn = new QPushButton(freqSegFrame_);
      btn->setCheckable(true);
      btn->setAutoDefault(false);
      btn->setCursor(Qt::PointingHandCursor);
      btn->setFixedHeight(26);
      const std::string modeKey = kFreqModeKeys[i];
      connect(btn, &QPushButton::clicked, this, [this, modeKey]() { onCustomFreqModeClicked(modeKey); });
      freqSegLy->addWidget(btn, 1);
      freqBtns_[i] = btn;
    }
    freqBlock->addWidget(freqSegFrame_);
    ly->addLayout(freqBlock);

    // Human-friendly "独立统计" row with SwitchButton
    auto* sbRow = new QHBoxLayout();
    sbRow->setSpacing(12);
    auto* sbTextCol = new QVBoxLayout();
    sbTextCol->setSpacing(2);
    sandboxTitleLabel_ = new QLabel(page);
    sandboxSubLabel_ = new QLabel(page);
    sandboxSubLabel_->setWordWrap(true);
    sbTextCol->addWidget(sandboxTitleLabel_);
    sbTextCol->addWidget(sandboxSubLabel_);
    sbRow->addLayout(sbTextCol, 1);

    auto* sw = new LexiconSwitchButton(page);
    sandboxSwitch_ = sw;
    connect(sw, &QAbstractButton::toggled, this, &LexiconManagerDialog::onCustomSandboxToggled);
    sbRow->addWidget(sw, 0, Qt::AlignVCenter);
    ly->addLayout(sbRow);

    // Collapsible technical details (rev / id / provenance)
    detailsToggleBtn_ = new QPushButton(page);
    detailsToggleBtn_->setObjectName(QStringLiteral("lexiconDetailsToggle"));
    detailsToggleBtn_->setFlat(true);
    detailsToggleBtn_->setAutoDefault(false);
    detailsToggleBtn_->setCursor(Qt::PointingHandCursor);
    connect(detailsToggleBtn_, &QPushButton::clicked, this, [this]() {
      detailsExpanded_ = !detailsExpanded_;
      refreshDetailPane();
    });
    auto* detHdr = new QHBoxLayout();
    detHdr->addWidget(detailsToggleBtn_);
    detHdr->addStretch(1);
    ly->addLayout(detHdr);

    detailsBodyLabel_ = new QLabel(page);
    detailsBodyLabel_->setWordWrap(true);
    detailsBodyLabel_->hide();
    ly->addWidget(detailsBodyLabel_);

    ly->addStretch(1);

    auto* actRow = new QHBoxLayout();
    actRow->setSpacing(10);
    setCustomActiveBtn_ = new QPushButton(page);
    setCustomActiveBtn_->setAutoDefault(false);
    setCustomActiveBtn_->setCursor(Qt::PointingHandCursor);
    setCustomActiveBtn_->setFixedHeight(32);
    setCustomActiveBtn_->setProperty("variant", QStringLiteral("primary"));
    connect(setCustomActiveBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onSetCurrentBank);

    customActiveBadge_ = new QLabel(page);
    customActiveBadge_->setObjectName(QStringLiteral("lexiconActiveBadge"));
    customActiveBadge_->setAlignment(Qt::AlignCenter);
    customActiveBadge_->setFixedHeight(22);

    exportCustomBtn_ = new QPushButton(page);
    exportCustomBtn_->setAutoDefault(false);
    exportCustomBtn_->setCursor(Qt::PointingHandCursor);
    exportCustomBtn_->setFixedHeight(32);
    connect(exportCustomBtn_, &QPushButton::clicked, this, &LexiconManagerDialog::onExportCustomBank);

    actRow->addWidget(setCustomActiveBtn_);
    actRow->addWidget(customActiveBadge_, 0, Qt::AlignVCenter);
    actRow->addWidget(exportCustomBtn_);
    actRow->addStretch(1);
    ly->addLayout(actRow);

    detailStack_->addWidget(page);
  }

  cardLayout->addWidget(detailStack_, 1);
  rightCol->addWidget(detailCard_, 1);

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
  closeBtn_->setFixedHeight(30);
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

void LexiconManagerDialog::selectBankById(const QString& bankId) {
  QString key=bankId;
  for(const auto& bank:customBanks_) if(bank.id==bankId.toStdString()) {
    key=QString::fromStdString(core::bankKey(bank));break;
  }
  for (int i = 0; i < bankList_->count(); ++i) {
    auto* item = bankList_->item(i);
    if (item && item->data(kRoleBankId).toString() == key) {
      bankList_->setCurrentItem(item);
      selectedBankId_ = key;
      refreshDetailPane();
      return;
    }
  }
}

void LexiconManagerDialog::setPersistenceHandlers(SaveHandler onSave,
                                                  DeleteHandler onDelete,
                                                  ImportHandler onImport) {
  saveHandler_ = std::move(onSave);
  deleteHandler_ = std::move(onDelete);
  importHandler_ = std::move(onImport);
}

void LexiconManagerDialog::rebuildList() {
  updatingUi_ = true;
  bankList_->clear();

  auto addGroupHeader = [this](const QString& title, bool secondGroup) {
    auto* item = new QListWidgetItem(title, bankList_);
    item->setFlags(Qt::NoItemFlags);
    item->setData(kRoleKind, kKindHeader);
    item->setData(kRoleIsSecondGroup, secondGroup);
  };

  auto addBankItem = [this](const QString& id, const QString& title, int wordCount) {
    auto* item = new QListWidgetItem(title, bankList_);
    item->setData(kRoleKind, kKindBank);
    item->setData(kRoleBankId, id);
    item->setData(kRoleWordCount, wordCount);
    item->setData(kRoleIsActive, id == activeBankId_);
    if (id == selectedBankId_) {
      bankList_->setCurrentItem(item);
    }
  };

  const int enCount = static_cast<int>(core::WordBank::instance().words().size());
  const int zhCount = static_cast<int>(core::ZhWordBank::instance().entries().size());

  addGroupHeader(L("Built-in", "内置"), false);
  addBankItem(QStringLiteral("builtin:en"), L("English Common Words", "英文常用词"), enCount);
  addBankItem(QStringLiteral("builtin:zh"), L("Chinese Common Words", "中文常用词"), zhCount);

  // Read-only: code packs are chosen per language in the deck picker and cannot be imported here.
  addBankItem(QStringLiteral("builtin:code"), L("Code Corpus", "编程语料"), codeCorpusLineCount());

  addGroupHeader(L("My Lexicons", "我的词库"), true);
  if (customBanks_.empty()) {
    auto* guide = new QListWidgetItem(L("No custom lexicons yet", "还没有自定义词库"), bankList_);
    guide->setFlags(Qt::NoItemFlags);
    guide->setData(kRoleKind, kKindEmptyGuide);
    guide->setData(kRoleSubtext, L("Click below to import", "点击下方导入"));
  } else {
    for (const auto& bank : customBanks_) {
      const QString id = QString::fromStdString(core::bankKey(bank));
      addBankItem(id, QString::fromStdString(bank.name), static_cast<int>(bank.entries.size()));
    }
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
  if (current->data(kRoleKind).toInt() != kKindBank) return;
  selectedBankId_ = current->data(kRoleBankId).toString();
  detailsExpanded_ = false;
  refreshDetailPane();
}

core::WordBankRecord* LexiconManagerDialog::selectedCustomBank() {
  const std::string target = selectedBankId_.toStdString();
  for (auto& b : customBanks_) {
    if (core::bankKey(b) == target) return &b;
  }
  return nullptr;
}

const core::WordBankRecord* LexiconManagerDialog::selectedCustomBank() const {
  const std::string target = selectedBankId_.toStdString();
  for (const auto& b : customBanks_) {
    if (core::bankKey(b) == target) return &b;
  }
  return nullptr;
}

void LexiconManagerDialog::refreshDetailPane() {
  if (isBuiltinId(selectedBankId_) || !selectedCustomBank()) {
    detailStack_->setCurrentIndex(0);
    const bool alreadyActive = selectedBankId_ == activeBankId_;
    builtinActiveBadge_->setVisible(alreadyActive);
    builtinActiveBadge_->setText(L("✓ Active", "✓ 正在使用"));
    if (selectedBankId_ == QStringLiteral("builtin:code")) {
      setBuiltinActiveBtn_->hide();
      exportTemplateBtn_->hide();
      builtinTitleLabel_->setText(L("Code Corpus", "编程语料"));
      builtinMetaLabel_->setText(L("Code · %1 lines · Built-in, read-only", "编程 · %1 条 · 内置，只读")
                                     .arg(groupedNumber(codeCorpusLineCount())));
      builtinDescLabel_->setText(
          L("Offline snippets for high-frequency symbols, C/C++, Python, JS/TS and Java, used by the Code track. "
            "To practice them, choose Code in the deck picker and pick a language.",
            "离线编程片段，包含高频符号、C/C++、Python、JS/TS 和 Java 五组，供编程模式使用。"
            "想练习时，在练习页的词库选择里切到「编程」并选择语言。"));
      builtinPreviewLabel_->setText(buildCodePreviewText());
      return;
    }
    exportTemplateBtn_->show();
    const bool isZh = selectedBankId_ == QStringLiteral("builtin:zh");
    const int count = isZh ? static_cast<int>(core::ZhWordBank::instance().entries().size())
                           : static_cast<int>(core::WordBank::instance().words().size());
    builtinTitleLabel_->setText(isZh ? L("Chinese Common Words", "中文常用词")
                                     : L("English Common Words", "英文常用词"));
    builtinMetaLabel_->setText(
        L("%1 · %2 · Built-in", "%1 · %2 · 内置")
            .arg(isZh ? L("Chinese", "中文") : L("English", "英文"), wordsText(count)));
    builtinDescLabel_->setText(
        isZh ? L("Offline high-frequency Chinese lexicon with toneless pinyin annotations. Covers daily words for Quanpin and all 5 Shuangpin schemes, used for weakness diagnosis, speed benchmarks, and adaptive drills. Export a template below to customize and re-import.",
                 "离线高频中文词库，自带标准无声调拼音标注。覆盖日常高频词组，适用于全拼与 5 种主流双拼方案的弱点诊断、60 秒测速及自适应强化训练；可导出下方模板二次编辑后导入。")
             : L("Offline frequency-ranked English lexicon covering the 3,300 most common modern words. Used for letter/bigram weakness diagnosis, 60s speed benchmarks, and adaptive drills. Export a template below to customize and re-import.",
                 "按真实词频排序的离线英文高频词库，覆盖现代英语最常用 3,300 词。适用于字母/双字母弱点诊断、60 秒基准测速与自适应强化训练；可导出下方模板二次编辑后导入。"));
    builtinPreviewLabel_->setText(buildBuiltinPreviewText(isZh));

    setBuiltinActiveBtn_->setVisible(!alreadyActive);
    setBuiltinActiveBtn_->setText(L("Set as Current Lexicon", "设为当前词库"));
    return;
  }

  detailStack_->setCurrentIndex(1);
  const auto* bank = selectedCustomBank();
  if (!bank) return;

  updatingUi_ = true;
  customTitleLabel_->setText(QString::fromStdString(bank->name));
  const QString langTxt = (bank->lang == "zh") ? L("Chinese", "中文") : L("English", "英文");
  const QString kindTxt = (bank->kind == "corpus") ? T("lexicon.kind.corpus") : T("lexicon.kind.list");
  customMetaLabel_->setText(
      L("%1 · %2 · %3", "%1 · %2 · %3")
          .arg(langTxt, wordsText(static_cast<long long>(bank->entries.size())), kindTxt));
  customPreviewLabel_->setText(buildCustomPreviewText(*bank));

  const auto eff = core::computeEffectiveFrequencies(*bank, bank->freqMode);
  for (std::size_t i = 0; i < freqBtns_.size(); ++i) {
    const bool isBankOnly = (i == 2);
    freqBtns_[i]->setEnabled(!isBankOnly || eff.provenance.bankOnlyAllowed);
    freqBtns_[i]->setChecked(eff.provenance.effectiveMode == kFreqModeKeys[i]);
    if (isBankOnly && !eff.provenance.bankOnlyAllowed) {
      freqBtns_[i]->setToolTip(
          L("Disabled for unweighted word lists — only weighted lists or corpus articles can use This Only.",
            "无显式权重的词表不支持「仅此词库」，仅带权重词表或语料文章可启用。"));
    } else {
      freqBtns_[i]->setToolTip(QString());
    }
  }

  if (auto* sw = static_cast<LexiconSwitchButton*>(sandboxSwitch_)) {
    sw->setCheckedImmediate(bank->sandbox);
  }

  const int shrinkPct = static_cast<int>(std::lround(eff.provenance.shrinkagePct));
  QStringList detailLines;
  if (bank->revision > 0 || !bank->id.empty()) {
    detailLines.append(L("Revision: %1  ·  ID: %2", "版本：%1  ·  标识：%2")
                           .arg(bank->revision)
                           .arg(QString::fromStdString(bank->id)));
  }
  if (!eff.provenance.sourceName.empty() || eff.provenance.tokenCount > 0) {
    detailLines.append(L("Provenance: %1 · %2 tokens · blend %3%",
                         "频度溯源：%1 · %2 词次 · 词库占比 %3%")
                           .arg(QString::fromStdString(eff.provenance.sourceName),
                                groupedNumber(eff.provenance.tokenCount))
                           .arg(shrinkPct));
  }
  const bool hasDetails = !detailLines.isEmpty();
  detailsToggleBtn_->setVisible(hasDetails);
  detailsToggleBtn_->setText(detailsExpanded_ ? L("▾ Details", "▾ 详细信息")
                                              : L("▸ Details", "▸ 详细信息"));
  detailsBodyLabel_->setText(detailLines.join(QStringLiteral("\n")));
  detailsBodyLabel_->setVisible(hasDetails && detailsExpanded_);

  const bool alreadyActive = selectedBankId_ == activeBankId_;
  setCustomActiveBtn_->setVisible(!alreadyActive);
  customActiveBadge_->setVisible(alreadyActive);
  setCustomActiveBtn_->setText(L("Set as Current Lexicon", "设为当前词库"));
  customActiveBadge_->setText(L("✓ Active", "✓ 正在使用"));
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

  core::WordBankRecord updated = *bank;
  updated.name = trimmed.toStdString();
  if(updated.revision==std::numeric_limits<int>::max()) return;
  ++updated.revision;

  if (saveHandler_) {
    QString err;
    if (!saveHandler_(updated, &err)) {
      rebuildList();
      showStatusMessage(false, L("Couldn't rename lexicon: %1", "重命名词库失败：%1")
                                   .arg(err.isEmpty() ? L("Storage error", "存储写入失败") : err));
      return;
    }
  }

  *bank = updated;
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

  const QString deletedId = selectedBankId_;
  const bool wasZh = (bank->lang == "zh");

  if (deleteHandler_) {
    QString err;
    if (!deleteHandler_(deletedId, &err)) {
      rebuildList();
      showStatusMessage(false, L("Couldn't delete lexicon: %1", "删除词库失败：%1")
                                   .arg(err.isEmpty() ? L("Storage error", "存储写入失败") : err));
      return;
    }
  }

  customBanks_.erase(
      std::remove_if(customBanks_.begin(), customBanks_.end(),
                     [&](const core::WordBankRecord& b) { return core::bankKey(b) == deletedId.toStdString(); }),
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

  core::WordBankRecord updated = *bank;
  updated.freqMode = mode;
  if(updated.revision==std::numeric_limits<int>::max()) return;
  ++updated.revision;

  if (saveHandler_) {
    QString err;
    if (!saveHandler_(updated, &err)) {
      refreshDetailPane();
      showStatusMessage(false, L("Couldn't save lexicon settings: %1", "保存词库设置失败：%1")
                                   .arg(err.isEmpty() ? L("Storage error", "存储写入失败") : err));
      return;
    }
  }

  *bank = updated;
  emit bankUpdated(*bank);
  refreshDetailPane();
}

void LexiconManagerDialog::onCustomSandboxToggled(bool checked) {
  if (updatingUi_) return;
  auto* bank = selectedCustomBank();
  if (!bank || bank->sandbox == checked) return;

  core::WordBankRecord updated = *bank;
  updated.sandbox = checked;
  if(updated.revision==std::numeric_limits<int>::max()) return;
  ++updated.revision;

  if (saveHandler_) {
    QString err;
    if (!saveHandler_(updated, &err)) {
      refreshDetailPane();
      showStatusMessage(false, L("Couldn't save lexicon settings: %1", "保存词库设置失败：%1")
                                   .arg(err.isEmpty() ? L("Storage error", "存储写入失败") : err));
      return;
    }
  }

  *bank = updated;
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
    auto imported = wizard.importedBank();
    for(const auto& b:customBanks_) if(core::bankKey(b)==core::bankKey(imported)) {
      if(b.revision==std::numeric_limits<int>::max())return;
      imported.revision=std::max(imported.revision,b.revision+1);
    }
    if (!imported.id.empty()) {
      if (importHandler_) {
        QString err;
        if (!importHandler_(imported, wizard.practiceImmediately(), &err)) {
          rebuildList();
          showStatusMessage(false, L("Couldn't import lexicon: %1", "导入词库失败：%1")
                                       .arg(err.isEmpty() ? L("Storage error", "存储写入失败") : err));
          return;
        }
      }
      bool replaced = false;
      for (auto& existing : customBanks_) {
        if (core::bankKey(existing)==core::bankKey(imported)) {
          existing = imported;
          replaced = true;
          break;
        }
      }
      if (!replaced) {
        customBanks_.push_back(imported);
      }
      selectedBankId_ = QString::fromStdString(core::bankKey(imported));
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
  setWindowTitle(L("Lexicon Manager", "词库管理"));
  importBtn_->setText(L("Import Lexicon…", "导入新词库…"));
  builtinPreviewHeading_->setText(L("Word Preview", "词条预览"));
  customPreviewHeading_->setText(L("Word Preview", "词条预览"));
  exportTemplateBtn_->setText(L("Export Template", "导出模板"));
  exportTsvAction_->setText(L("TSV Template (.tsv)", "TSV 模板 (.tsv)"));
  exportCsvAction_->setText(L("Excel CSV Template (.csv)", "Excel CSV 模板 (.csv)"));
  renameBtn_->setText(L("Rename", "重命名"));
  deleteBtn_->setText(L("Delete", "删除"));
  freqHeadingLabel_->setText(L("Word Weighting", "选词依据"));
  freqBtns_[0]->setText(L("General", "通用"));
  freqBtns_[1]->setText(L("Blend", "混合"));
  freqBtns_[2]->setText(L("This Only", "仅此词库"));
  sandboxTitleLabel_->setText(L("Isolated Stats", "独立统计"));
  sandboxSubLabel_->setText(
      L("Practice in this lexicon does not affect your daily weakness analysis.",
        "本词库练习不影响日常弱点分析"));
  exportCustomBtn_->setText(L("Export…", "导出词库…"));
  closeBtn_->setText(L("Close", "关闭"));
  rebuildList();
}

void LexiconManagerDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();

  bankList_->setStyleSheet(
      QStringLiteral("QListWidget#lexiconBankList { background: %1; border: 1px solid %2; "
                     "border-radius: 12px; padding: 6px 2px; outline: none; } "
                     "QListWidget#lexiconBankList::item { border: none; background: transparent; }")
          .arg(pal.surface.name(), pal.border.name()));

  detailCard_->setStyleSheet(
      QStringLiteral("QFrame#lexiconDetailCard { background: %1; border: 1px solid %2; border-radius: 12px; } "
                     "QPushButton#lexiconExportBtn { padding: 0 28px 0 12px; } "
                     "QPushButton#lexiconExportBtn::menu-indicator { subcontrol-origin: padding; "
                     "subcontrol-position: right center; right: 10px; width: 10px; }")
          .arg(pal.surface.name(), pal.border.name()));

  const QString previewBoxCss =
      QStringLiteral("QFrame#lexiconPreviewBox { background: %1; border: 1px solid %2; border-radius: 8px; }")
          .arg(pal.surfaceAlt.name(), pal.hair.name());
  builtinPreviewBox_->setStyleSheet(previewBoxCss);
  customPreviewBox_->setStyleSheet(previewBoxCss);

  const QString headingCss =
      QStringLiteral("QLabel { color: %1; font-size: 11px; font-weight: 600; }").arg(pal.textMuted.name());
  builtinPreviewHeading_->setStyleSheet(headingCss);
  customPreviewHeading_->setStyleSheet(headingCss);

  const QString pvTextCss =
      QStringLiteral("QLabel { color: %1; font-size: 12px; line-height: 1.5; }").arg(pal.text2.name());
  builtinPreviewLabel_->setStyleSheet(pvTextCss);
  customPreviewLabel_->setStyleSheet(pvTextCss);

  builtinDescLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 13px; }").arg(pal.text2.name()));

  const QColor activeBg = ThemeManager::blendOver(pal.okSoft, pal.surface);
  const QString activeBadgeCss =
      QStringLiteral("QLabel#lexiconActiveBadge { background: %1; color: %2; border-radius: 11px; "
                     "padding: 0 10px; font-size: 11px; font-weight: 600; }")
          .arg(activeBg.name(), pal.ok.name());
  builtinActiveBadge_->setStyleSheet(activeBadgeCss);
  customActiveBadge_->setStyleSheet(activeBadgeCss);

  freqHeadingLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 13px; font-weight: 500; }").arg(pal.text.name()));

  freqSegFrame_->setStyleSheet(
      QStringLiteral("QFrame#lexiconFreqSeg { background: %1; border-radius: 8px; } "
                     "QFrame#lexiconFreqSeg QPushButton { background: transparent; border: none; "
                     "border-radius: 6px; color: %2; font-size: 12px; font-weight: 500; padding: 0 10px; } "
                     "QFrame#lexiconFreqSeg QPushButton:checked { background: %3; color: %4; font-weight: 600; } "
                     "QFrame#lexiconFreqSeg QPushButton:disabled { color: %5; }")
          .arg(pal.pill.name(), pal.text2.name(), pal.navSelected.name(), pal.text.name(),
               pal.textMuted.name()));

  sandboxTitleLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 13px; font-weight: 500; }").arg(pal.text.name()));
  sandboxSubLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 11px; }").arg(pal.textMuted.name()));

  detailsToggleBtn_->setStyleSheet(
      QStringLiteral("QPushButton#lexiconDetailsToggle { background: transparent; border: none; "
                     "color: %1; font-size: 12px; font-weight: 500; padding: 2px 0; } "
                     "QPushButton#lexiconDetailsToggle:hover { color: %2; }")
          .arg(pal.textMuted.name(), pal.text.name()));
  detailsBodyLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 11px; background: %2; border-radius: 6px; padding: 8px 10px; }")
          .arg(pal.textMuted.name(), pal.surfaceAlt.name()));

  if (statusLabel_ && statusLabel_->isVisible()) {
    const QColor bg = ThemeManager::blendOver(lastStatusOk_ ? pal.okSoft : pal.errSoft, pal.bg);
    statusLabel_->setStyleSheet(
        QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; padding: 6px 10px; font-size: 12px; }")
            .arg(bg.name(), (lastStatusOk_ ? pal.ok : pal.err).name()));
  }
  bankList_->viewport()->update();
  update();
}

} // namespace weakkey::ui
