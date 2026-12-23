#include "ui/widgets/deck_picker_popover.hpp"

#include "core/generated_code_packs.hpp"
#include "core/pinyin_tables.hpp"
#include "core/word_bank.hpp"
#include "core/zh_word_bank.hpp"
#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QEnterEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <utility>

namespace weakkey::ui {

namespace {

constexpr std::array<v3::SchemeId, 6> kZhSchemes = {
    v3::SchemeId::Quanpin,
    v3::SchemeId::Xiaohe,
    v3::SchemeId::Ziranma,
    v3::SchemeId::Microsoft,
    v3::SchemeId::Sogou,
    v3::SchemeId::Abc,
};

constexpr std::array<v3::SchemeId, 5> kCodeSchemes = {
    v3::SchemeId::CodeSymbols,
    v3::SchemeId::CodeCpp,
    v3::SchemeId::CodePython,
    v3::SchemeId::CodeJsts,
    v3::SchemeId::CodeJava,
};

constexpr std::array<v3::SchemeId, 2> kKeysSchemes = {v3::SchemeId::KeysRandom, v3::SchemeId::KeysSmooth};

QString zhSchemeChipName(v3::SchemeId scheme) {
  switch (scheme) {
    case v3::SchemeId::Quanpin: return L("Quanpin", "全拼");
    case v3::SchemeId::Xiaohe: return L("Xiaohe", "小鹤");
    case v3::SchemeId::Ziranma: return L("Ziranma", "自然码");
    case v3::SchemeId::Microsoft: return L("Microsoft", "微软");
    case v3::SchemeId::Sogou: return L("Sogou", "搜狗");
    case v3::SchemeId::Abc: return L("Smart ABC", "智能ABC");
    default: return schemeLabel(scheme);
  }
}

QString codeSchemeChipName(v3::SchemeId scheme) {
  switch (scheme) {
    case v3::SchemeId::CodeSymbols: return L("Symbols", "高频符号");
    case v3::SchemeId::CodeCpp: return QStringLiteral("C/C++");
    case v3::SchemeId::CodePython: return QStringLiteral("Python");
    case v3::SchemeId::CodeJsts: return QStringLiteral("JS/TS");
    case v3::SchemeId::CodeJava: return QStringLiteral("Java");
    default: return schemeLabel(scheme);
  }
}

QString codeBuiltinTitle(v3::SchemeId scheme) {
  switch (scheme) {
    case v3::SchemeId::CodeSymbols: return L("High-Frequency Symbols", "高频编程符号");
    case v3::SchemeId::CodeCpp: return L("C/C++ Snippets", "C/C++ 常用片段");
    case v3::SchemeId::CodePython: return L("Python Snippets", "Python 常用片段");
    case v3::SchemeId::CodeJsts: return L("JS / TS Snippets", "JS / TS 常用片段");
    case v3::SchemeId::CodeJava: return L("Java Snippets", "Java 常用片段");
    default: return L("Code Pack", "编程内置语料");
  }
}

QString builtinBankIdForTrack(v3::Track track) {
  if (track == v3::Track::Code) return QStringLiteral("builtin:code");
  return v3::capabilities(track).isChinese ? QStringLiteral("builtin:zh") : QStringLiteral("builtin:en");
}

int builtinEntryCountForTrack(v3::Track track, v3::SchemeId scheme) {
  if (track == v3::Track::Code) {
    const auto pack = core::codePack(v3::toString(scheme));
    return static_cast<int>(pack.size());
  }
  if (v3::capabilities(track).isChinese) {
    return static_cast<int>(core::ZhWordBank::instance().entries().size());
  }
  return static_cast<int>(core::WordBank::instance().words().size());
}

QString formatSnippetCount(int count) {
  return L("%1 lines", "%1 条").arg(count);
}

class PopoverCardWidget final : public QWidget {
 public:
  explicit PopoverCardWidget(QWidget* parent = nullptr) : QWidget(parent) {}

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setBrush(pal.surface);
    p.setPen(QPen(pal.borderStrong, 1.0));
    p.drawRoundedRect(r, tokens::kCardRadius, tokens::kCardRadius);
  }
};

} // namespace

class DeckRowWidget final : public QWidget {
 public:
  explicit DeckRowWidget(QWidget* parent = nullptr) : QWidget(parent) {
    setFixedHeight(32);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setMouseTracking(true);
  }

  void configure(const QString& title, const QString& countText, bool active, bool sandbox,
                 std::function<void()> onClick) {
    title_ = title;
    countText_ = countText;
    active_ = active;
    sandbox_ = sandbox;
    onClick_ = std::move(onClick);
    update();
  }

 protected:
  void enterEvent(QEnterEvent* event) override {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
  }

  void leaveEvent(QEvent* event) override {
    hovered_ = false;
    pressed_ = false;
    update();
    QWidget::leaveEvent(event);
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      pressed_ = true;
      update();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton && pressed_) {
      pressed_ = false;
      const bool inside = rect().contains(event->pos());
      update();
      if (inside && onClick_) onClick_();
      event->accept();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

  void paintEvent(QPaintEvent* /*event*/) override {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg(Qt::transparent);
    if (active_) {
      bg = pal.pill;
    } else if (hovered_ || pressed_) {
      bg = pal.surfaceAlt;
    }

    if (bg.alpha() > 0) {
      p.setBrush(bg);
      p.setPen(Qt::NoPen);
      p.drawRoundedRect(r, 7.0, 7.0);
    }

    constexpr int kPadX = 10;
    int rightEdge = width() - kPadX;

    // Subtle right-side brand-orange checkmark when active (keeps title flush left with section header)
    if (active_) {
      const qreal cx = rightEdge - 6.0;
      const qreal cy = height() * 0.5;
      QPainterPath check;
      check.moveTo(cx - 4.0, cy + 0.2);
      check.lineTo(cx - 1.2, cy + 3.1);
      check.lineTo(cx + 4.3, cy - 2.9);
      QPen pen(pal.accent, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
      p.setPen(pen);
      p.setBrush(Qt::NoBrush);
      p.drawPath(check);
      rightEdge -= 18;
    }

    // Right-aligned monospace count
    if (!countText_.isEmpty()) {
      const QFont monoFont = ThemeManager::monoFont(11);
      p.setFont(monoFont);
      const QFontMetricsF mfm(monoFont);
      const int cw = static_cast<int>(std::ceil(mfm.horizontalAdvance(countText_))) + 2;
      const QRectF countRect(rightEdge - cw, 0, cw, height());
      p.setPen(pal.textMuted);
      p.drawText(countRect, Qt::AlignRight | Qt::AlignVCenter, countText_);
      rightEdge -= cw + 8;
    }

    // Soft neutral sandbox badge ("独立统计")
    if (sandbox_) {
      const QString badgeText = L("Isolated", "独立统计");
      QFont bf = font();
      bf.setPixelSize(10);
      bf.setWeight(QFont::Medium);
      p.setFont(bf);
      const QFontMetricsF bfm(bf);
      const int bw = static_cast<int>(std::ceil(bfm.horizontalAdvance(badgeText))) + 10;
      const int bh = 16;
      const QRectF badgeRect(rightEdge - bw, (height() - bh) * 0.5, bw, bh);
      p.setPen(Qt::NoPen);
      p.setBrush(active_ ? pal.surface : pal.pill);
      p.drawRoundedRect(badgeRect, 4.0, 4.0);
      p.setPen(pal.textMuted);
      p.drawText(badgeRect, Qt::AlignCenter, badgeText);
      rightEdge -= bw + 6;
    }

    // Primary title flush left with section header
    const int titleLeft = kPadX;
    const int titleWidth = std::max(24, rightEdge - titleLeft);
    QFont tf = font();
    tf.setPixelSize(12);
    tf.setWeight(active_ ? QFont::DemiBold : QFont::Normal);
    p.setFont(tf);
    const QFontMetricsF tfm(tf);
    const QString elided = tfm.elidedText(title_, Qt::ElideRight, titleWidth);
    p.setPen(pal.text);
    p.drawText(QRectF(titleLeft, 0, titleWidth, height()), Qt::AlignLeft | Qt::AlignVCenter, elided);
  }

 private:
  QString title_;
  QString countText_;
  bool active_ = false;
  bool sandbox_ = false;
  bool hovered_ = false;
  bool pressed_ = false;
  std::function<void()> onClick_;
};

DeckPickerPopover::DeckPickerPopover(QWidget* parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
  setAttribute(Qt::WA_TranslucentBackground, true);
#ifdef Q_OS_WIN
  constexpr int kShadowPad = 0;
#else
  constexpr int kShadowPad = 12;
#endif
  setFixedWidth(tokens::kDeckPopoverWidth + kShadowPad * 2);
  setupUi();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &DeckPickerPopover::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &DeckPickerPopover::retranslateUi);
  retranslateUi();
  refreshTheme();
}

void DeckPickerPopover::setupUi() {
#ifdef Q_OS_WIN
  constexpr int kShadowPad = 0;
#else
  constexpr int kShadowPad = 12;
#endif
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(kShadowPad, kShadowPad, kShadowPad, kShadowPad);
  outer->setSpacing(0);

  card_ = new PopoverCardWidget(this);
  card_->setObjectName(QStringLiteral("deckPopoverCard"));
#ifndef Q_OS_WIN
  auto* shadow = new QGraphicsDropShadowEffect(card_);
  shadow->setBlurRadius(22);
  shadow->setOffset(0, 6);
  shadow->setColor(QColor(0, 0, 0, 34));
  card_->setGraphicsEffect(shadow);
#endif

  auto* root = new QVBoxLayout(card_);
  root->setContentsMargins(10, 10, 10, 8);
  root->setSpacing(6);
  root->setSizeConstraint(QLayout::SetMinimumSize);

  // 1) Top mode switcher: English | Chinese | Code | Letter groups (matches navSeg 1:1)
  auto* segFrame = new QFrame(card_);
  segFrame->setObjectName(QStringLiteral("deckTrackSeg"));
  segFrame->setFixedHeight(tokens::kControlHeight);
  segFrame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  auto* segLayout = new QHBoxLayout(segFrame);
  segLayout->setContentsMargins(2, 2, 2, 2);
  segLayout->setSpacing(2);
  for (int i = 0; i < 4; ++i) {
    auto* btn = new QPushButton(segFrame);
    btn->setCheckable(true);
    btn->setAutoDefault(false);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(btn, &QPushButton::clicked, this, [this, i]() {
      v3::Track targetTrack = v3::Track::En;
      if (i == 0) {
        targetTrack = v3::Track::En;
      } else if (i == 1) {
        targetTrack = v3::capabilities(track_).isChinese ? track_ : v3::Track::ZhQuanpin;
      } else {
        targetTrack = i == 2 ? v3::Track::Code : v3::Track::Keys;
      }
      if (track_ == targetTrack) {
        updateTrackSelection();
        return;
      }
      track_ = targetTrack;
      if (track_ == v3::Track::En) {
        scheme_ = v3::SchemeId::None;
      } else if (track_ == v3::Track::ZhQuanpin) {
        scheme_ = v3::SchemeId::Quanpin;
      } else if (track_ == v3::Track::ZhShuangpin && !v3::isShuangpinScheme(scheme_)) {
        scheme_ = v3::SchemeId::Xiaohe;
      } else if (!v3::isValidTrackScheme(track_, scheme_)) {
        scheme_ = v3::defaultSchemeForTrack(track_);
      }
      updateTrackSelection();
      updateSchemeSelection();
      rebuildDynamicSections();
      emit trackSelected(track_);
    });
    segLayout->addWidget(btn, 1);
    modeBtns_[static_cast<std::size_t>(i)] = btn;
  }
  root->addWidget(segFrame);

  // 2a) Chinese input scheme chips: 2 rows (3 + 3)
  zhSchemeSection_ = new QWidget(card_);
  auto* zhLayout = new QVBoxLayout(zhSchemeSection_);
  zhLayout->setContentsMargins(0, 0, 0, 0);
  zhLayout->setSpacing(6);

  auto* zhGrid = new QGridLayout();
  zhGrid->setContentsMargins(0, 0, 0, 0);
  zhGrid->setHorizontalSpacing(6);
  zhGrid->setVerticalSpacing(6);
  for (std::size_t i = 0; i < kZhSchemes.size(); ++i) {
    auto* chip = new QPushButton(zhSchemeSection_);
    chip->setCheckable(true);
    chip->setAutoDefault(false);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFixedHeight(26);
    const v3::SchemeId sc = kZhSchemes[i];
    connect(chip, &QPushButton::clicked, this, [this, sc]() {
      if (sc == v3::SchemeId::Quanpin) {
        if (track_ == v3::Track::ZhQuanpin && scheme_ == v3::SchemeId::Quanpin) {
          updateSchemeSelection();
          return;
        }
        track_ = v3::Track::ZhQuanpin;
        scheme_ = v3::SchemeId::Quanpin;
        updateTrackSelection();
        updateSchemeSelection();
        rebuildDynamicSections();
        emit trackSelected(v3::Track::ZhQuanpin);
      } else {
        if (track_ == v3::Track::ZhShuangpin && scheme_ == sc) {
          updateSchemeSelection();
          return;
        }
        track_ = v3::Track::ZhShuangpin;
        scheme_ = sc;
        updateTrackSelection();
        updateSchemeSelection();
        rebuildDynamicSections();
        emit schemeSelected(sc);
      }
    });
    zhGrid->addWidget(chip, static_cast<int>(i / 3), static_cast<int>(i % 3));
    zhSchemeBtns_[i] = chip;
  }
  for (int col = 0; col < 3; ++col) zhGrid->setColumnStretch(col, 1);
  zhLayout->addLayout(zhGrid);

  layoutHintBanner_ = new QLabel(zhSchemeSection_);
  layoutHintBanner_->setWordWrap(true);
  layoutHintBanner_->setTextFormat(Qt::PlainText);
  layoutHintBanner_->hide();
  zhLayout->addWidget(layoutHintBanner_);
  root->addWidget(zhSchemeSection_);

  // 2b) Code language pack chips: 2 rows (3 + 2)
  codeSchemeSection_ = new QWidget(card_);
  auto* codeGrid = new QGridLayout(codeSchemeSection_);
  codeGrid->setContentsMargins(0, 0, 0, 0);
  codeGrid->setHorizontalSpacing(6);
  codeGrid->setVerticalSpacing(6);
  for (std::size_t i = 0; i < kCodeSchemes.size(); ++i) {
    auto* chip = new QPushButton(codeSchemeSection_);
    chip->setCheckable(true);
    chip->setAutoDefault(false);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFixedHeight(26);
    const v3::SchemeId sc = kCodeSchemes[i];
    connect(chip, &QPushButton::clicked, this, [this, sc]() {
      if (track_ == v3::Track::Code && scheme_ == sc) {
        updateSchemeSelection();
        return;
      }
      track_ = v3::Track::Code;
      scheme_ = sc;
      updateTrackSelection();
      updateSchemeSelection();
      rebuildDynamicSections();
      emit schemeSelected(sc);
    });
    codeGrid->addWidget(chip, static_cast<int>(i / 3), static_cast<int>(i % 3));
    codeSchemeBtns_[i] = chip;
  }
  for (int col = 0; col < 3; ++col) codeGrid->setColumnStretch(col, 1);
  root->addWidget(codeSchemeSection_);

  // 2c) Letter groups are generated, so this panel has two styles and no lexicons.
  keysSchemeSection_ = new QWidget(card_);
  auto* keysLayout = new QVBoxLayout(keysSchemeSection_);
  keysLayout->setContentsMargins(0, 0, 0, 0);
  keysLayout->setSpacing(6);
  auto* keysRow = new QHBoxLayout();
  keysRow->setSpacing(6);
  for (std::size_t i = 0; i < kKeysSchemes.size(); ++i) {
    auto* chip = new QPushButton(keysSchemeSection_);
    chip->setCheckable(true);
    chip->setAutoDefault(false);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setFixedHeight(26);
    const v3::SchemeId sc = kKeysSchemes[i];
    connect(chip, &QPushButton::clicked, this, [this, sc]() {
      if (track_ == v3::Track::Keys && scheme_ == sc) {
        updateSchemeSelection();
        return;
      }
      track_ = v3::Track::Keys;
      scheme_ = sc;
      updateTrackSelection();
      updateSchemeSelection();
      rebuildDynamicSections();
      emit schemeSelected(sc);
    });
    keysRow->addWidget(chip, 1);
    keysSchemeBtns_[i] = chip;
  }
  keysLayout->addLayout(keysRow);
  keysNoteLabel_ = new QLabel(keysSchemeSection_);
  keysNoteLabel_->setWordWrap(true);
  keysNoteLabel_->setTextFormat(Qt::PlainText);
  keysNoteLabel_->setFixedWidth(tokens::kDeckPopoverWidth - 20);
  keysLayout->addWidget(keysNoteLabel_);
  root->addWidget(keysSchemeSection_);

  // 3) Built-in deck group
  builtinHeaderLabel_ = new QLabel(card_);
  root->addWidget(builtinHeaderLabel_);

  builtinRow_ = new DeckRowWidget(card_);
  root->addWidget(builtinRow_);

  // 4) Custom word banks group
  customHeaderLabel_ = new QLabel(card_);
  root->addWidget(customHeaderLabel_);

  customScroll_ = new QScrollArea(card_);
  customScroll_->setWidgetResizable(true);
  customScroll_->setFrameShape(QFrame::NoFrame);
  customScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  customScroll_->setMaximumHeight(148);
  customScroll_->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));

  customListContainer_ = new QWidget(customScroll_);
  customListContainer_->setStyleSheet(QStringLiteral("background: transparent;"));
  customListLayout_ = new QVBoxLayout(customListContainer_);
  customListLayout_->setContentsMargins(0, 0, 0, 0);
  customListLayout_->setSpacing(3);
  customScroll_->setWidget(customListContainer_);
  root->addWidget(customScroll_);

  // 5) Clean footer action bar
  auto* divider = new QFrame(card_);
  divider->setFrameShape(QFrame::HLine);
  divider->setFixedHeight(1);
  divider->setObjectName(QStringLiteral("deckPopoverDivider"));
  root->addWidget(divider);

  manageBtn_ = new QPushButton(card_);
  manageBtn_->setAutoDefault(false);
  manageBtn_->setCursor(Qt::PointingHandCursor);
  manageBtn_->setFixedHeight(28);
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
#ifdef Q_OS_WIN
  constexpr int kShadowPad = 0;
#else
  constexpr int kShadowPad = 12;
#endif
  if (!anchor) {
    show();
    return;
  }
  adjustSize();
  QPoint pos = anchor->mapToGlobal(QPoint(-kShadowPad, anchor->height() + 6 - kShadowPad));
  QScreen* scr = anchor->screen();
  if (!scr) scr = QGuiApplication::primaryScreen();
  if (scr) {
    const QRect avail = scr->availableGeometry();
    if (pos.x() + width() > avail.right() - 4) {
      pos.setX(std::max(avail.left() + 4, avail.right() - width() - 4));
    }
    if (pos.y() + height() > avail.bottom() - 4) {
      pos.setY(std::max(avail.top() + 4,
                        anchor->mapToGlobal(QPoint(0, 0)).y() - height() - 6 + kShadowPad));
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

void DeckPickerPopover::retranslateUi() {
  modeBtns_[0]->setText(L("English", "英文"));
  modeBtns_[1]->setText(L("Chinese", "中文"));
  modeBtns_[2]->setText(L("Code", "编程"));
  modeBtns_[3]->setText(L("Letters", "字母组"));

  for (std::size_t i = 0; i < kZhSchemes.size(); ++i) {
    zhSchemeBtns_[i]->setText(zhSchemeChipName(kZhSchemes[i]));
  }
  for (std::size_t i = 0; i < kCodeSchemes.size(); ++i) {
    codeSchemeBtns_[i]->setText(codeSchemeChipName(kCodeSchemes[i]));
  }

  for (std::size_t i = 0; i < kKeysSchemes.size(); ++i) keysSchemeBtns_[i]->setText(schemeLabel(kKeysSchemes[i]));

  builtinHeaderLabel_->setText(L("Built-in Lexicon", "内置词库"));
  customHeaderLabel_->setText(L("My Lexicons", "我的词库"));
  manageBtn_->setText(L("Manage Lexicons…", "管理词库…"));

  updateSchemeSelection();
  rebuildDynamicSections();
}

void DeckPickerPopover::updateTrackSelection() {
  const bool isZh = v3::capabilities(track_).isChinese;
  const bool isCode = track_ == v3::Track::Code;
  modeBtns_[0]->setChecked(track_ == v3::Track::En);
  modeBtns_[1]->setChecked(isZh);
  modeBtns_[2]->setChecked(isCode);
  const bool isKeys = track_ == v3::Track::Keys;
  modeBtns_[3]->setChecked(isKeys);

  zhSchemeSection_->setVisible(isZh);
  codeSchemeSection_->setVisible(isCode);
  keysSchemeSection_->setVisible(isKeys);
  for (QWidget* w : {static_cast<QWidget*>(builtinHeaderLabel_), static_cast<QWidget*>(builtinRow_),
                     static_cast<QWidget*>(customHeaderLabel_), static_cast<QWidget*>(customScroll_),
                     static_cast<QWidget*>(manageBtn_)}) w->setVisible(!isKeys);
  if (auto* div = card_->findChild<QFrame*>(QStringLiteral("deckPopoverDivider"))) div->setVisible(!isKeys);
}

void DeckPickerPopover::updateSchemeSelection() {
  const bool isZh = v3::capabilities(track_).isChinese;
  const bool isCode = track_ == v3::Track::Code;

  for (std::size_t i = 0; i < kZhSchemes.size(); ++i) {
    const v3::SchemeId sc = kZhSchemes[i];
    bool checked = false;
    if (isZh) {
      if (sc == v3::SchemeId::Quanpin) {
        checked = (track_ == v3::Track::ZhQuanpin);
      } else {
        checked = (track_ == v3::Track::ZhShuangpin && scheme_ == sc);
      }
    }
    zhSchemeBtns_[i]->setChecked(checked);
  }

  for (std::size_t i = 0; i < kCodeSchemes.size(); ++i) {
    codeSchemeBtns_[i]->setChecked(isCode && scheme_ == kCodeSchemes[i]);
  }
  for (std::size_t i = 0; i < kKeysSchemes.size(); ++i) {
    keysSchemeBtns_[i]->setChecked(track_ == v3::Track::Keys && scheme_ == kKeysSchemes[i]);
  }
  keysNoteLabel_->setText(scheme_ == v3::SchemeId::KeysSmooth
      ? L("Built from letter sequences that are common in English, so they flow. Focus keys come up more.",
          "按英文里常见的字母连接拼成，更顺手，重点键加量。")
      : L("Groups of 4–5 random letters. All 26 keys take turns and focus keys come up more. "
          "With no familiar spelling to lean on, every key counts.",
          "每串 4～5 个随机字母，26 个键轮流出现，重点键加量。没有熟悉的拼法可依靠，专练单个键。"));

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
  const bool isCode = track_ == v3::Track::Code;
  const QString builtinId = builtinBankIdForTrack(track_);
  const int entryCount = builtinEntryCountForTrack(track_, scheme_);

  builtinHeaderLabel_->setText(
      isCode ? L("Built-in Corpus", "内置语料") : L("Built-in Lexicon", "内置词库"));

  const QString builtinTitle = isCode
      ? codeBuiltinTitle(scheme_)
      : (v3::capabilities(track_).isChinese ? L("Chinese Common Words", "中文常用词")
                                            : L("English Common Words", "英文常用词"));
  const QString builtinCount = isCode ? formatSnippetCount(entryCount) : wordsText(entryCount);

  // Clear custom rows immediately so no stale QLabel paints at (0,0) before deferred deletion.
  while (QLayoutItem* item = customListLayout_->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete item;
  }

  const QString wantLang = isCode
      ? QStringLiteral("code")
      : (v3::capabilities(track_).isChinese ? QStringLiteral("zh") : QStringLiteral("en"));
  std::vector<DeckItem> filtered;
  bool customMatchesActive = false;
  for (const auto& d : customDecks_) {
    if (isCode) {
      if (d.lang == QStringLiteral("code")) {
        filtered.push_back(d);
        if (d.bankId == activeBankId_) customMatchesActive = true;
      }
    } else if (d.lang.isEmpty() || d.lang == wantLang) {
      filtered.push_back(d);
      if (d.bankId == activeBankId_) customMatchesActive = true;
    }
  }
  const bool builtinActive = isCode || !customMatchesActive;

  builtinRow_->configure(builtinTitle, builtinCount, builtinActive, false, [this, builtinId]() {
    activeBankId_ = builtinId;
    rebuildDynamicSections();
    emit deckSelected(builtinId);
    close();
  });

  if (filtered.empty()) {
    auto* emptyLabel = new QLabel(
        isCode
            ? L("For your own code, switch the mode to Paste Code.",
                "练自己的代码：顶部模式切到「粘贴代码」")
            : L("No custom lexicons yet.", "暂无自定义词库"),
        customListContainer_);
    emptyLabel->setWordWrap(true);
    emptyLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 11.5px; padding: 2px 10px;")
                                  .arg(pal.textMuted.name()));
    customListLayout_->addWidget(emptyLabel);
    if (customScroll_) customScroll_->setFixedHeight(24);
  } else {
    for (const auto& deck : filtered) {
      const bool active = deck.bankId == activeBankId_;
      const QString id = deck.bankId;
      auto* row = new DeckRowWidget(customListContainer_);
      row->configure(deck.name, wordsText(deck.wordCount), active, deck.sandbox, [this, id]() {
        activeBankId_ = id;
        rebuildDynamicSections();
        emit deckSelected(id);
        close();
      });
      customListLayout_->addWidget(row);
    }
    if (customScroll_) {
      const int contentH = static_cast<int>(filtered.size()) * 35 - 3;
      customScroll_->setFixedHeight(std::min(148, std::max(32, contentH)));
    }
  }

  applyThemeStyles();
#ifdef Q_OS_WIN
  constexpr int kShadowPad = 0;
#else
  constexpr int kShadowPad = 12;
#endif
  if (card_ && card_->layout()) {
    card_->layout()->activate();
    const int cardH = card_->sizeHint().height();
    card_->setFixedHeight(cardH);
    setFixedHeight(cardH + kShadowPad * 2);
  }
}

void DeckPickerPopover::refreshTheme() {
  rebuildDynamicSections();
}

void DeckPickerPopover::applyThemeStyles() {
  const auto& pal = ThemeManager::instance().palette();
#ifndef Q_OS_WIN
  if (auto* eff = qobject_cast<QGraphicsDropShadowEffect*>(card_->graphicsEffect())) {
    eff->setColor(pal.dark ? QColor(0, 0, 0, 128) : QColor(0, 0, 0, 34));
  }
#endif

  if (auto* seg = card_->findChild<QFrame*>(QStringLiteral("deckTrackSeg"))) {
    seg->setStyleSheet(
        QStringLiteral("QFrame#deckTrackSeg { background: %1; border: 1px solid %5; border-radius: 8px; } "
                       "QFrame#deckTrackSeg QPushButton { background: transparent; border: none; "
                       "border-radius: 6px; padding: 0px 6px; min-height: 0px; color: %2; font-size: 12px; font-weight: 500; } "
                       "QFrame#deckTrackSeg QPushButton:hover:!checked { color: %4; } "
                       "QFrame#deckTrackSeg QPushButton:checked { background: %3; color: %4; font-weight: 600; "
                       "border: 1px solid %5; }")
            .arg(pal.pill.name(), pal.textMuted.name(), pal.navSelected.name(), pal.text.name(), pal.border.name()));
  }

  const QString chipStyle =
      QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                     "border-radius: %4px; font-size: 12px; font-weight: 500; padding: 0px 6px; "
                     "min-height: 24px; max-height: 24px; } "  // + 1px borders = 26px
                     "QPushButton:hover { background: %8; border-color: %9; color: %10; } "
                     "QPushButton:checked { background: %5; color: %6; border-color: %7; font-weight: 600; }")
          .arg(pal.surface.name(), pal.text2.name(), pal.border.name())
          .arg(tokens::kChipRadius)
          .arg(pal.pill.name(), pal.text.name(), pal.borderStrong.name(),
               pal.surfaceAlt.name(), pal.borderStrong.name(), pal.text.name());
  for (auto* chip : zhSchemeBtns_) chip->setStyleSheet(chipStyle);
  for (auto* chip : codeSchemeBtns_) chip->setStyleSheet(chipStyle);
  for (auto* chip : keysSchemeBtns_) chip->setStyleSheet(chipStyle);
  keysNoteLabel_->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; padding: 2px 4px 4px 4px; }")
                                    .arg(pal.textMuted.name()));

  layoutHintBanner_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 6px; "
                     "padding: 6px 8px; font-size: 11px; }")
          .arg(ThemeManager::cssColor(pal.reviewSoft), pal.reviewText.name()));

  const QString headerStyle =
      QStringLiteral("QLabel { color: %1; font-size: 11px; font-weight: 600; padding: 4px 10px 0 10px; }")
          .arg(pal.textMuted.name());
  builtinHeaderLabel_->setStyleSheet(headerStyle);
  customHeaderLabel_->setStyleSheet(headerStyle);

  if (auto* div = card_->findChild<QFrame*>(QStringLiteral("deckPopoverDivider"))) {
    div->setStyleSheet(QStringLiteral("QFrame#deckPopoverDivider { background: %1; border: none; }")
                           .arg(pal.hair.name()));
  }

  manageBtn_->setStyleSheet(
      QStringLiteral("QPushButton { background: transparent; color: %1; border: none; "
                     "border-radius: %2px; font-size: 12px; font-weight: 500; padding: 4px 8px; } "
                     "QPushButton:hover { background: %3; color: %4; }")
          .arg(pal.text2.name())
          .arg(tokens::kControlRadius)
          .arg(pal.surfaceAlt.name(), pal.text.name()));

  card_->update();
  update();
}

} // namespace weakkey::ui
