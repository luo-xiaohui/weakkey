#include "ui/dialogs/detail_dialog.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/mini_sparkline.hpp"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLayoutItem>
#include <QMouseEvent>
#include <QPushButton>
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
  switch (st) {
    case core::FocusState::Done:
      return QStringLiteral(
                 " <span style='background:%1;color:%2;padding:2px 7px;border-radius:10px;font-size:11px;'>已攻破</span>")
          .arg(ThemeManager::blendOver(pal.okSoft, pal.surface).name(), pal.ok.name());
    case core::FocusState::Rest:
      return QStringLiteral(
                 " <span style='background:%1;color:%2;padding:2px 7px;border-radius:10px;font-size:11px;'>休息中</span>")
          .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.focus.name());
    case core::FocusState::Active:
      return QStringLiteral(
                 " <span style='background:%1;color:%2;padding:2px 7px;border-radius:10px;font-size:11px;'>正在攻</span>")
          .arg(ThemeManager::blendOver(pal.accentSoft, pal.surface).name(), pal.accent.name());
    case core::FocusState::Past:
      return {};
  }
  return {};
}

} // namespace

DetailDialog::DetailDialog(bool isLetter,
                           const QString& key,
                           const QStringList& nearbyKeys,
                           const std::vector<core::SessionRecord>& sessions,
                           const core::AggregateStats& agg,
                           const core::ImpactModel& impact,
                           const core::AppSettings& settings,
                           QWidget* parent)
    : QDialog(parent),
      isLetter_(isLetter),
      currentKey_(key),
      nearbyKeys_(nearbyKeys),
      sessions_(sessions),
      agg_(agg),
      impact_(impact),
      settings_(settings) {
  setupUi();
  refreshNearby();
  refreshTheme();

  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          &DetailDialog::refreshTheme);
}

void DetailDialog::setupUi() {
  resize(680, 580);
  setMinimumSize(560, 480);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(20, 18, 20, 18);
  root->setSpacing(12);

  // Header row
  auto* headerRow = new QHBoxLayout();
  headerRow->setSpacing(10);

  backBtn_ = new QPushButton(QStringLiteral("← 返回"), this);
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

  auto* closeBtn = new QPushButton(QStringLiteral("关闭"), this);
  closeBtn->setAutoDefault(false);
  closeBtn->setCursor(Qt::PointingHandCursor);
  headerRow->addWidget(closeBtn);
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

  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  connect(backBtn_, &QPushButton::clicked, this, [this]() { goBack(); });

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
  backBtn_->setToolTip(QStringLiteral("返回上一项（%1 / Backspace / 鼠标侧键）")
                           .arg(QKeySequence(QKeySequence::Back).toString(QKeySequence::NativeText)));
  // Mouse side "back" button over the rich-text area (QTextBrowser would swallow it).
  detailsBrowser_->viewport()->installEventFilter(this);
  connect(focusToggleBtn_, &QPushButton::clicked, this, [this]() {
    evictionNotice_->hide();
    auto& manualList = isLetter_ ? settings_.manualLetter : settings_.manualBigram;
    const std::string keyStd = currentKey_.toStdString();
    auto it = std::find(manualList.begin(), manualList.end(), keyStd);
    if (it != manualList.end()) {
      manualList.erase(it);
    } else {
      manualList.push_back(keyStd);
      if (manualList.size() > kManualFocusCapacity) {
        evictionNotice_->setText(QStringLiteral("已加入专练，已自动移出最早的「%1」")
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
  const auto& manualList = isLetter_ ? settings_.manualLetter : settings_.manualBigram;
  const std::string key = currentKey_.toStdString();
  const bool isManual = std::find(manualList.begin(), manualList.end(), key) != manualList.end();
  focusToggleBtn_->setText((isManual ? QStringLiteral("已设专练 · 取消 (%1/%2)")
                                    : QStringLiteral("加入专练 (%1/%2)"))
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

  auto* label = new QLabel(QStringLiteral("邻近重叠："), nearbyContainer_);
  label->setProperty("role", QStringLiteral("muted"));
  nearbyLayout_->addWidget(label);
  for (const QString& key : nearbyKeys_) {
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

  setWindowTitle(isLetter_ ? QStringLiteral("字母详情 · %1").arg(key)
                           : QStringLiteral("组合详情 · %1").arg(key));

  // Metadata badge
  QString metaBadge;
  if (isLetter_ && !keyStd.empty()) {
    metaBadge = QString::fromStdString(core::KeyboardLayout::fingerName(keyStd[0]));
  } else if (!isLetter_ && keyStd.size() >= 2) {
    const auto cat = core::KeyboardLayout::bigramCategory(keyStd[0], keyStd[1]);
    metaBadge = QString::fromStdString(core::categoryDisplayName(cat));
  }

  const core::Mode mode = isLetter_ ? core::Mode::Letter : core::Mode::Bigram;
  const auto focusMap = core::AdaptiveEngine::computeFocusStatus(mode, sessions_, impact_);
  QString stBadge;
  if (auto it = focusMap.find(keyStd); it != focusMap.end()) {
    stBadge = focusStateBadge(it->second.status, pal);
  }

  const QString badgeBg = ThemeManager::blendOver(pal.accentSoft, pal.surface).name();
  titleLabel_->setText(
      QStringLiteral(
          "<span style=\"font-family:%9;font-size:22px;font-weight:700;"
          "background:%1;color:%2;padding:3px 10px;border-radius:8px;\">%3</span>"
          " &nbsp;<span style='font-size:16px;font-weight:600;color:%4;'>%5</span>"
          " &nbsp;<span style='font-size:12px;color:%6;'>%7</span>%8")
          .arg(badgeBg,
               pal.accent.name(),
               htmlEsc(key),
               pal.text.name(),
               isLetter_ ? QStringLiteral("字母详情") : QStringLiteral("组合详情"),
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
          "<div style='font-size:11px;color:%3;'>样本次数</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%4</div>"
          "<div style='font-size:11px;color:%3;'>词内平均耗时</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%5</div>"
          "<div style='font-size:11px;color:%3;'>比同类耗时（平滑）</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%6</div>"
          "<div style='font-size:11px;color:%3;'>出错率%7</div></td>"
          "<td width='20%'><div style='font-size:17px;font-weight:700;color:%1;'>%8</div>"
          "<div style='font-size:11px;color:%3;'>每千词可省</div></td>"
          "</tr></table>")
          .arg(pal.text.name())
          .arg(sampleN)
          .arg(pal.textMuted.name(), latStr, exStr, errStr, errSub, impStr));

  // Build item detail report & sparklines
  const auto report = core::MetricsEngine::buildItemDetail(sessions_, isLetter_, keyStd);

  std::vector<std::optional<double>> latSeries;
  std::vector<std::optional<double>> errSeries;
  latSeries.reserve(report.history.size());
  errSeries.reserve(report.history.size());
  for (const auto& pt : report.history) {
    latSeries.push_back(pt.meanLatMs);
    errSeries.push_back(pt.errRate * 100.0);
  }

  latSpark_->setSeries(QStringLiteral("历次词内耗时变化"), latSeries, QStringLiteral("ms"),
                       pal.accent, expectedLat);
  errSpark_->setSeries(QStringLiteral("历次出错率变化"), errSeries, QStringLiteral("%"),
                       pal.err, std::nullopt);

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
              .arg(pal.text.name(), pal.textMuted.name(), pal.border.name(), pal.accent.name(),
                   ThemeManager::monoCss());

  if (isLetter_) {
    html += QStringLiteral("<h4>最拖慢「%1」的前接组合</h4>").arg(htmlEsc(key));
    if (report.topSlowBigrams.empty()) {
      html += QStringLiteral("<div class='muted'>样本不足</div>");
    } else {
      html += QStringLiteral("<table class='list'>");
      for (const auto& [bg, impactMs] : report.topSlowBigrams) {
        QString catStr;
        if (bg.size() >= 2) {
          catStr = QString::fromStdString(
              core::categoryDisplayName(core::KeyboardLayout::bigramCategory(bg[0], bg[1])));
        }
        std::optional<double> singleLat;
        QString extraInfo;
        double saveSec = impactMs / 1000.0;
        if (auto it = impact_.bigrams.find(bg); it != impact_.bigrams.end()) {
          singleLat = it->second.lat;
          if (it->second.latN > 0.0) {
            extraInfo = QStringLiteral(" · 比同类 %1").arg(formatSignedMs(it->second.exLatSigned));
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
          errInfo = QStringLiteral(" · 错 %1%").arg(it->second.errRate() * 100.0, 0, 'f', 1);
        }
        const QString singleLatStr =
            singleLat ? QStringLiteral("%1 ms").arg(std::round(*singleLat), 0, 'f', 0)
                      : QStringLiteral("—");
        const QString saveInfo = QStringLiteral(" · 每千词可省 %1 秒").arg(saveSec, 0, 'f', 1);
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
  html += QStringLiteral("<h4>常见错法</h4>");
  if (report.confusions.empty() && report.topConfusions.empty()) {
    html += QStringLiteral("<div class='muted'>暂无出错记录</div>");
  } else if (!report.confusions.empty()) {
    html += QStringLiteral("<table class='list'>");
    for (const auto& entry : report.confusions) {
      const QString leftLabel =
          QStringLiteral("%1 → %2")
              .arg(QString::fromStdString(core::KeyboardLayout::visibleChar(entry.expected)),
                   QString::fromStdString(core::KeyboardLayout::visibleChar(entry.typed)));
      const QString kindName = QString::fromStdString(core::errorKindDisplayName(entry.kind));
      const QString suffix = kindName.isEmpty() ? QString() : QStringLiteral(" · %1").arg(htmlEsc(kindName));
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2 次%3</td></tr>")
                  .arg(htmlEsc(leftLabel))
                  .arg(entry.count)
                  .arg(suffix);
    }
    html += QStringLiteral("</table>");
  } else {
    html += QStringLiteral("<table class='list'>");
    for (const auto& [typedStr, count] : report.topConfusions) {
      // Entries are either a single typed char (expected char implied by the key) or an
      // explicit "expected>typed" pair; both render as "expected → typed".
      char expectedCh = '\0';
      char typedCh = '\0';
      if (const auto sep = typedStr.find('>'); sep != std::string::npos && sep > 0 && sep + 1 < typedStr.size()) {
        expectedCh = typedStr[0];
        typedCh = typedStr[sep + 1];
      } else if (!typedStr.empty()) {
        typedCh = typedStr[0];
        if (isLetter_ && !keyStd.empty()) {
          expectedCh = keyStd[0];
        } else if (!isLetter_ && keyStd.size() >= 2) {
          // Bigram errors land on its second key, except transpositions ("th" typed as "h…"),
          // which are charged at the first key with the second key as the typed char.
          expectedCh = (typedCh == keyStd[1]) ? keyStd[0] : keyStd[1];
        }
      }
      QString leftLabel;
      QString relStr;
      if (expectedCh != '\0' && typedCh != '\0') {
        const std::string ckKey = std::string(1, expectedCh) + ">" + std::string(1, typedCh);
        std::optional<core::ConfusionMeta> meta;
        if (auto it = agg_.confMeta.find(ckKey); it != agg_.confMeta.end()) {
          meta = it->second;
        }
        relStr = QString::fromStdString(core::KeyboardLayout::relationDescription(expectedCh, typedCh, meta));
        leftLabel = QStringLiteral("%1 → %2")
                        .arg(QString::fromStdString(core::KeyboardLayout::visibleChar(expectedCh)),
                             QString::fromStdString(core::KeyboardLayout::visibleChar(typedCh)));
      } else {
        leftLabel = QString::fromStdString(typedStr);
      }
      const QString relSuffix = relStr.isEmpty() ? QString() : QStringLiteral(" · %1").arg(htmlEsc(relStr));
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2 次%3</td></tr>")
                  .arg(htmlEsc(leftLabel))
                  .arg(count)
                  .arg(relSuffix);
    }
    html += QStringLiteral("</table>");
  }

  // Slow words
  html += QStringLiteral("<h4>最慢 / 易错关联词</h4>");
  if (report.topSlowWords.empty()) {
    html += QStringLiteral("<div class='muted'>暂无关联词样本</div>");
  } else {
    html += QStringLiteral("<table class='list'>");
    for (const auto& sw : report.topSlowWords) {
      html += QStringLiteral("<tr><td class='mono'>%1</td><td class='right'>%2 ms · %3 次</td></tr>")
                  .arg(htmlEsc(QString::fromStdString(sw.word)))
                  .arg(std::round(sw.meanLatMs), 0, 'f', 0)
                  .arg(sw.n);
    }
    html += QStringLiteral("</table>");
  }

  detailsBrowser_->setHtml(html);
}

} // namespace weakkey::ui
