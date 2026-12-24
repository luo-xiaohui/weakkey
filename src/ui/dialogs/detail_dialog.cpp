#include "ui/dialogs/detail_dialog.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/mini_sparkline.hpp"

#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLayoutItem>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QStyle>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace weakkey::ui {

namespace {

constexpr std::size_t kManualFocusCapacity = 4;
constexpr int kEvictionNoticeMs = 5000;

QString htmlEsc(const QString& s) {
  return s.toHtmlEscaped();
}

QString formatSignedMs(double v) {
  const double rounded = std::round(v);
  if (rounded >= 0.0) {
    return QStringLiteral("+%1 ms").arg(static_cast<int>(rounded));
  }
  return QStringLiteral("−%1 ms").arg(static_cast<int>(std::abs(rounded)));
}

void applyVariant(QPushButton* btn, const QString& variant) {
  btn->setProperty("variant", variant);
  if (QStyle* st = btn->style()) {
    st->unpolish(btn);
    st->polish(btn);
  }
}

QString shuangpinHintStateLabel(int level) {
  switch (std::clamp(level, 0, 3)) {
    case 0: return L("Always shown", "常显");
    case 1: return L("0.4s delay", "延迟 0.4 秒");
    case 2: return L("0.8s delay", "延迟 0.8 秒");
    default: return L("Hidden", "隐藏");
  }
}

enum class UnifiedBadgeTone { None, Practicing, PendingVerify, Mastered };

struct BadgeSpec {
  UnifiedBadgeTone tone = UnifiedBadgeTone::None;
  QString text;
};

BadgeSpec badgeForFocusState(core::FocusState st) {
  switch (st) {
    case core::FocusState::Active:
      return {UnifiedBadgeTone::Practicing, L("Practicing", "练习中")};
    case core::FocusState::Rest:
      return {UnifiedBadgeTone::PendingVerify, L("Pending verify", "待复测")};
    case core::FocusState::Done:
      return {UnifiedBadgeTone::Mastered, L("Mastered", "已攻克")};
    case core::FocusState::Past:
      return {};
  }
  return {};
}

BadgeSpec badgeForCapsule(const core::FocusCapsuleVM& cap) {
  if (cap.flags.stale) {
    return {};
  }
  if (cap.flags.resting) {
    return {UnifiedBadgeTone::PendingVerify, L("Pending verify", "待复测")};
  }
  switch (cap.phase) {
    case core::Phase::Done:
      return {UnifiedBadgeTone::Mastered, L("Mastered", "已攻克")};
    case core::Phase::PendingVerify:
    case core::Phase::ReviewDue:
      return {UnifiedBadgeTone::PendingVerify, L("Pending verify", "待复测")};
    case core::Phase::Active:
    case core::Phase::Relapsed:
      return {UnifiedBadgeTone::Practicing, L("Practicing", "练习中")};
  }
  return {};
}

void applyUnifiedStateBadge(QLabel* label, const BadgeSpec& spec, const ThemePalette& pal) {
  if (!label) return;
  if (spec.tone == UnifiedBadgeTone::None || spec.text.isEmpty()) {
    label->hide();
    return;
  }
  QColor bg;
  QColor fg;
  switch (spec.tone) {
    case UnifiedBadgeTone::Practicing:
      bg = ThemeManager::blendOver(pal.accentSoft, pal.surface);
      fg = pal.text;
      break;
    case UnifiedBadgeTone::PendingVerify:
      bg = ThemeManager::blendOver(pal.focusSoft, pal.surface);
      fg = pal.focus;
      break;
    case UnifiedBadgeTone::Mastered:
      bg = ThemeManager::blendOver(pal.okSoft, pal.surface);
      fg = pal.ok;
      break;
    case UnifiedBadgeTone::None:
      label->hide();
      return;
  }
  label->setText(spec.text);
  label->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; border-radius: 10px; "
                     "padding: 2px 9px; font-size: 11px; font-weight: 600; }")
          .arg(bg.name(), fg.name()));
  label->show();
}

} // namespace

DetailDialog::DetailDialog(bool isLetter,
                           const QString& key,
                           const QStringList& nearbyKeys,
                           const std::vector<core::SessionRecord>& sessions,
                           const core::AggregateStats& agg,
                           const core::ImpactModel& impact,
                           const core::AppSettings& settings,
                           FocusMap globalFocus,
                           QWidget* parent)
    : QDialog(parent),
      isLetter_(isLetter),
      currentKey_(key),
      nearbyKeys_(nearbyKeys),
      sessions_(sessions),
      agg_(agg),
      impact_(impact),
      settings_(settings),
      globalFocus_(std::move(globalFocus)) {
  setupUi();
  refreshNearby();
  refreshTheme();

  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          &DetailDialog::refreshTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &DetailDialog::retranslateUi);
  retranslateUi();
}

void DetailDialog::setV3Context(const V3Context& ctx) {
  v3Ctx_ = ctx;
  loadKey();
}

void DetailDialog::retranslateUi() {
  backBtn_->setText(L("← Back", "← 返回"));
  backBtn_->setToolTip(L("Previous item (%1 / Backspace / mouse back button)", "返回上一项（%1 / Backspace / 鼠标侧键）")
                           .arg(QKeySequence(QKeySequence::Back).toString(QKeySequence::NativeText)));
  resetFadeBtn_->setText(L("Restore always-on hint", "恢复常显提示"));
  closeBtn_->setText(L("Close", "关闭"));
  refreshNearby();
  loadKey();
}

void DetailDialog::setupUi() {
  // Cap the launch size to the usable screen height so 1366×768 @125% (≈574 px usable) never
  // pushes the footer off-screen.
  {
    QScreen* scr = parentWidget() ? parentWidget()->screen() : nullptr;
    if (scr == nullptr) scr = QGuiApplication::primaryScreen();
    const int availH = scr ? scr->availableGeometry().height() : 800;
    const int maxH = std::max(380, availH - 48);
    setMinimumSize(560, std::min(520, maxH));
    resize(680, std::min(640, maxH));
  }

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 16, 20, 16);
  root->setSpacing(10);

  // Header row with real rounded QLabel key box and status pill (zero RichText pseudo-capsules)
  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);

  backBtn_ = new QPushButton(this);
  backBtn_->setCursor(Qt::PointingHandCursor);
  backBtn_->setProperty("variant", QStringLiteral("ghost"));
  backBtn_->hide();
  headerRow->addWidget(backBtn_);

  keyBadgeLabel_ = new QLabel(this);
  keyBadgeLabel_->setObjectName(QStringLiteral("detailKeyBadge"));
  keyBadgeLabel_->setAlignment(Qt::AlignCenter);
  keyBadgeLabel_->setFont(ThemeManager::monoFont(20, QFont::Bold));
  headerRow->addWidget(keyBadgeLabel_);

  titleTextLabel_ = new QLabel(this);
  titleTextLabel_->setTextFormat(Qt::PlainText);
  headerRow->addWidget(titleTextLabel_);

  metaLabel_ = new QLabel(this);
  metaLabel_->setTextFormat(Qt::PlainText);
  headerRow->addWidget(metaLabel_);

  stateBadgeLabel_ = new QLabel(this);
  stateBadgeLabel_->setObjectName(QStringLiteral("detailStateBadge"));
  stateBadgeLabel_->setAlignment(Qt::AlignCenter);
  stateBadgeLabel_->hide();
  headerRow->addWidget(stateBadgeLabel_);

  headerRow->addStretch(1);

  focusToggleBtn_ = new QPushButton(this);
  focusToggleBtn_->setCursor(Qt::PointingHandCursor);
  headerRow->addWidget(focusToggleBtn_);

  resetFadeBtn_ = new QPushButton(this);
  resetFadeBtn_->setObjectName(QStringLiteral("resetShuangpinFadeBtn"));
  resetFadeBtn_->setCursor(Qt::PointingHandCursor);
  resetFadeBtn_->setProperty("variant", QStringLiteral("ghost"));
  resetFadeBtn_->hide();
  headerRow->addWidget(resetFadeBtn_);

  closeBtn_ = new QPushButton(this);
  closeBtn_->setAutoDefault(false);
  closeBtn_->setCursor(Qt::PointingHandCursor);
  headerRow->addWidget(closeBtn_);
  root->addLayout(headerRow);

  evictionNotice_ = new QLabel(this);
  evictionNotice_->setTextFormat(Qt::PlainText);
  evictionNotice_->setWordWrap(true);
  evictionNotice_->hide();
  root->addWidget(evictionNotice_);

  evictionTimer_ = new QTimer(this);
  evictionTimer_->setSingleShot(true);
  connect(evictionTimer_, &QTimer::timeout, evictionNotice_, &QWidget::hide);

  // Nearby quick-switch chips
  nearbyContainer_ = new QWidget(this);
  nearbyLayout_ = new QHBoxLayout(nearbyContainer_);
  nearbyLayout_->setSpacing(6);
  nearbyLayout_->setContentsMargins(0, 0, 0, 0);
  root->addWidget(nearbyContainer_);

  // Summary metrics bar
  summaryLabel_ = new QLabel(this);
  summaryLabel_->setTextFormat(Qt::RichText);
  summaryLabel_->setWordWrap(true);
  root->addWidget(summaryLabel_);

  // Two sparklines side-by-side
  auto* sparkRow = new QHBoxLayout();
  sparkRow->setSpacing(12);
  latSpark_ = new MiniSparklineWidget(this);
  errSpark_ = new MiniSparklineWidget(this);
  latSpark_->setMinimumHeight(104);
  errSpark_->setMinimumHeight(104);
  sparkRow->addWidget(latSpark_, 1);
  sparkRow->addWidget(errSpark_, 1);
  root->addLayout(sparkRow);

  // Breakdown browser
  detailsBrowser_ = new QTextBrowser(this);
  detailsBrowser_->setOpenLinks(false);
  detailsBrowser_->setFrameShape(QFrame::NoFrame);
  root->addWidget(detailsBrowser_, 1);

  connect(closeBtn_, &QPushButton::clicked, this, &QDialog::accept);
  connect(backBtn_, &QPushButton::clicked, this, [this]() { goBack(); });
  connect(resetFadeBtn_, &QPushButton::clicked, this, [this]() {
    if (!v3Ctx_ || v3Ctx_->shuangpinSlotKey.isEmpty()) return;
    v3Ctx_->shuangpinFadeLevel = 0;
    emit resetShuangpinFadeRequested(v3Ctx_->shuangpinSlotKey);
    loadKey();
  });

  // Back-stack shortcuts: Backspace, Alt+← and the platform "Back" (⌘[ on macOS, Alt+← on Windows).
  const QKeySequence backSeqs[] = {QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::ALT | Qt::Key_Left),
                                   QKeySequence(QKeySequence::Back),
                                   QKeySequence(Qt::CTRL | Qt::Key_BracketLeft)};
  QList<QKeySequence> seen;
  for (const QKeySequence& seq : backSeqs) {
    if (seq.isEmpty() || seen.contains(seq)) {
      continue;
    }
    seen.push_back(seq);
    auto* sc = new QShortcut(seq, this);
    sc->setContext(Qt::WindowShortcut);
    connect(sc, &QShortcut::activated, this, [this]() { goBack(); });
  }
  // Mouse side "back" button over the rich-text area (QTextBrowser would swallow it).
  detailsBrowser_->viewport()->installEventFilter(this);
  connect(focusToggleBtn_, &QPushButton::clicked, this, [this]() {
    evictionNotice_->hide();
    const core::ScopeKey scope = v3Ctx_
                                     ? v3Ctx_->scope
                                     : core::ScopeKey{settings_.layout, settings_.track, settings_.schemeId, {}};
    const core::Mode focusMode = isLetter_ ? core::Mode::Letter : core::Mode::Bigram;
    const std::string keyStd = currentKey_.toStdString();
    if (!core::validFocus(scope.track, focusMode, keyStd)) return;
    auto& manualList = settings_.manualFor(scope, focusMode);
    auto it = std::find(manualList.begin(), manualList.end(), keyStd);
    if (it != manualList.end()) {
      manualList.erase(it);
    } else {
      manualList.push_back(keyStd);
      if (manualList.size() > kManualFocusCapacity) {
        evictionNotice_->setText(L("Pinned — the oldest pin “%1” was removed", "已加入专练，已自动移出最早的「%1」")
                                     .arg(QString::fromStdString(manualList.front())));
        manualList.erase(manualList.begin());
        evictionNotice_->show();
        evictionTimer_->start(kEvictionNoticeMs);
      }
    }
    emit toggleManualFocusRequested(isLetter_, currentKey_);
    refreshFocusButton();
  });

  connect(detailsBrowser_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
    const QString scheme = url.scheme();
    const QString targetKey = url.path();
    if (targetKey.isEmpty()) {
      return;
    }
    if (scheme == QStringLiteral("bigram")) {
      navigateTo({false, targetKey, {}});
    } else if (scheme == QStringLiteral("letter")) {
      navigateTo({true, targetKey, {}});
    }
  });
}

bool DetailDialog::goBack() {
  if (history_.empty()) {
    return false;
  }
  NavEntry previous = std::move(history_.back());
  history_.pop_back();
  showEntry(std::move(previous));
  return true;
}

bool DetailDialog::eventFilter(QObject* watched, QEvent* event) {
  if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) &&
      static_cast<QMouseEvent*>(event)->button() == Qt::BackButton) {
    if (event->type() == QEvent::MouseButtonPress) {
      goBack();
    }
    return true;
  }
  return QDialog::eventFilter(watched, event);
}

void DetailDialog::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::BackButton) {
    goBack();
    event->accept();
    return;
  }
  QDialog::mousePressEvent(event);
}

void DetailDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  keyBadgeLabel_->setStyleSheet(
      QStringLiteral("QLabel#detailKeyBadge { background: %1; color: %2; border: 1px solid %3; "
                     "border-radius: 8px; padding: 3px 10px; }")
          .arg(pal.surfaceAlt.name(), pal.text.name(), pal.border.name()));
  titleTextLabel_->setStyleSheet(
      QStringLiteral("QLabel { font-size: 16px; font-weight: 600; color: %1; }").arg(pal.text.name()));
  metaLabel_->setStyleSheet(
      QStringLiteral("QLabel { font-size: 12px; color: %1; }").arg(pal.textMuted.name()));
  summaryLabel_->setStyleSheet(
      QStringLiteral("background: %1; border: 1px solid %2; border-radius: 10px; padding: 10px 14px;")
          .arg(pal.surfaceAlt.name(), pal.border.name()));
  detailsBrowser_->setStyleSheet(
      QStringLiteral("QTextBrowser { background: %1; border: 1px solid %2; border-radius: 10px; padding: 10px; }")
          .arg(pal.surface.name(), pal.border.name()));
  evictionNotice_->setStyleSheet(
      QStringLiteral("background: %1; color: %2; border-radius: 8px; padding: 7px 12px; font-size: 12px;")
          .arg(ThemeManager::blendOver(pal.accentSoft, pal.bg).name(), pal.textMuted.name()));
  loadKey();
}

void DetailDialog::refreshFocusButton() {
  const core::ScopeKey scope = v3Ctx_
                                   ? v3Ctx_->scope
                                   : core::ScopeKey{settings_.layout, settings_.track, settings_.schemeId, {}};
  const core::Mode focusMode = isLetter_ ? core::Mode::Letter : core::Mode::Bigram;
  const std::string key = currentKey_.toStdString();
  const bool canFocus = core::validFocus(scope.track, focusMode, key);
  focusToggleBtn_->setVisible(canFocus);
  if (!canFocus) return;
  const auto& manualList = settings_.manualFor(scope, focusMode);
  const bool isManual = std::find(manualList.begin(), manualList.end(), key) != manualList.end();
  focusToggleBtn_->setText((isManual ? L("Pinned · Unpin (%1/%2)", "已设专练 · 取消 (%1/%2)")
                                     : L("Pin for practice (%1/%2)", "加入专练 (%1/%2)"))
                               .arg(manualList.size())
                               .arg(kManualFocusCapacity));
  applyVariant(focusToggleBtn_, isManual ? QStringLiteral("primary") : QString());
}

void DetailDialog::refreshNearby() {
  while (QLayoutItem* item = nearbyLayout_->takeAt(0)) {
    if (QWidget* widget = item->widget()) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }
  nearbyContainer_->setVisible(!nearbyKeys_.isEmpty());
  if (nearbyKeys_.isEmpty()) {
    return;
  }

  auto* label = new QLabel(L("Overlapping nearby:", "邻近重叠："), nearbyContainer_);
  label->setProperty("role", QStringLiteral("muted"));
  nearbyLayout_->addWidget(label);
  // At most 6 chips keep the row inside the dialog width; the rest are summarised as "+N".
  constexpr int kMaxNearbyChips = 6;
  int shown = 0;
  for (const QString& key : nearbyKeys_) {
    if (shown >= kMaxNearbyChips) break;
    ++shown;
    auto* chip = new QPushButton(key, nearbyContainer_);
    chip->setCursor(Qt::PointingHandCursor);
    chip->setMaximumHeight(26);
    chip->setProperty("variant", QStringLiteral("chip"));
    connect(chip, &QPushButton::clicked, this, [this, key]() {
      QStringList nearby = nearbyKeys_;
      nearby.removeAll(key);
      nearby.append(currentKey_);
      navigateTo({isLetter_, key, std::move(nearby)});
    });
    nearbyLayout_->addWidget(chip);
  }
  if (const auto extra = nearbyKeys_.size() - shown; extra > 0) {
    QStringList rest = nearbyKeys_.mid(shown);
    auto* more = new QLabel(QStringLiteral("+%1").arg(extra), nearbyContainer_);
    more->setProperty("role", QStringLiteral("muted"));
    more->setToolTip(rest.join(QStringLiteral("  ")));
    nearbyLayout_->addWidget(more);
  }
  nearbyLayout_->addStretch(1);
}

void DetailDialog::navigateTo(NavEntry entry) {
  if (entry.isLetter == isLetter_ && entry.key == currentKey_) {
    return;
  }
  history_.push_back({isLetter_, currentKey_, nearbyKeys_,v3Ctx_});
  showEntry(std::move(entry));
}

void DetailDialog::showEntry(NavEntry entry) {
  v3Ctx_=std::move(entry.context);
  isLetter_ = entry.isLetter;
  currentKey_ = std::move(entry.key);
  nearbyKeys_ = std::move(entry.nearby);
  backBtn_->setVisible(!history_.empty());
  evictionNotice_->hide();
  refreshNearby();
  loadKey();
  emit switchKeyRequested(isLetter_, currentKey_);
}

void DetailDialog::loadKey() {
  const QString& key = currentKey_;
  const std::string keyStd = key.toStdString();
  const auto& pal = ThemeManager::instance().palette();

  const auto layoutId = v3Ctx_?v3Ctx_->scope.layout:settings_.layout;
  const bool isZh = v3Ctx_ && v3::capabilities(v3Ctx_->track).isChinese;
  const bool isCode = v3Ctx_ && v3Ctx_->track == v3::Track::Code;
  const bool isKeys = v3Ctx_ && v3Ctx_->track == v3::Track::Keys;
  const bool isV3Unit = isZh || isCode || isKeys || (keyStd.find(':') != std::string::npos);
  const QString displayTitle = (v3Ctx_ && !v3Ctx_->displayLabel.isEmpty())
                                   ? v3Ctx_->displayLabel
                                   : (isV3Unit ? fmt::v3UnitLabel(keyStd) : key);
  setWindowTitle(isV3Unit
                     ? L("Weakness · %1", "弱点详情 · %1").arg(displayTitle)
                     : (isLetter_ ? L("Letter · %1", "字母详情 · %1") : L("Bigram · %1", "组合详情 · %1")).arg(key));

  // Metadata badge
  QString metaBadge;
  if (isV3Unit) {
    if (isKeys && !keyStd.empty()) {
      metaBadge = fmt::fingerForKey(static_cast<unsigned char>(keyStd[0]), layoutId);
    } else if (keyStd.rfind("final:", 0) == 0 && keyStd.size() > 6) {
      metaBadge = fmt::fingerForKey(static_cast<unsigned char>(keyStd[6]), layoutId);
    }
  } else if (isLetter_ && !keyStd.empty()) {
    metaBadge = fmt::fingerForKey(static_cast<unsigned char>(keyStd[0]), layoutId);
  } else if (!isLetter_ && keyStd.size() >= 2) {
    metaBadge = fmt::category(core::KeyboardLayout::bigramCategory(keyStd[0], keyStd[1], layoutId));
  }

  BadgeSpec badgeSpec;
  if (v3Ctx_ && v3Ctx_->capsule) {
    badgeSpec = badgeForCapsule(*v3Ctx_->capsule);
  } else if (!isV3Unit) {
    if (auto it = globalFocus_.find(keyStd); it != globalFocus_.end()) {
      badgeSpec = badgeForFocusState(it->second.status);
    }
  }

  const bool showResetFade = v3Ctx_ && v3Ctx_->track == v3::Track::ZhShuangpin &&
                             v3Ctx_->shuangpinFadeLevel.has_value() && !v3Ctx_->shuangpinSlotKey.isEmpty();
  if (resetFadeBtn_) {
    resetFadeBtn_->setVisible(showResetFade);
    resetFadeBtn_->setEnabled(showResetFade && *v3Ctx_->shuangpinFadeLevel > 0);
  }
  if (v3Ctx_ && v3Ctx_->shuangpinFadeLevel.has_value()) {
    const QString hintText = L("Hint: %1", "双拼提示：%1").arg(shuangpinHintStateLabel(*v3Ctx_->shuangpinFadeLevel));
    metaBadge = metaBadge.isEmpty() ? hintText : (metaBadge + QStringLiteral(" · ") + hintText);
  }

  keyBadgeLabel_->setText(displayTitle);
  titleTextLabel_->setText(isV3Unit
                               ? L("Weakness detail", "弱点详情")
                               : (isLetter_ ? L("Letter detail", "字母详情") : L("Bigram detail", "组合详情")));
  metaLabel_->setText(metaBadge);
  metaLabel_->setVisible(!metaBadge.isEmpty());
  applyUnifiedStateBadge(stateBadgeLabel_, badgeSpec, pal);

  refreshFocusButton();

  // Gather raw & impact stats
  int sampleN = 0;
  std::optional<double> meanLat;
  double errRatePct = 0.0;
  bool hasRaw = false;
  std::optional<double> exLat;
  double exErr = 0.0;
  std::optional<double> impactSec;
  std::optional<double> expectedLat;

  if (!isV3Unit) {
    if (isLetter_ && !keyStd.empty()) {
      if (auto it = agg_.letters.find(keyStd[0]); it != agg_.letters.end()) {
        hasRaw = true;
        sampleN = it->second.n;
        meanLat = it->second.meanLat();
        errRatePct = it->second.errRate() * 100.0;
      }
      if (auto it = impact_.letters.find(keyStd[0]); it != impact_.letters.end()) {
        exLat = it->second.exLatSigned;
        exErr = it->second.exErr;
        impactSec = it->second.impact / 1000.0;
        expectedLat = it->second.exp;
      }
    } else {
      if (auto it = agg_.bigrams.find(keyStd); it != agg_.bigrams.end()) {
        hasRaw = true;
        sampleN = it->second.n;
        meanLat = it->second.meanLat();
        errRatePct = it->second.errRate() * 100.0;
      }
      if (auto it = impact_.bigrams.find(keyStd); it != impact_.bigrams.end()) {
        if (it->second.latN > 0.0) {
          exLat = it->second.exLatSigned;
        }
        exErr = it->second.exErr;
        impactSec = it->second.impact / 1000.0;
        expectedLat = it->second.exp;
      }
    }
  }

  // For v3 units, also compute per-session latency & error trend across the last 20 scoped sessions.
  std::vector<std::optional<double>> v3LatSeries;
  std::vector<std::optional<double>> v3ErrSeries;
  bool v3HasTrend = false;
  std::map<core::ConfusionKey,int> codeMisses;
  std::map<std::string,int> codeFragments;
  if (isV3Unit && v3Ctx_) {
    std::vector<const core::SessionRecord*> scopedSessions;
    scopedSessions.reserve(sessions_.size());
    for (const auto& s : sessions_) {
      if (core::trainingScope(s) == v3Ctx_->scope) {
        scopedSessions.push_back(&s);
      }
    }
    double total=0;
    int n=0;
    for(auto it=scopedSessions.rbegin();it!=scopedSessions.rend();++it) {
      const auto* s=*it;
      const auto m=core::computeUnitRoundStats(*s,keyStd);
      if(!m.attempts) continue;
      if(isCode || isKeys) {
        for(auto& [pair,count]:m.confusions)codeMisses[pair]+=count;
        for(auto& [line,count]:m.fragments)codeFragments[line]+=count;
      }
      total+=m.latSum;
      n+=m.latN;
      if(v3LatSeries.size()>=20)continue;
      double errorRate=double(m.errors)/m.attempts;
      if(keyStd.size()==1) {
        // Physical-key estimates pool incoming transitions, including swap
        // attribution. Keep the latency trace in observed milliseconds.
        core::EngineV3 round(v3Ctx_->scope);
        if(!round.append(*s))continue;
        const auto pooled=round.impact();
        const auto unit=pooled.units.find(keyStd);
        if(unit==pooled.units.end() || !unit->second.hasSamples)continue;
        errorRate=unit->second.errors/unit->second.attempts;
      }
      v3HasTrend=true;
      v3LatSeries.push_back(m.latN?std::optional(m.latSum/m.latN):std::nullopt);
      v3ErrSeries.push_back(100.*errorRate);
    }
    std::reverse(v3LatSeries.begin(),v3LatSeries.end());
    std::reverse(v3ErrSeries.begin(),v3ErrSeries.end());
    if(n)meanLat=total/n;
  }

  if (v3Ctx_ && v3Ctx_->causal) {
    const auto& c = *v3Ctx_->causal;
    if (c.attempts > 0.0) {
      hasRaw = true;
      sampleN = static_cast<int>(c.rawAttempts);
      errRatePct = (c.errors / c.attempts) * 100.0;
    }
    exLat = c.latencyDeltaMs;
    exErr = c.errorCostMs;
    impactSec = c.savedSecPerK;
  }

  const QString latStr = meanLat ? QStringLiteral("%1 ms").arg(std::round(*meanLat), 0, 'f', 0)
                                 : QStringLiteral("—");
  const QString exStr = exLat ? formatSignedMs(*exLat) : QStringLiteral("—");
  const QString errStr = hasRaw && sampleN > 0
                             ? QStringLiteral("%1%").arg(errRatePct, 0, 'f', 1)
                             : QStringLiteral("—");
  const QString errSub = exErr >= 2.0
                             ? QStringLiteral(" (+%1ms)").arg(std::round(exErr), 0, 'f', 0)
                             : QString();
  const QString impStr = !impactSec ? QStringLiteral("—")
                         : isKeys   ? QStringLiteral("%1 ms").arg(fmt::savedValue(*impactSec, v3::Track::Keys), 0, 'f', 0)
                                    : QStringLiteral("%1 s").arg(*impactSec, 0, 'f', 1);

  summaryLabel_->setText(
      QStringLiteral(
          "<table width='100%' cellspacing='0' cellpadding='4'><tr>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%2</div>"
          "<div style='font-size:11px;color:%3;'>%9</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%4</div>"
          "<div style='font-size:11px;color:%3;'>%10</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%5</div>"
          "<div style='font-size:11px;color:%3;'>%11</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%6</div>"
          "<div style='font-size:11px;color:%3;'>%12%7</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%8</div>"
          "<div style='font-size:11px;color:%3;'>%13</div></td>"
          "</tr></table>")
          .arg(pal.text.name())
          .arg(sampleN)
          .arg(pal.textMuted.name(), latStr, exStr, errStr, errSub, impStr,
               L("Samples", "样本次数"), L("Avg in-word time", "平均耗时"))
          .arg(L("vs similar (smoothed)", "比同类耗时（平滑）"), L("Error rate", "出错率"),
               isZh ? L("Saved / 1k chars", "每千字可省")
                    : isKeys ? L("Extra per key", "综合多耗时")
                    : (isCode ? L("Saved / 1k chars", "每千字符可省") : L("Saved / 1k words", "每千词可省"))));

  // Build rich HTML breakdown
  QString html;
  html += QStringLiteral(
              "<style>"
              "body { color: %1; font-size: 13px; margin: 0; }"
              "h4 { margin: 10px 0 6px 0; font-size: 13px; color: %2; }"
              "table.list { width: 100%; border-collapse: collapse; }"
              "table.list td { padding: 5px 4px; border-top: 1px solid %3; }"
              ".mono { font-family: %5; font-weight: 600; }"
              ".muted { color: %2; font-size: 12px; }"
              ".right { text-align: right; }"
              "a { color: %4; text-decoration: none; }"
              "</style>")
              .arg(pal.text.name(), pal.textMuted.name(), pal.border.name(), pal.text.name(),
                   ThemeManager::monoCss());

  if (isV3Unit) {
    if (latSpark_) {
      latSpark_->setVisible(v3HasTrend);
      if (v3HasTrend) {
        latSpark_->setSeries(L("Latency per round", "历次耗时变化"), v3LatSeries, QStringLiteral("ms"),
                             pal.accent, std::nullopt);
      }
    }
    if (errSpark_) {
      errSpark_->setVisible(v3HasTrend);
      if (v3HasTrend) {
        errSpark_->setSeries(L("Error rate per round", "历次出错率变化"), v3ErrSeries, QStringLiteral("%"),
                             pal.err, std::nullopt);
      }
    }

    // v3 Causal reason & real Chinese first-try missed words (P1-48)
    bool anySection = false;
    if (v3Ctx_ && v3Ctx_->causal) {
      anySection = true;
      const auto& c = *v3Ctx_->causal;
      html += QStringLiteral("<h4>%1</h4>").arg(L("Weakness attribution", "弱点归因与状态"));
      QStringList parts;
      parts << L("Latency excess %1", "耗时超出 %1").arg(formatSignedMs(c.latencyDeltaMs));
      if (c.errorCostMs >= 1.0) {
        parts << L("Error penalty +%1 ms", "错误折合 +%1 ms").arg(std::round(c.errorCostMs), 0, 'f', 0);
      }
      parts << fmt::secondsPerThousand(c.savedSecPerK,v3Ctx_->track);
      if (v3Ctx_->capsule) {
        parts << L("State: %1", "当前状态：%1").arg(badgeSpec.text.isEmpty() ? fmt::capsuleState(*v3Ctx_->capsule) : badgeSpec.text);
      }
      html += QStringLiteral("<div class='muted'>%1</div>").arg(htmlEsc(parts.join(QStringLiteral(" · "))));
    }

    if (isZh) {
      // Compute real first-try missed Chinese words via scoped Wave A zhErrorCounts.
      const auto errCounts = core::zhErrorCounts(sessions_, keyStd, v3Ctx_->scope);
      std::vector<std::pair<QString, int>> rankedErrs;
      for (const auto& [w, cnt] : errCounts) {
        if (cnt > 0) rankedErrs.emplace_back(QString::fromStdString(w), cnt);
      }
      std::stable_sort(rankedErrs.begin(), rankedErrs.end(),
                       [](const auto& a, const auto& b) { return a.second > b.second; });
      if (!rankedErrs.empty()) {
        anySection = true;
        html += QStringLiteral("<h4>%1</h4>").arg(L("Most missed words", "最常打错的词"));
        html += QStringLiteral("<table class='list' width='100%' cellspacing='0'>");
        const std::size_t limit = std::min<std::size_t>(5, rankedErrs.size());
        for (std::size_t i = 0; i < limit; ++i) {
          const auto& [word, cnt] = rankedErrs[i];
          html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2</td></tr>")
                      .arg(htmlEsc(word), timesText(cnt));
        }
        html += QStringLiteral("</table>");
      }
    }

    if(isCode || isKeys) {
      const auto ranked=[](const auto& counts) {
        using Map=std::decay_t<decltype(counts)>;
        std::vector<std::pair<typename Map::key_type,int>> rows(counts.begin(),counts.end());
        std::stable_sort(rows.begin(),rows.end(),[](auto& a,auto& b){return a.second>b.second;});
        if(rows.size()>5)rows.resize(5);
        return rows;
      };
      if(!codeMisses.empty())html+=QStringLiteral("<h4>%1</h4>").arg(L("Wrong keys","错键"));
      for(const auto& [pair,count]:ranked(codeMisses))
        html+=QStringLiteral("<div>%1 → %2 · %3</div>").arg(htmlEsc(fmt::visibleChar(static_cast<unsigned char>(pair.target))),htmlEsc(fmt::visibleChar(pair.typed)),timesText(count));
      if(!codeFragments.empty())html+=QStringLiteral("<h4>%1</h4>").arg(L("Related code","关联片段"));
      for(const auto& [line,count]:ranked(codeFragments))
        html+=QStringLiteral("<div class='mono'>%1 · %2</div>").arg(htmlEsc(QString::fromStdString(line)),timesText(count));
      anySection|=!codeFragments.empty()||!codeMisses.empty();
    }
    if (!anySection) {
      html += QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough samples", "样本不足"));
    }
    detailsBrowser_->setHtml(html);
    return;
  }

  if (latSpark_) latSpark_->setVisible(true);
  if (errSpark_) errSpark_->setVisible(true);

  // Build item detail report & sparklines (English letter/bigram path)
  const auto report = core::MetricsEngine::buildItemDetail(sessions_, isLetter_, keyStd);

  std::vector<std::optional<double>> latSeries;
  std::vector<std::optional<double>> errSeries;
  latSeries.reserve(report.history.size());
  errSeries.reserve(report.history.size());
  for (const auto& pt : report.history) {
    latSeries.push_back(pt.meanLatMs);
    errSeries.push_back(pt.errRate * 100.0);
  }

  latSpark_->setSeries(L("In-word time per round", "历次词内耗时变化"), latSeries, QStringLiteral("ms"),
                       pal.accent, expectedLat);
  errSpark_->setSeries(L("Error rate per round", "历次出错率变化"), errSeries, QStringLiteral("%"),
                       pal.err, std::nullopt);

  if (isLetter_) {
    html += L("<h4>Bigrams leading into “%1” that cost the most</h4>", "<h4>最拖慢「%1」的前接组合</h4>").arg(htmlEsc(key));
    if (report.topSlowBigrams.empty()) {
      html += QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough samples", "样本不足"));
    } else {
      html += QStringLiteral("<table class='list' width='100%' cellspacing='0'>");
      for (const auto& [bg, impactMs] : report.topSlowBigrams) {
        QString catStr;
        if (bg.size() >= 2) {
          catStr = fmt::category(core::KeyboardLayout::bigramCategory(bg[0], bg[1], layoutId));
        }
        std::optional<double> singleLat;
        QString extraInfo;
        double saveSec = impactMs / 1000.0;
        if (auto it = impact_.bigrams.find(bg); it != impact_.bigrams.end()) {
          singleLat = it->second.lat;
          if (it->second.latN > 0.0) {
            extraInfo = L(" · vs similar %1", " · 比同类 %1").arg(formatSignedMs(it->second.exLatSigned));
          }
          saveSec = it->second.impact / 1000.0;
        }
        if (!singleLat) {
          if (auto it = agg_.bigrams.find(bg); it != agg_.bigrams.end()) {
            singleLat = it->second.meanLat();
          }
        }
        QString errInfo;
        if (auto it = agg_.bigrams.find(bg); it != agg_.bigrams.end() && it->second.n > 0) {
          errInfo = L(" · %1% errors", " · 错 %1%").arg(it->second.errRate() * 100.0, 0, 'f', 1);
        }
        const QString singleLatStr =
            singleLat ? QStringLiteral("%1 ms").arg(std::round(*singleLat), 0, 'f', 0)
                      : QStringLiteral("—");
        const QString saveInfo = QStringLiteral(" · ") + fmt::secondsPerThousand(saveSec);
        const QString bgQ = QString::fromStdString(bg);
        html += QStringLiteral(
                    "<tr><td><a href='bigram:%1'><span class='mono'>%2</span></a> "
                    "<span class='muted'>%3</span></td>"
                    "<td class='right'>%4%5%6%7</td></tr>")
                    .arg(htmlEsc(bgQ), htmlEsc(bgQ), htmlEsc(catStr),
                         singleLatStr, extraInfo, errInfo, saveInfo);
      }
      html += QStringLiteral("</table>");
    }
  }

  // Confusion pairs
  html += QStringLiteral("<h4>%1</h4>").arg(L("Common slips", "常见错法"));
  if (report.confusions.empty() && report.topConfusions.empty()) {
    html += QStringLiteral("<div class='muted'>%1</div>").arg(L("No misses recorded", "暂无出错记录"));
  } else if (!report.confusions.empty()) {
    html += QStringLiteral("<table class='list' width='100%' cellspacing='0'>");
    for (const auto& entry : report.confusions) {
      const QString leftLabel = QStringLiteral("%1 → %2").arg(fmt::visibleChar(static_cast<unsigned char>(entry.expected)),
                                                              fmt::visibleChar(entry.typed));
      const QString kindName = fmt::errorKind(entry.kind);
      const QString suffix = kindName.isEmpty() ? QString() : QStringLiteral(" · %1").arg(htmlEsc(kindName));
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2%3</td></tr>")
                  .arg(htmlEsc(leftLabel), timesText(entry.count), suffix);
    }
    html += QStringLiteral("</table>");
  } else {
    html += QStringLiteral("<table class='list' width='100%' cellspacing='0'>");
    for (const auto& [ck, count] : report.topConfusions) {
      std::optional<core::ConfusionMeta> meta;
      if (auto it = agg_.confMeta.find(ck); it != agg_.confMeta.end()) meta = it->second;
      const QString relStr = fmt::relationForPair(static_cast<unsigned char>(ck.target), ck.typed, layoutId, meta);
      const QString leftLabel =
          QStringLiteral("%1 → %2").arg(fmt::visibleChar(static_cast<unsigned char>(ck.target)), fmt::visibleChar(ck.typed));
      const QString relSuffix = relStr.isEmpty() ? QString() : QStringLiteral(" · %1").arg(htmlEsc(relStr));
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2%3</td></tr>")
                  .arg(htmlEsc(leftLabel), timesText(count), relSuffix);
    }
    html += QStringLiteral("</table>");
  }

  // Slow words
  html += QStringLiteral("<h4>%1</h4>").arg(L("Slowest / most error-prone words", "最慢 / 易错关联词"));
  if (report.topSlowWords.empty()) {
    html += QStringLiteral("<div class='muted'>%1</div>").arg(L("No related words yet", "暂无关联词样本"));
  } else {
    html += QStringLiteral("<table class='list' width='100%' cellspacing='0'>");
    for (const auto& sw : report.topSlowWords) {
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2 ms · %3</td></tr>")
                  .arg(htmlEsc(QString::fromStdString(sw.word)))
                  .arg(std::round(sw.meanLatMs), 0, 'f', 0)
                  .arg(timesText(sw.n));
    }
    html += QStringLiteral("</table>");
  }

  detailsBrowser_->setHtml(html);
}

} // namespace weakkey::ui
