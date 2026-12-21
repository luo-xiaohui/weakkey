#include "ui/dialogs/detail_dialog.hpp"

#include "core/keyboard_layout.hpp"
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

QString focusStateBadge(core::FocusState st, const ThemePalette& pal) {
  QColor bg;
  QColor fg;
  switch (st) {
    case core::FocusState::Done:
      bg = ThemeManager::blendOver(pal.okSoft, pal.surface);
      fg = pal.ok;
      break;
    case core::FocusState::Rest:
      bg = ThemeManager::blendOver(pal.focusSoft, pal.surface);
      fg = pal.focus;
      break;
    case core::FocusState::Active:
      bg = ThemeManager::blendOver(pal.accentSoft, pal.surface);
      fg = pal.accentText;
      break;
    case core::FocusState::Past:
      return {};
  }
  return QStringLiteral(" <span style='background:%1;color:%2;padding:2px 7px;border-radius:10px;font-size:11px;'>%3</span>")
      .arg(bg.name(), fg.name(), fmt::focusState(st));
}

QString capsuleBadgeHtml(const core::FocusCapsuleVM& cap, const ThemePalette& pal) {
  QColor bg = ThemeManager::blendOver(pal.accentSoft, pal.surface);
  QColor fg = pal.accentText;
  if (cap.flags.resting) {
    bg = ThemeManager::blendOver(pal.focusSoft, pal.surface);
    fg = pal.focus;
  } else {
    switch (cap.phase) {
      case core::Phase::Done:
        bg = ThemeManager::blendOver(pal.okSoft, pal.surface);
        fg = pal.ok;
        break;
      case core::Phase::PendingVerify:
      case core::Phase::ReviewDue:
        bg = ThemeManager::blendOver(pal.focusSoft, pal.surface);
        fg = pal.focus;
        break;
      case core::Phase::Relapsed:
        bg = ThemeManager::blendOver(pal.errSoft, pal.surface);
        fg = pal.err;
        break;
      case core::Phase::Active:
        break;
    }
  }
  return QStringLiteral(" <span style='background:%1;color:%2;padding:2px 7px;border-radius:10px;font-size:11px;'>%3</span>")
      .arg(bg.name(), fg.name(), fmt::capsuleState(cap));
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
  resetFadeBtn_->setText(L("Reset to L0 Always-Show", "重置为 L0 常显"));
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

  // Header row
  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(10);

  backBtn_ = new QPushButton(this);
  backBtn_->setCursor(Qt::PointingHandCursor);
  backBtn_->setProperty("variant", QStringLiteral("ghost"));
  backBtn_->hide();
  headerRow->addWidget(backBtn_);

  titleLabel_ = new QLabel(this);
  titleLabel_->setTextFormat(Qt::RichText);
  headerRow->addWidget(titleLabel_, 1);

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
    auto& manualList = settings_.manualFor(v3Ctx_?v3Ctx_->scope:core::ScopeKey{settings_.layout,settings_.track,settings_.schemeId,{}},isLetter_?core::Mode::Letter:core::Mode::Bigram);
    const std::string keyStd = currentKey_.toStdString();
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
  const auto& manualList = settings_.manualFor(v3Ctx_?v3Ctx_->scope:core::ScopeKey{settings_.layout,settings_.track,settings_.schemeId,{}},isLetter_?core::Mode::Letter:core::Mode::Bigram);
  const std::string key = currentKey_.toStdString();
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
  history_.push_back({isLetter_, currentKey_, nearbyKeys_});
  showEntry(std::move(entry));
}

void DetailDialog::showEntry(NavEntry entry) {
  v3Ctx_.reset();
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

  const auto layoutId = settings_.layout;
  const bool isZh = v3Ctx_ && v3::capabilities(v3Ctx_->track).isChinese;
  const bool isV3Unit = isZh || (keyStd.find(':') != std::string::npos);
  const QString displayTitle = (v3Ctx_ && !v3Ctx_->displayLabel.isEmpty()) ? v3Ctx_->displayLabel : key;
  setWindowTitle(isV3Unit
                     ? L("Weakness · %1", "弱点详情 · %1").arg(displayTitle)
                     : (isLetter_ ? L("Letter · %1", "字母详情 · %1") : L("Bigram · %1", "组合详情 · %1")).arg(key));

  // Metadata badge
  QString metaBadge;
  if (isV3Unit) {
    if (keyStd.rfind("final:", 0) == 0 && keyStd.size() > 6) {
      metaBadge = fmt::fingerForKey(static_cast<unsigned char>(keyStd[6]), layoutId);
    }
  } else if (isLetter_ && !keyStd.empty()) {
    metaBadge = fmt::fingerForKey(static_cast<unsigned char>(keyStd[0]), layoutId);
  } else if (!isLetter_ && keyStd.size() >= 2) {
    metaBadge = fmt::category(core::KeyboardLayout::bigramCategory(keyStd[0], keyStd[1], layoutId));
  }

  QString stBadge;
  if (v3Ctx_ && v3Ctx_->capsule) {
    stBadge = capsuleBadgeHtml(*v3Ctx_->capsule, pal);
  } else if (!isV3Unit) {
    if (auto it = globalFocus_.find(keyStd); it != globalFocus_.end()) {
      stBadge = focusStateBadge(it->second.status, pal);
    }
  }

  const bool showResetFade = v3Ctx_ && v3Ctx_->track == v3::Track::ZhShuangpin &&
                             v3Ctx_->shuangpinFadeLevel.has_value() && !v3Ctx_->shuangpinSlotKey.isEmpty();
  if (resetFadeBtn_) {
    resetFadeBtn_->setVisible(showResetFade);
    resetFadeBtn_->setEnabled(showResetFade && *v3Ctx_->shuangpinFadeLevel > 0);
  }
  if (v3Ctx_ && v3Ctx_->shuangpinFadeLevel.has_value()) {
    const QString levelText = QStringLiteral("L%1").arg(std::clamp(*v3Ctx_->shuangpinFadeLevel, 0, 3));
    metaBadge = metaBadge.isEmpty() ? L("Fade %1", "渐隐等级 %1").arg(levelText)
                                    : metaBadge + QStringLiteral(" · ") + L("Fade %1", "渐隐等级 %1").arg(levelText);
  }

  const QString badgeBg = ThemeManager::blendOver(pal.accentSoft, pal.surface).name();
  titleLabel_->setText(
      QStringLiteral(
          "<span style=\"font-family:%9;font-size:22px;font-weight:700;"
          "background:%1;color:%2;padding:3px 10px;border-radius:8px;\">%3</span>"
          " &nbsp;<span style='font-size:16px;font-weight:600;color:%4;'>%5</span>"
          " &nbsp;<span style='font-size:12px;color:%6;'>%7</span>%8")
          .arg(badgeBg,
               pal.accentText.name(),
               htmlEsc(displayTitle),
               pal.text.name(),
               isZh ? L("Weakness detail", "弱点详情")
                    : (isLetter_ ? L("Letter detail", "字母详情") : L("Bigram detail", "组合详情")),
               pal.textMuted.name(),
               htmlEsc(metaBadge),
               stBadge, ThemeManager::monoCss()));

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

  if (v3Ctx_ && v3Ctx_->causal) {
    const auto& c = *v3Ctx_->causal;
    if (c.attempts > 0.0) {
      hasRaw = true;
      sampleN = static_cast<int>(std::lround(c.attempts));
      errRatePct = (c.errors / std::max(1.0, c.attempts)) * 100.0;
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
  const QString impStr = impactSec ? QStringLiteral("%1 s").arg(*impactSec, 0, 'f', 1)
                                   : QStringLiteral("—");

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
               L("Samples", "样本次数"), L("Avg in-word time", "词内平均耗时"))
          .arg(L("vs similar (smoothed)", "比同类耗时（平滑）"), L("Error rate", "出错率"),
               isZh ? L("Saved / 1k chars", "每千字可省") : L("Saved / 1k words", "每千词可省")));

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
              .arg(pal.text.name(), pal.textMuted.name(), pal.border.name(), pal.accentText.name(),
                   ThemeManager::monoCss());

  if (latSpark_) latSpark_->setVisible(!isV3Unit);
  if (errSpark_) errSpark_->setVisible(!isV3Unit);

  if (isV3Unit) {
    // v3 Causal reason & Chinese top-5 error example words only (never mix English agg_/impact_).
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
      parts << fmt::secondsPerThousand(c.savedSecPerK, isZh);
      if (v3Ctx_->capsule) {
        parts << L("State: %1", "当前状态：%1").arg(fmt::capsuleState(*v3Ctx_->capsule));
      }
      html += QStringLiteral("<div class='muted'>%1</div>").arg(htmlEsc(parts.join(QStringLiteral(" · "))));
    }
    if (v3Ctx_ && !v3Ctx_->zhErrorExamples.empty()) {
      anySection = true;
      html += QStringLiteral("<h4>%1</h4>").arg(L("Top 5 error-prone Chinese words", "最易错中文例词 Top 5"));
      html += QStringLiteral("<table class='list'>");
      const std::size_t limit = std::min<std::size_t>(5, v3Ctx_->zhErrorExamples.size());
      for (std::size_t i = 0; i < limit; ++i) {
        const auto& [word, cnt] = v3Ctx_->zhErrorExamples[i];
        html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2</td></tr>")
                    .arg(htmlEsc(word), timesText(cnt));
      }
      html += QStringLiteral("</table>");
    }
    if (!anySection) {
      html += QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough samples", "样本不足"));
    }
    detailsBrowser_->setHtml(html);
    return;
  }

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
      html += QStringLiteral("<table class='list'>");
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
    html += QStringLiteral("<table class='list'>");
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
    html += QStringLiteral("<table class='list'>");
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

  // v3 Causal reason & Chinese top-5 error example words
  if (v3Ctx_ && v3Ctx_->causal) {
    const auto& c = *v3Ctx_->causal;
    html += QStringLiteral("<h4>%1</h4>").arg(L("Weakness attribution", "弱点归因与状态"));
    QStringList parts;
    parts << L("Latency excess %1", "耗时超出 %1").arg(formatSignedMs(c.latencyDeltaMs));
    if (c.errorCostMs >= 1.0) {
      parts << L("Error penalty +%1 ms", "错误折合 +%1 ms").arg(std::round(c.errorCostMs), 0, 'f', 0);
    }
    parts << fmt::secondsPerThousand(c.savedSecPerK, isZh);
    if (v3Ctx_->capsule) {
      parts << L("State: %1", "当前状态：%1").arg(fmt::capsuleState(*v3Ctx_->capsule));
    }
    html += QStringLiteral("<div class='muted'>%1</div>").arg(htmlEsc(parts.join(QStringLiteral(" · "))));
  }
  if (v3Ctx_ && !v3Ctx_->zhErrorExamples.empty()) {
    html += QStringLiteral("<h4>%1</h4>").arg(L("Top 5 error-prone Chinese words", "最易错中文例词 Top 5"));
    html += QStringLiteral("<table class='list'>");
    const std::size_t limit = std::min<std::size_t>(5, v3Ctx_->zhErrorExamples.size());
    for (std::size_t i = 0; i < limit; ++i) {
      const auto& [word, cnt] = v3Ctx_->zhErrorExamples[i];
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2</td></tr>")
                  .arg(htmlEsc(word), timesText(cnt));
    }
    html += QStringLiteral("</table>");
  }

  // Slow words
  html += QStringLiteral("<h4>%1</h4>").arg(L("Slowest / most error-prone words", "最慢 / 易错关联词"));
  if (report.topSlowWords.empty()) {
    html += QStringLiteral("<div class='muted'>%1</div>").arg(L("No related words yet", "暂无关联词样本"));
  } else {
    html += QStringLiteral("<table class='list'>");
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
