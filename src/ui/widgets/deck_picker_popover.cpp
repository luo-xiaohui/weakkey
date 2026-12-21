#include "ui/widgets/deck_picker_popover.hpp"

#include "core/pinyin_tables.hpp"
#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace weakkey::ui {

namespace {

constexpr std::array<v3::Track, 4> kTrackOrder = {
    v3::Track::En,
    v3::Track::ZhQuanpin,
    v3::Track::ZhShuangpin,v3::Track::Code,
};

constexpr std::array<v3::SchemeId, 5> kShuangpinSchemes = {
    v3::SchemeId::Xiaohe,
    v3::SchemeId::Ziranma,
    v3::SchemeId::Microsoft,
    v3::SchemeId::Sogou,
    v3::SchemeId::Abc,
};

constexpr std::array codeSchemes{v3::SchemeId::CodeSymbols,v3::SchemeId::CodeCpp,v3::SchemeId::CodePython,
  v3::SchemeId::CodeJsts,v3::SchemeId::CodeJava};

QString shortTrackName(v3::Track track) {
  switch (track) {
    case v3::Track::Code: return L("Code","编程");
    case v3::Track::En: return L("English", "英文");
    case v3::Track::ZhQuanpin: return L("Quanpin", "全拼");
    case v3::Track::ZhShuangpin: return L("Shuangpin", "双拼");
  }
  return L("English", "英文");
}

QString shortSchemeChipName(v3::SchemeId scheme) {
  switch (scheme) {
    case v3::SchemeId::CodeSymbols: return L("Symbols","符号");
    case v3::SchemeId::CodeCpp: return QStringLiteral("C++");
    case v3::SchemeId::CodePython: return QStringLiteral("Python");
    case v3::SchemeId::CodeJsts: return QStringLiteral("JS/TS");
    case v3::SchemeId::CodeJava: return QStringLiteral("Java");
    case v3::SchemeId::Xiaohe: return L("Xiaohe", "小鹤");
    case v3::SchemeId::Ziranma: return L("Ziranma", "自然码");
    case v3::SchemeId::Microsoft: return L("Microsoft", "微软");
    case v3::SchemeId::Sogou: return L("Sogou", "搜狗");
    case v3::SchemeId::Abc: return L("Smart ABC", "智能ABC");
    case v3::SchemeId::None:
    case v3::SchemeId::Quanpin:
      break;
  }
  return schemeLabel(scheme);
}

QString builtinBankIdForTrack(v3::Track track) {
  if(track==v3::Track::Code) return QStringLiteral("builtin:code");
  return track == v3::Track::En ? QStringLiteral("builtin:en") : QStringLiteral("builtin:zh");
}

int builtinWordCountForTrack(v3::Track track) {
  return track == v3::Track::En ? 3300 : 3000;
}

} // namespace

DeckPickerPopover::DeckPickerPopover(QWidget* parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
  setAttribute(Qt::WA_TranslucentBackground, true);
  setFixedWidth(tokens::kDeckPopoverWidth);
  setupUi();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &DeckPickerPopover::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &DeckPickerPopover::retranslateUi);
  retranslateUi();
  refreshTheme();
}

void DeckPickerPopover::setupUi() {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  card_ = new QWidget(this);
  auto* root = new QVBoxLayout(card_);
  root->setContentsMargins(14, 14, 14, 14);
  root->setSpacing(10);

  // 1) 3-segment Track switcher (English / Quanpin / Shuangpin)
  auto* segFrame = new QFrame(card_);
  segFrame->setObjectName(QStringLiteral("deckTrackSeg"));
  auto* segLayout = new QHBoxLayout(segFrame);
  segLayout->setContentsMargins(3, 3, 3, 3);
  segLayout->setSpacing(3);
  for (std::size_t i = 0; i < kTrackOrder.size(); ++i) {
    auto* btn = new QPushButton(segFrame);
    btn->setCheckable(true);
    btn->setAutoDefault(false);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFixedHeight(28);
    const v3::Track tr = kTrackOrder[i];
    connect(btn, &QPushButton::clicked, this, [this, tr]() {
      if (track_ == tr) return;
      track_ = tr;
      if(track_==v3::Track::Code) scheme_=v3::SchemeId::CodeSymbols;
      if (track_ == v3::Track::ZhShuangpin && !v3::isShuangpinScheme(scheme_)) {
        scheme_ = v3::SchemeId::Xiaohe;
      } else if (track_ == v3::Track::ZhQuanpin) {
        scheme_ = v3::SchemeId::Quanpin;
      } else if (track_ == v3::Track::En) {
        scheme_ = v3::SchemeId::None;
      }
      updateTrackSelection();
      updateSchemeSelection();
      rebuildDynamicSections();
      emit trackSelected(track_);
    });
    segLayout->addWidget(btn, 1);
    trackBtns_[i] = btn;
  }
  root->addWidget(segFrame);

  // 2) Shuangpin 5-scheme chip row + non-QWERTY inline advisory banner
  schemeSection_ = new QWidget(card_);
  auto* spLayout = new QVBoxLayout(schemeSection_);
  spLayout->setContentsMargins(0, 0, 0, 0);
  spLayout->setSpacing(6);

  auto* chipRow = new QHBoxLayout();
  chipRow->setContentsMargins(0, 0, 0, 0);
  chipRow->setSpacing(4);
  for (std::size_t i = 0; i < kShuangpinSchemes.size(); ++i) {
    auto* chip = new QPushButton(schemeSection_);
    chip->setCheckable(true);
    chip->setAutoDefault(false);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFixedHeight(26);
    connect(chip, &QPushButton::clicked, this, [this, i]() {
      const auto sc=track_==v3::Track::Code?codeSchemes[i]:kShuangpinSchemes[i];
      if (scheme_ == sc) return;
      scheme_ = sc;
      updateSchemeSelection();
      rebuildDynamicSections();
      emit schemeSelected(scheme_);
    });
    chipRow->addWidget(chip, 1);
    schemeBtns_[i] = chip;
  }
  spLayout->addLayout(chipRow);

  layoutHintBanner_ = new QLabel(schemeSection_);
  layoutHintBanner_->setWordWrap(true);
  layoutHintBanner_->setTextFormat(Qt::PlainText);
  layoutHintBanner_->hide();
  spLayout->addWidget(layoutHintBanner_);
  root->addWidget(schemeSection_);

  // 3) Single compact built-in featured deck row
  builtinRowBtn_ = new QPushButton(card_);
  builtinRowBtn_->setAutoDefault(false);
  builtinRowBtn_->setCursor(Qt::PointingHandCursor);
  builtinRowBtn_->setFixedHeight(36);
  connect(builtinRowBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = builtinBankIdForTrack(track_);
    activeBankId_ = id;
    rebuildDynamicSections();
    emit deckSelected(id);
    close();
  });
  root->addWidget(builtinRowBtn_);

  // 4) Custom word banks section
  customHeaderLabel_ = new QLabel(card_);
  root->addWidget(customHeaderLabel_);

  auto* scroll = new QScrollArea(card_);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setMaximumHeight(180);
  scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));

  customListContainer_ = new QWidget(scroll);
  customListContainer_->setStyleSheet(QStringLiteral("background: transparent;"));
  customListLayout_ = new QVBoxLayout(customListContainer_);
  customListLayout_->setContentsMargins(0, 0, 0, 0);
  customListLayout_->setSpacing(4);
  scroll->setWidget(customListContainer_);
  root->addWidget(scroll);

  // 5) Full-width footer button
  auto* divider = new QFrame(card_);
  divider->setFrameShape(QFrame::HLine);
  divider->setObjectName(QStringLiteral("deckPopoverDivider"));
  root->addWidget(divider);

  manageBtn_ = new QPushButton(card_);
  manageBtn_->setAutoDefault(false);
  manageBtn_->setCursor(Qt::PointingHandCursor);
  manageBtn_->setFixedHeight(32);
  connect(manageBtn_, &QPushButton::clicked, this, [this]() {
    close();
    emit manageLexiconsRequested();
  });
  root->addWidget(manageBtn_);

  outer->addWidget(card_);
}

void DeckPickerPopover::setState(weakkey::v3::Track track,
                                 weakkey::v3::SchemeId scheme,
                                 core::KeyboardLayoutId layout,
                                 const QString& activeBankId,
                                 const std::vector<DeckItem>& customDecks) {
  track_ = track;
  scheme_ = scheme;
  layout_ = layout;
  activeBankId_ = activeBankId;
  customDecks_ = customDecks;
  updateTrackSelection();
  updateSchemeSelection();
  rebuildDynamicSections();
  adjustSize();
}

void DeckPickerPopover::showBelow(QWidget* anchor) {
  if (!anchor) {
    show();
    return;
  }
  adjustSize();
  QPoint pos = anchor->mapToGlobal(QPoint(0, anchor->height() + 6));
  QScreen* scr = anchor->screen();
  if (!scr) scr = QGuiApplication::primaryScreen();
  if (scr) {
    const QRect avail = scr->availableGeometry();
    if (pos.x() + width() > avail.right() - 8) {
      pos.setX(std::max(avail.left() + 8, avail.right() - width() - 8));
    }
    if (pos.y() + height() > avail.bottom() - 8) {
      pos.setY(std::max(avail.top() + 8, anchor->mapToGlobal(QPoint(0, 0)).y() - height() - 6));
    }
  }
  move(pos);
  show();
  raise();
  activateWindow();
}

void DeckPickerPopover::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape) {
    close();
    event->accept();
    return;
  }
  QFrame::keyPressEvent(event);
}

void DeckPickerPopover::paintEvent(QPaintEvent* /*event*/) {
  const auto& pal = ThemeManager::instance().palette();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  p.setBrush(pal.surface);
  p.setPen(QPen(pal.borderStrong, 1.0));
  p.drawRoundedRect(r, tokens::kCardRadius, tokens::kCardRadius);
}

void DeckPickerPopover::retranslateUi() {
  for (std::size_t i = 0; i < kTrackOrder.size(); ++i) {
    trackBtns_[i]->setText(shortTrackName(kTrackOrder[i]));
  }
  for (std::size_t i = 0; i < kShuangpinSchemes.size(); ++i) {
    schemeBtns_[i]->setText(shortSchemeChipName(kShuangpinSchemes[i]));
  }
  customHeaderLabel_->setText(L("My Lexicons", "我的词库"));
  manageBtn_->setText(L("+ Import / Manage Custom Lexicons…", "+ 导入 / 管理自定义词库…"));
  updateSchemeSelection();
  rebuildDynamicSections();
}

void DeckPickerPopover::updateTrackSelection() {
  for (std::size_t i = 0; i < kTrackOrder.size(); ++i) {
    trackBtns_[i]->setChecked(kTrackOrder[i] == track_);
  }
  schemeSection_->setVisible(track_ == v3::Track::ZhShuangpin || track_==v3::Track::Code);
}

void DeckPickerPopover::updateSchemeSelection() {
  for (std::size_t i = 0; i < kShuangpinSchemes.size(); ++i) {
    const auto id=track_==v3::Track::Code?codeSchemes[i]:kShuangpinSchemes[i];
    schemeBtns_[i]->setText(shortSchemeChipName(id));
    schemeBtns_[i]->setChecked(id==scheme_);
  }
  const bool showNonQwertyHint =
      track_ == v3::Track::ZhShuangpin &&
      layout_ != core::KeyboardLayoutId::QwertyUs &&
      v3::schemeUsesSemicolon(scheme_);
  layoutHintBanner_->setVisible(showNonQwertyHint);
  if (showNonQwertyHint) {
    layoutHintBanner_->setText(
        L("Note: %1 uses ';' for 'ing'. On non-QWERTY layouts, ';' sits at a different physical position.",
          "提示：%1 使用分号键 ; 作为 ing，当前非 QWERTY 布局下 ; 键物理位置不同。")
            .arg(schemeLabel(scheme_)));
  }
}

void DeckPickerPopover::rebuildDynamicSections() {
  const auto& pal = ThemeManager::instance().palette();
  const QString builtinId = builtinBankIdForTrack(track_);
  const bool builtinActive = activeBankId_.isEmpty() || activeBankId_ == builtinId;
  const int wc = builtinWordCountForTrack(track_);
  const QString dot = builtinActive ? QStringLiteral("● ") : QStringLiteral("○ ");
  builtinRowBtn_->setText(
      L("%1Common Words  [Built-in]  %2", "%1常用词  [内置]  %2").arg(dot, wordsText(wc)));

  // Clear custom rows
  while (QLayoutItem* item = customListLayout_->takeAt(0)) {
    if (QWidget* w = item->widget()) w->deleteLater();
    delete item;
  }

  builtinRowBtn_->setVisible(track_!=v3::Track::Code);
  const QString wantLang = v3::capabilities(track_).isChinese ? QStringLiteral("zh") : QStringLiteral("en");
  std::vector<DeckItem> filtered;
  for (const auto& d : customDecks_) {
    if (track_!=v3::Track::Code && (d.lang.isEmpty() || d.lang == wantLang)) {
      filtered.push_back(d);
    }
  }

  if (filtered.empty()) {
    auto* emptyLabel = new QLabel(
        L("No custom lexicons yet — import TSV, CSV, TXT, or .wkpack.json below.",
          "暂无自定义词库，可在下方导入 TSV / CSV / TXT 或词库包。"),
        customListContainer_);
    emptyLabel->setWordWrap(true);
    emptyLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; padding: 6px 4px;")
                                  .arg(pal.textMuted.name()));
    customListLayout_->addWidget(emptyLabel);
  } else {
    for (const auto& deck : filtered) {
      const bool active = deck.bankId == activeBankId_;
      auto* rowWidget = new QFrame(customListContainer_);
      rowWidget->setCursor(Qt::PointingHandCursor);
      auto* hl = new QHBoxLayout(rowWidget);
      hl->setContentsMargins(8, 4, 8, 4);
      hl->setSpacing(6);

      auto* selectBtn = new QPushButton(rowWidget);
      selectBtn->setAutoDefault(false);
      selectBtn->setFlat(true);
      selectBtn->setCursor(Qt::PointingHandCursor);
      selectBtn->setText((active ? QStringLiteral("● ") : QStringLiteral("○ ")) + deck.name);
      selectBtn->setStyleSheet(
          QStringLiteral("QPushButton { text-align: left; border: none; background: transparent; "
                         "color: %1; font-weight: %2; font-size: 13px; padding: 2px 0; }")
              .arg(active ? pal.accentText.name() : pal.text.name(),
                   active ? QStringLiteral("600") : QStringLiteral("400")));
      const QString id = deck.bankId;
      connect(selectBtn, &QPushButton::clicked, this, [this, id]() {
        activeBankId_ = id;
        rebuildDynamicSections();
        emit deckSelected(id);
        close();
      });
      hl->addWidget(selectBtn, 1);

      if (deck.sandbox) {
        auto* badge = new QLabel(L("Sandbox", "沙盒"), rowWidget);
        badge->setStyleSheet(
            QStringLiteral("QLabel { background: %1; color: %2; border-radius: 4px; "
                           "padding: 1px 6px; font-size: 11px; font-weight: 600; }")
                .arg(ThemeManager::cssColor(pal.sandboxBg), pal.sandboxText.name()));
        hl->addWidget(badge);
      }

      auto* countLabel = new QLabel(wordsText(deck.wordCount), rowWidget);
      countLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(pal.textMuted.name()));
      hl->addWidget(countLabel);

      rowWidget->setStyleSheet(
          QStringLiteral("QFrame { background: %1; border-radius: 8px; } "
                         "QFrame:hover { background: %2; }")
              .arg(active ? pal.sel.name() : QStringLiteral("transparent"), pal.surfaceAlt.name()));
      customListLayout_->addWidget(rowWidget);
    }
  }
  applyThemeStyles();
  adjustSize();
}

void DeckPickerPopover::refreshTheme() {
  rebuildDynamicSections();
}

void DeckPickerPopover::applyThemeStyles() {
  const auto& pal = ThemeManager::instance().palette();
  if (auto* seg = card_->findChild<QFrame*>(QStringLiteral("deckTrackSeg"))) {
    seg->setStyleSheet(
        QStringLiteral("QFrame#deckTrackSeg { background: %1; border-radius: 8px; } "
                       "QFrame#deckTrackSeg QPushButton { background: transparent; border: none; "
                       "border-radius: 6px; color: %2; font-size: 12px; font-weight: 500; } "
                       "QFrame#deckTrackSeg QPushButton:checked { background: %3; color: %4; font-weight: 600; }")
            .arg(pal.pill.name(), pal.text2.name(), pal.navSelected.name(), pal.text.name()));
  }

  const QString chipStyle =
      QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                     "border-radius: %4px; font-size: 11px; padding: 2px 4px; } "
                     "QPushButton:checked { background: %5; color: %6; border-color: %7; font-weight: 600; }")
          .arg(pal.surfaceAlt.name(), pal.text2.name(), pal.border.name())
          .arg(tokens::kChipRadius)
          .arg(ThemeManager::cssColor(pal.accentSoft), pal.accentText.name(), pal.accent.name());
  for (auto* chip : schemeBtns_) {
    chip->setStyleSheet(chipStyle);
  }

  layoutHintBanner_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 6px; "
                     "padding: 6px 8px; font-size: 11px; }")
          .arg(ThemeManager::cssColor(pal.reviewSoft), pal.reviewText.name()));

  const QString builtinId = builtinBankIdForTrack(track_);
  const bool builtinActive = activeBankId_.isEmpty() || activeBankId_ == builtinId;
  builtinRowBtn_->setStyleSheet(
      QStringLiteral("QPushButton { text-align: left; padding: 6px 10px; border-radius: 8px; "
                     "background: %1; color: %2; border: 1px solid %3; font-size: 13px; font-weight: %4; } "
                     "QPushButton:hover { background: %5; }")
          .arg(builtinActive ? pal.sel.name() : pal.surfaceAlt.name(),
               builtinActive ? pal.accentText.name() : pal.text.name(),
               builtinActive ? pal.accent.name() : pal.border.name(),
               builtinActive ? QStringLiteral("600") : QStringLiteral("500"),
               pal.sel.name()));

  customHeaderLabel_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 11px; font-weight: 600; padding-top: 2px; }")
          .arg(pal.textMuted.name()));

  if (auto* div = card_->findChild<QFrame*>(QStringLiteral("deckPopoverDivider"))) {
    div->setStyleSheet(QStringLiteral("color: %1;").arg(pal.hair.name()));
  }

  manageBtn_->setStyleSheet(
      QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                     "border-radius: %4px; font-size: 12px; font-weight: 600; } "
                     "QPushButton:hover { background: %5; }")
          .arg(pal.surfaceAlt.name(), pal.accentText.name(), pal.border.name())
          .arg(tokens::kControlRadius)
          .arg(pal.sel.name()));
  update();
}

} // namespace weakkey::ui
