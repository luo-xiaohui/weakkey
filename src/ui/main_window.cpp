#include "ui/main_window.hpp"

#include "core/adaptive_engine.hpp"
#include "core/custom_text_generator.hpp"
#include "core/metrics_engine.hpp"
#include "storage/backup_codec.hpp"
#include "storage/track_settings.hpp"
#include "storage/import_service.hpp"
#include "ui/control_metrics.hpp"
#include "ui/demo_data.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/dialogs/custom_text_dialog.hpp"
#include "ui/dialogs/data_dialog.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/dialogs/lexicon_import_dialog.hpp"
#include "ui/dialogs/lexicon_manager_dialog.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/views/practice_view.hpp"
#include "ui/views/stats_view.hpp"
#include "ui/widgets/deck_picker_popover.hpp"
#include "ui/widgets/scatter_plot.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionButton>
#include <QTimer>
#include <QUrl>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <unordered_set>

namespace weakkey::ui {

namespace {

const char* const kGeometryKey = "window/geometry";
const char* const kKeyboardDimKey = "ui/keyboardDim";
const char* const kRepoUrl = "https://github.com/luo-xiaohui/weakkey";
constexpr int64_t kBackupNudgeMs = 7LL * 24 * 3600 * 1000;
#ifdef Q_OS_WIN
constexpr int kPopoverRadius = 0;  // opaque popup; DWM rounds the window on Windows 11
#else
constexpr int kPopoverRadius = 12;
#endif

std::string statsTabNameForIndex(int idx) {
  switch (idx) {
    case 0: return "overview";
    case 1: return "trend";
    case 2: return "weakness";
    case 3: return "errors";
    case 4: return "records";
    default: return "overview";
  }
}

QColor withAlphaHelper(QColor c, double a) {
  c.setAlphaF(static_cast<float>(a));
  return c;
}

QString nativeShortcut(const QKeySequence& seq) {
  return seq.toString(QKeySequence::NativeText);
}

void sortByStart(std::vector<core::SessionRecord>& v) {
  std::stable_sort(v.begin(), v.end(), [](const core::SessionRecord& a, const core::SessionRecord& b) {
    return a.startedAtMs < b.startedAtMs;
  });
}

void repolish(QWidget* w) {
  if (!w) return;
  w->style()->unpolish(w);
  w->style()->polish(w);
  w->update();
}

// Unified toolbar deck picker button with a crisp 10x10 chevron matching QComboBox::down-arrow.
class DeckPickerButton final : public QPushButton {
 public:
  explicit DeckPickerButton(QWidget* parent = nullptr) : QPushButton(parent) {}

 protected:
  void paintEvent(QPaintEvent*) override {
    QStyleOptionButton opt;
    initStyleOption(&opt);
    opt.text.clear();
    QPainter p(this);
    style()->drawControl(QStyle::CE_PushButton, &opt, &p, this);

    const auto& pal = ThemeManager::instance().palette();
    p.setRenderHint(QPainter::Antialiasing);

    QString label = text();
    label.replace(QStringLiteral("&&"), QStringLiteral("&"));
    const int chevX = width() - 18;
    const int chevY = (height() - 10) / 2;
    const QRect textRect(10, 0, std::max(0, chevX - 14), height());
    p.setFont(font());
    p.setPen(isEnabled() ? pal.text : pal.textFaint);
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, label);

    // 10x10 thin chevron identical to ThemeManager's ensureGlyph("chev-down", pal.textMuted, false).
    QPen pen(isEnabled() ? pal.textMuted : pal.textFaint, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    QPainterPath chev;
    chev.moveTo(chevX + 2.0, chevY + 3.5);
    chev.lineTo(chevX + 5.0, chevY + 6.5);
    chev.lineTo(chevX + 8.0, chevY + 3.5);
    p.drawPath(chev);
  }
};

// Keep the full button text accessible even though the shortcut is painted separately.
class RoundButton final : public QPushButton {
 public:
  RoundButton(const QString& key, QWidget* parent) : QPushButton(key, parent), key_(key) {}

  QSize sizeHint() const override {
    ensurePolished();
    return {contentWidth() + 12, tokens::kControlHeight};
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QStyleOptionButton opt;
    initStyleOption(&opt);
    opt.text.clear();
    QPainter p(this);
    style()->drawControl(QStyle::CE_PushButton, &opt, &p, this);
    const auto& pal = ThemeManager::instance().palette();
    const int start = (width() - contentWidth()) / 2;
    const int keyX = width() - start - keyWidth();
    if (!label().isEmpty()) {
      p.setPen(pal.text);
      p.drawText(QRect(start, 0, keyX - start - kGap, height()), Qt::AlignCenter, label());
    }
    const QRect cap(keyX, (height() - 18) / 2, keyWidth(), 18);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(pal.border);
    p.setBrush(pal.surfaceAlt);
    p.drawRoundedRect(QRectF(cap).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    p.setFont(keyFont());
    p.setPen(pal.textMuted);
    p.drawText(cap, Qt::AlignCenter, key_);
  }

 private:
  static constexpr int kGap = 5;
  const QString key_;
  QString label() const { return text().chopped(key_.size()).trimmed(); }
  QFont keyFont() const { return ThemeManager::monoFont(11, QFont::Medium); }
  int keyWidth() const { return QFontMetrics(keyFont(), this).horizontalAdvance(key_) + 8; }
  int contentWidth() const {
    return keyWidth() + (label().isEmpty() ? 0 : fontMetrics().horizontalAdvance(label()) + kGap);
  }
};

// Compact iOS/macOS-style slider switch. Plain QAbstractButton subclass (no Q_OBJECT needed).
class SwitchButton : public QAbstractButton {
 public:
  explicit SwitchButton(QWidget* parent = nullptr) : QAbstractButton(parent) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    anim_ = new QVariantAnimation(this);
    anim_->setDuration(140);
    anim_->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
      pos_ = v.toReal();
      update();
    });
    QObject::connect(this, &QAbstractButton::toggled, this, [this](bool on) {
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

  QSize sizeHint() const override { return {38, 22}; }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    const ThemePalette& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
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
    const double x = track.left() + 2.0 + t * (track.width() - d - 4.0);
    p.setBrush(QColor(0, 0, 0, 40));
    p.drawEllipse(QRectF(x, track.top() + 2.6, d, d));
    p.setBrush(Qt::white);
    p.drawEllipse(QRectF(x, track.top() + 2.0, d, d));
  }

 private:
  QVariantAnimation* anim_ = nullptr;
  double pos_ = 0.0;
};

} // namespace

MainWindow::MainWindow(std::unique_ptr<storage::ISessionRepository> repo,
                       const QString& dbPath,
                       QWidget* parent)
    : QMainWindow(parent),
      repo_(std::move(repo)),
      memoryOnly_(!repo_ || dynamic_cast<const storage::InMemorySessionRepository*>(repo_.get()) != nullptr ||
                  dbPath.isEmpty()),
      dbPath_(dbPath) {
  setWindowTitle(QStringLiteral("WeakKey"));
#ifdef Q_OS_MACOS
  setWindowFlag(Qt::WindowFullscreenButtonHint, true);
#endif

  setupUi();
  setupActionsAndMenus();
  restoreWindowState();
  loadFromRepository();
  recomputeDerivedStats();

  ThemeManager::instance().setThemeMode(settings_.theme);
  if (auto* app = qobject_cast<QApplication*>(QApplication::instance())) {
    ThemeManager::instance().applyToApplication(app);
  }

  practiceView_->setHistoryCache(&historyCache_);
  statsView_->setHistoryCache(&historyCache_);
  pushWordBanksToViews();
  settings_.keyboardDimmed = keyboardVisual() == 1;
  practiceView_->setKeyboardDimmed(settings_.keyboardDimmed);

  syncToolbarControls();
  updatePracticeControlsVisibility();
  retranslateUi();

  // Settings first, so the very first generated group already uses the stored mode / length /
  // manual focus; the history snapshot then triggers exactly one generation.
  practiceView_->refreshSettings(settings_);
  practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
  statsDirty_ = true;  // built on first visit to the stats page

  connect(&I18n::instance(), &I18n::languageChanged, this, &MainWindow::retranslateUi);
}

storage::ISessionRepository* MainWindow::activeRepo() const {
  return demoMode_ && demoRepo_ ? demoRepo_.get() : repo_.get();
}

void MainWindow::setDatabaseOpenFailure(const QString& error) {
  setStorageWarning([error] {
    return L("Couldn't open the local database (%1). Running in memory — this session's rounds won't be kept after you quit.",
             "无法打开本地 SQLite 数据库（%1），当前已降级为内存模式，关闭应用后数据将不会保留。")
        .arg(error);
  });
  updateBackupIndicator();
}

void MainWindow::setStorageWarning(std::function<QString()> message) {
  storageWarningText_ = std::move(message);
  if (!storageBanner_) return;
  const QString text = storageWarningText_ ? storageWarningText_() : QString();
  storageBanner_->setText(text);
  storageBanner_->setVisible(!text.isEmpty());
}

void MainWindow::saveSettingsOrWarn() {
  try {
    settings_.rememberTrack();
    if (auto* repo = activeRepo()) repo->saveSettings(settings_);
    if(!demoMode_) QSettings().setValue(QStringLiteral("v3/trackSettings"),
      QString::fromStdString(storage::json::stringify(storage::trackSettingsJson(settings_))));
  } catch (const std::exception& ex) {
    const QString err = QString::fromUtf8(ex.what());
    setStorageWarning([err] { return L("Couldn't save settings: %1", "保存设置失败：%1").arg(err); });
  }
}

void MainWindow::showNotice(std::function<QString()> message, int msec) {
  if (!noticeLabel_) return;
  noticeText_ = std::move(message);
  noticeLabel_->setText(noticeText_ ? noticeText_() : QString());
  noticeLabel_->show();
  noticeTimer_->start(std::max(800, msec));
}

void MainWindow::setupUi() {
  auto* central = new QWidget(this);
  auto* root = new QVBoxLayout(central);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  // Compact, self-explanatory top bar: every control carries its own meaning (no captions).
  auto* topBar = new QFrame(central);
  topBar->setObjectName(QStringLiteral("topToolbar"));
  topBar->setFixedHeight(tokens::kToolbarHeight);
  auto* topOuter = new QHBoxLayout(topBar);
  topOuter->setContentsMargins(14, 8, 14, 8);
  topOuter->setSpacing(8);

  brandBtn_ = new QPushButton(QStringLiteral(" WeakKey"), topBar);
  brandBtn_->setObjectName(QStringLiteral("brandBtn"));
  brandBtn_->setFixedHeight(tokens::kControlHeight);
  brandBtn_->setIcon(QApplication::windowIcon());
  brandBtn_->setIconSize(QSize(24, 24));
  brandBtn_->setCursor(Qt::PointingHandCursor);
  brandBtn_->setFocusPolicy(Qt::NoFocus);
  brandBtn_->setContextMenuPolicy(Qt::CustomContextMenu);
  topOuter->addWidget(brandBtn_);

  // Practice-only controls container
  practiceToolbarGroup_ = new QWidget(topBar);
  auto* pracLayout = new QHBoxLayout(practiceToolbarGroup_);
  pracLayout->setContentsMargins(0, 0, 0, 0);
  pracLayout->setSpacing(8);

  deckPickerBtn_ = new DeckPickerButton(practiceToolbarGroup_);
  deckPickerBtn_->setObjectName(QStringLiteral("deckPickerBtn"));
  deckPickerBtn_->setFixedHeight(tokens::kControlHeight);
  deckPickerBtn_->setCursor(Qt::PointingHandCursor);
  deckPickerBtn_->setFocusPolicy(Qt::NoFocus);

  modeCombo_ = new QComboBox(practiceToolbarGroup_);
  modeCombo_->setObjectName(QStringLiteral("modeCombo"));
  modeCombo_->setFocusPolicy(Qt::NoFocus);
  modeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  for (core::Mode m : core::kModeOrder) {
    modeCombo_->addItem(QString(), static_cast<int>(m));
  }

  lenSpin_ = new QSpinBox(practiceToolbarGroup_);
  lenSpin_->setObjectName(QStringLiteral("lenSpin"));
  lenSpin_->setRange(10, 200);
  lenSpin_->setSingleStep(5);
  lenSpin_->setValue(40);
  lenSpin_->setKeyboardTracking(false);
  lenSpin_->setFocusPolicy(Qt::ClickFocus);
  lenSpin_->installEventFilter(this);

  targetAccCombo_ = new QComboBox(practiceToolbarGroup_);
  targetAccCombo_->setObjectName(QStringLiteral("targetAccCombo"));
  targetAccCombo_->setFocusPolicy(Qt::NoFocus);
  targetAccCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  for (int pct = 90; pct <= 99; ++pct) {
    targetAccCombo_->addItem(QStringLiteral("%1%").arg(pct), pct);
  }

  auto* grpBox = new QFrame(practiceToolbarGroup_);
  grpBox->setObjectName(QStringLiteral("tbSegPair"));
  grpBox->setFixedHeight(tokens::kControlHeight);
  auto* grpLay = new QHBoxLayout(grpBox);
  grpLay->setContentsMargins(0, 0, 0, 0);
  grpLay->setSpacing(0);
  retryTbBtn_ = new RoundButton(QStringLiteral("Esc"), grpBox);
  retryTbBtn_->setObjectName(QStringLiteral("tbSegLeft"));
  nextTbBtn_ = new RoundButton(QStringLiteral("Tab"), grpBox);
  nextTbBtn_->setObjectName(QStringLiteral("tbSegRight"));
  for (QPushButton* b : {retryTbBtn_, nextTbBtn_}) {
    b->setFixedHeight(tokens::kControlHeight);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
    grpLay->addWidget(b);
  }

  pracLayout->addWidget(deckPickerBtn_);
  pracLayout->addWidget(modeCombo_);
  pracLayout->addWidget(lenSpin_);
  pracLayout->addWidget(targetAccCombo_);
  pracLayout->addWidget(grpBox);
  topOuter->addWidget(practiceToolbarGroup_);
  topOuter->addStretch(1);

  // [Practice | Stats] segmented navigation
  auto* navSeg = new QFrame(topBar);
  navSeg->setObjectName(QStringLiteral("navSeg"));
  navSeg->setFixedHeight(tokens::kControlHeight);
  auto* navLay = new QHBoxLayout(navSeg);
  navLay->setContentsMargins(2, 2, 2, 2);
  navLay->setSpacing(2);
  practiceNavBtn_ = new QPushButton(navSeg);
  statsNavBtn_ = new QPushButton(navSeg);
  auto* navGroup = new QButtonGroup(navSeg);
  navGroup->setExclusive(true);
  for (QPushButton* b : {practiceNavBtn_, statsNavBtn_}) {
    b->setProperty("navSegBtn", true);
    b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    b->setCheckable(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
    navGroup->addButton(b);
    navLay->addWidget(b);
  }
  practiceNavBtn_->setChecked(true);
  topOuter->addWidget(navSeg);

  // Display settings stay reachable from every page (also via ⌘, / Ctrl+,).
  displayBtn_ = new QPushButton(topBar);
  displayBtn_->setObjectName(QStringLiteral("displayBtn"));
  displayBtn_->setCursor(Qt::PointingHandCursor);
  displayBtn_->setFocusPolicy(Qt::NoFocus);
  topOuter->addWidget(displayBtn_);

  dataBtn_ = new QPushButton(topBar);
  dataBtn_->setObjectName(QStringLiteral("dataBtn"));
  dataBtn_->setCursor(Qt::PointingHandCursor);
  dataBtn_->setFocusPolicy(Qt::NoFocus);
  topOuter->addWidget(dataBtn_);
  root->addWidget(topBar);

  // Demo banner
  demoBanner_ = new QFrame(central);
  demoBanner_->setObjectName(QStringLiteral("demoBanner"));
  auto* dbLay = new QHBoxLayout(demoBanner_);
  dbLay->setContentsMargins(20, 6, 20, 6);
  dbLay->setSpacing(10);
  demoLabel_ = new QLabel(demoBanner_);
  demoLabel_->setObjectName(QStringLiteral("demoLabel"));
  demoExitBtn_ = new QPushButton(demoBanner_);
  demoExitBtn_->setObjectName(QStringLiteral("demoExit"));
  demoExitBtn_->setCursor(Qt::PointingHandCursor);
  demoExitBtn_->setFocusPolicy(Qt::NoFocus);
  dbLay->addWidget(demoLabel_, 1);
  dbLay->addWidget(demoExitBtn_);
  demoBanner_->hide();
  root->addWidget(demoBanner_);
  connect(demoExitBtn_, &QPushButton::clicked, this, &MainWindow::exitDemoMode);

  // Storage error banner (hidden unless a database error occurs)
  storageBanner_ = new QLabel(central);
  storageBanner_->setObjectName(QStringLiteral("storageBanner"));
  storageBanner_->setWordWrap(true);
  storageBanner_->setContentsMargins(20, 8, 20, 8);
  storageBanner_->hide();
  root->addWidget(storageBanner_);

  // Unsaved-session banner with recovery actions
  unsavedBanner_ = new QFrame(central);
  unsavedBanner_->setObjectName(QStringLiteral("unsavedBanner"));
  auto* ubLay = new QHBoxLayout(unsavedBanner_);
  ubLay->setContentsMargins(20, 6, 20, 6);
  ubLay->setSpacing(10);
  unsavedLabel_ = new QLabel(unsavedBanner_);
  unsavedLabel_->setObjectName(QStringLiteral("unsavedLabel"));
  unsavedLabel_->setWordWrap(true);
  unsavedRetryBtn_ = new QPushButton(unsavedBanner_);
  unsavedRetryBtn_->setObjectName(QStringLiteral("unsavedRetry"));
  unsavedRetryBtn_->setCursor(Qt::PointingHandCursor);
  unsavedRetryBtn_->setFocusPolicy(Qt::NoFocus);
  unsavedRetryBtn_->setHidden(memoryOnly_);
  unsavedExportBtn_ = new QPushButton(unsavedBanner_);
  unsavedExportBtn_->setObjectName(QStringLiteral("unsavedExport"));
  unsavedExportBtn_->setCursor(Qt::PointingHandCursor);
  unsavedExportBtn_->setFocusPolicy(Qt::NoFocus);
  ubLay->addWidget(unsavedLabel_, 1);
  ubLay->addWidget(unsavedRetryBtn_);
  ubLay->addWidget(unsavedExportBtn_);
  unsavedBanner_->hide();
  root->addWidget(unsavedBanner_);
  connect(unsavedRetryBtn_, &QPushButton::clicked, this, [this]() {
    const auto before = static_cast<long long>(pendingUnsaved_.size());
    if (retryPendingSaves()) {
      showNotice([before] { return L("Saved %1 to the local database", "已补存 %1练习记录到本地数据库").arg(sessionsText(before)); });
    } else {
      showNotice([] { return L("Still can't write to the database — export a backup first.", "仍然无法写入数据库，建议先导出备份"); });
    }
    practiceView_->focusTypingArea();
  });
  connect(unsavedExportBtn_, &QPushButton::clicked, this, &MainWindow::openDataDialog);

  // Transient info notice (auto-hides)
  noticeLabel_ = new QLabel(central);
  noticeLabel_->setObjectName(QStringLiteral("noticeBanner"));
  noticeLabel_->setWordWrap(true);
  noticeLabel_->setContentsMargins(20, 6, 20, 6);
  noticeLabel_->hide();
  root->addWidget(noticeLabel_);
  noticeTimer_ = new QTimer(this);
  noticeTimer_->setSingleShot(true);
  connect(noticeTimer_, &QTimer::timeout, noticeLabel_, [this]() {
    noticeLabel_->hide();
    noticeText_ = nullptr;
  });

  // Main stacked views: 0 = PracticeView, 1 = StatsView
  mainStack_ = new QStackedWidget(central);
  practiceView_ = new PracticeView(mainStack_);
  statsView_ = new StatsView(mainStack_);
  auto advance=[this](core::TrainingEngineV3& eng,bool persist) {
    if(demoMode_)return;
    const auto key=core::clockKey(eng.metrics.scope());
    auto it=std::find_if(clockMarks_.begin(),clockMarks_.end(),[&](const auto& mark){return mark.scopeKey==key;});
    const auto now=QDateTime::currentDateTime();
    const auto ts=now.toMSecsSinceEpoch();
    const auto day=static_cast<int>((ts+now.offsetFromUtc()*1000LL)/86400000);
    if(it!=clockMarks_.end()) {
      const auto obj=storage::json::parse(it->json);
      const auto* saved=obj.isNumber()?&obj:obj.find("maxTs");
      const auto* date=obj.find("day");
      eng.advanceClock(saved && saved->isNumber() && saved->number()>=0 && saved->number()<=8640000000000000. ?
                       static_cast<std::int64_t>(saved->number()):0,
                       date && date->isNumber() && date->number()>=0 && date->number()<=100000001 ?
                       static_cast<int>(date->number()):0);
    }
    eng.advanceClock(ts,day);
    if(!persist || !activeRepo())return;
    const auto& h=eng.metrics.health();
    core::ClockWatermark mark{key,storage::json::stringify(storage::json::Value::Object{
       {"maxTs",h.maxObservedTsMs},{"day",h.maxObservedDay}})};
    storage::BackupExtras patch;
    patch.clockWatermarks.push_back(mark);
    try {
      activeRepo()->insertBackup({},patch);
      if(it==clockMarks_.end())clockMarks_.push_back(mark);
      else *it=mark;
    } catch(const std::exception& e) {
      const auto error=QString::fromUtf8(e.what());
      setStorageWarning([error]{return error;});
    }
  };
  practiceView_->syncClock=[advance](auto& eng){advance(eng,true);};
  statsView_->syncClock=[advance](auto& eng){advance(eng,false);};
  mainStack_->addWidget(practiceView_);
  mainStack_->addWidget(statsView_);
  root->addWidget(mainStack_, 1);

  // Esc inside StatsView returns to PracticeView
  auto* statsEscShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), statsView_);
  statsEscShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(statsEscShortcut, &QShortcut::activated, this, &MainWindow::switchToPracticeView);

  setCentralWidget(central);

  // Toolbar / banner theme colours
  auto applyChromeStyles = [this, topBar]() {
    const auto& pal = ThemeManager::instance().palette();
    const QColor tbBg = pal.toolbar;
    const QColor pill = pal.pill;
    const QColor segOn = pal.navSelected;
    topBar->setStyleSheet(
        QStringLiteral(
            "QFrame#topToolbar { background: %1; border-bottom: 1px solid %2; }"
            "QPushButton#brandBtn { border: none; border-radius: 8px; padding: 0px 8px 0px 4px;"
            "  background: transparent; color: %6; font-size: 18px; font-weight: 700; }"
            "QPushButton#brandBtn:hover { background: %5; }"
            "QPushButton#brandBtn:pressed { background: %2; }"
            "QPushButton#tbSegLeft, QPushButton#tbSegRight { background: %4; border: 1px solid %2;"
            "  border-radius: 8px; padding: 0px; font-size: 12px; }"
            "QPushButton#tbSegLeft { border-top-right-radius: 0px; border-bottom-right-radius: 0px; }"
            "QPushButton#tbSegRight { border-left: none; border-top-left-radius: 0px; border-bottom-left-radius: 0px; }"
            "QPushButton#tbSegLeft:hover, QPushButton#tbSegRight:hover { background: %5; }"
            "QPushButton#tbSegLeft:pressed, QPushButton#tbSegRight:pressed { background: %7; }"
            "QPushButton#displayBtn, QPushButton#dataBtn { padding: 0px 12px; }"
            "QPushButton#deckPickerBtn { background: %4; border: 1px solid %2; border-radius: 8px;"
            "  padding: 0px 26px 0px 10px; color: %6; font-size: 13px; font-weight: 500; }"
            "QPushButton#deckPickerBtn:hover { background: %4; border-color: %9; }"
            "QPushButton#deckPickerBtn:pressed, QPushButton#deckPickerBtn[popupOpen='true'] {"
            "  background: %5; border-color: %9; }"
            "QPushButton#displayBtn:hover, QPushButton#dataBtn:hover { background: %5; border-color: %9; }"
            "QPushButton#displayBtn:pressed, QPushButton#dataBtn:pressed,"
            "QPushButton#displayBtn[popupOpen='true'] { background: %5; border-color: %9; }"
            "QFrame#navSeg { background: %7; border: 1px solid %2; border-radius: 8px; }"
            "QPushButton[navSegBtn='true'] { border: none; border-radius: 6px; background: transparent;"
            "  color: %3; padding: 0px 10px; }"
            "QPushButton[navSegBtn='true']:hover:!checked { color: %6; }"
            "QPushButton[navSegBtn='true']:checked { background: %8; color: %6; font-weight: 600;"
            "  border: 1px solid %2; }")
            .arg(tbBg.name(), pal.border.name(), pal.textMuted.name(),
                 pal.surface.name(), pal.surfaceAlt.name(), pal.text.name(), pill.name(), segOn.name(),
                 pal.borderStrong.name()));
    storageBanner_->setStyleSheet(
        QStringLiteral("QLabel#storageBanner { background: %1; color: %2; font-size: 12px; font-weight: 500; }")
            .arg(ThemeManager::blendOver(pal.errSoft, pal.surface).name(), pal.err.name()));
    unsavedBanner_->setStyleSheet(
        QStringLiteral("QFrame#unsavedBanner { background: %1; border-bottom: 1px solid %3; }"
                       "QLabel#unsavedLabel { color: %2; font-size: 12px; font-weight: 600; background: transparent; }"
                       "QPushButton#unsavedRetry, QPushButton#unsavedExport { padding: 3px 12px; min-height: 18px;"
                       "  font-size: 12px; }"
                       "QPushButton#unsavedExport { background: %2; border-color: %2; color: %4; font-weight: 600; }")
            .arg(ThemeManager::blendOver(pal.errSoft, pal.surface).name(), pal.err.name(),
                 ThemeManager::blendOver(withAlphaHelper(pal.err, 0.35), pal.surface).name(),
                 pal.dark ? QStringLiteral("#1a1a1a") : QStringLiteral("#ffffff")));
    demoBanner_->setStyleSheet(
        QStringLiteral("QFrame#demoBanner { background: %1; border-bottom: 1px solid %2; }"
                       "QLabel#demoLabel { color: %3; font-size: 12px; font-weight: 600; background: transparent; }"
                       "QPushButton#demoExit { padding: 3px 12px; min-height: 18px; font-size: 12px; }")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(),
                 ThemeManager::blendOver(withAlphaHelper(pal.focus, 0.35), pal.surface).name(), pal.text.name()));
    noticeLabel_->setStyleSheet(
        QStringLiteral("QLabel#noticeBanner { background: %1; color: %2; font-size: 12px; }")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.text.name()));
    fitToolbarControls();
    updateBackupIndicator();
  };
  applyChromeStyles();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, applyChromeStyles);

  connect(brandBtn_, &QPushButton::clicked, this, &MainWindow::switchToPracticeView);
  connect(brandBtn_, &QPushButton::customContextMenuRequested, this, [this](const QPoint& pos) {
    QMenu menu(this);
    QAction* back = menu.addAction(L("Back to practice", "返回打字练习"));
    QAction* about = menu.addAction(L("About WeakKey…", "关于 WeakKey…"));
    QAction* chosen = menu.exec(brandBtn_->mapToGlobal(pos));
    QTimer::singleShot(0, this, [this] { resyncWidgetHover(brandBtn_); });
    if (chosen == back) {
      switchToPracticeView();
    } else if (chosen == about) {
      showAboutDialog();
    }
  });
  connect(retryTbBtn_, &QPushButton::clicked, this, [this]() {
    switchToPracticeView();
    practiceView_->startFreshSession(true);
    practiceView_->focusTypingArea();
  });
  connect(nextTbBtn_, &QPushButton::clicked, this, [this]() {
    switchToPracticeView();
    practiceView_->startFreshSession(false);
    practiceView_->focusTypingArea();
  });

  // Toolbar connections
  connect(deckPickerBtn_, &QPushButton::clicked, this, &MainWindow::openDeckPicker);
  connect(modeCombo_, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
    const auto mode = static_cast<core::Mode>(modeCombo_->itemData(idx).toInt());
    if (mode == core::Mode::Custom) {
      openCustomTextDialog(/*fromModePicker=*/true);
    } else {
      selectMode(mode);
    }
    practiceView_->focusTypingArea();
  });
  connect(modeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
    if (width() <= 940) updateCompactToolbar();
  });

  connect(lenSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    settings_.len = std::clamp(val, 10, 200);
    saveSettingsOrWarn();
    practiceView_->refreshSettings(settings_);
  });
  connect(lenSpin_, &QSpinBox::editingFinished, this, [this] {
    if (practiceView_->isVisible()) practiceView_->focusTypingArea();
  });

  connect(targetAccCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.targetAcc = targetAccCombo_->itemData(idx).toInt();
    saveSettingsOrWarn();
    practiceView_->refreshSettings(settings_);
    refreshStatsView();
    practiceView_->focusTypingArea();
  });
  connect(targetAccCombo_, qOverload<int>(&QComboBox::activated), this, [this](int) {
    practiceView_->focusTypingArea();
  });

  connect(displayBtn_, &QPushButton::clicked, this, &MainWindow::openDisplayMenu);
  connect(dataBtn_, &QPushButton::clicked, this, &MainWindow::openDataDialog);

  connect(practiceNavBtn_, &QPushButton::clicked, this, &MainWindow::switchToPracticeView);
  connect(statsNavBtn_, &QPushButton::clicked, this, [this]() { switchToStatsTab(-1); });

  // PracticeView signals
  connect(practiceView_, &PracticeView::sessionCompleted, this, &MainWindow::onSessionCompleted);
  connect(practiceView_, &PracticeView::saveCustomSessionRequested, this, &MainWindow::onSessionCompleted);
  connect(practiceView_,&PracticeView::openUnitRequested,this,[this](const QString& key,const core::ScopeKey& scope){
    DetailDialog::V3Context ctx;
    ctx.scope=scope;
    ctx.track=v3::parseTrack(scope.track).value_or(v3::Track::En);
    ctx.scheme=v3::parseSchemeId(scope.schemeId).value_or(v3::SchemeId::None);
    core::TrainingEngineV3 eng(scope);
    for(const auto& s:sessions_)eng.append(s);
    if(statsView_->syncClock)statsView_->syncClock(eng);
    const auto snapshot=eng.metrics.impact();
    const auto id=key.toStdString();
    ctx.displayLabel=fmt::v3UnitLabel(id,ctx.track);
    if(snapshot.units.contains(id))ctx.causal=snapshot.units.at(id);
    if(eng.capsules().contains(id))ctx.capsule=eng.capsules().at(id);
    openV3DetailDialogFor(key,ctx);
  });
  connect(practiceView_, &PracticeView::openDetailRequested, this,
          [this](bool isLetter, const QString& key, const core::ScopeKey& scope) { openDetailDialogFor(isLetter, key, {}, scope); });
  connect(practiceView_, &PracticeView::openStatsRequested, this, [this]() { switchToStatsTab(0); });
  connect(practiceView_, &PracticeView::calibrationWeaknessRequested, this, [this](const QString& key) {
    switchToStatsTab(2);
    statsView_->showCalibrationWeakness(practiceView_->currentRound(), key);
  });
  connect(practiceView_, &PracticeView::clearManualFocusRequested, this,
          [this](core::Mode mode, const core::ScopeKey& scope) { clearManualFocus(mode, scope); });
  connect(practiceView_, &PracticeView::switchModeRequested, this, &MainWindow::selectMode);
  connect(practiceView_, &PracticeView::editCustomTextRequested, this, [this]() { openCustomTextDialog(false); });

  // StatsView signals (merge ONLY filter/tab fields to preserve backupTsMs and other settings)
  connect(statsView_, &StatsView::filterSettingsChanged, this,
          [this](core::StatsRange range, const QString& statsMode, const QString& statsTab, int minBigramN) {
            settings_.statsRange = range;
            settings_.statsMode = statsMode.toStdString();
            settings_.statsTab = statsTab.toStdString();
            settings_.minBigramN = std::clamp(minBigramN, 1, 200);
            saveSettingsOrWarn();
          });
  connect(statsView_, &StatsView::basisChanged, this, [this](const QString& basis) {
    settings_.basis = basis.toStdString();
    saveSettingsOrWarn();
  });
  connect(statsView_, &StatsView::startPracticeRequested, this, &MainWindow::switchToPracticeView);
  connect(statsView_, &StatsView::exploreDemoRequested, this, &MainWindow::enterDemoMode);
  connect(statsView_, &StatsView::openDetailRequested, this,
          [this](bool isLetter, const QString& key, const QStringList& nearby) {
            openDetailDialogFor(isLetter, key, nearby, statsView_->currentStatsScope());
          });
  connect(statsView_, &StatsView::openV3DetailRequested, this, &MainWindow::openV3DetailDialogFor);
  connect(statsView_, &StatsView::clearManualFocusRequested, this,
          [this](bool isLetter, const core::ScopeKey& scope) {
            clearManualFocus(isLetter ? core::Mode::Letter : core::Mode::Bigram, scope);
          });
  connect(statsView_, &StatsView::toggleManualFocusRequested, this,
          [this](bool isLetter, const QString& key, const core::ScopeKey& scope) {
            onToggleManualFocus(isLetter, key, true, scope);
          });
  for (auto* plot : statsView_->findChildren<ScatterPlotWidget*>()) {
    connect(plot, &ScatterPlotWidget::undoFocusRequested, this, &MainWindow::undoManualFocus);
  }
  connect(statsView_, &StatsView::deleteSessionRequested, this, &MainWindow::onDeleteSession);
  connect(statsView_, &StatsView::replaySessionRequested, this, &MainWindow::replayRecord);
  connect(statsView_, &StatsView::startDrillRequested, this, [this](const QString& sessionId) {
    if (blockDuringTimedTest()) return;
    const std::string idStd = sessionId.toStdString();
    for (const auto& s : sessions_) {
      if (s.id == idStd) {
        auto it = summaries_.find(s.id);
        const core::SessionSummary sum =
            (it != summaries_.end()) ? it->second : core::MetricsEngine::computeSummary(s);
        const core::SessionRecord rec = s;
        switchToPracticeView();
        practiceView_->startDrillForRecord(rec, sum);
        break;
      }
    }
  });
}

void MainWindow::setupActionsAndMenus() {
  auto makeAction = [this](const QKeySequence& seq, std::function<void()> fn) {
    auto* act = new QAction(this);
    if (!seq.isEmpty()) act->setShortcut(seq);
    act->setShortcutContext(Qt::WindowShortcut);
    connect(act, &QAction::triggered, this, [cb = std::move(fn)]() { cb(); });
    return act;
  };
  // Standard edit commands act on whichever widget has focus (text fields, browsers, tables).
  auto editAction = [makeAction](QKeySequence::StandardKey key, const char* slot) {
    return makeAction(QKeySequence(key), [slot]() {
      if (QWidget* fw = QApplication::focusWidget()) QMetaObject::invokeMethod(fw, slot);
    });
  };

  practiceAct_ = makeAction(QKeySequence(Qt::CTRL | Qt::Key_1), [this]() { switchToPracticeView(); });
  statsAct_ = makeAction(QKeySequence(Qt::CTRL | Qt::Key_2), [this]() { switchToStatsTab(-1); });
  dataAct_ = makeAction(QKeySequence(Qt::CTRL | Qt::Key_E), [this]() { openDataDialog(); });
  // ⌘, opens Display from any page (no forced jump back to Practice).
  displayAct_ = makeAction(QKeySequence(Qt::CTRL | Qt::Key_Comma),
                           [this]() { QTimer::singleShot(0, this, &MainWindow::openDisplayMenu); });
  displayAct_->setMenuRole(QAction::PreferencesRole);
  aboutAct_ = makeAction(QKeySequence(), [this]() { showAboutDialog(); });
  aboutAct_->setMenuRole(QAction::AboutRole);
  demoAct_ = makeAction(QKeySequence(), [this]() { demoMode_ ? exitDemoMode() : enterDemoMode(); });
  restartAct_ = makeAction(QKeySequence(), [this]() {
    switchToPracticeView();
    practiceView_->startFreshSession(true);
  });
  nextAct_ = makeAction(QKeySequence(), [this]() {
    switchToPracticeView();
    practiceView_->startFreshSession(false);
  });
  backToAutoAct_ = makeAction(QKeySequence(), [this]() { clearManualFocus(settings_.mode); });
  customEditAct_ = makeAction(QKeySequence(), [this]() { openCustomTextDialog(false); });
  undoAct_ = editAction(QKeySequence::Undo, "undo");
  redoAct_ = editAction(QKeySequence::Redo, "redo");
  cutAct_ = editAction(QKeySequence::Cut, "cut");
  copyAct_ = editAction(QKeySequence::Copy, "copy");
  pasteAct_ = editAction(QKeySequence::Paste, "paste");
  selectAllAct_ = editAction(QKeySequence::SelectAll, "selectAll");
  minimizeAct_ = makeAction(QKeySequence(Qt::CTRL | Qt::Key_M), [this]() { showMinimized(); });
  zoomAct_ = makeAction(QKeySequence(), [this]() { isMaximized() ? showNormal() : showMaximized(); });
  fullScreenAct_ = makeAction(QKeySequence::FullScreen, [this]() {
    if (isFullScreen()) {
      setWindowState(windowState() & ~Qt::WindowFullScreen);
    } else {
      showFullScreen();
    }
  });
  fullScreenAct_->setShortcutContext(Qt::ApplicationShortcut);
  addAction(fullScreenAct_);
  githubAct_ = makeAction(QKeySequence(), []() { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kRepoUrl))); });
  issuesAct_ = makeAction(QKeySequence(),
                          []() { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kRepoUrl) + QStringLiteral("/issues"))); });

  modeActGroup_ = new QActionGroup(this);
  for (core::Mode m : core::kModeOrder) {
    QAction* a = makeAction(QKeySequence(), [this, m]() {
      if (m == core::Mode::Custom) openCustomTextDialog(true);
      else selectMode(m);
    });
    a->setCheckable(true);
    a->setData(static_cast<int>(m));
    modeActGroup_->addAction(a);
    modeActs_.push_back(a);
  }

  const Qt::Key digitKeys[] = {Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4, Qt::Key_5};
  for (int i = 0; i < 5; ++i) {
    tabActs_.push_back(makeAction(QKeySequence(Qt::CTRL | Qt::SHIFT | digitKeys[i]), [this, i]() { switchToStatsTab(i); }));
  }

  langActGroup_ = new QActionGroup(this);
  for (Language lang : {Language::System, Language::English, Language::Chinese}) {
    QAction* a = makeAction(QKeySequence(), [this, lang]() { setLanguage(static_cast<int>(lang)); });
    a->setCheckable(true);
    a->setData(static_cast<int>(lang));
    langActGroup_->addAction(a);
    langActs_.push_back(a);
  }
  themeActGroup_ = new QActionGroup(this);
  for (core::ThemeMode tm : {core::ThemeMode::Auto, core::ThemeMode::Light, core::ThemeMode::Dark}) {
    QAction* a = makeAction(QKeySequence(), [this, tm]() {
      settings_.theme = tm;
      ThemeManager::instance().setThemeMode(tm);
      saveSettingsOrWarn();
    });
    a->setCheckable(true);
    a->setData(static_cast<int>(tm));
    themeActGroup_->addAction(a);
    themeActs_.push_back(a);
  }

#ifdef Q_OS_MACOS
  // Native global menu bar: WeakKey / Practice / Edit / View / Data / Window / Help.
  QMenuBar* mb = menuBar();
  QMenu* appMenu = mb->addMenu(QStringLiteral("WeakKey"));
  appMenu->addAction(aboutAct_);    // moved into the application menu by AboutRole
  appMenu->addAction(displayAct_);  // "Settings…" (⌘,) via PreferencesRole
  practiceMenu_ = mb->addMenu(QString());
  practiceMenu_->addAction(restartAct_);
  practiceMenu_->addAction(nextAct_);
  practiceMenu_->addSeparator();
  for (QAction* a : modeActs_) practiceMenu_->addAction(a);
  practiceMenu_->addAction(customEditAct_);
  practiceMenu_->addSeparator();
  practiceMenu_->addAction(backToAutoAct_);
  editMenu_ = mb->addMenu(QString());
  editMenu_->addAction(undoAct_);
  editMenu_->addAction(redoAct_);
  editMenu_->addSeparator();
  editMenu_->addAction(cutAct_);
  editMenu_->addAction(copyAct_);
  editMenu_->addAction(pasteAct_);
  editMenu_->addAction(selectAllAct_);
  viewMenu_ = mb->addMenu(QString());
  viewMenu_->addAction(practiceAct_);
  viewMenu_->addAction(statsAct_);
  viewMenu_->addSeparator();
  for (QAction* a : tabActs_) viewMenu_->addAction(a);
  viewMenu_->addSeparator();
  languageMenu_ = viewMenu_->addMenu(QString());
  for (QAction* a : langActs_) languageMenu_->addAction(a);
  themeMenu_ = viewMenu_->addMenu(QString());
  for (QAction* a : themeActs_) themeMenu_->addAction(a);
  viewMenu_->addSeparator();
  viewMenu_->addAction(fullScreenAct_);
  dataMenu_ = mb->addMenu(QString());
  dataMenu_->addAction(dataAct_);
  dataMenu_->addSeparator();
  dataMenu_->addAction(demoAct_);
  windowMenu_ = mb->addMenu(QString());
  windowMenu_->addAction(minimizeAct_);
  windowMenu_->addAction(zoomAct_);
  helpMenu_ = mb->addMenu(QString());
  helpMenu_->addAction(githubAct_);
  helpMenu_->addAction(issuesAct_);
#else
  // Windows keeps a clean chrome without a menu bar; shortcuts stay active on the window.
  for (QAction* a : {practiceAct_, statsAct_, dataAct_, displayAct_}) {
    addAction(a);
  }
  for (QAction* a : tabActs_) {
    addAction(a);
  }
#endif
}

namespace {
QString lengthSuffix(v3::Track track, bool compact) {
  const auto caps = v3::capabilities(track);
  if (track == v3::Track::Keys) return compact ? L("g", "串") : L(" groups", " 串");
  if (caps.isCode) return compact ? L("c", "字") : L(" chars", " 字符");
  if (caps.isChinese) return compact ? L("c", "字") : L(" chars", " 字");
  return compact ? L("w", "词") : L(" words", " 词");
}
}  // namespace

void MainWindow::retranslateUi() {
  const v3::Track curTrack = v3::parseTrack(settings_.track).value_or(v3::Track::En);
  const auto caps = v3::capabilities(curTrack);
  const bool zhTrack = caps.isChinese;
  const bool codeTrack = caps.isCode;
  const auto modeText = [curTrack](core::Mode m) {
    return m == core::Mode::Custom ? fmt::modeForTrack(m, curTrack) + QStringLiteral("…") : fmt::modeForTrack(m, curTrack);
  };
  {
    const QSignalBlocker b(modeCombo_);
    modeCombo_->clear();
    for (core::Mode m : core::kModeOrder) {
      if (!settings_.allowsMode(m) || (zhTrack && m == core::Mode::Custom)) continue;
      modeCombo_->addItem(modeText(m), static_cast<int>(m));
    }
    const int mIdx = modeCombo_->findData(static_cast<int>(settings_.mode));
    modeCombo_->setCurrentIndex(mIdx >= 0 ? mIdx : 0);
  }
  modeCombo_->setToolTip(L("Practice mode", "练习模式"));
  lenSpin_->setSuffix(lengthSuffix(curTrack, false));
  lenSpin_->setToolTip(codeTrack ? L("Characters per round", "每组字符数")
                       : zhTrack ? L("Characters per round", "每组字数")
                       : curTrack == v3::Track::Keys ? L("Letter groups per round", "每组多少串")
                                                     : L("Words per round", "每组词数"));
  updateDeckCapsuleLabel();
  targetAccCombo_->setToolTip(L("Target accuracy — the pacer and advice adapt to it", "目标准确率：领跑和建议会据此调整"));
  retryTbBtn_->setToolTip(L("Restart this round (Esc)", "重来本组（Esc）"));
  nextTbBtn_->setToolTip(L("Skip to a new round (Tab)", "换一组（Tab）"));
  practiceNavBtn_->setText(T("nav.practice"));
  statsNavBtn_->setText(T("nav.stats"));
  displayBtn_->setText(T("nav.display"));
  dataBtn_->setText(T("nav.data"));
  demoLabel_->setText(T("demo.banner"));
  demoExitBtn_->setText(T("demo.exit"));
  unsavedRetryBtn_->setText(L("Retry save", "重试保存"));
  unsavedExportBtn_->setText(L("Export full backup", "导出完整备份"));

  practiceAct_->setText(T("nav.practice"));
  statsAct_->setText(T("nav.stats"));
  dataAct_->setText(L("Export / Import…", "导出 / 导入…"));
  displayAct_->setText(L("Display Settings…", "显示设置…"));
  aboutAct_->setText(L("About WeakKey", "关于 WeakKey"));
  demoAct_->setText(demoMode_ ? T("demo.exit") : T("demo.try_sample"));
  restartAct_->setText(L("Restart Round  (Esc)", "重来本组  (Esc)"));
  nextAct_->setText(L("Next Round  (Tab)", "下一组  (Tab)"));
  backToAutoAct_->setText(T("focus.back_to_auto"));
  customEditAct_->setText(L("Edit Custom Text…", "编辑自定义文本…"));
  undoAct_->setText(L("Undo", "撤销"));
  redoAct_->setText(L("Redo", "重做"));
  cutAct_->setText(L("Cut", "剪切"));
  copyAct_->setText(L("Copy", "拷贝"));
  pasteAct_->setText(L("Paste", "粘贴"));
  selectAllAct_->setText(L("Select All", "全选"));
  minimizeAct_->setText(L("Minimize", "最小化"));
  zoomAct_->setText(L("Zoom", "缩放"));
  if (fullScreenAct_) {
    fullScreenAct_->setText(isFullScreen() ? L("Exit Full Screen", "退出全屏") : L("Enter Full Screen", "进入全屏"));
  }
  githubAct_->setText(L("WeakKey on GitHub", "WeakKey GitHub 主页"));
  issuesAct_->setText(L("Report an Issue…", "反馈问题…"));
  for (QAction* a : modeActs_) a->setText(modeText(static_cast<core::Mode>(a->data().toInt())));
  const char* tabKeys[] = {"stats.tab.overview", "stats.tab.trend", "stats.tab.weakness",
                           "stats.tab.errors", "stats.tab.records"};
  for (std::size_t i = 0; i < tabActs_.size(); ++i) {
    tabActs_[i]->setText(QStringLiteral("%1 · %2").arg(T("nav.stats"), T(tabKeys[i])));
  }
  const char* langKeys[] = {"lang.system", "lang.en", "lang.zh"};
  for (std::size_t i = 0; i < langActs_.size(); ++i) {
    langActs_[i]->setText(T(langKeys[i]));
    langActs_[i]->setChecked(langActs_[i]->data().toInt() == static_cast<int>(I18n::instance().language()));
  }
  const char* themeKeys[] = {"theme.auto", "theme.light", "theme.dark"};
  for (std::size_t i = 0; i < themeActs_.size(); ++i) {
    themeActs_[i]->setText(T(themeKeys[i]));
    themeActs_[i]->setChecked(themeActs_[i]->data().toInt() == static_cast<int>(ThemeManager::instance().themeMode()));
  }
  if (practiceMenu_) practiceMenu_->setTitle(T("nav.practice"));
  if (editMenu_) editMenu_->setTitle(L("Edit", "编辑"));
  if (viewMenu_) viewMenu_->setTitle(L("View", "显示"));
  if (languageMenu_) languageMenu_->setTitle(L("Language", "语言"));
  if (themeMenu_) themeMenu_->setTitle(L("Theme", "主题"));
  if (dataMenu_) dataMenu_->setTitle(T("nav.data"));
  if (windowMenu_) windowMenu_->setTitle(L("Window", "窗口"));
  if (helpMenu_) helpMenu_->setTitle(L("Help", "帮助"));

  // Tooltips carry the platform-native shortcut text (⌘1 on macOS, Ctrl+1 elsewhere).
  brandBtn_->setToolTip(L("WeakKey %1 · back to practice (%2) · right-click: About", "WeakKey %1 · 返回打字练习（%2）· 右键：关于")
                            .arg(QApplication::applicationVersion(), nativeShortcut(practiceAct_->shortcut())));
  practiceNavBtn_->setToolTip(L("Typing practice (%1)", "打字练习（%1）").arg(nativeShortcut(practiceAct_->shortcut())));
  statsNavBtn_->setToolTip(L("Records & charts (%1; %2 and up switch tabs)", "记录与图表（%1；%2 起切换子页）")
                               .arg(nativeShortcut(statsAct_->shortcut()),
                                    nativeShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_1))));
  displayBtn_->setToolTip(L("Keyboard, layout, heatmap, pacer, theme and language (%1)", "键盘、布局、热力图、领跑、主题与语言（%1）")
                              .arg(nativeShortcut(displayAct_->shortcut())));
  if (storageWarningText_) storageBanner_->setText(storageWarningText_());
  if (noticeText_ && noticeLabel_->isVisible()) noticeLabel_->setText(noticeText_());
  updateUnsavedBanner();
  updateBackupIndicator();
  fitToolbarControls();
  updateCompactToolbar();
}

void MainWindow::fitToolbarControls() {
  if (!dataBtn_) return;
  constexpr int height = tokens::kControlHeight;
  if (deckPickerBtn_) fitDeckCapsuleWidth(deckPickerBtn_, height);
  fitComboBoxWidth(modeCombo_, height);
  fitComboBoxWidth(targetAccCombo_, height);
  fitSpinBoxWidth(lenSpin_, QString::number(lenSpin_->maximum()), height);

  const auto buttonWidth = [](QPushButton* button) {
    button->ensurePolished();
    QStyleOptionButton opt;
    opt.initFrom(button);
    opt.text = button->text();
    QFont font = button->font();
    // Reserve the checked border and weight on both navigation segments.
    if (button->isCheckable()) {
      font.setWeight(QFont::DemiBold);
      opt.state |= QStyle::State_On;
    }
    const QFontMetricsF fm(font, button);
    const QSize textSize(static_cast<int>(std::ceil(detail::measureTextExtent(fm, opt.text))),
                         static_cast<int>(std::ceil(fm.height())));
    return button->style()->sizeFromContents(QStyle::CT_PushButton, &opt, textSize, button).width();
  };
  const auto fitPair = [&](QPushButton* left, QPushButton* right, int minWidth = 0) {
    const int width = std::max({minWidth, buttonWidth(left), buttonWidth(right)});
    left->setFixedWidth(width);
    right->setFixedWidth(width);
  };
  const int roundWidth = std::max(retryTbBtn_->sizeHint().width(), nextTbBtn_->sizeHint().width());
  retryTbBtn_->setFixedWidth(roundWidth);
  nextTbBtn_->setFixedWidth(roundWidth);
  fitPair(practiceNavBtn_, statsNavBtn_);
  fitPair(displayBtn_, dataBtn_, 68);
  displayBtn_->setFixedHeight(height);
  dataBtn_->setFixedHeight(height);
}

void MainWindow::showEvent(QShowEvent* event) {
  QMainWindow::showEvent(event);
  if (auto* handle = windowHandle()) {
    connect(handle, &QWindow::screenChanged, this, &MainWindow::fitToolbarControls, Qt::UniqueConnection);
  }
  fitToolbarControls();
}

void MainWindow::changeEvent(QEvent* event) {
  QMainWindow::changeEvent(event);
  if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
    // Let the new font/style propagate to child widgets before measuring.
    QTimer::singleShot(0, this, &MainWindow::fitToolbarControls);
  } else if (event->type() == QEvent::WindowStateChange) {
    if (fullScreenAct_) {
      fullScreenAct_->setText(isFullScreen() ? L("Exit Full Screen", "退出全屏") : L("Enter Full Screen", "进入全屏"));
    }
    updateCompactToolbar();
  }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
  if (watched == lenSpin_ && event->type() == QEvent::KeyPress &&
      static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
    lenSpin_->setValue(lenSpin_->value());  // discard uncommitted input
    practiceView_->focusTypingArea();
    return true;
  }
  if (watched == displayPopup_) {
    if (event->type() == QEvent::MouseButtonPress) {
      // Qt clears this attribute at the start of each popup mouse press.
      displayPopup_->setAttribute(Qt::WA_NoMouseReplay);
    } else if (event->type() == QEvent::Hide) {
      resetDisplayButton();
    }
  }
  return QMainWindow::eventFilter(watched, event);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
  QMainWindow::resizeEvent(event);
  updateCompactToolbar();
}

// 5-breakpoint responsive toolbar: >1080, 941-1080, 861-940, 720-860, <=719.
void MainWindow::updateCompactToolbar() {
  if (!brandBtn_) return;
  const int w = width();
  const bool practice = mainStack_->currentIndex() == 0;
  auto* row = brandBtn_->parentWidget()->layout();

  int margin = 14;
  int spacing = 8;
  if (w <= 719) {
    margin = 4;
    spacing = 3;
  } else if (w <= 860) {
    margin = 6;
    spacing = 4;
  } else if (w <= 940) {
    margin = 8;
    spacing = 6;
  } else if (w <= 1080) {
    margin = 10;
    spacing = 6;
  }
  row->setContentsMargins(margin, 8, margin, 8);
  row->setSpacing(spacing);
  practiceToolbarGroup_->layout()->setSpacing(spacing);

  const bool shortcutsOnly = practice && w < 1080;
  const QString restart = shortcutsOnly ? QStringLiteral("Esc") : L("Restart Esc", "重来 Esc");
  const QString next = shortcutsOnly ? QStringLiteral("Tab") : L("Next Tab", "换组 Tab");
  if (retryTbBtn_->text() != restart || nextTbBtn_->text() != next) {
    retryTbBtn_->setText(restart);
    nextTbBtn_->setText(next);
    fitToolbarControls();
  }

  const bool compactBrand = practice && w <= 940;
  const QString compactText = brandBtn_->icon().isNull() ? QStringLiteral("W") : QString();
  brandBtn_->setText(compactBrand ? compactText : QStringLiteral(" WeakKey"));

  if (modeCombo_) {
    if (practice && w <= 940) {
      fitComboBoxCurrentWidth(modeCombo_, tokens::kControlHeight);
    } else {
      fitComboBoxWidth(modeCombo_, tokens::kControlHeight);
    }
  }
  if (targetAccCombo_) {
    targetAccCombo_->setVisible(w > 860);
  }
  if (lenSpin_) {
    const v3::Track curTrack = v3::parseTrack(settings_.track).value_or(v3::Track::En);
    const QString wantSuffix = lengthSuffix(curTrack, practice && w <= 940);
    if (lenSpin_->suffix() != wantSuffix) {
      lenSpin_->setSuffix(wantSuffix);
      fitSpinBoxWidth(lenSpin_, QString::number(lenSpin_->maximum()), tokens::kControlHeight);
    }
  }
  if (deckPickerBtn_) {
    updateDeckCapsuleLabel();
  }
}

// Initial size fits the available screen area (e.g. 1366×768 @125% laptops), then any saved
// geometry / maximized state from the previous run is restored.
void MainWindow::restoreWindowState() {
  QScreen* scr = QGuiApplication::primaryScreen();
  const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1280, 800);
  setMinimumSize(std::min(900, avail.width()), std::min(560, avail.height()));
  const QSize want = QSize(1240, 780).boundedTo(avail.size() - QSize(24, 24)).expandedTo(minimumSize());
  resize(want);
  move(avail.center() - QPoint(want.width() / 2, want.height() / 2));

  const QByteArray geo = QSettings().value(QString::fromLatin1(kGeometryKey)).toByteArray();
  if (!geo.isEmpty()) {
    restoreGeometry(geo);
  }
}

void MainWindow::saveWindowState() {
  QSettings().setValue(QString::fromLatin1(kGeometryKey), saveGeometry());
}

void MainWindow::closeEvent(QCloseEvent* event) {
  while (!pendingUnsaved_.empty() || !realPendingUnsaved_.empty()) {
    if (!realPendingUnsaved_.empty()) {
      // Retry/export must operate on the real history, never on the demo repository.
      event->ignore();
      QMessageBox box(QMessageBox::Warning, L("Unsaved practice rounds", "有练习记录尚未保存"),
                      L("Your practice history outside the demo has %1 saved only in memory.",
                        "你的真实练习记录中还有 %1 尚未保存。")
                          .arg(sessionsText(static_cast<long long>(realPendingUnsaved_.size()))),
                      QMessageBox::NoButton, this);
      box.setInformativeText(L("Exit the demo to save your rounds or export a full backup before quitting.",
                               "请先退出演示，保存真实练习记录或导出完整备份后再退出应用。"));
      auto* leave = box.addButton(T("demo.exit"), QMessageBox::AcceptRole);
      auto* backup = box.addButton(L("Exit demo and export…", "退出演示并导出备份…"), QMessageBox::ActionRole);
      box.setDefaultButton(leave);
      box.setEscapeButton(box.addButton(L("Cancel", "取消"), QMessageBox::RejectRole));
      box.exec();
      if (box.clickedButton() == leave || box.clickedButton() == backup) {
        exitDemoMode();
        if (!demoMode_ && box.clickedButton() == backup) openDataDialog();
      }
      return;
    }
    const auto unbacked = static_cast<long long>(unbackedPendingIds().size());
    if (unbacked == 0) break;
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(L("Unsaved practice rounds", "有练习记录尚未保存"));
    box.setText(L("%1 only in memory and not backed up.", "还有 %1练习记录仅在内存中，尚未备份。").arg(sessionsText(unbacked)));
    QString advice = memoryOnly_ ? L("WeakKey is running in memory — quitting now loses these rounds. Export a full backup first.",
                                     "当前为内存模式，直接退出会丢失这些记录。请先导出完整备份。")
                                 : L("Quitting now loses these rounds. Retry saving or export a full backup first.",
                                     "直接退出会丢失这些记录。请先重试保存或导出完整备份。");
    if (!lastSaveError_.isEmpty()) {
      advice += L("\nLast error: %1", "\n最近一次错误：%1").arg(lastSaveError_);
    }
    box.setInformativeText(advice);
    QPushButton* retryBtn = memoryOnly_ ? nullptr : box.addButton(L("Retry save", "重试保存"), QMessageBox::AcceptRole);
    QPushButton* exportBtn = box.addButton(L("Export full backup…", "导出完整备份…"), QMessageBox::ActionRole);
    QPushButton* quitBtn = box.addButton(L("Quit anyway", "仍然退出"), QMessageBox::DestructiveRole);
    QPushButton* cancelBtn = box.addButton(L("Cancel", "取消"), QMessageBox::RejectRole);
    box.setDefaultButton(retryBtn ? retryBtn : exportBtn);
    box.setEscapeButton(cancelBtn);
    box.exec();
    QAbstractButton* clicked = box.clickedButton();
    if (retryBtn && clicked == retryBtn) {
      if (!retryPendingSaves()) {
        continue;  // still failing: ask again
      }
      break;
    }
    if (clicked == exportBtn) {
      if (demoMode_) exitDemoMode();
      openDataDialog();
      event->ignore();
      return;
    }
    if (clicked == quitBtn) {
      break;
    }
    event->ignore();
    return;
  }
  saveWindowState();
  QMainWindow::closeEvent(event);
}

void MainWindow::loadFromRepository() {
  if (!repo_) {
    setStorageWarning([] { return L("The local database isn't initialised — data stays in memory.", "本地数据库未初始化，当前数据仅保存在内存中。"); });
    return;
  }
  try {
    settings_ = repo_->loadSettings();
    if(settings_.trackPrefs.empty() && settings_.manualFocusByScope.empty()) {
      auto raw=QSettings().value(QStringLiteral("v3/trackSettings")).toString();
      if(!raw.isEmpty()) {
        try {storage::readTrackSettings(settings_,storage::json::parse(raw.toStdString()));}
        catch(const std::runtime_error&) { /* Keep SQLite defaults. */ }
      }
    }
    if (settings_.mode == core::Mode::Custom) settings_.mode = core::Mode::Letter;  // custom text is never persisted
    sessions_ = repo_->loadAllSessions();
    sortByStart(sessions_);
    auto extras=repo_->loadBackupExtras();
    clockMarks_=std::move(extras.clockWatermarks);
    wordBanks_=std::move(extras.wordBanks);
    resolveBank();
  } catch (const std::exception& ex) {
    const QString err = QString::fromUtf8(ex.what());
    setStorageWarning([err] { return L("Couldn't read the local database: %1", "读取本地数据库失败：%1").arg(err); });
  }
}

void MainWindow::recomputeDerivedStats() {
  // Summaries are cached per immutable session id; only new / changed suffixes are recomputed.
  historyCache_.setLayout(settings_.layout);
  historyCache_.sync(sessions_);
  summaries_ = historyCache_.summaries();
  agg_ = core::MetricsEngine::aggregate(sessions_);
  impact_ = historyCache_.impact();
}

void MainWindow::pushHistoryToViews() {
  recomputeDerivedStats();
  refreshDataDialog();
  updateBackupIndicator();
  practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
  refreshStatsView();
}

void MainWindow::refreshStatsView() {
  if (mainStack_ && mainStack_->currentIndex() == 1) {
    statsView_->refreshData(settings_, sessions_, summaries_, agg_, impact_);
    statsDirty_ = false;
  } else {
    statsDirty_ = true;
  }
}

void MainWindow::syncToolbarControls() {
  {
    const QSignalBlocker b1(modeCombo_);
    const int mIdx = modeCombo_->findData(static_cast<int>(settings_.mode));
    if (mIdx >= 0) modeCombo_->setCurrentIndex(mIdx);
  }
  {
    const QSignalBlocker b2(lenSpin_);
    lenSpin_->setValue(std::clamp(settings_.len, 10, 200));
    lenSpin_->setEnabled(settings_.mode != core::Mode::Test && settings_.mode != core::Mode::Custom);
  }
  {
    const QSignalBlocker b3(targetAccCombo_);
    const int target = settings_.targetAcc;
    int aIdx = targetAccCombo_->findData(target);
    if (aIdx < 0) {
      aIdx = 0;
      while (aIdx < targetAccCombo_->count() && targetAccCombo_->itemData(aIdx).toInt() < target) ++aIdx;
      targetAccCombo_->insertItem(aIdx, QStringLiteral("%1%").arg(target), target);
      fitComboBoxWidth(targetAccCombo_, tokens::kControlHeight);
    }
    targetAccCombo_->setCurrentIndex(aIdx);
  }
  for (QAction* a : modeActs_) {
    a->setChecked(a->data().toInt() == static_cast<int>(settings_.mode));
    a->setVisible(settings_.allowsMode(static_cast<core::Mode>(a->data().toInt())));
  }
  if (customEditAct_) customEditAct_->setEnabled(settings_.mode == core::Mode::Custom);
  if (backToAutoAct_) {
    backToAutoAct_->setEnabled((settings_.mode == core::Mode::Letter && !scopedManual(true).empty()) ||
                               (settings_.mode == core::Mode::Bigram && !scopedManual(false).empty()));
  }
}

bool MainWindow::customTextReady() const {
  const auto text = customTexts_.find(settings_.customKey());
  const auto prefs = settings_.trackPrefs.find("code");
  return text != customTexts_.end() && core::CustomTextGenerator::prepareForTrack(text->second, settings_.track,
      prefs != settings_.trackPrefs.end() && prefs->second.codeAutoSkipIndent).size() >= 10;
}

void MainWindow::selectMode(core::Mode mode) {
  if (!settings_.allowsMode(mode)) return;
  if (mode == core::Mode::Custom && !customTextReady()) {
    openCustomTextDialog(true);
    return;
  }
  settings_.mode = mode;
  saveSettingsOrWarn();
  syncToolbarControls();
  switchToPracticeView();
  practiceView_->refreshSettings(settings_);
  practiceView_->focusTypingArea();
}

void MainWindow::openCustomTextDialog(bool fromModePicker) {
  if(blockDuringTimedTest()) {syncToolbarControls();return;}
  const bool isZh = v3::capabilities(settings_.track).isChinese;
  CustomTextDialog dlg(customTexts_[settings_.customKey()], this, settings_.track == "code",
                       settings_.prefs("code").codeAutoSkipIndent, isZh);
  if (dlg.exec() == QDialog::Accepted) {
    if (isZh) selectTrack(v3::Track::En);
    customTexts_[settings_.customKey()] = dlg.request();
    practiceView_->setCustomTexts(customTexts_);
    const bool wasCustom = settings_.mode == core::Mode::Custom;
    settings_.mode = core::Mode::Custom;
    saveSettingsOrWarn();
    syncToolbarControls();
    switchToPracticeView();
    if (wasCustom) {
      if (!practiceView_->isTimedTestRunning()) practiceView_->startFreshSession(false);
    } else {
      practiceView_->refreshSettings(settings_);
    }
  } else if (dlg.importLexiconRequested()) {
    if (fromModePicker) syncToolbarControls();
    LexiconImportDialog wizard(this);
    if (wizard.exec() == QDialog::Accepted) {
      auto imported = wizard.importedBank();
      for (const auto& b : wordBanks_) {
        if (core::bankKey(b) == core::bankKey(imported)) {
          if (b.revision < std::numeric_limits<int>::max()) {
            imported.revision = std::max(imported.revision, b.revision + 1);
          }
          break;
        }
      }
      if (!imported.id.empty()) {
        bool saved = true;
        try {
          if (auto* repo = activeRepo()) repo->saveWordBank(imported);
        } catch (const std::exception& ex) {
          saved = false;
          const QString err = QString::fromUtf8(ex.what());
          setStorageWarning([err] { return L("Couldn't save imported lexicon: %1", "保存导入词库失败：%1").arg(err); });
        }
        if (saved) {
          bool found = false;
          for (auto& existing : wordBanks_) {
            if (core::bankKey(existing) == core::bankKey(imported)) {
              existing = imported;
              found = true;
              break;
            }
          }
          if (!found) wordBanks_.push_back(imported);
          if (!demoMode_) wordBanksDirtySinceBackup_ = true;
          pushWordBanksToViews();
          if (wizard.practiceImmediately()) {
            selectDeck(QString::fromStdString(core::bankKey(imported)));
            switchToPracticeView();
          } else {
            updateDeckCapsuleLabel();
            refreshStatsView();
          }
          updateBackupIndicator();
          refreshDataDialog();
        }
      }
    }
  } else if (fromModePicker) {
    syncToolbarControls();  // revert the picker to the active mode
  }
  practiceView_->focusTypingArea();
}

void MainWindow::updatePracticeControlsVisibility() {
  const bool inPractice = (mainStack_->currentIndex() == 0);
  practiceToolbarGroup_->setVisible(inPractice);
  const QSignalBlocker bp(practiceNavBtn_);
  const QSignalBlocker bs(statsNavBtn_);
  practiceNavBtn_->setChecked(inPractice);
  statsNavBtn_->setChecked(!inPractice);
  updateCompactToolbar();
}

void MainWindow::updateBackupIndicator() {
  if (!dataBtn_) return;
  QString tip = L("Export backups and analysis files, or import a backup (%1)", "导出备份、摘要或导入备份（%1）")
                    .arg(dataAct_ ? nativeShortcut(dataAct_->shortcut()) : QString());
  if (demoMode_) {
    dataBtn_->setToolTip(tip);
    return;
  }
  const auto unbackedIds = unbackedPendingIds();
  int unbacked = 0;
  int64_t oldestUnbacked = std::numeric_limits<int64_t>::max();
  for (const auto& s : sessions_) {
    if (s.startedAtMs > settings_.backupTsMs || unbackedIds.contains(s.id)) {
      ++unbacked;
      oldestUnbacked = std::min(oldestUnbacked, s.startedAtMs);
    }
  }
  const int64_t now = QDateTime::currentMSecsSinceEpoch();
  const bool writeFailing = !pendingUnsaved_.empty();
  const bool stale = unbacked > 0 && now - oldestUnbacked > kBackupNudgeMs;
  if (writeFailing) {
    tip += QStringLiteral("\n") + L("%1 couldn't be written to the database — export a backup.", "%1未能写入数据库，建议导出备份。")
                                      .arg(sessionsText(static_cast<long long>(pendingUnsaved_.size())));
  } else if (stale) {
    tip += QStringLiteral("\n") + L("%1 not backed up for more than 7 days.", "%1超过 7 天未备份。").arg(sessionsText(unbacked));
  }
  if (wordBanksDirtySinceBackup_) {
    tip += QStringLiteral("\n") + L("Custom lexicon changes are not backed up yet.", "自定义词库变动尚未备份。");
  }
  dataBtn_->setToolTip(tip);
}

void MainWindow::switchToStatsTab(int tabIndex) {
  const bool wasPractice = mainStack_->currentIndex() == 0;
  const int clamped = (tabIndex >= 0) ? std::clamp(tabIndex, 0, 4) : -1;
  if (clamped >= 0) {
    settings_.statsTab = statsTabNameForIndex(clamped);
  }
  mainStack_->setCurrentIndex(1);
  updatePracticeControlsVisibility();
  if (statsDirty_) {
    statsView_->refreshData(settings_, sessions_, summaries_, agg_, impact_);
    statsDirty_ = false;
  } else if (clamped >= 0) {
    statsView_->setCurrentTab(clamped);
  }
  statsView_->setFocus(Qt::OtherFocusReason);
  if (wasPractice && practiceView_->isTimedTestRunning()) {
    const QString sc = nativeShortcut(practiceAct_ ? practiceAct_->shortcut() : QKeySequence());
    showNotice([sc] { return L("The 60s test is still running · press %1 or Esc to get back", "60 秒标准测试仍在计时 · 按 %1 或 Esc 回到练习页继续").arg(sc); },
               5000);
  }
}

void MainWindow::switchToPracticeView() {
  mainStack_->setCurrentIndex(0);
  updatePracticeControlsVisibility();
  practiceView_->refreshSettings(settings_);
  practiceView_->focusTypingArea();
}

bool MainWindow::importBackupFiles(const QStringList& paths, QString* messageOut) {
  const auto fail = [&](const QString& message) {
    if (messageOut) *messageOut = message;
    return false;
  };
  std::vector<storage::ImportResult> batch;
  int invalidSkipped = 0;
  for (const auto& path : paths) {
    const QFileInfo info(path);
    const auto reject = [&](const QString& message) {
      return fail(paths.size() > 1 ? info.fileName() + L(": ", "：") + message : message);
    };
    if (!info.isFile()) return reject(fmt::backupError(storage::BackupErrorCode::FileReadFailure));
    if (static_cast<std::size_t>(info.size()) > storage::BackupCodec::kMaxFileBytes) {
      return reject(fmt::backupError(storage::BackupErrorCode::FileTooLarge,
                                     QString::number(storage::BackupCodec::kMaxFileBytes)));
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return reject(fmt::backupError(storage::BackupErrorCode::FileReadFailure));
    const QByteArray raw = file.readAll();
    file.close();

    auto parsed = storage::BackupCodec::parseBackupJson(std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())));
    if (!parsed.ok()) {
      return reject(fmt::backupError(parsed.errorCode, QString::fromStdString(parsed.errorParam)));
    }
    if (parsed.sessions.empty() && parsed.wordBanks.empty()) {
      QString msg = fmt::backupError(storage::BackupErrorCode::NoValidSessions);
      if (parsed.invalidSkipped > 0) {
        msg += L(" (%1 malformed entries skipped)", "（%1 条记录格式异常已跳过）").arg(parsed.invalidSkipped);
      }
      return reject(msg);
    }
    invalidSkipped += parsed.invalidSkipped;
    batch.push_back(std::move(parsed));
  }
  if (batch.empty()) return fail(fmt::backupError(storage::BackupErrorCode::FileReadFailure));
  const auto preferences = batch.front().preferences;
  const bool wasEmpty = sessions_.empty();

  auto* repo = activeRepo();
  if (!repo) return fail(fmt::backupError(storage::BackupErrorCode::StorageFailure, QStringLiteral("no repository")));
  std::unordered_set<std::string> have;
  have.reserve(sessions_.size());
  for (const auto& s : sessions_) have.insert(s.id);
  std::unordered_set<std::string> fileIds;
  int64_t fileMaxTs = 0;
  int added = 0, identicalSkipped = 0, conflicts = 0;
  std::size_t committed = 0;
  QString failure;
  for (auto& parsed : batch) {
    const std::vector<core::SessionRecord> incoming = parsed.sessions;
    const auto report = storage::ImportService::importParsed(*repo, std::move(parsed));
    if (!report.ok()) {
      failure = fmt::backupError(report.errorCode, QString::fromStdString(report.errorParam));
      setStorageWarning([code = report.errorCode, param = QString::fromStdString(report.errorParam)] {
        return fmt::backupError(code, param);
      });
      break;
    }
    ++committed;
    identicalSkipped += report.identicalSkipped;
    conflicts += report.conflicts;
    const std::unordered_set<std::string> inserted(report.insertedIds.begin(), report.insertedIds.end());
    for (const auto& s : incoming) {
      fileIds.insert(s.id);
      fileMaxTs = std::max(fileMaxTs, s.startedAtMs);
      if (inserted.contains(s.id) && have.insert(s.id).second) {
        sessions_.push_back(s);
        ++added;
      }
    }
  }
  // Volumes committed before a failure stay visible. Selecting all files again resumes.
  if (committed == 0) return fail(failure);

  try {
    auto extras=repo->loadBackupExtras();
    clockMarks_=std::move(extras.clockWatermarks);
    wordBanks_=std::move(extras.wordBanks);
  } catch (...) {
  }
  pushWordBanksToViews();
  updateDeckCapsuleLabel();
  sortByStart(sessions_);

  // Everything up to the newest imported round is backed up, unless an older local round is
  // missing from the file.
  int64_t minMissing = std::numeric_limits<int64_t>::max();
  for (const auto& s : sessions_) {
    if (!fileIds.count(s.id) && s.startedAtMs < minMissing) minMissing = s.startedAtMs;
  }
  const int64_t watermark = (minMissing == std::numeric_limits<int64_t>::max()) ? fileMaxTs
                                                                                : std::min(fileMaxTs, minMissing - 1);
  settings_.backupTsMs = std::max(settings_.backupTsMs, watermark);
  // Restoring onto a fresh install also restores the backed-up preferences.
  if (wasEmpty && preferences) {
    const int64_t keepTs = settings_.backupTsMs;
    preferences->applyTo(settings_);
    settings_.backupTsMs = keepTs;
    resolveBank();
    if (!settings_.activeBankId.empty()) {
      const std::string wantLang = v3::capabilities(settings_.track).isChinese?"zh":settings_.track;
      bool compatible = false;
      for (const auto& b : wordBanks_) {
        if (settings_.selects(b) && b.lang == wantLang) {
          compatible = true;
          break;
        }
      }
      if (!compatible) settings_.clearBank();
    }
    ThemeManager::instance().setThemeMode(settings_.theme);
    if (auto* app = qobject_cast<QApplication*>(QApplication::instance())) {
      ThemeManager::instance().applyToApplication(app);
    }
    retranslateUi();
    updateDeckCapsuleLabel();
    syncToolbarControls();
    setKeyboardVisual(settings_.kbMode == core::KeyboardDisplayMode::Hide ? 2 : settings_.keyboardDimmed ? 1 : 0);
  }
  saveSettingsOrWarn();
  pushHistoryToViews();
  if (!failure.isEmpty()) {
    return fail(L("%1 of %2 files imported, then: %3", "已导入 %1 / %2 个文件，随后出错：%3")
                    .arg(committed).arg(batch.size()).arg(failure));
  }

  if (messageOut) {
    QString msg = L("Imported %1 (%2 already here", "已导入 %1（%2 已存在").arg(sessionsText(added)).arg(identicalSkipped);
    if (conflicts > 0) msg += L(", %1 conflicting IDs kept as local", "，%1 条 ID 冲突保留本地").arg(conflicts);
    if (invalidSkipped > 0) msg += L(", %1 malformed skipped", "，格式异常跳过 %1 条").arg(invalidSkipped);
    msg += L(").", "）。");
    *messageOut = msg;
  }
  return true;
}

void MainWindow::openDetailDialogFor(bool isLetter, const QString& key, const QStringList& nearby, const core::ScopeKey& scope) {
  const bool useFiltered = (mainStack_ && mainStack_->currentIndex() == 1 && statsView_);
  auto toggleFromDetail = [this, scope](bool letter, const QString& item) {
    onToggleManualFocus(letter, item, false, scope);
  };
  core::AppSettings dlgSettings = settings_;
  dlgSettings.layout = scope.layout;
  dlgSettings.track = scope.track;
  dlgSettings.schemeId = scope.schemeId;
  // Keep global badges across filtered detail views and letter-to-pair navigation.
  core::HistoryCache other(dlgSettings.layout);
  const bool own = dlgSettings.layout == settings_.layout;
  auto& cache = own ? historyCache_ : other;
  const auto fullImp = own ? impact_ : core::MetricsEngine::computeImpact(sessions_, dlgSettings.layout);
  auto globalFocus = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, sessions_, fullImp, &cache);
  globalFocus.merge(core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, sessions_, fullImp, &cache));
  auto rounds = useFiltered ? statsView_->activeFilteredSessions() : sessions_;
  std::erase_if(rounds, [&](const auto& s) { return s.layout != scope.layout; });
  DetailDialog dlg(isLetter, key, nearby, rounds, core::MetricsEngine::aggregate(rounds), core::MetricsEngine::computeImpact(rounds),
                   dlgSettings, std::move(globalFocus), this);
  connect(&dlg, &DetailDialog::toggleManualFocusRequested, this, toggleFromDetail);
  dlg.exec();
}

void MainWindow::openV3DetailDialogFor(const QString& unitKey, const DetailDialog::V3Context& source) {
  auto ctx=source;
  if(ctx.track==v3::Track::ZhShuangpin) {
    core::EngineV3 eng(ctx.scope);
    for(const auto& row:sessions_)eng.append(row);
    ctx.shuangpinFadeLevel=practiceView_->effectiveFade(ctx.scope,unitKey.toStdString(),eng.impact());
    if(ctx.shuangpinFadeLevel)ctx.shuangpinSlotKey=unitKey;
  }
  const bool single=core::validFocus(ctx.scope.track,core::Mode::Letter,unitKey.toStdString());
  auto toggleFromDetail = [this,scope=ctx.scope](bool letter, const QString& item) {
    const auto mode=letter?core::Mode::Letter:core::Mode::Bigram;
    const auto key=item.toStdString();
    if(!core::validFocus(scope.track,mode,key)) return;
    auto& list=settings_.manualFor(scope,mode);
    if(!std::erase(list,key)) {
      if(list.size()>=4) list.erase(list.begin());
      list.push_back(key);
    }
    applyManualFocus();
  };
  auto resetFade = [this,scope=ctx.scope](const QString& slotKey) {
    practiceView_->resetShuangpinFadeSlot(slotKey,scope);
    showNotice([slotKey] {
      return L("Restored always-on Shuangpin hint for %1.", "已将双拼码位 %1 的提示恢复为常显。").arg(slotKey);
    });
  };
  const bool useFiltered = (mainStack_ && mainStack_->currentIndex() == 1 && statsView_);
  if (useFiltered) {
    const auto filtered = statsView_->activeFilteredSessions();
    if (filtered.size() != sessions_.size()) {
      const auto filtAgg = core::MetricsEngine::aggregate(filtered);
      const auto filtImp = core::MetricsEngine::computeImpact(filtered);
      DetailDialog dlg(single, unitKey, {}, filtered, filtAgg, filtImp, settings_, {}, this);
      dlg.setV3Context(ctx);
      connect(&dlg, &DetailDialog::toggleManualFocusRequested, this, toggleFromDetail);
      connect(&dlg, &DetailDialog::resetShuangpinFadeRequested, this, resetFade);
      dlg.exec();
      return;
    }
  }
  DetailDialog dlg(single, unitKey, {}, sessions_, agg_, impact_, settings_, {}, this);
  dlg.setV3Context(ctx);
  connect(&dlg, &DetailDialog::toggleManualFocusRequested, this, toggleFromDetail);
  connect(&dlg, &DetailDialog::resetShuangpinFadeRequested, this, resetFade);
  dlg.exec();
}

void MainWindow::resolveBank() {
  const core::WordBankRecord* found=nullptr;
  for(const auto& b:wordBanks_) if(settings_.selects(b)) {
    if(found){settings_.clearBank();return;}
    found=&b;
  }
  const auto cap=v3::capabilities(settings_.track);
  if(found && cap.supportsWordBank && found->lang==(cap.isChinese?"zh":"en")) settings_.activeBankHash=found->hash;
  else settings_.clearBank();
}

void MainWindow::pushWordBanksToViews() {
  if (practiceView_) practiceView_->setWordBanks(wordBanks_);
  if (statsView_) statsView_->setWordBanks(wordBanks_);
}

void MainWindow::resetDeckButton() {
  deckPopover_.clear();
  if (!deckPickerBtn_) return;
  deckPickerBtn_->setProperty("popupOpen", false);
  repolish(deckPickerBtn_);
  QTimer::singleShot(0, this, [this] {
    if (!deckPopover_) resyncWidgetHover(deckPickerBtn_);
  });
}

void MainWindow::updateDeckCapsuleLabel() {
  if (!deckPickerBtn_) return;
  const v3::Track track = v3::parseTrack(settings_.track).value_or(v3::Track::En);
  const v3::SchemeId scheme = v3::parseSchemeId(settings_.schemeId).value_or(v3::defaultSchemeForTrack(track));

  auto shortSchemeName = [](v3::SchemeId sc) -> QString {
    switch (sc) {
      case v3::SchemeId::Xiaohe: return L("Xiaohe", "小鹤");
      case v3::SchemeId::Ziranma: return L("Ziranma", "自然码");
      case v3::SchemeId::Microsoft: return L("Microsoft", "微软");
      case v3::SchemeId::Sogou: return L("Sogou", "搜狗");
      case v3::SchemeId::Abc: return L("ABC", "智能ABC");
      case v3::SchemeId::CodeSymbols: return L("Symbols", "符号");
      case v3::SchemeId::CodeCpp: return QStringLiteral("C++");
      case v3::SchemeId::CodePython: return QStringLiteral("Python");
      case v3::SchemeId::CodeJsts: return QStringLiteral("JS/TS");
      case v3::SchemeId::CodeJava: return QStringLiteral("Java");
      default: return schemeLabel(sc);
    }
  };

  QString customName;
  if (!settings_.activeBankId.empty()) {
    for (const auto& b : wordBanks_) {
      if (settings_.selects(b)) {
        customName = QString::fromStdString(b.name);
        break;
      }
    }
  }

  QString prefix;
  QString suffix;
  if (track == v3::Track::En) {
    prefix = L("English", "英文");
    suffix = customName;
  } else if (track == v3::Track::ZhQuanpin) {
    prefix = L("Quanpin", "全拼");
    suffix = customName;
  } else if (track == v3::Track::ZhShuangpin) {
    const QString spShort = shortSchemeName(v3::isShuangpinScheme(scheme) ? scheme : v3::SchemeId::Xiaohe);
    if (customName.isEmpty()) {
      prefix = L("Shuangpin", "双拼");
      suffix = spShort;
    } else {
      prefix = spShort;
      suffix = customName;
    }
  } else if (track == v3::Track::Keys) {
    prefix = trackLabel(track);
    suffix = schemeLabel(scheme);
  } else {
    prefix = L("Code", "编程");
    suffix = customName.isEmpty() ? shortSchemeName(scheme) : customName;
  }

  deckPickerBtn_->ensurePolished();
  const QFontMetricsF fm(deckPickerBtn_->font(), deckPickerBtn_);
  const QString sep = QStringLiteral(" · ");
  const int winW = width();
  const int maxCapsule = (winW > 0 && winW <= 940)
                             ? (I18n::instance().isChinese() ? 148 : 140)
                             : tokens::kDeckCapsuleMaxWidth;

  QString finalLabel = prefix;
  if (!suffix.isEmpty()) {
    const int maxSuffixPx = std::max(
        28,
        maxCapsule - 36 - static_cast<int>(std::ceil(detail::measureTextExtent(fm, prefix + sep))));
    finalLabel = prefix + sep + fm.elidedText(suffix, Qt::ElideRight, maxSuffixPx);
  }
  QString escaped = finalLabel;
  escaped.replace(QLatin1Char('&'), QStringLiteral("&&"));
  deckPickerBtn_->setText(escaped);
  fitDeckCapsuleWidth(deckPickerBtn_, tokens::kControlHeight);
  if (deckPickerBtn_->width() > maxCapsule) {
    deckPickerBtn_->setFixedWidth(maxCapsule);
  }

  QString tip = L("Mode: %1", "模式：%1").arg(trackLabel(track));
  if (track == v3::Track::ZhShuangpin && v3::isShuangpinScheme(scheme)) {
    tip += QStringLiteral(" · ") + shortSchemeName(scheme);
  } else if (track == v3::Track::Code || track == v3::Track::Keys) {
    tip += QStringLiteral(" · ") + shortSchemeName(scheme);
  }
  if (!customName.isEmpty()) {
    tip += QStringLiteral("\n") + L("Lexicon: %1", "词库：%1").arg(customName);
  }
  deckPickerBtn_->setToolTip(tip);
}

void MainWindow::openDeckPicker() {
  if (deckPopover_ && deckPopover_->isVisible()) {
    deckPopover_->close();
    return;
  }
  auto* pop = new DeckPickerPopover(this);
  pop->setAttribute(Qt::WA_DeleteOnClose);
  deckPopover_ = pop;
  connect(pop, &QObject::destroyed, deckPickerBtn_, [this]() {
    if (!deckPopover_ && deckPickerBtn_ && deckPickerBtn_->property("popupOpen").toBool()) {
      resetDeckButton();
    }
  });
  deckPickerBtn_->setProperty("popupOpen", true);
  repolish(deckPickerBtn_);

  std::vector<DeckItem> items;
  items.reserve(wordBanks_.size());
  for (const auto& b : wordBanks_) {
    DeckItem item;
    item.bankId = QString::fromStdString(core::bankKey(b));
    item.name = QString::fromStdString(b.name);
    item.lang = QString::fromStdString(b.lang);
    item.wordCount = static_cast<int>(b.entries.size());
    item.isBuiltin = false;
    item.sandbox = b.sandbox;
    items.push_back(std::move(item));
  }

  const v3::Track track = v3::parseTrack(settings_.track).value_or(v3::Track::En);
  const v3::SchemeId scheme = v3::parseSchemeId(settings_.schemeId).value_or(v3::defaultSchemeForTrack(track));
  const QString activeId = settings_.activeBankId.empty()
                               ? (v3::capabilities(track).isChinese ? QStringLiteral("builtin:zh") : QStringLiteral("builtin:en"))
                               : QString::fromStdString(core::bankKey(settings_.activeBankId,settings_.activeBankHash));
  pop->setState(track, scheme, settings_.layout, activeId, items);

  connect(pop, &DeckPickerPopover::trackSelected, this, &MainWindow::selectTrack);
  connect(pop, &DeckPickerPopover::schemeSelected, this, &MainWindow::selectScheme);
  connect(pop, &DeckPickerPopover::deckSelected, this, &MainWindow::selectDeck);
  connect(pop, &DeckPickerPopover::manageLexiconsRequested, this, [this]() {
    QTimer::singleShot(0, this, &MainWindow::openLexiconManager);
  });

  pop->showBelow(deckPickerBtn_);
}

void MainWindow::selectTrack(v3::Track track) {
  if (blockDuringTimedTest()) return;
  settings_.rememberTrack();
  settings_.track = std::string(v3::toString(track));
  settings_.restoreTrack();
  letterUndo_={}; bigramUndo_={};
  if(!v3::capabilities(track).supportsWordBank) settings_.clearBank();
  const v3::SchemeId curScheme = v3::parseSchemeId(settings_.schemeId).value_or(v3::SchemeId::None);
  if (!v3::isValidTrackScheme(track, curScheme)) {
    settings_.schemeId = std::string(v3::toString(v3::defaultSchemeForTrack(track)));
  }
  if (!settings_.activeBankId.empty()) {
    const std::string wantLang = v3::capabilities(track).isChinese ? "zh" : "en";
    bool compatible = false;
    for (const auto& b : wordBanks_) {
      if (settings_.selects(b) && b.lang == wantLang) {
        compatible = true;
        break;
      }
    }
    if (!compatible) settings_.clearBank();
  }
  if (settings_.mode == core::Mode::Custom && !customTextReady()) settings_.mode = core::Mode::Letter;
  saveSettingsOrWarn();
  retranslateUi();
  syncToolbarControls();
  practiceView_->refreshSettings(settings_);
  refreshStatsView();
  practiceView_->focusTypingArea();
}

void MainWindow::selectScheme(v3::SchemeId scheme) {
  if (blockDuringTimedTest()) return;
  settings_.rememberTrack();
  const auto previous=settings_.track;
  letterUndo_={}; bigramUndo_={};
  settings_.schemeId = std::string(v3::toString(scheme));
  for(const auto track:{v3::Track::Code,v3::Track::Keys}) if(v3::isValidTrackScheme(track,scheme)) {
    settings_.track=v3::toString(track);
    settings_.clearBank();
  }
  if (v3::isShuangpinScheme(scheme) && v3::parseTrack(settings_.track).value_or(v3::Track::En) != v3::Track::ZhShuangpin) {
    settings_.track = std::string(v3::toString(v3::Track::ZhShuangpin));
  }
  if(previous!=settings_.track) settings_.restoreTrack();
  if (settings_.mode == core::Mode::Custom && !customTextReady()) settings_.mode = core::Mode::Letter;
  saveSettingsOrWarn();
  retranslateUi();
  syncToolbarControls();
  practiceView_->refreshSettings(settings_);
  refreshStatsView();
  practiceView_->focusTypingArea();
}

void MainWindow::selectDeck(const QString& bankId) {
  if (blockDuringTimedTest()) return;
  settings_.rememberTrack();
  const auto previous=settings_.track;
  letterUndo_={}; bigramUndo_={};
  const v3::Track curTrack = v3::parseTrack(settings_.track).value_or(v3::Track::En);
  if (bankId.isEmpty() || bankId == QStringLiteral("builtin:code") || bankId == QStringLiteral("builtin:en")) {
    settings_.clearBank();
    if (bankId == QStringLiteral("builtin:en") && curTrack != v3::Track::En) {
      settings_.track = std::string(v3::toString(v3::Track::En));
      settings_.schemeId = std::string(v3::toString(v3::SchemeId::None));
    }
  } else if (bankId == QStringLiteral("builtin:zh")) {
    settings_.clearBank();
    if (!v3::capabilities(curTrack).isChinese) {
      settings_.track = std::string(v3::toString(v3::Track::ZhQuanpin));
      settings_.schemeId = std::string(v3::toString(v3::SchemeId::Quanpin));
    }
  } else {
    for (const auto& b : wordBanks_) {
      if (core::bankKey(b)==bankId.toStdString()) {
        settings_.activeBankId=b.id;
        settings_.activeBankHash=b.hash;
        if (b.lang == "zh" && !v3::capabilities(curTrack).isChinese) {
          settings_.track = std::string(v3::toString(v3::Track::ZhQuanpin));
          settings_.schemeId = std::string(v3::toString(v3::SchemeId::Quanpin));
        } else if (b.lang == "en" && curTrack != v3::Track::En) {
          settings_.track = std::string(v3::toString(v3::Track::En));
          settings_.schemeId = std::string(v3::toString(v3::SchemeId::None));
        }
        break;
      }
    }
  }
  if(previous!=settings_.track) settings_.restoreTrack();
  if(!settings_.activeBankId.empty() && settings_.mode!=core::Mode::Letter && settings_.mode!=core::Mode::Bigram)
    settings_.mode=core::Mode::Letter;
  if (settings_.mode == core::Mode::Custom && !customTextReady()) settings_.mode = core::Mode::Letter;
  saveSettingsOrWarn();
  retranslateUi();
  syncToolbarControls();
  practiceView_->refreshSettings(settings_);
  refreshStatsView();
  practiceView_->focusTypingArea();
}

void MainWindow::openLexiconManager() {
  LexiconManagerDialog dlg(this);
  auto resolvedActiveId = [this]() -> QString {
    const v3::Track tr = v3::parseTrack(settings_.track).value_or(v3::Track::En);
    return settings_.activeBankId.empty()
               ? (tr == v3::Track::Code            ? QStringLiteral("builtin:code")
                  : v3::capabilities(tr).isChinese ? QStringLiteral("builtin:zh")
                                                   : QStringLiteral("builtin:en"))
               : QString::fromStdString(core::bankKey(settings_.activeBankId,settings_.activeBankHash));
  };
  dlg.setWordBanks(wordBanks_, resolvedActiveId());

  connect(&dlg, &LexiconManagerDialog::activeBankChanged, this, &MainWindow::selectDeck);
  dlg.setPersistenceHandlers(
      // Save / update handler
      [this](const core::WordBankRecord& bank, QString* errorOut) -> bool {
        try {
          if (auto* repo = activeRepo()) repo->saveWordBank(bank);
        } catch (const std::exception& ex) {
          const QString err = QString::fromUtf8(ex.what());
          if (errorOut) *errorOut = err;
          setStorageWarning([err] { return L("Couldn't save lexicon: %1", "保存词库失败：%1").arg(err); });
          return false;
        }
        bool found = false;
        for (auto& existing : wordBanks_) {
          if (core::bankKey(existing)==core::bankKey(bank)) {
            existing = bank;
            found = true;
            break;
          }
        }
        if (!found) wordBanks_.push_back(bank);
        if (!demoMode_) wordBanksDirtySinceBackup_ = true;
        pushWordBanksToViews();
        updateDeckCapsuleLabel();
        updateBackupIndicator();
        refreshDataDialog();
        practiceView_->refreshSettings(settings_);
        refreshStatsView();
        return true;
      },
      // Delete handler
      [this](const QString& bankId, QString* errorOut) -> bool {
        const std::string idStd = bankId.toStdString();
        const auto it=std::find_if(wordBanks_.begin(),wordBanks_.end(),[&](const auto& b){return core::bankKey(b)==idStd;});
        if(it==wordBanks_.end())return false;
        const bool active=settings_.selects(*it);
        try {
          auto* repo=activeRepo();
          if(!repo || !repo->deleteWordBank(it->id,it->hash))return false;
        } catch (const std::exception& ex) {
          const QString err = QString::fromUtf8(ex.what());
          if (errorOut) *errorOut = err;
          setStorageWarning([err] { return L("Couldn't delete lexicon: %1", "删除词库失败：%1").arg(err); });
          return false;
        }
        wordBanks_.erase(it);
        if (active) {
          settings_.clearBank();
          saveSettingsOrWarn();
        }
        if (!demoMode_) wordBanksDirtySinceBackup_ = true;
        pushWordBanksToViews();
        updateDeckCapsuleLabel();
        updateBackupIndicator();
        refreshDataDialog();
        practiceView_->refreshSettings(settings_);
        refreshStatsView();
        return true;
      },
      // Import handler
      [this](const core::WordBankRecord& bank, bool practiceNow, QString* errorOut) -> bool {
        try {
          if (auto* repo = activeRepo()) repo->saveWordBank(bank);
        } catch (const std::exception& ex) {
          const QString err = QString::fromUtf8(ex.what());
          if (errorOut) *errorOut = err;
          setStorageWarning([err] { return L("Couldn't save imported lexicon: %1", "保存导入词库失败：%1").arg(err); });
          return false;
        }
        bool found = false;
        for (auto& existing : wordBanks_) {
          if (core::bankKey(existing)==core::bankKey(bank)) {
            existing = bank;
            found = true;
            break;
          }
        }
        if (!found) wordBanks_.push_back(bank);
        if (!demoMode_) wordBanksDirtySinceBackup_ = true;
        pushWordBanksToViews();
        if (practiceNow) {
          selectDeck(QString::fromStdString(core::bankKey(bank)));
          switchToPracticeView();
        } else {
          updateDeckCapsuleLabel();
          refreshStatsView();
        }
        updateBackupIndicator();
        refreshDataDialog();
        return true;
      });

  dlg.exec();
  QTimer::singleShot(0, this, [this] { resyncWidgetHover(deckPickerBtn_); });
}

void MainWindow::showAboutDialog() {
  // In-memory / demo sessions never advertise a database path.
  AboutDialog dlg(memoryOnly_ || demoMode_ ? QString() : dbPath_, this);
  dlg.exec();
}

int MainWindow::keyboardVisual() const {
  if (settings_.kbMode == core::KeyboardDisplayMode::Hide) return 2;
  if (demoMode_) return demoKeyboardDim_ ? 1 : 0;
  return QSettings().value(QString::fromLatin1(kKeyboardDimKey), false).toBool() ? 1 : 0;
}

void MainWindow::setKeyboardVisual(int visual) {
  settings_.kbMode = visual == 2 ? core::KeyboardDisplayMode::Hide : core::KeyboardDisplayMode::Show;
  if (demoMode_) {
    demoKeyboardDim_ = (visual == 1);
  } else {
    QSettings().setValue(QString::fromLatin1(kKeyboardDimKey), visual == 1);
  }
  settings_.keyboardDimmed = visual == 1;
  practiceView_->setKeyboardDimmed(visual == 1);
  saveSettingsOrWarn();
  practiceView_->refreshSettings(settings_);
}

void MainWindow::setLanguage(int languageValue) {
  I18n::instance().setLanguage(static_cast<Language>(languageValue));
  for (QAction* a : langActs_) a->setChecked(a->data().toInt() == languageValue);
}

void MainWindow::resetDisplayButton() {
  displayPopup_.clear();
  displayBtn_->setProperty("popupOpen", false);
  repolish(displayBtn_);
  QTimer::singleShot(0, this, [this] {
    if (!displayPopup_) resyncWidgetHover(displayBtn_);
  });
}

void MainWindow::openDisplayMenu() {
  if (displayPopup_ && displayPopup_->isVisible()) {
    displayPopup_->close();
    return;
  }
  // Frameless popover card. macOS: translucent window + soft painted shadow so the rounded card
  // has truly transparent corners. Windows: opaque popup (layered translucent windows show black
  // fringes there); DWM supplies the shadow and, on Windows 11, rounded corners.
#ifdef Q_OS_WIN
  auto* popup = new QWidget(this, Qt::Popup | Qt::FramelessWindowHint);
  const int shadowTop = 0;
  const QMargins outerMargins(0, 0, 0, 0);
#else
  auto* popup = new QWidget(this, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  popup->setAttribute(Qt::WA_TranslucentBackground);
  const int shadowTop = 8;
  const QMargins outerMargins(12, shadowTop, 12, 16);  // room for soft drop shadow
#endif
  popup->setAttribute(Qt::WA_DeleteOnClose);
  popup->setAttribute(Qt::WA_NoMouseReplay);
  displayPopup_ = popup;
  popup->installEventFilter(this);
  connect(popup, &QObject::destroyed, displayBtn_, [this] {
    // A deferred deletion may arrive after a new popover has opened.
    if (!displayPopup_ && displayBtn_->property("popupOpen").toBool()) resetDisplayButton();
  });
  displayBtn_->setProperty("popupOpen", true);
  repolish(displayBtn_);

  auto* outer = new QVBoxLayout(popup);
  outer->setContentsMargins(outerMargins);

  auto* card = new QFrame(popup);
  card->setObjectName(QStringLiteral("displayPopoverCard"));
  card->setMinimumWidth(360);  // grows with the longest localized row instead of a fixed width
  QGraphicsDropShadowEffect* shadow = nullptr;
#ifndef Q_OS_WIN
  shadow = new QGraphicsDropShadowEffect(card);
  shadow->setBlurRadius(22);
  shadow->setOffset(0, 6);
  card->setGraphicsEffect(shadow);
#endif

  auto* v = new QVBoxLayout(card);
  v->setContentsMargins(14, 8, 14, 12);
  v->setSpacing(0);

  // Every label registers a re-translator, so a language switch made from inside the popover
  // relabels it in place.
  auto retranslators = std::make_shared<std::vector<std::function<void()>>>();
  auto bindText = [retranslators](std::function<void()> fn) {
    fn();
    retranslators->push_back(std::move(fn));
  };

  auto applyCardStyle = [card, shadow]() {
    const auto& p = ThemeManager::instance().palette();
    if (shadow) {
      shadow->setColor(QColor(0, 0, 0, p.dark ? 110 : 38));
    }
    const QColor hair = p.dark ? QColor("#2a2b2f") : QColor("#ededf0");
    const QColor pill = p.dark ? QColor("#2f3034") : QColor("#ebebe8");
    card->setStyleSheet(
        QStringLiteral(
            "QFrame#displayPopoverCard { background: %1; border: 1px solid %2; border-radius: %9px; }"
            "QFrame[popSep='true'] { background: %3; max-height: 1px; border: none; }"
            "QLabel[popHint='true'] { color: %4; font-size: 11px; background: transparent; }"
            "QLabel[popTitle='true'] { font-size: 13px; background: transparent; }"
            "QPushButton[segBtn='true'] { background: transparent; border: 1px solid %2; border-radius: 7px;"
            "  padding: 4px 9px; min-height: 20px; color: %4; font-size: 12px; }"
            "QPushButton[segBtn='true']:hover { border-color: %5; color: %6; }"
            "QPushButton[segBtn='true'][active='true'] { background: %7; border-color: %2; color: %6; font-weight: 600; }"
            "QPushButton[segBtn='true']:disabled { color: %8; border-color: %3; }")
            .arg(p.surface.name(), p.border.name(), hair.name(), p.textMuted.name(),
                 p.borderStrong.name(), p.text.name(), pill.name(), p.textFaint.name())
            .arg(kPopoverRadius));
  };
  applyCardStyle();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, popup, applyCardStyle);

  auto saveAndSync = [this]() {
    saveSettingsOrWarn();
    practiceView_->refreshSettings(settings_);
  };

  auto addSep = [&]() {
    auto* sep = new QFrame(card);
    sep->setProperty("popSep", true);
    sep->setFixedHeight(1);
    v->addWidget(sep);
  };

  // Row: title + grey one-line explanation on the left, control(s) on the right.
  auto makeRow = [&](std::function<QString()> title, std::function<QString()> hint) {
    auto* rowW = new QWidget(card);
    auto* row = new QHBoxLayout(rowW);
    row->setContentsMargins(0, 5, 0, 5);
    row->setSpacing(10);
    auto* texts = new QVBoxLayout();
    texts->setSpacing(1);
    auto* lbl = new QLabel(rowW);
    lbl->setProperty("popTitle", true);
    auto* sub = new QLabel(rowW);
    sub->setProperty("popHint", true);
    texts->addWidget(lbl);
    texts->addWidget(sub);
    row->addLayout(texts);
    row->addStretch(1);
    bindText([lbl, sub, title, hint]() {
      lbl->setText(title());
      sub->setText(hint());
    });
    v->addWidget(rowW);
    return row;
  };

  auto makeSwitch = [&](QHBoxLayout* row, bool initial, std::function<void(bool)> onToggle) {
    auto* sw = new SwitchButton(card);
    sw->setCheckedImmediate(initial);
    connect(sw, &QAbstractButton::toggled, this, [onToggle](bool on) { onToggle(on); });
    row->addWidget(sw, 0, Qt::AlignVCenter);
    return sw;
  };

  // Helper for segmented rows
  auto addSegmented = [&](std::function<QString()> title, std::function<QString()> hint,
                          const std::vector<std::pair<std::function<QString()>, int>>& opts, int currentVal,
                          std::function<void(int)> onSelect) {
    auto* row = makeRow(std::move(title), std::move(hint));
    row->setSpacing(4);
    auto btns = std::make_shared<std::vector<QPushButton*>>();
    auto selectSegment = [btns](int value) {
      for (QPushButton* item : *btns) {
        item->setProperty("active", item->property("segVal").toInt() == value);
        repolish(item);
      }
    };
    for (const auto& [label, val] : opts) {
      auto* b = new QPushButton(card);
      b->setProperty("segBtn", true);
      b->setProperty("segVal", val);
      b->setProperty("active", val == currentVal);
      b->setCursor(Qt::PointingHandCursor);
      b->setFocusPolicy(Qt::NoFocus);
      bindText([b, label = label]() { b->setText(label()); });
      repolish(b);
      btns->push_back(b);
      row->addWidget(b, 0, Qt::AlignVCenter);
      connect(b, &QPushButton::clicked, this, [selectSegment, val = val, onSelect]() {
        selectSegment(val);
        onSelect(val);
      });
    }
    return selectSegment;
  };

  const v3::Track curTrack = v3::parseTrack(settings_.track).value_or(v3::Track::En);
  const auto caps = v3::capabilities(curTrack);
  const bool isZh = caps.isChinese;
  const bool isCode = caps.isCode;
  const bool isEn = !isZh && !isCode;

  // Mode-specific section: completely independent per track, zero disabled irrelevant options.
  if (isCode) {
    auto& codePrefs = settings_.prefs("code");
    auto* shiftGuideRow = makeRow(
        [] { return L("Opposite-hand Shift guide", "异侧 Shift 双键高亮"); },
        [] { return L("Highlight both the symbol key and opposite Shift", "同时高亮目标符号键与异侧 Shift 键"); });
    auto* shiftGuideSw = makeSwitch(shiftGuideRow, codePrefs.codeShiftGuide, [this, saveAndSync](bool on) {
      settings_.prefs("code").codeShiftGuide = on;
      saveAndSync();
    });
    shiftGuideSw->setObjectName(QStringLiteral("codeShiftGuideSwitch"));
    addSep();

    auto* sameHandRow = makeRow(
        [] { return L("Same-hand Shift reminder", "同手 Shift 指法提醒"); },
        [] { return L("Warn when pressing Shift with the same hand", "同手按 Shift 组合时给出指法提示"); });
    auto* sameHandSw = makeSwitch(sameHandRow, codePrefs.codeSameHandWarn, [this, saveAndSync](bool on) {
      settings_.prefs("code").codeSameHandWarn = on;
      saveAndSync();
    });
    sameHandSw->setObjectName(QStringLiteral("codeSameHandReminderSwitch"));
    addSep();

    auto* indentRow = makeRow(
        [] { return L("Auto-skip leading indent", "自动跳过前导缩进"); },
        [] { return L("Jump past leading spaces after Enter", "换行后自动跳过行首缩进空格"); });
    auto* indentSw = makeSwitch(indentRow, codePrefs.codeAutoSkipIndent, [this, saveAndSync](bool on) {
      settings_.prefs("code").codeAutoSkipIndent = on;
      if (settings_.mode == core::Mode::Custom && !customTextReady()) {
        settings_.mode = core::Mode::Letter;
        syncToolbarControls();
        showNotice([] { return L("Without its indent the pasted code is too short, so letter practice is back.",
                                 "跳过缩进后，粘贴的代码不足 10 个字符，已换回普通练习。"); });
      }
      saveAndSync();
    });
    indentSw->setObjectName(QStringLiteral("codeAutoSkipIndentSwitch"));
    addSep();
  } else if (isZh) {
    const int curRuby = (settings_.rubyLayout == "hanzi_top") ? 1 : 0;
    addSegmented(
        [] { return L("Pinyin position", "注音位置"); },
        [] { return L("Place pinyin above or below hanzi", "拼音与汉字的上下排布"); },
        {{[] { return L("Pinyin top", "拼音在上"); }, 0},
         {[] { return L("Hanzi top", "汉字在上"); }, 1}},
        curRuby, [this, saveAndSync](int val) {
          settings_.rubyLayout = (val == 1) ? "hanzi_top" : "pinyin_top";
          saveAndSync();
        });
    addSep();

    const int curHint = (settings_.hintMode == "smart_fade") ? 1 : (settings_.hintMode == "error_only" ? 2 : 0);
    addSegmented(
        [] { return L("Pinyin display", "注音显示"); },
        [] { return L("Always show, fade completed, or show on error", "始终显示、淡化已完成或出错时显示"); },
        {{[] { return L("Always", "始终显示"); }, 0},
         {[] { return L("Fade done", "淡化已完成"); }, 1},
         {[] { return L("On error", "出错时显示"); }, 2}},
        curHint, [this, saveAndSync](int val) {
          settings_.hintMode = (val == 1) ? "smart_fade" : (val == 2 ? "error_only" : "always");
          saveAndSync();
        });
    addSep();

    if (curTrack == v3::Track::ZhShuangpin) {
      const auto zhPrefIt = settings_.trackPrefs.find("zh");
      const std::string spKeycapMode =
          (zhPrefIt != settings_.trackPrefs.end()) ? zhPrefIt->second.spKeycapHintMode : "always";
      const int curSpHint = (spKeycapMode == "smart_fade") ? 0 : (spKeycapMode == "error_only" ? 2 : 1);
      addSegmented(
          [] { return L("Shuangpin keycap hints", "双拼键帽提示"); },
          [] { return L("Show rhyme legends on keys while practicing", "屏幕键盘上的双拼声韵提示"); },
          {{[] { return L("Smart fade", "智能渐隐"); }, 0},
           {[] { return L("Always", "常显"); }, 1},
           {[] { return L("Hide", "隐藏"); }, 2}},
          curSpHint, [this, saveAndSync](int val) {
            const std::string mode = (val == 0) ? "smart_fade" : (val == 2 ? "error_only" : "always");
            settings_.prefs("zh").spKeycapHintMode = mode;
            saveAndSync();
          });
      addSep();
    }
  }

  addSegmented(
      [] { return L("Focus strength", "重点强度"); },
      [] { return L("How densely rounds are packed with your focus", "每组里重点内容的密集程度"); },
      {{[] { return L("Standard", "标准"); }, 0}, {[] { return L("Strong", "加强"); }, 1}, {[] { return L("Max", "专攻"); }, 2}},
      settings_.focusStrength == "max" ? 2 : settings_.focusStrength == "standard" ? 0 : 1,
      [this, saveAndSync](int val) {
        settings_.focusStrength = val == 2 ? "max" : val == 0 ? "standard" : "strong";
        saveAndSync();
      });
  addSep();

  // Highlight focus (shared, track-adapted hint)
  makeSwitch(makeRow([] { return L("Highlight focus", "标出重点"); },
                     [isCode, isZh] {
                       if (isCode) return L("Tint this round's target symbols", "给本组重点符号轻着色");
                       if (isZh) return L("Tint this round's focus characters", "给本组重点字词轻着色");
                       return L("Tint this round's weak letters", "给本组重点字母着色");
                     }),
             settings_.highlightFocus, [this, saveAndSync](bool on) {
               settings_.highlightFocus = on;
               saveAndSync();
             });
  addSep();

  // English-only lookahead
  if (isEn) {
    makeSwitch(makeRow([] { return L("Lookahead", "预读高亮"); },
                       [] { return L("Softly mark the next word", "轻标下一个词，帮助提前看词"); }),
               settings_.lookahead, [this, saveAndSync](bool on) {
                 settings_.lookahead = on;
                 saveAndSync();
               });
    addSep();
  }

  auto* mistakeRow = makeRow([] { return L("Show typed mistake", "显示错打字符"); },
                             [] { return L("Show the wrong key pressed above the current character",
                                           "按错时在字符上方显示实际按下的键"); });
  auto* mistakeSwitch = makeSwitch(mistakeRow, settings_.wrongCharHint, [this, saveAndSync](bool on) {
    settings_.wrongCharHint = on;
    saveAndSync();
  });
  mistakeSwitch->setObjectName(QStringLiteral("wrongCharHint"));
  addSep();

  // Pacer (English & Chinese; hidden in Code mode to keep popover compact and focused)
  if (!isCode) {
    auto* paceRow = makeRow([] { return T("metric.pacer"); },
                            [] { return L("Show ahead/behind count vs target speed", "右上角显示领先或落后多少键"); });
    auto* paceCtrlRow = new QHBoxLayout();
    paceCtrlRow->setContentsMargins(0, 0, 0, 4);
    paceCtrlRow->setSpacing(6);
    auto* paceMinus = new QPushButton(QStringLiteral("−"), card);
    auto* paceMid = new QPushButton(card);
    auto* pacePlus = new QPushButton(QStringLiteral("+"), card);
    for (QPushButton* b : {paceMinus, paceMid, pacePlus}) {
      b->setProperty("segBtn", true);
      b->setCursor(Qt::PointingHandCursor);
      b->setFocusPolicy(Qt::NoFocus);
    }
    paceCtrlRow->addWidget(paceMinus);
    paceCtrlRow->addWidget(paceMid, 1);
    paceCtrlRow->addWidget(pacePlus);
    v->addLayout(paceCtrlRow);

    QAbstractButton* paceCaretSwitch = nullptr;
    if (isEn) {
      auto* paceCaretRow = makeRow([] { return L("Pacer caret", "领跑光标"); },
                                   [] { return L("Show a subtle moving marker in the text", "在打字区显示一条柔和移动的领跑下划线"); });
      paceCaretSwitch = makeSwitch(paceCaretRow, settings_.paceCaret, [this, saveAndSync](bool on) {
        settings_.paceCaret = on;
        saveAndSync();
      });
    }

    auto refreshPaceUi = [this, paceMinus, paceMid, pacePlus, paceCaretSwitch]() {
      const int autoP = core::AdaptiveEngine::computeAutoPace(settings_.mode, settings_, sessions_, summaries_);
      auto round = practiceView_->currentRound();
      if (round.track != settings_.track) round = {};  // no text to go by
      round.track = settings_.track;
      const QString pace = fmt::paceText(settings_.paceLock.value_or(autoP), round);
      paceMid->setText(((settings_.paceLock ? L("Locked", "已锁定") : L("Auto", "自动")) + QLatin1Char(' ') + pace).trimmed());
      paceMid->setToolTip(L("Click to lock or unlock the pacer speed", "点击锁定 / 解锁领跑速度"));
      paceMid->setProperty("active", settings_.paceLock.has_value());
      paceMinus->setEnabled(settings_.paceOn);
      paceMid->setEnabled(settings_.paceOn);
      pacePlus->setEnabled(settings_.paceOn);
      if (paceCaretSwitch) paceCaretSwitch->setEnabled(settings_.paceOn);
      repolish(paceMid);
    };
    bindText(refreshPaceUi);

    makeSwitch(paceRow, settings_.paceOn, [this, saveAndSync, refreshPaceUi](bool on) {
      settings_.paceOn = on;
      saveAndSync();
      refreshPaceUi();
    });
    connect(paceMid, &QPushButton::clicked, this, [this, saveAndSync, refreshPaceUi]() {
      const int autoP = core::AdaptiveEngine::computeAutoPace(settings_.mode, settings_, sessions_, summaries_);
      if (settings_.paceLock) {
        settings_.paceLock.reset();
      } else {
        settings_.paceLock = std::clamp(autoP > 0 ? autoP : 45, 15, 200);
      }
      saveAndSync();
      refreshPaceUi();
    });
    for (auto [btn, step] : {std::pair{paceMinus, -2}, std::pair{pacePlus, 2}}) {
      connect(btn, &QPushButton::clicked, this, [this, saveAndSync, refreshPaceUi, step = step]() {
        const int autoP = core::AdaptiveEngine::computeAutoPace(settings_.mode, settings_, sessions_, summaries_);
        const int base = settings_.paceLock.value_or(autoP > 0 ? autoP : 45);
        settings_.paceLock = std::clamp(base + step, 15, 200);
        saveAndSync();
        refreshPaceUi();
      });
    }
    addSep();
  }

  // On-screen keyboard
  addSegmented([] { return L("Keyboard", "屏幕键盘"); }, [] { return L("On-screen keyboard below the text", "文本下方的屏幕键盘"); },
               {{[] { return T("kb.show"); }, 0}, {[] { return T("kb.dim"); }, 1}, {[] { return T("kb.hide"); }, 2}},
               keyboardVisual(), [this](int visual) { setKeyboardVisual(visual); });
  addSep();

  // Physical layout
  addSegmented([] { return L("Layout", "键位布局"); }, [] { return L("The layout you physically type on", "你实际使用的键盘布局"); },
               {{[] { return T("layout.qwerty"); }, static_cast<int>(core::KeyboardLayoutId::QwertyUs)},
                {[] { return T("layout.colemak"); }, static_cast<int>(core::KeyboardLayoutId::Colemak)},
                {[] { return T("layout.colemak_dh"); }, static_cast<int>(core::KeyboardLayoutId::ColemakDh)},
                {[] { return T("layout.dvorak"); }, static_cast<int>(core::KeyboardLayoutId::Dvorak)}},
               static_cast<int>(settings_.layout), [this, saveAndSync](int id) {
                 settings_.layout = static_cast<core::KeyboardLayoutId>(id);
                 saveAndSync();
                 pushHistoryToViews();  // the English model covers one layout
               });
  addSep();

  // Heatmap
  addSegmented([] { return L("Heatmap", "热力图"); }, [] { return L("Colour keys by your history", "按历史数据给按键着色"); },
               {{[] { return L("Off", "关闭"); }, static_cast<int>(core::HeatmapMode::Off)},
                {[] { return L("Time", "耗时"); }, static_cast<int>(core::HeatmapMode::Latency)},
                {[] { return L("Errors", "出错率"); }, static_cast<int>(core::HeatmapMode::ErrorRate)}},
               static_cast<int>(settings_.heatMode), [this, saveAndSync](int vMode) {
                 settings_.heatMode = static_cast<core::HeatmapMode>(vMode);
                 saveAndSync();
               });
  addSep();

  // Theme
  const auto selectTheme = addSegmented(
      [] { return L("Theme", "主题"); }, [] { return L("Light, dark or follow the system", "浅色、深色或跟随系统"); },
      {{[] { return T("theme.auto"); }, static_cast<int>(core::ThemeMode::Auto)},
       {[] { return T("theme.light"); }, static_cast<int>(core::ThemeMode::Light)},
       {[] { return T("theme.dark"); }, static_cast<int>(core::ThemeMode::Dark)}},
      static_cast<int>(ThemeManager::instance().themeMode()), [this, saveAndSync](int vMode) {
        settings_.theme = static_cast<core::ThemeMode>(vMode);
        ThemeManager::instance().setThemeMode(settings_.theme);
        for (QAction* a : themeActs_) a->setChecked(a->data().toInt() == vMode);
        saveAndSync();
      });
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, popup, [selectTheme]() {
    selectTheme(static_cast<int>(ThemeManager::instance().themeMode()));
  });
  addSep();

  // Language (switches live; the typing round, timers and replay keep going)
  addSegmented([] { return L("Language", "语言"); }, [] { return L("Switches instantly, nothing restarts", "即时切换，不打断练习"); },
               {{[] { return T("lang.system"); }, static_cast<int>(Language::System)},
                {[] { return T("lang.en"); }, static_cast<int>(Language::English)},
                {[] { return T("lang.zh"); }, static_cast<int>(Language::Chinese)}},
               static_cast<int>(I18n::instance().language()), [this](int lang) { setLanguage(lang); });

  // Footer: shortcut hint + about entry
  {
    auto* foot = new QHBoxLayout();
    foot->setContentsMargins(0, 8, 0, 0);
    auto* hint = new QLabel(card);
    hint->setProperty("popHint", true);
    auto* aboutBtn = new QPushButton(card);
    aboutBtn->setProperty("segBtn", true);
    aboutBtn->setCursor(Qt::PointingHandCursor);
    aboutBtn->setFocusPolicy(Qt::NoFocus);
    const QString sc = nativeShortcut(displayAct_->shortcut());
    bindText([hint, aboutBtn, sc]() {
      hint->setText(L("Shortcut %1", "快捷键 %1").arg(sc));
      aboutBtn->setText(L("About WeakKey", "关于 WeakKey"));
    });
    connect(aboutBtn, &QPushButton::clicked, this, [this, popup]() {
      popup->close();
      QTimer::singleShot(0, this, &MainWindow::showAboutDialog);
    });
    foot->addWidget(hint);
    foot->addStretch(1);
    foot->addWidget(aboutBtn);
    addSep();
    v->addLayout(foot);
  }

  connect(&I18n::instance(), &I18n::languageChanged, popup, [retranslators, popup]() {
    for (const auto& fn : *retranslators) fn();
    popup->adjustSize();
  });

  outer->addWidget(card);
  popup->adjustSize();

  // The visible card border sits exactly 6px below displayBtn_ (outer top margin compensated),
  // matching every QComboBox popup gap; both axes are clamped to the available screen area.
  QPoint pos = displayBtn_->mapToGlobal(QPoint(displayBtn_->width() - popup->width() + outerMargins.right(),
                                               displayBtn_->height() + 6 - shadowTop));
  if (QScreen* scr = displayBtn_->screen()) {
    const QRect avail = scr->availableGeometry();
    const int minX = avail.left() + 4;
    const int minY = avail.top() + 4;
    pos.setX(std::clamp(pos.x(), minX, std::max(minX, avail.right() - popup->width() - 4)));
    pos.setY(std::clamp(pos.y(), minY, std::max(minY, avail.bottom() - popup->height() - 4)));
  }
  popup->move(pos);
  popup->show();
}

void MainWindow::openDataDialog() {
  if (activeDataDialog_) return;
  if (demoMode_) {
    showNotice([] { return L("Exit the demo to export or import your own data.", "请先退出演示，再导出或导入你自己的数据。"); });
    return;
  }
  settings_.keyboardDimmed = keyboardVisual() == 1;
  DataDialog dlg(settings_, memoryOnly_ ? QString() : dbPath_, this);
  activeDataDialog_ = &dlg;
  dlg.setImporter([this](const QStringList& paths, QString* message) { return importBackupFiles(paths, message); });
  dlg.setClearDataHandler([this](QString* message) -> bool {
    const auto removedSessions = static_cast<long long>(sessions_.size());
    const auto removedBanks = static_cast<long long>(wordBanks_.size());
    try {
      if (auto* repo = activeRepo()) {
        repo->clearAllPracticeData();
      }
    } catch (const std::exception& ex) {
      if (message) {
        *message = L("Couldn't clear local data: %1", "清空本地数据失败：%1").arg(QString::fromUtf8(ex.what()));
      }
      return false;
    }
    sessions_.clear();
    wordBanks_.clear();
    clockMarks_.clear();
    practiceView_->clearShuangpinResets();
    pendingUnsaved_.clear();
    exportedPendingIds_.clear();
    wordBanksDirtySinceBackup_ = false;
    settings_.clearBank();
    saveSettingsOrWarn();
    pushWordBanksToViews();
    pushHistoryToViews();
    updateDeckCapsuleLabel();
    updateUnsavedBanner();
    updateBackupIndicator();
    refreshDataDialog();
    if (message) {
      *message = L("Cleared %1 practice rounds and %2 custom lexicons.",
                   "已清空 %1 组练习记录和 %2 个自定义词库。")
                     .arg(groupedNumber(removedSessions), groupedNumber(removedBanks));
    }
    return true;
  });
  refreshDataDialog();

  connect(&dlg, &DataDialog::backupExported, this,
          [this](int64_t backupTs, const std::unordered_set<std::string>& pendingIds) {
            exportedPendingIds_.insert(pendingIds.begin(), pendingIds.end());
            settings_.backupTsMs = std::max(settings_.backupTsMs, backupTs);
            wordBanksDirtySinceBackup_ = false;
            saveSettingsOrWarn();
            updateBackupIndicator();
            if (!pendingUnsaved_.empty()) {
              updateUnsavedBanner();
            }
          });

  dlg.exec();
  QTimer::singleShot(0, this, [this] { resyncWidgetHover(dataBtn_); });
}

void MainWindow::refreshDataDialog() {
  if (activeDataDialog_) {
    storage::BackupExtras extras;
    if (auto* repo = activeRepo()) {
      try {
        extras = repo->loadBackupExtras();
      } catch (...) {
      }
    }
    if (extras.wordBanks.empty() && !wordBanks_.empty()) {
      extras.wordBanks = wordBanks_;
    }
    activeDataDialog_->refreshSessions(sessions_, summaries_, agg_, impact_, unbackedPendingIds(),
                                       std::move(extras), wordBanksDirtySinceBackup_);
  }
}

void MainWindow::onSessionCompleted(const core::SessionRecord& record) {
  // Demo rounds land in the demo repository; nothing is pending there.
  bool saved = demoMode_ || !memoryOnly_;
  try {
    if (auto* repo = activeRepo()) {
      repo->saveSession(record);
    }
  } catch (const std::exception& ex) {
    saved = false;
    lastSaveError_ = QString::fromUtf8(ex.what());
  }

  // Never drop a finished group: it joins the in-memory history either way, so stats,
  // focus progress and exports include it while the database write is pending.
  if (std::none_of(sessions_.begin(), sessions_.end(), [&](const auto& s) { return s.id == record.id; })) {
    sessions_.push_back(record);
    sortByStart(sessions_);
  }
  if (!saved) {
    exportedPendingIds_.erase(record.id);
    pendingUnsaved_.push_back(record);
    updateUnsavedBanner();
  }
  pushHistoryToViews();
}

bool MainWindow::retryPendingSaves() {
  if (memoryOnly_ || demoMode_) return false;
  std::vector<core::SessionRecord> stillPending;
  for (const auto& rec : pendingUnsaved_) {
    try {
      repo_->saveSession(rec);
      exportedPendingIds_.erase(rec.id);
    } catch (const std::exception& ex) {
      lastSaveError_ = QString::fromUtf8(ex.what());
      stillPending.push_back(rec);
    }
  }
  pendingUnsaved_ = std::move(stillPending);
  updateUnsavedBanner();
  updateBackupIndicator();
  return pendingUnsaved_.empty();
}

std::unordered_set<std::string> MainWindow::unbackedPendingIds() const {
  std::unordered_set<std::string> ids;
  for (const auto& record : pendingUnsaved_) {
    if (!exportedPendingIds_.contains(record.id)) ids.insert(record.id);
  }
  return ids;
}

void MainWindow::updateUnsavedBanner() {
  if (!unsavedBanner_) {
    return;
  }
  if (pendingUnsaved_.empty()) {
    unsavedBanner_->hide();
    return;
  }
  const bool backedUp = unbackedPendingIds().empty();
  const auto n = static_cast<long long>(pendingUnsaved_.size());
  QString text;
  if (memoryOnly_) {
    text = L("In-memory mode: %1 exist only in memory and disappear when you quit. ", "内存模式：%1新记录仅保存在内存中，关闭应用后将清除。")
               .arg(sessionsText(n));
    text += backedUp ? L("A full backup was exported and can restore them.", "已导出完整备份，可从备份恢复。")
                     : L("Export a full backup before quitting.", "关闭前请导出完整备份。");
  } else {
    text = L("%1 couldn't be written to the local database and are held in memory (stats and exports include them). ",
             "%1练习记录未能写入本地数据库，暂存在内存中（统计与导出已包含）。")
               .arg(sessionsText(n));
    text += backedUp ? L("A full backup was exported; you can retry later.", "已导出完整备份，可稍后重试写入。")
                     : L("Retry saving or export a full backup before quitting.", "关闭应用前请重试保存或导出完整备份。");
  }
  if (!lastSaveError_.isEmpty()) {
    text += L(" (%1)", "（%1）").arg(lastSaveError_);
  }
  unsavedLabel_->setText(text);
  unsavedBanner_->show();
}

void MainWindow::onDeleteSession(const QString& sessionId) {
  const std::string idStd = sessionId.toStdString();
  auto pendingIt = std::find_if(pendingUnsaved_.begin(), pendingUnsaved_.end(),
                                [&idStd](const core::SessionRecord& s) { return s.id == idStd; });
  if (pendingIt != pendingUnsaved_.end() && !demoMode_) {
    if (memoryOnly_ && repo_) repo_->deleteSession(idStd);
    exportedPendingIds_.erase(idStd);
    pendingUnsaved_.erase(pendingIt);
    updateUnsavedBanner();
  } else {
    try {
      if (auto* repo = activeRepo()) {
        if (!repo->deleteSession(idStd)) {
          setStorageWarning([] { return L("Couldn't delete the round: it isn't in the database.", "删除记录失败：数据库中未找到该记录。"); });
          return;
        }
      }
    } catch (const std::exception& ex) {
      const QString err = QString::fromUtf8(ex.what());
      setStorageWarning([err] { return L("Couldn't delete the round: %1", "删除记录失败：%1").arg(err); });
      return;
    }
  }

  sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(),
                                 [&idStd](const core::SessionRecord& s) { return s.id == idStd; }),
                  sessions_.end());

  pushHistoryToViews();
  practiceView_->notifySessionDeleted(sessionId);
}

std::vector<std::string>& MainWindow::scopedManual(bool isLetter) {
  std::string partition;
  for(auto& b:wordBanks_) if(settings_.selects(b) && b.sandbox) partition=b.hash;
  return settings_.manualFor(isLetter?core::Mode::Letter:core::Mode::Bigram,partition);
}
void MainWindow::onToggleManualFocus(bool isLetter, const QString& key, bool allowUndo,
                                     const std::optional<core::ScopeKey>& scopeOverride) {
  const core::Mode mode = isLetter ? core::Mode::Letter : core::Mode::Bigram;
  if(!core::validFocus(scopeOverride?scopeOverride->track:settings_.track,mode,key.toStdString()))return;
  auto& list = scopeOverride ? settings_.manualFor(*scopeOverride, mode) : scopedManual(isLetter);
  auto& undo = isLetter ? letterUndo_ : bigramUndo_;
  undo = allowUndo ? FocusUndo{key, list, scopeOverride} : FocusUndo{};
  const std::string keyStd = key.toStdString();
  auto it = std::find(list.begin(), list.end(), keyStd);
  if (it != list.end()) {
    list.erase(it);
  } else {
    list.push_back(keyStd);
    if (list.size() > 4) {
      list.erase(list.begin());
    }
  }

  applyManualFocus();
}

void MainWindow::undoManualFocus(const QString& key) {
  if (key.isEmpty()) return;
  const bool isLetter = key == letterUndo_.key;
  auto& undo = isLetter ? letterUndo_ : bigramUndo_;
  if (undo.key != key) return;
  const core::Mode mode = isLetter ? core::Mode::Letter : core::Mode::Bigram;
  auto& list = undo.scope ? settings_.manualFor(*undo.scope, mode) : scopedManual(isLetter);
  list = std::move(undo.before);
  undo = {};
  applyManualFocus();
}

void MainWindow::clearManualFocus(core::Mode mode, const std::optional<core::ScopeKey>& scopeOverride) {
  if (mode != core::Mode::Letter && mode != core::Mode::Bigram) return;
  if (scopeOverride) {
    settings_.manualFor(*scopeOverride, mode).clear();
  } else if (mode == core::Mode::Letter) {
    scopedManual(true).clear();
  } else {
    scopedManual(false).clear();
  }
  applyManualFocus();
}

void MainWindow::applyManualFocus() {
  saveSettingsOrWarn();
  syncToolbarControls();
  practiceView_->refreshSettings(settings_);
  if (mainStack_->currentIndex() == 1) statsView_->refreshManualFocus(settings_);
  else statsDirty_ = true;
}

bool MainWindow::blockDuringTimedTest() {
  if (!practiceView_->isTimedTestRunning()) return false;
  showNotice([] {
    return L("The 60s test is still running — finish it first, or press Esc on the practice page to reset.",
             "60 秒测速仍在进行，请先完成当前测速，或回到练习页按 Esc 重置。");
  });
  return true;
}

void MainWindow::replayRecord(const QString& sessionId) {
  if (blockDuringTimedTest()) return;
  const std::string idStd = sessionId.toStdString();
  for (const auto& s : sessions_) {
    if (s.id == idStd) {
      const core::SessionRecord rec = s;
      if (rec.events.empty()) {
        showNotice([] { return L("This round has no keystroke data to replay.", "这组记录没有逐键数据，无法回放"); });
        return;
      }
      switchToPracticeView();
      practiceView_->replayHistoricalSession(rec);
      return;
    }
  }
}

void MainWindow::enterDemoMode() {
  if (demoMode_) return;
  if (blockDuringTimedTest()) return;
  realSessions_ = sessions_;
  realWordBanks_ = wordBanks_;
  realSettings_ = settings_;
  realPendingUnsaved_ = pendingUnsaved_;
  realExportedPendingIds_ = exportedPendingIds_;
  realLastSaveError_ = lastSaveError_;
  realCustomTexts_ = customTexts_;
  realLanguage_ = static_cast<int>(I18n::instance().language());
  demoKeyboardDim_ = QSettings().value(QString::fromLatin1(kKeyboardDimKey), false).toBool();

  I18n::instance().setPersistEnabled(false);
  pendingUnsaved_.clear();
  exportedPendingIds_.clear();
  lastSaveError_.clear();

  wordBanks_.clear();
  settings_.track = "en";
  settings_.schemeId = "none";
  settings_.layout = core::KeyboardLayoutId::QwertyUs;  // the layout of the demo rounds
  if (settings_.mode == core::Mode::Custom) settings_.mode = core::Mode::Letter;
  settings_.clearBank();
  customTexts_.clear();
  practiceView_->setCustomTexts(customTexts_);

  auto demo = buildDemoSessions(QDateTime::currentMSecsSinceEpoch());
  sortByStart(demo);
  demoRepo_ = std::make_unique<storage::InMemorySessionRepository>();
  demoRepo_->saveSettings(settings_);
  demoRepo_->insertSessions(demo);
  demoMode_ = true;
  sessions_ = std::move(demo);
  historyCache_.clear();
  pushWordBanksToViews();
  syncToolbarControls();
  practiceView_->refreshSettings(settings_);
  statsView_->setDemoMode(true);
  demoBanner_->show();
  updateUnsavedBanner();
  retranslateUi();
  pushHistoryToViews();
  practiceView_->startFreshSession(false);  // next round adapts to the demo history
  if (mainStack_->currentIndex() == 1) switchToStatsTab(0);
}

void MainWindow::exitDemoMode() {
  if (!demoMode_) return;
  if (blockDuringTimedTest()) return;
  demoMode_ = false;
  sessions_ = std::move(realSessions_);
  realSessions_.clear();
  wordBanks_ = std::move(realWordBanks_);
  realWordBanks_.clear();
  pushWordBanksToViews();
  settings_ = realSettings_;  // demo-time tweaks are discarded with the demo
  pendingUnsaved_ = std::move(realPendingUnsaved_);
  realPendingUnsaved_.clear();
  exportedPendingIds_ = std::move(realExportedPendingIds_);
  realExportedPendingIds_.clear();
  lastSaveError_ = realLastSaveError_;
  realLastSaveError_.clear();
  customTexts_ = std::move(realCustomTexts_);
  realCustomTexts_.clear();
  practiceView_->setCustomTexts(customTexts_);
  demoRepo_.reset();
  historyCache_.clear();
  statsView_->setDemoMode(false);
  demoBanner_->hide();
  I18n::instance().setLanguage(static_cast<Language>(realLanguage_), false);
  I18n::instance().setPersistEnabled(true);
  ThemeManager::instance().setThemeMode(settings_.theme);
  practiceView_->setKeyboardDimmed(keyboardVisual() == 1);
  syncToolbarControls();
  retranslateUi();
  updateUnsavedBanner();
  practiceView_->refreshSettings(settings_);
  pushHistoryToViews();
  practiceView_->startFreshSession(false);
}

void MainWindow::selectTrackForAutomation(v3::Track track) {
  selectTrack(track);
}

void MainWindow::selectSchemeForAutomation(v3::SchemeId scheme) {
  selectScheme(scheme);
}

QWidget* MainWindow::openDeckPickerForAutomation() {
  if (deckPopover_ && deckPopover_->isVisible()) {
    deckPopover_->close();
  }
  openDeckPicker();
  return deckPopover_.data();
}

QWidget* MainWindow::openDisplayPopoverForAutomation() {
  if (displayPopup_ && displayPopup_->isVisible()) {
    displayPopup_->close();
  }
  openDisplayMenu();
  return displayPopup_.data();
}

bool MainWindow::advancePracticeToShiftedSymbol() {
  return practiceView_ ? practiceView_->advanceToFirstShiftedSymbol() : false;
}

void MainWindow::scrollStatsWeaknessToTable() {
  if (statsView_) statsView_->scrollWeaknessToTable();
}

void MainWindow::injectDemoCustomBankForAutomation(const core::WordBankRecord& bank) {
  wordBanks_.erase(std::remove_if(wordBanks_.begin(), wordBanks_.end(),
                                  [&](const auto& b) { return b.id == bank.id; }),
                   wordBanks_.end());
  wordBanks_.push_back(bank);
  pushWordBanksToViews();
}

} // namespace weakkey::ui
