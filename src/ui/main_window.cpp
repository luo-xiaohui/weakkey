#include "ui/main_window.hpp"

#include "core/adaptive_engine.hpp"
#include "core/metrics_engine.hpp"
#include "storage/backup_codec.hpp"
#include "ui/dialogs/data_dialog.hpp"
#include "ui/dialogs/detail_dialog.hpp"
#include "ui/theme_manager.hpp"
#include "ui/views/practice_view.hpp"
#include "ui/views/stats_view.hpp"
#include "ui/widgets/scatter_plot.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <functional>
#include <limits>
#include <unordered_set>

namespace weakkey::ui {

namespace {

const QString kAppVersion = QStringLiteral("v1.1.0");
const char* const kGeometryKey = "window/geometry";
#ifdef Q_OS_WIN
constexpr int kPopoverRadius = 0;  // opaque popup; DWM rounds the window on Windows 11
#else
constexpr int kPopoverRadius = 12;
#endif

std::string statsTabNameForIndex(int idx) {
  switch (idx) {
    case 0: return "overview";
    case 1: return "trend";
    case 2: return "letters";
    case 3: return "bigrams";
    case 4: return "errors";
    case 5: return "records";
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

// Vector chevron matching the combo-box drop-down arrow, rendered at the screen's DPR.
QIcon chevronIcon(const QColor& color, qreal dpr) {
  const qreal scale = std::max<qreal>(1.0, dpr);
  QPixmap pm(QSize(10, 10) * scale);
  pm.setDevicePixelRatio(scale);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  QPainterPath path;
  path.moveTo(2.0, 3.5);
  path.lineTo(5.0, 6.5);
  path.lineTo(8.0, 3.5);
  p.drawPath(path);
  p.end();
  return QIcon(pm);
}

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
      memoryOnly_(!repo_ || dynamic_cast<const storage::InMemorySessionRepository*>(repo_.get()) != nullptr),
      dbPath_(dbPath) {
  setWindowTitle(QStringLiteral("WeakKey"));

  setupUi();
  setupActionsAndMenus();
  restoreWindowState();
  loadFromRepository();
  recomputeDerivedStats();

  ThemeManager::instance().setThemeMode(settings_.theme);
  if (auto* app = qobject_cast<QApplication*>(QApplication::instance())) {
    ThemeManager::instance().applyToApplication(app);
  }

  syncToolbarControls();
  updatePracticeControlsVisibility();
  updateBackupCountBadge();

  // Settings first, so the very first generated group already uses the stored mode / length /
  // manual focus; the history snapshot then triggers exactly one generation.
  practiceView_->refreshSettings(settings_);
  practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
  statsDirty_ = true;  // built on first visit to the stats page
}

void MainWindow::setStorageWarning(const QString& message) {
  if (!storageBanner_) {
    return;
  }
  if (message.isEmpty()) {
    storageBanner_->clear();
    storageBanner_->hide();
  } else {
    storageBanner_->setText(message);
    storageBanner_->show();
  }
}

void MainWindow::saveSettingsOrWarn(const QString& context) {
  try {
    if (repo_) repo_->saveSettings(settings_);
  } catch (const std::exception& ex) {
    setStorageWarning(QStringLiteral("%1失败：%2").arg(context, QString::fromUtf8(ex.what())));
  }
}

void MainWindow::showNotice(const QString& message, int msec) {
  if (!noticeLabel_) {
    return;
  }
  noticeLabel_->setText(message);
  noticeLabel_->show();
  noticeTimer_->start(std::max(800, msec));
}

void MainWindow::setupUi() {
  auto* central = new QWidget(this);
  auto* root = new QVBoxLayout(central);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  // Top toolbar: controls with small captions underneath
  auto* topBar = new QFrame(central);
  topBar->setObjectName(QStringLiteral("topToolbar"));
  auto* topOuter = new QHBoxLayout(topBar);
  topOuter->setContentsMargins(20, 8, 20, 8);
  topOuter->setSpacing(12);

  auto* brandWrap = new QWidget(topBar);
  auto* brandCol = new QVBoxLayout(brandWrap);
  brandCol->setContentsMargins(0, 0, 8, 0);
  brandCol->setSpacing(0);
  brandBtn_ = new QPushButton(QStringLiteral(" WeakKey"), brandWrap);
  brandBtn_->setObjectName(QStringLiteral("brandBtn"));
  brandBtn_->setIcon(QApplication::windowIcon());
  brandBtn_->setIconSize(QSize(26, 26));
  brandBtn_->setCursor(Qt::PointingHandCursor);
  brandBtn_->setFocusPolicy(Qt::NoFocus);
  brandBtn_->setContextMenuPolicy(Qt::CustomContextMenu);
  brandCol->addStretch(1);
  brandCol->addWidget(brandBtn_);
  brandCol->addStretch(1);
  topOuter->addWidget(brandWrap);

  auto* tbInner = new QWidget(topBar);
  tbInner->setMaximumWidth(1000);
  tbInner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  auto* topLayout = new QHBoxLayout(tbInner);
  topLayout->setContentsMargins(0, 0, 0, 0);
  topLayout->setSpacing(12);

  auto makeCtl = [](QWidget* parent, QWidget* ctrl, const QString& caption, QLabel** capOut = nullptr) {
    auto* box = new QWidget(parent);
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(3);
    v->addWidget(ctrl, 0, Qt::AlignHCenter);
    auto* lb = new QLabel(caption, box);
    lb->setProperty("tbCap", true);
    lb->setAlignment(Qt::AlignCenter);
    v->addWidget(lb);
    if (capOut) *capOut = lb;
    return box;
  };

  // Practice-only controls container
  practiceToolbarGroup_ = new QWidget(tbInner);
  auto* pracLayout = new QHBoxLayout(practiceToolbarGroup_);
  pracLayout->setContentsMargins(0, 0, 0, 0);
  pracLayout->setSpacing(12);

  modeCombo_ = new QComboBox(practiceToolbarGroup_);
  modeCombo_->setFocusPolicy(Qt::ClickFocus);
  modeCombo_->setMinimumWidth(96);
  modeCombo_->addItem(QStringLiteral("字母练习"), static_cast<int>(core::Mode::Letter));
  modeCombo_->addItem(QStringLiteral("组合练习"), static_cast<int>(core::Mode::Bigram));
  modeCombo_->addItem(QStringLiteral("标准测试"), static_cast<int>(core::Mode::Test));

  lenSpin_ = new QSpinBox(practiceToolbarGroup_);
  lenSpin_->setRange(10, 200);
  lenSpin_->setSingleStep(5);
  lenSpin_->setValue(40);
  lenSpin_->setFixedWidth(78);
  lenSpin_->setKeyboardTracking(false);
  lenSpin_->setFocusPolicy(Qt::ClickFocus);

  targetAccCombo_ = new QComboBox(practiceToolbarGroup_);
  targetAccCombo_->setFocusPolicy(Qt::ClickFocus);
  targetAccCombo_->setFixedWidth(78);
  for (int pct : {94, 95, 96, 97, 98}) {
    targetAccCombo_->addItem(QString::number(pct), pct);
  }

  // Joined segmented pair: [ 重来 Esc | 下一组 Tab ]
  auto* grpBox = new QFrame(practiceToolbarGroup_);
  grpBox->setObjectName(QStringLiteral("tbSegPair"));
  auto* grpLay = new QHBoxLayout(grpBox);
  grpLay->setContentsMargins(0, 0, 0, 0);
  grpLay->setSpacing(0);
  auto* retryTbBtn = new QPushButton(QStringLiteral("重来 Esc"), grpBox);
  retryTbBtn->setObjectName(QStringLiteral("tbSegLeft"));
  retryTbBtn->setCursor(Qt::PointingHandCursor);
  retryTbBtn->setFocusPolicy(Qt::NoFocus);
  auto* nextTbBtn = new QPushButton(QStringLiteral("下一组 Tab"), grpBox);
  nextTbBtn->setObjectName(QStringLiteral("tbSegRight"));
  nextTbBtn->setCursor(Qt::PointingHandCursor);
  nextTbBtn->setFocusPolicy(Qt::NoFocus);
  grpLay->addWidget(retryTbBtn);
  grpLay->addWidget(nextTbBtn);

  displayBtn_ = new QPushButton(QStringLiteral("显示"), practiceToolbarGroup_);
  displayBtn_->setObjectName(QStringLiteral("displayBtn"));
  displayBtn_->setCursor(Qt::PointingHandCursor);
  displayBtn_->setFocusPolicy(Qt::NoFocus);
  displayBtn_->setLayoutDirection(Qt::RightToLeft);  // chevron icon after the text
  displayBtn_->setIconSize(QSize(10, 10));

  pracLayout->addWidget(makeCtl(practiceToolbarGroup_, modeCombo_, QStringLiteral("模式")));
  pracLayout->addWidget(makeCtl(practiceToolbarGroup_, lenSpin_, QStringLiteral("每组词数")));
  pracLayout->addWidget(makeCtl(practiceToolbarGroup_, targetAccCombo_, QStringLiteral("目标准确率 %")));
  pracLayout->addWidget(makeCtl(practiceToolbarGroup_, grpBox, QStringLiteral("本组")));
  pracLayout->addWidget(makeCtl(practiceToolbarGroup_, displayBtn_, QStringLiteral("键盘与标记")));

  topLayout->addWidget(practiceToolbarGroup_);
  topLayout->addStretch(1);

  // [练习 | 统计] segmented navigation
  auto* navSeg = new QFrame(tbInner);
  navSeg->setObjectName(QStringLiteral("navSeg"));
  auto* navLay = new QHBoxLayout(navSeg);
  navLay->setContentsMargins(2, 2, 2, 2);
  navLay->setSpacing(2);
  practiceNavBtn_ = new QPushButton(QStringLiteral("练习"), navSeg);
  statsNavBtn_ = new QPushButton(QStringLiteral("统计"), navSeg);
  auto* navGroup = new QButtonGroup(navSeg);
  navGroup->setExclusive(true);
  for (QPushButton* b : {practiceNavBtn_, statsNavBtn_}) {
    b->setProperty("navSegBtn", true);
    b->setCheckable(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
    navGroup->addButton(b);
    navLay->addWidget(b);
  }
  practiceNavBtn_->setChecked(true);
  QLabel* viewCap = nullptr;
  auto* viewBox = makeCtl(tbInner, navSeg, QStringLiteral("打字 · 记录与图表"), &viewCap);
  viewCap->setObjectName(QStringLiteral("viewToggleCap"));

  dataBtn_ = new QPushButton(QStringLiteral("导出 / 导入"), tbInner);
  dataBtn_->setCursor(Qt::PointingHandCursor);
  dataBtn_->setFocusPolicy(Qt::NoFocus);
  QLabel* dataCap = nullptr;
  auto* dataBox = makeCtl(tbInner, dataBtn_, QStringLiteral("0 组"), &dataCap);
  dataCap->setObjectName(QStringLiteral("dataCountCap"));

  topLayout->addWidget(viewBox);
  topLayout->addWidget(dataBox);

  topOuter->addStretch(1);
  topOuter->addWidget(tbInner, 100);
  topOuter->addStretch(1);
  root->addWidget(topBar);

  // Dedicated storage error banner (hidden unless DB error occurs)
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
  auto* retryBtn = new QPushButton(QStringLiteral("重试保存"), unsavedBanner_);
  retryBtn->setObjectName(QStringLiteral("unsavedRetry"));
  retryBtn->setCursor(Qt::PointingHandCursor);
  retryBtn->setFocusPolicy(Qt::NoFocus);
  retryBtn->setHidden(memoryOnly_);
  auto* exportBtn = new QPushButton(QStringLiteral("导出完整备份"), unsavedBanner_);
  exportBtn->setObjectName(QStringLiteral("unsavedExport"));
  exportBtn->setCursor(Qt::PointingHandCursor);
  exportBtn->setFocusPolicy(Qt::NoFocus);
  ubLay->addWidget(unsavedLabel_, 1);
  ubLay->addWidget(retryBtn);
  ubLay->addWidget(exportBtn);
  unsavedBanner_->hide();
  root->addWidget(unsavedBanner_);
  connect(retryBtn, &QPushButton::clicked, this, [this]() {
    const size_t before = pendingUnsaved_.size();
    if (retryPendingSaves()) {
      showNotice(QStringLiteral("已补存 %1 组练习记录到本地数据库").arg(before));
    } else {
      showNotice(QStringLiteral("仍然无法写入数据库，建议先导出备份"));
    }
    practiceView_->focusTypingArea();
  });
  connect(exportBtn, &QPushButton::clicked, this, &MainWindow::openDataDialog);

  // Transient info notice (auto-hides)
  noticeLabel_ = new QLabel(central);
  noticeLabel_->setObjectName(QStringLiteral("noticeBanner"));
  noticeLabel_->setWordWrap(true);
  noticeLabel_->setContentsMargins(20, 6, 20, 6);
  noticeLabel_->hide();
  root->addWidget(noticeLabel_);
  noticeTimer_ = new QTimer(this);
  noticeTimer_->setSingleShot(true);
  connect(noticeTimer_, &QTimer::timeout, noticeLabel_, &QLabel::hide);

  // Main stacked views: 0 = PracticeView, 1 = StatsView
  mainStack_ = new QStackedWidget(central);
  practiceView_ = new PracticeView(mainStack_);
  statsView_ = new StatsView(mainStack_);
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
    const QColor tbBg = pal.dark ? QColor("#1c1d20") : QColor("#ffffff");
    const QColor pill = pal.dark ? QColor("#2f3034") : QColor("#ebebe8");
    const QColor segOn = pal.dark ? QColor("#3a3b40") : QColor("#ffffff");
    topBar->setStyleSheet(
        QStringLiteral(
            "QFrame#topToolbar { background: %1; border-bottom: 1px solid %2; }"
            "QPushButton#brandBtn { border: none; border-radius: 8px; padding: 4px 10px 4px 6px;"
            "  background: transparent; color: %6; font-size: 20px; font-weight: 700; }"
            "QPushButton#brandBtn:hover { background: %5; }"
            "QPushButton#brandBtn:pressed { background: %2; }"
            "QLabel[tbCap='true'] { color: %3; font-size: 11px; background: transparent; }"
            "QFrame#tbSegPair { background: %4; border: 1px solid %2; border-radius: 8px; }"
            "QPushButton#tbSegLeft { border: none; border-right: 1px solid %2; border-top-left-radius: 7px;"
            "  border-bottom-left-radius: 7px; border-top-right-radius: 0px; border-bottom-right-radius: 0px;"
            "  padding: 4px 10px; min-height: 22px; background: transparent; }"
            "QPushButton#tbSegRight { border: none; border-top-right-radius: 7px; border-bottom-right-radius: 7px;"
            "  border-top-left-radius: 0px; border-bottom-left-radius: 0px;"
            "  padding: 4px 10px; min-height: 22px; background: transparent; }"
            "QPushButton#tbSegLeft:hover, QPushButton#tbSegRight:hover { background: %5; }"
            "QPushButton#tbSegLeft:pressed, QPushButton#tbSegRight:pressed { background: %7; }"
            "QPushButton#displayBtn { padding: 5px 10px 5px 12px; }"
            "QFrame#navSeg { background: %7; border: 1px solid %2; border-radius: 8px; }"
            "QPushButton[navSegBtn='true'] { border: none; border-radius: 6px; background: transparent;"
            "  color: %3; padding: 3px 14px; min-height: 20px; }"
            "QPushButton[navSegBtn='true']:hover:!checked { color: %6; }"
            "QPushButton[navSegBtn='true']:checked { background: %8; color: %6; font-weight: 600;"
            "  border: 1px solid %2; }")
            .arg(tbBg.name(), pal.border.name(), pal.textMuted.name(),
                 pal.surface.name(), pal.surfaceAlt.name(), pal.text.name(), pill.name(), segOn.name()));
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
    noticeLabel_->setStyleSheet(
        QStringLiteral("QLabel#noticeBanner { background: %1; color: %2; font-size: 12px; }")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.text.name()));
    displayBtn_->setIcon(chevronIcon(pal.textMuted, devicePixelRatioF()));
  };
  applyChromeStyles();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, applyChromeStyles);

  connect(brandBtn_, &QPushButton::clicked, this, &MainWindow::switchToPracticeView);
  connect(brandBtn_, &QPushButton::customContextMenuRequested, this, [this](const QPoint& pos) {
    QMenu menu(this);
    QAction* back = menu.addAction(QStringLiteral("返回打字练习"));
    QAction* about = menu.addAction(QStringLiteral("关于 WeakKey…"));
    QAction* chosen = menu.exec(brandBtn_->mapToGlobal(pos));
    if (chosen == back) {
      switchToPracticeView();
    } else if (chosen == about) {
      showAboutDialog();
    }
  });
  connect(retryTbBtn, &QPushButton::clicked, this, [this]() {
    practiceView_->startFreshSession(true);
    practiceView_->focusTypingArea();
  });
  connect(nextTbBtn, &QPushButton::clicked, this, [this]() {
    practiceView_->startFreshSession(false);
    practiceView_->focusTypingArea();
  });

  // Toolbar connections
  connect(modeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.mode = static_cast<core::Mode>(modeCombo_->itemData(idx).toInt());
    saveSettingsOrWarn(QStringLiteral("保存设置"));
    practiceView_->refreshSettings(settings_);
    practiceView_->focusTypingArea();
  });
  connect(modeCombo_, qOverload<int>(&QComboBox::activated), this, [this](int) {
    practiceView_->focusTypingArea();
  });

  connect(lenSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    settings_.len = std::clamp(val, 10, 200);
    saveSettingsOrWarn(QStringLiteral("保存设置"));
    practiceView_->refreshSettings(settings_);
  });
  connect(lenSpin_, &QSpinBox::editingFinished, this, [this]() {
    practiceView_->focusTypingArea();
  });

  connect(targetAccCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.targetAcc = targetAccCombo_->itemData(idx).toInt();
    saveSettingsOrWarn(QStringLiteral("保存设置"));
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
  connect(practiceView_, &PracticeView::openDetailRequested, this,
          [this](bool isLetter, const QString& key) { openDetailDialogFor(isLetter, key, {}); });
  connect(practiceView_, &PracticeView::openStatsRequested, this, [this]() { switchToStatsTab(0); });

  // StatsView signals (merge ONLY filter/tab fields to preserve backupTsMs and other settings)
  connect(statsView_, &StatsView::filterSettingsChanged, this,
          [this](const QString& range, const QString& statsMode, const QString& statsTab, int minBigramN) {
            settings_.range = range.toStdString();
            settings_.statsMode = statsMode.toStdString();
            settings_.statsTab = statsTab.toStdString();
            settings_.minBigramN = std::clamp(minBigramN, 1, 200);
            saveSettingsOrWarn(QStringLiteral("保存设置"));
          });
  connect(statsView_, &StatsView::basisChanged, this, [this](const QString& basis) {
    settings_.basis = basis.toStdString();
    saveSettingsOrWarn(QStringLiteral("保存统计口径"));
  });
  connect(statsView_, &StatsView::startPracticeRequested, this, &MainWindow::switchToPracticeView);
  connect(statsView_, &StatsView::openDetailRequested, this, &MainWindow::openDetailDialogFor);
  connect(statsView_, &StatsView::toggleManualFocusRequested, this,
          [this](bool isLetter, const QString& key) { onToggleManualFocus(isLetter, key, true); });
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
  auto makeAction = [this](const QString& text, const QKeySequence& seq, std::function<void()> fn) {
    auto* act = new QAction(text, this);
    act->setShortcut(seq);
    act->setShortcutContext(Qt::WindowShortcut);
    connect(act, &QAction::triggered, this, [cb = std::move(fn)]() { cb(); });
    return act;
  };

  practiceAct_ = makeAction(QStringLiteral("练习"), QKeySequence(Qt::CTRL | Qt::Key_1),
                            [this]() { switchToPracticeView(); });
  statsAct_ = makeAction(QStringLiteral("统计"), QKeySequence(Qt::CTRL | Qt::Key_2),
                         [this]() { switchToStatsTab(-1); });
  dataAct_ = makeAction(QStringLiteral("导出 / 导入…"), QKeySequence(Qt::CTRL | Qt::Key_E),
                        [this]() { openDataDialog(); });
  displayAct_ = makeAction(QStringLiteral("显示设置…"), QKeySequence(Qt::CTRL | Qt::Key_Comma), [this]() {
    if (mainStack_->currentIndex() != 0) {
      switchToPracticeView();
    }
    QTimer::singleShot(0, this, &MainWindow::openDisplayMenu);
  });
  displayAct_->setMenuRole(QAction::PreferencesRole);
  aboutAct_ = new QAction(QStringLiteral("关于 WeakKey"), this);
  aboutAct_->setMenuRole(QAction::AboutRole);
  connect(aboutAct_, &QAction::triggered, this, &MainWindow::showAboutDialog);

  const QStringList tabNames = {QStringLiteral("总览"), QStringLiteral("趋势"), QStringLiteral("字母"),
                                QStringLiteral("组合"), QStringLiteral("错误"), QStringLiteral("记录")};
  const Qt::Key digitKeys[] = {Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4, Qt::Key_5, Qt::Key_6};
  std::vector<QAction*> tabActs;
  for (int i = 0; i < static_cast<int>(tabNames.size()); ++i) {
    tabActs.push_back(makeAction(QStringLiteral("统计 · %1").arg(tabNames[i]),
                                 QKeySequence(Qt::CTRL | Qt::SHIFT | digitKeys[i]),
                                 [this, i]() { switchToStatsTab(i); }));
  }

#ifdef Q_OS_MACOS
  // Native global menu bar (Windows keeps a clean chrome without one).
  QMenuBar* mb = menuBar();
  QMenu* appMenu = mb->addMenu(QStringLiteral("WeakKey"));
  appMenu->addAction(aboutAct_);    // moved into the application menu by AboutRole
  appMenu->addAction(displayAct_);  // "Settings…" (⌘,) via PreferencesRole
  QMenu* viewMenu = mb->addMenu(QStringLiteral("视图"));
  viewMenu->addAction(practiceAct_);
  viewMenu->addAction(statsAct_);
  viewMenu->addSeparator();
  for (QAction* a : tabActs) {
    viewMenu->addAction(a);
  }
  QMenu* dataMenu = mb->addMenu(QStringLiteral("数据"));
  dataMenu->addAction(dataAct_);
  QMenu* winMenu = mb->addMenu(QStringLiteral("窗口"));
  QAction* minAct = winMenu->addAction(QStringLiteral("最小化"));
  minAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
  connect(minAct, &QAction::triggered, this, &QWidget::showMinimized);
  QAction* zoomAct = winMenu->addAction(QStringLiteral("缩放"));
  connect(zoomAct, &QAction::triggered, this, [this]() { isMaximized() ? showNormal() : showMaximized(); });
#else
  for (QAction* a : {practiceAct_, statsAct_, dataAct_, displayAct_}) {
    addAction(a);
  }
  for (QAction* a : tabActs) {
    addAction(a);
  }
#endif

  // Tooltips carry the platform-native shortcut text (⌘1 on macOS, Ctrl+1 elsewhere).
  brandBtn_->setToolTip(QStringLiteral("WeakKey %1 · 返回打字练习（%2）· 右键：关于")
                            .arg(kAppVersion, nativeShortcut(practiceAct_->shortcut())));
  practiceNavBtn_->setToolTip(QStringLiteral("打字练习（%1）").arg(nativeShortcut(practiceAct_->shortcut())));
  statsNavBtn_->setToolTip(QStringLiteral("记录与图表（%1；%2 起切换子页）")
                               .arg(nativeShortcut(statsAct_->shortcut()),
                                    nativeShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_1))));
  dataBtn_->setToolTip(QStringLiteral("导出备份、摘要或导入备份（%1）").arg(nativeShortcut(dataAct_->shortcut())));
  displayBtn_->setToolTip(QStringLiteral("键盘、热力图、领跑与主题（%1）").arg(nativeShortcut(displayAct_->shortcut())));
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
  while (!pendingUnsaved_.empty()) {
    const auto unbacked = unbackedPendingIds().size();
    if (unbacked == 0) break;
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(QStringLiteral("有练习记录尚未保存"));
    box.setText(QStringLiteral("还有 %1 组练习记录仅在内存中，尚未备份。").arg(unbacked));
    QString advice = memoryOnly_ ? QStringLiteral("当前为内存模式，直接退出会丢失这些记录。请先导出完整备份。")
                                 : QStringLiteral("直接退出会丢失这些记录。请先重试保存或导出完整备份。");
    if (!lastSaveError_.isEmpty()) {
      advice += QStringLiteral("\n最近一次错误：%1").arg(lastSaveError_);
    }
    box.setInformativeText(advice);
    QPushButton* retryBtn = memoryOnly_ ? nullptr : box.addButton(QStringLiteral("重试保存"), QMessageBox::AcceptRole);
    QPushButton* exportBtn = box.addButton(QStringLiteral("导出完整备份…"), QMessageBox::ActionRole);
    QPushButton* quitBtn = box.addButton(QStringLiteral("仍然退出"), QMessageBox::DestructiveRole);
    QPushButton* cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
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
    setStorageWarning(QStringLiteral("本地数据库未初始化，当前数据仅保存在内存中。"));
    return;
  }
  try {
    settings_ = repo_->loadSettings();
    sessions_ = repo_->loadAllSessions();
    sortByStart(sessions_);
    setStorageWarning(QString());
  } catch (const std::exception& ex) {
    setStorageWarning(
        QStringLiteral("读取本地数据库失败：%1").arg(QString::fromUtf8(ex.what())));
  }
}

void MainWindow::recomputeDerivedStats() {
  summaries_.clear();
  summaries_.reserve(sessions_.size());
  for (const auto& s : sessions_) {
    summaries_.emplace(s.id, core::MetricsEngine::computeSummary(s));
  }
  agg_ = core::MetricsEngine::aggregate(sessions_);
  impact_ = core::MetricsEngine::computeImpact(sessions_);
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
  const QSignalBlocker b1(modeCombo_);
  const int mIdx = modeCombo_->findData(static_cast<int>(settings_.mode));
  if (mIdx >= 0) modeCombo_->setCurrentIndex(mIdx);

  const QSignalBlocker b2(lenSpin_);
  lenSpin_->setValue(std::clamp(settings_.len, 10, 200));

  const QSignalBlocker b3(targetAccCombo_);
  const int aIdx = targetAccCombo_->findData(settings_.targetAcc);
  if (aIdx >= 0) targetAccCombo_->setCurrentIndex(aIdx);
}

void MainWindow::updatePracticeControlsVisibility() {
  const bool inPractice = (mainStack_->currentIndex() == 0);
  practiceToolbarGroup_->setVisible(inPractice);
  {
    const QSignalBlocker bp(practiceNavBtn_);
    const QSignalBlocker bs(statsNavBtn_);
    practiceNavBtn_->setChecked(inPractice);
    statsNavBtn_->setChecked(!inPractice);
  }
  if (auto* cap = findChild<QLabel*>(QStringLiteral("viewToggleCap"))) {
    cap->setText(inPractice ? QStringLiteral("打字 · 记录与图表") : QStringLiteral("Esc 返回打字"));
  }
}

void MainWindow::updateBackupCountBadge() {
  const auto unbackedIds = unbackedPendingIds();
  int unbacked = 0;
  for (const auto& s : sessions_) {
    if (s.startedAtMs > settings_.backupTsMs || unbackedIds.contains(s.id)) {
      ++unbacked;
    }
  }
  dataBtn_->setText(QStringLiteral("导出 / 导入"));
  if (auto* cap = findChild<QLabel*>(QStringLiteral("dataCountCap"))) {
    QString text = unbacked > 0 ? QStringLiteral("%1 组 · %2 组未备份").arg(sessions_.size()).arg(unbacked)
                                : QStringLiteral("%1 组 · 已备份").arg(sessions_.size());
    if (!pendingUnsaved_.empty()) {
      text += QStringLiteral(" · %1 组未入库").arg(pendingUnsaved_.size());
    }
    cap->setText(text);
  }
}

void MainWindow::switchToStatsTab(int tabIndex) {
  const bool wasPractice = mainStack_->currentIndex() == 0;
  if (tabIndex >= 0 && tabIndex <= 5) {
    settings_.statsTab = statsTabNameForIndex(tabIndex);
  }
  mainStack_->setCurrentIndex(1);
  updatePracticeControlsVisibility();
  if (statsDirty_) {
    statsView_->refreshData(settings_, sessions_, summaries_, agg_, impact_);
    statsDirty_ = false;
  } else if (tabIndex >= 0 && tabIndex <= 5) {
    statsView_->setCurrentTab(tabIndex);
  }
  statsView_->setFocus(Qt::OtherFocusReason);
  if (wasPractice && practiceView_->isTimedTestRunning()) {
    showNotice(QStringLiteral("60 秒标准测试仍在计时 · 按 %1 或 Esc 回到练习页继续")
                   .arg(nativeShortcut(practiceAct_ ? practiceAct_->shortcut() : QKeySequence())),
               5000);
  }
}

void MainWindow::switchToPracticeView() {
  mainStack_->setCurrentIndex(0);
  updatePracticeControlsVisibility();
  practiceView_->refreshSettings(settings_);
  practiceView_->focusTypingArea();
}

bool MainWindow::importBackupFile(const QString& filePath, QString* messageOut) {
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (messageOut) *messageOut = QStringLiteral("无法打开文件：%1").arg(file.errorString());
    return false;
  }
  const QByteArray raw = file.readAll();
  file.close();

  storage::ImportResult res;
  try {
    res = storage::BackupCodec::parseBackupJson(
        std::string(raw.constData(), static_cast<size_t>(raw.size())));
  } catch (const std::exception& ex) {
    if (messageOut) {
      *messageOut = QStringLiteral("解析备份文件失败：%1").arg(QString::fromUtf8(ex.what()));
    }
    return false;
  }

  if (!res.ok() || res.sessions.empty()) {
    if (messageOut) {
      if (!res.ok()) {
        *messageOut = QString::fromStdString(res.errorMessage);
      } else if (res.invalidSkipped > 0) {
        *messageOut = QStringLiteral("文件中无有效练习记录（%1 条记录格式异常已跳过）").arg(res.invalidSkipped);
      } else {
        *messageOut = QStringLiteral("文件中无有效练习记录");
      }
    }
    return false;
  }

  std::unordered_set<std::string> have;
  have.reserve(sessions_.size());
  for (const auto& s : sessions_) have.insert(s.id);

  std::unordered_set<std::string> fileIds;
  int64_t fileMaxTs = 0;
  std::vector<core::SessionRecord> added;
  for (const auto& s : res.sessions) {
    fileIds.insert(s.id);
    if (s.startedAtMs > fileMaxTs) fileMaxTs = s.startedAtMs;
    if (!have.count(s.id)) {
      have.insert(s.id);
      added.push_back(s);
    }
  }

  try {
    if (repo_ && !added.empty()) {
      repo_->saveSessions(added);
    }
  } catch (const std::exception& ex) {
    const QString errMsg =
        QStringLiteral("导入写入数据库失败：%1").arg(QString::fromUtf8(ex.what()));
    setStorageWarning(errMsg);
    if (messageOut) *messageOut = errMsg;
    return false;
  }

  for (const auto& s : added) sessions_.push_back(s);
  sortByStart(sessions_);

  int64_t minMissing = std::numeric_limits<int64_t>::max();
  for (const auto& s : sessions_) {
    if (!fileIds.count(s.id) && s.startedAtMs < minMissing) minMissing = s.startedAtMs;
  }
  const int64_t watermark = (minMissing == std::numeric_limits<int64_t>::max())
                                ? fileMaxTs
                                : std::min(fileMaxTs, minMissing - 1);
  settings_.backupTsMs = std::max(settings_.backupTsMs, watermark);
  saveSettingsOrWarn(QStringLiteral("保存备份状态"));

  recomputeDerivedStats();
  updateBackupCountBadge();
  practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
  refreshStatsView();

  if (messageOut) {
    const auto duplicates = res.sessions.size() - added.size();
    QString msg = QStringLiteral("已导入 %1 组（重复跳过 %2 组").arg(added.size()).arg(duplicates);
    if (res.invalidSkipped > 0) {
      msg += QStringLiteral("，格式异常跳过 %1 条").arg(res.invalidSkipped);
    }
    msg += QStringLiteral("）");
    *messageOut = msg;
  }
  return true;
}

void MainWindow::openDetailDialogFor(bool isLetter, const QString& key, const QStringList& nearby) {
  auto toggleFromDetail = [this](bool letter, const QString& item) {
    onToggleManualFocus(letter, item, false);
  };
  const bool useFiltered = (mainStack_ && mainStack_->currentIndex() == 1 && statsView_);
  if (useFiltered) {
    const auto filtered = statsView_->activeFilteredSessions();
    if (filtered.size() != sessions_.size()) {
      const auto filtAgg = core::MetricsEngine::aggregate(filtered);
      const auto filtImp = core::MetricsEngine::computeImpact(filtered);
      DetailDialog dlg(isLetter, key, nearby, filtered, filtAgg, filtImp, settings_, this);
      connect(&dlg, &DetailDialog::toggleManualFocusRequested, this, toggleFromDetail);
      dlg.exec();
      return;
    }
  }
  DetailDialog dlg(isLetter, key, nearby, sessions_, agg_, impact_, settings_, this);
  connect(&dlg, &DetailDialog::toggleManualFocusRequested, this, toggleFromDetail);
  dlg.exec();
}

void MainWindow::showAboutDialog() {
  const auto& pal = ThemeManager::instance().palette();
  QMessageBox box(this);
  box.setWindowTitle(QStringLiteral("关于 WeakKey"));
  box.setIconPixmap(QApplication::windowIcon().pixmap(64, 64));
  box.setTextFormat(Qt::RichText);
  box.setText(QStringLiteral("<div style='font-size:18px;font-weight:700;'>WeakKey <span style='color:%1;'>%2</span></div>"
                             "<div style='margin-top:4px;'>自适应弱点打字训练 · Qt 6 原生桌面版</div>")
                  .arg(pal.accent.name(), kAppVersion));
  box.setInformativeText(
      QStringLiteral("找出最拖慢你的字母与组合，生成针对性练习，并用趋势、散点与逐键回放追踪进步。\n\n"
                     "数据保存在本机：%1\n\nQt %2")
          .arg(dbPath_.isEmpty() ? QStringLiteral("（内存模式）") : QDir::toNativeSeparators(dbPath_),
               QString::fromLatin1(qVersion())));
  box.addButton(QStringLiteral("好"), QMessageBox::AcceptRole);
  box.exec();
}

void MainWindow::openDisplayMenu() {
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

  auto* outer = new QVBoxLayout(popup);
  outer->setContentsMargins(outerMargins);

  auto* card = new QFrame(popup);
  card->setObjectName(QStringLiteral("displayPopoverCard"));
  card->setFixedWidth(332);
  QGraphicsDropShadowEffect* shadow = nullptr;
#ifndef Q_OS_WIN
  shadow = new QGraphicsDropShadowEffect(card);
  shadow->setBlurRadius(22);
  shadow->setOffset(0, 6);
  card->setGraphicsEffect(shadow);
#endif

  auto* v = new QVBoxLayout(card);
  v->setContentsMargins(14, 10, 14, 12);
  v->setSpacing(0);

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
            "QPushButton[segBtn='true'] { background: transparent; border: 1px solid %2; border-radius: 7px;"
            "  padding: 4px 10px; min-height: 20px; color: %4; font-size: 12px; }"
            "QPushButton[segBtn='true']:hover { border-color: %5; color: %6; }"
            "QPushButton[segBtn='true'][active='true'] { background: %7; border-color: %2; color: %6; font-weight: 600; }"
            "QPushButton[segBtn='true']:disabled { color: %8; border-color: %3; }")
            .arg(p.surface.name(), p.border.name(), hair.name(), p.textMuted.name(),
                 p.borderStrong.name(), p.text.name(), pill.name(), p.textFaint.name())
            .arg(kPopoverRadius));
  };
  applyCardStyle();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, popup, applyCardStyle);

  auto repolish = [](QWidget* w) {
    if (!w) return;
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
  };

  auto saveAndSync = [this]() {
    saveSettingsOrWarn(QStringLiteral("保存设置"));
    practiceView_->refreshSettings(settings_);
  };

  auto addSep = [&]() {
    auto* sep = new QFrame(card);
    sep->setProperty("popSep", true);
    sep->setFixedHeight(1);
    v->addWidget(sep);
  };

  auto makeRow = [&](const QString& labelText) {
    auto* rowW = new QWidget(card);
    auto* row = new QHBoxLayout(rowW);
    row->setContentsMargins(0, 8, 0, 8);
    row->setSpacing(10);
    auto* lbl = new QLabel(labelText, rowW);
    lbl->setStyleSheet(QStringLiteral("font-size: 13px; background: transparent;"));
    row->addWidget(lbl);
    row->addStretch(1);
    v->addWidget(rowW);
    return row;
  };

  auto makeSwitch = [&](QHBoxLayout* row, bool initial, std::function<void(bool)> onToggle) {
    auto* sw = new SwitchButton(card);
    sw->setCheckedImmediate(initial);
    connect(sw, &QAbstractButton::toggled, this, [onToggle](bool on) { onToggle(on); });
    row->addWidget(sw);
    return sw;
  };

  // 1. 标出重点
  makeSwitch(makeRow(QStringLiteral("标出重点")), settings_.highlightFocus, [this, saveAndSync](bool on) {
    settings_.highlightFocus = on;
    saveAndSync();
  });
  addSep();

  // 2. 预读高亮
  makeSwitch(makeRow(QStringLiteral("预读高亮")), settings_.lookahead, [this, saveAndSync](bool on) {
    settings_.lookahead = on;
    saveAndSync();
  });
  addSep();

  // 3. 领跑开关 + 速度控制
  auto* paceRow = makeRow(QStringLiteral("领跑"));
  auto* paceCtrlRow = new QHBoxLayout();
  paceCtrlRow->setContentsMargins(0, 0, 0, 8);
  paceCtrlRow->setSpacing(6);

  auto* paceMinus = new QPushButton(QStringLiteral("−2"), card);
  auto* paceMid = new QPushButton(card);
  auto* pacePlus = new QPushButton(QStringLiteral("+2"), card);
  for (QPushButton* b : {paceMinus, paceMid, pacePlus}) {
    b->setProperty("segBtn", true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
  }
  paceCtrlRow->addWidget(paceMinus);
  paceCtrlRow->addWidget(paceMid, 1);
  paceCtrlRow->addWidget(pacePlus);
  v->addLayout(paceCtrlRow);

  auto refreshPaceUi = [this, paceMinus, paceMid, pacePlus, repolish]() {
    const int autoP = core::AdaptiveEngine::computeAutoPace(settings_.mode, settings_, sessions_, summaries_);
    paceMid->setText(settings_.paceLock ? QStringLiteral("锁定 %1 WPM").arg(*settings_.paceLock)
                                        : QStringLiteral("自动 %1 WPM").arg(autoP));
    paceMid->setProperty("active", settings_.paceLock.has_value());
    paceMinus->setEnabled(settings_.paceOn);
    paceMid->setEnabled(settings_.paceOn);
    pacePlus->setEnabled(settings_.paceOn);
    repolish(paceMid);
  };
  refreshPaceUi();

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
  connect(paceMinus, &QPushButton::clicked, this, [this, saveAndSync, refreshPaceUi]() {
    const int autoP = core::AdaptiveEngine::computeAutoPace(settings_.mode, settings_, sessions_, summaries_);
    const int base = settings_.paceLock.value_or(autoP > 0 ? autoP : 45);
    settings_.paceLock = std::clamp(base - 2, 15, 200);
    saveAndSync();
    refreshPaceUi();
  });
  connect(pacePlus, &QPushButton::clicked, this, [this, saveAndSync, refreshPaceUi]() {
    const int autoP = core::AdaptiveEngine::computeAutoPace(settings_.mode, settings_, sessions_, summaries_);
    const int base = settings_.paceLock.value_or(autoP > 0 ? autoP : 45);
    settings_.paceLock = std::clamp(base + 2, 15, 200);
    saveAndSync();
    refreshPaceUi();
  });
  addSep();

  // Helper for segmented rows
  auto addSegmented = [&](const QString& title,
                          const std::vector<std::pair<QString, int>>& opts,
                          int currentVal,
                          std::function<void(int)> onSelect) {
    auto* row = makeRow(title);
    row->setSpacing(4);
    auto btns = std::make_shared<std::vector<QPushButton*>>();
    auto selectSegment = [btns, repolish](int value) {
      for (QPushButton* item : *btns) {
        item->setProperty("active", item->property("segVal").toInt() == value);
        repolish(item);
      }
    };
    for (const auto& [lbl, val] : opts) {
      auto* b = new QPushButton(lbl, card);
      b->setProperty("segBtn", true);
      b->setProperty("segVal", val);
      b->setProperty("active", val == currentVal);
      b->setCursor(Qt::PointingHandCursor);
      b->setFocusPolicy(Qt::NoFocus);
      repolish(b);
      btns->push_back(b);
      row->addWidget(b);
      connect(b, &QPushButton::clicked, this, [selectSegment, val, onSelect]() {
        selectSegment(val);
        onSelect(val);
      });
    }
    return selectSegment;
  };

  // 4. 屏幕键盘
  addSegmented(
      QStringLiteral("屏幕键盘"),
      {{QStringLiteral("显示"), static_cast<int>(core::KeyboardDisplayMode::Show)},
       {QStringLiteral("隐藏"), static_cast<int>(core::KeyboardDisplayMode::Hide)}},
      static_cast<int>(settings_.kbMode),
      [this, saveAndSync](int vMode) {
        settings_.kbMode = static_cast<core::KeyboardDisplayMode>(vMode);
        saveAndSync();
      });
  addSep();

  // 5. 热力图
  addSegmented(
      QStringLiteral("热力图"),
      {{QStringLiteral("关闭"), static_cast<int>(core::HeatmapMode::Off)},
       {QStringLiteral("耗时"), static_cast<int>(core::HeatmapMode::Latency)},
       {QStringLiteral("出错率"), static_cast<int>(core::HeatmapMode::ErrorRate)}},
      static_cast<int>(settings_.heatMode),
      [this, saveAndSync](int vMode) {
        settings_.heatMode = static_cast<core::HeatmapMode>(vMode);
        saveAndSync();
      });
  addSep();

  // 6. 主题
  const auto selectTheme = addSegmented(
      QStringLiteral("主题"),
      {{QStringLiteral("跟随系统"), static_cast<int>(core::ThemeMode::Auto)},
       {QStringLiteral("浅色"), static_cast<int>(core::ThemeMode::Light)},
       {QStringLiteral("深色"), static_cast<int>(core::ThemeMode::Dark)}},
      static_cast<int>(ThemeManager::instance().themeMode()),
      [this, saveAndSync](int vMode) {
        settings_.theme = static_cast<core::ThemeMode>(vMode);
        ThemeManager::instance().setThemeMode(settings_.theme);
        saveAndSync();
      });
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, popup, [selectTheme]() {
    selectTheme(static_cast<int>(ThemeManager::instance().themeMode()));
  });

  // Footer: shortcut hint + about entry
  {
    auto* foot = new QHBoxLayout();
    foot->setContentsMargins(0, 8, 0, 0);
    auto* hint = new QLabel(QStringLiteral("快捷键 %1").arg(nativeShortcut(displayAct_->shortcut())), card);
    hint->setProperty("popHint", true);
    auto* aboutBtn = new QPushButton(QStringLiteral("关于 WeakKey"), card);
    aboutBtn->setProperty("segBtn", true);
    aboutBtn->setCursor(Qt::PointingHandCursor);
    aboutBtn->setFocusPolicy(Qt::NoFocus);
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

  outer->addWidget(card);
  popup->adjustSize();

  // The visible card border sits exactly 6px below displayBtn_ (outer top margin compensated),
  // matching every QComboBox popup gap; both axes are clamped to the available screen area.
  QPoint pos = displayBtn_->mapToGlobal(QPoint(displayBtn_->width() / 2 - popup->width() / 2,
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
  DataDialog dlg(settings_, memoryOnly_ ? QStringLiteral("内存模式") : dbPath_, this);
  activeDataDialog_ = &dlg;
  refreshDataDialog();

  connect(&dlg, &DataDialog::sessionsImported, this,
          [this, &dlg](const std::vector<core::SessionRecord>& imported, int64_t newBackupTs) {
            try {
              if (repo_ && !imported.empty()) {
                repo_->saveSessions(imported);
              }
            } catch (const std::exception& ex) {
              const QString errMsg =
                  QStringLiteral("写入导入记录失败：%1").arg(QString::fromUtf8(ex.what()));
              dlg.setProperty("importPersistError", errMsg);
              setStorageWarning(errMsg);
              return;
            }
            for (const auto& s : imported) {
              sessions_.push_back(s);
            }
            sortByStart(sessions_);
            settings_.backupTsMs = std::max(settings_.backupTsMs, newBackupTs);
            saveSettingsOrWarn(QStringLiteral("保存备份状态"));

            recomputeDerivedStats();
            updateBackupCountBadge();
            practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
            refreshStatsView();
          });

  connect(&dlg, &DataDialog::backupExported, this,
          [this](int64_t backupTs, const std::unordered_set<std::string>& pendingIds) {
    exportedPendingIds_.insert(pendingIds.begin(), pendingIds.end());
    settings_.backupTsMs = std::max(settings_.backupTsMs, backupTs);
    saveSettingsOrWarn(QStringLiteral("保存备份状态"));
    updateBackupCountBadge();
    if (!pendingUnsaved_.empty()) {
      updateUnsavedBanner();
    }
  });

  dlg.exec();
}

void MainWindow::refreshDataDialog() {
  if (activeDataDialog_) {
    activeDataDialog_->refreshSessions(sessions_, summaries_, agg_, impact_, unbackedPendingIds());
  }
}

void MainWindow::onSessionCompleted(const core::SessionRecord& record) {
  bool saved = !memoryOnly_;
  try {
    if (repo_) {
      repo_->saveSession(record);
    }
  } catch (const std::exception& ex) {
    saved = false;
    lastSaveError_ = QString::fromUtf8(ex.what());
  }

  // Never drop a finished group: it joins the in-memory history either way, so stats,
  // focus progress and exports include it while the database write is pending.
  sessions_.push_back(record);
  sortByStart(sessions_);
  if (!saved) {
    exportedPendingIds_.erase(record.id);
    pendingUnsaved_.push_back(record);
    updateUnsavedBanner();
  }

  recomputeDerivedStats();
  refreshDataDialog();
  updateBackupCountBadge();
  practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
  refreshStatsView();
}

bool MainWindow::retryPendingSaves() {
  if (memoryOnly_) return false;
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
  updateBackupCountBadge();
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
  QString text;
  if (memoryOnly_) {
    text = QStringLiteral("内存模式：%1 组新记录仅保存在内存中，关闭应用后将清除。").arg(pendingUnsaved_.size());
    text += backedUp ? QStringLiteral("已导出完整备份，可从备份恢复。")
                     : QStringLiteral("关闭前请导出完整备份。");
  } else {
    text = QStringLiteral("%1 组练习记录未能写入本地数据库，暂存在内存中（统计与导出已包含）。")
               .arg(pendingUnsaved_.size());
    text += backedUp ? QStringLiteral("已导出完整备份，可稍后重试写入。")
                     : QStringLiteral("关闭应用前请重试保存或导出完整备份。");
  }
  if (!lastSaveError_.isEmpty()) {
    text += QStringLiteral("（%1）").arg(lastSaveError_);
  }
  unsavedLabel_->setText(text);
  unsavedBanner_->show();
}

void MainWindow::onDeleteSession(const QString& sessionId) {
  const std::string idStd = sessionId.toStdString();
  auto pendingIt = std::find_if(pendingUnsaved_.begin(), pendingUnsaved_.end(),
                                [&idStd](const core::SessionRecord& s) { return s.id == idStd; });
  if (pendingIt != pendingUnsaved_.end()) {
    if (memoryOnly_ && repo_) repo_->deleteSession(idStd);
    exportedPendingIds_.erase(idStd);
    pendingUnsaved_.erase(pendingIt);
    updateUnsavedBanner();
  } else {
    try {
      if (repo_) {
        if (!repo_->deleteSession(idStd)) {
          setStorageWarning(QStringLiteral("删除记录失败：数据库中未找到该记录。"));
          return;
        }
      }
    } catch (const std::exception& ex) {
      setStorageWarning(QStringLiteral("删除记录失败：%1").arg(QString::fromUtf8(ex.what())));
      return;
    }
  }

  sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(),
                                 [&idStd](const core::SessionRecord& s) { return s.id == idStd; }),
                  sessions_.end());

  recomputeDerivedStats();
  updateBackupCountBadge();
  practiceView_->refreshHistoryContext(sessions_, summaries_, agg_, impact_);
  practiceView_->notifySessionDeleted(sessionId);
  refreshStatsView();
}

void MainWindow::onToggleManualFocus(bool isLetter, const QString& key, bool allowUndo) {
  auto& list = isLetter ? settings_.manualLetter : settings_.manualBigram;
  auto& undo = isLetter ? letterUndo_ : bigramUndo_;
  undo = allowUndo ? FocusUndo{key, list} : FocusUndo{};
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
  auto& list = isLetter ? settings_.manualLetter : settings_.manualBigram;
  list = std::move(undo.before);
  undo = {};
  applyManualFocus();
}

void MainWindow::applyManualFocus() {
  saveSettingsOrWarn(QStringLiteral("保存专练设置"));
  practiceView_->refreshSettings(settings_);
  refreshStatsView();
}

bool MainWindow::blockDuringTimedTest() {
  if (!practiceView_->isTimedTestRunning()) return false;
  showNotice(QStringLiteral("60 秒测速仍在进行，请先完成当前测速，或回到练习页按 Esc 重置。"));
  return true;
}

void MainWindow::replayRecord(const QString& sessionId) {
  if (blockDuringTimedTest()) return;
  const std::string idStd = sessionId.toStdString();
  for (const auto& s : sessions_) {
    if (s.id == idStd) {
      const core::SessionRecord rec = s;
      if (rec.events.empty()) {
        showNotice(QStringLiteral("这组记录没有逐键数据，无法回放"));
        return;
      }
      switchToPracticeView();
      practiceView_->replayHistoricalSession(rec);
      return;
    }
  }
}

} // namespace weakkey::ui
