#include "ui/dialogs/about_dialog.hpp"

#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QProcess>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace weakkey::ui {

namespace {

const char* const kRepoUrl = "https://github.com/luo-xiaohui/weakkey";

QPixmap vectorIcon(int sizePx) {
  QPixmap pm(sizePx, sizePx);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  const double pad = sizePx * 0.06;
  const double s = sizePx - 2.0 * pad;
  p.setPen(Qt::NoPen);
  p.setBrush(QColor("#e8892f"));
  p.drawRoundedRect(QRectF(pad, pad, s, s), s * (7.0 / 32.0), s * (7.0 / 32.0));
  QPainterPath w;
  auto pt = [&](double x, double y) { return QPointF(pad + s * (x / 32.0), pad + s * (y / 32.0)); };
  w.moveTo(pt(7, 10));
  w.lineTo(pt(11, 22));
  w.lineTo(pt(16, 13));
  w.lineTo(pt(21, 22));
  w.lineTo(pt(25, 10));
  p.setPen(QPen(Qt::white, s * (3.0 / 32.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  p.drawPath(w);
  return pm;
}

const QPixmap& bundledIcon() {
  static const QPixmap icon = [] {
    const QDir exeDir(QCoreApplication::applicationDirPath());
    for (const QString& candidate : {exeDir.filePath(QStringLiteral("../Resources/AppIcon.png")),
                                     exeDir.filePath(QStringLiteral("AppIcon.png")),
                                     exeDir.filePath(QStringLiteral("resources/AppIcon.png"))}) {
      if (QFileInfo(candidate).isFile()) {
        QPixmap pm(candidate);
        if (!pm.isNull()) return pm;
      }
    }
    return QPixmap();
  }();
  return icon;
}

} // namespace

QPixmap appIconPixmap(int logicalPx, qreal devicePixelRatio) {
  const qreal dpr = std::max<qreal>(1.0, devicePixelRatio);
  const int px = static_cast<int>(logicalPx * dpr);
  QPixmap pm = bundledIcon().isNull()
                   ? vectorIcon(px)
                   : bundledIcon().scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  pm.setDevicePixelRatio(dpr);
  return pm;
}

QIcon appIcon() {
  QIcon icon;
  for (int sz : {64, 128, 256, 512}) icon.addPixmap(appIconPixmap(sz, 1.0));
  return icon;
}

AboutDialog::AboutDialog(const QString& dataLocation, QWidget* parent)
    : QDialog(parent), dataLocation_(dataLocation) {
  setMinimumWidth(420);
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(28, 26, 28, 20);
  root->setSpacing(8);

  iconLabel_ = new QLabel(this);
  iconLabel_->setAlignment(Qt::AlignCenter);
  iconLabel_->setPixmap(appIconPixmap(96, devicePixelRatioF()));
  root->addWidget(iconLabel_);

  nameLabel_ = new QLabel(QStringLiteral("WeakKey"), this);
  nameLabel_->setAlignment(Qt::AlignCenter);
  root->addWidget(nameLabel_);

  versionLabel_ = new QLabel(this);
  versionLabel_->setAlignment(Qt::AlignCenter);
  versionLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  root->addWidget(versionLabel_);

  taglineLabel_ = new QLabel(this);
  taglineLabel_->setAlignment(Qt::AlignCenter);
  taglineLabel_->setWordWrap(true);
  root->addWidget(taglineLabel_);
  root->addSpacing(6);

  linksLabel_ = new QLabel(this);
  linksLabel_->setAlignment(Qt::AlignCenter);
  linksLabel_->setTextFormat(Qt::RichText);
  linksLabel_->setOpenExternalLinks(true);
  root->addWidget(linksLabel_);

  dataRowWidget_ = new QWidget(this);
  auto* dataRow = new QHBoxLayout(dataRowWidget_);
  dataRow->setContentsMargins(0, 0, 0, 0);
  dataRow->setSpacing(6);
  dataLabel_ = new QLabel(dataRowWidget_);
  dataLabel_->setAlignment(Qt::AlignCenter);
  dataLabel_->setWordWrap(true);
  dataLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  dataRow->addWidget(dataLabel_, 1);

  copyPathBtn_ = new QPushButton(dataRowWidget_);
  copyPathBtn_->setObjectName(QStringLiteral("aboutCopyPathBtn"));
  copyPathBtn_->setAutoDefault(false);
  copyPathBtn_->setCursor(Qt::PointingHandCursor);
  copyPathBtn_->setFixedHeight(24);
  copyPathBtn_->setProperty("variant", QStringLiteral("ghost"));
  dataRow->addWidget(copyPathBtn_);

  revealPathBtn_ = new QPushButton(dataRowWidget_);
  revealPathBtn_->setObjectName(QStringLiteral("aboutRevealPathBtn"));
  revealPathBtn_->setAutoDefault(false);
  revealPathBtn_->setCursor(Qt::PointingHandCursor);
  revealPathBtn_->setFixedHeight(24);
  revealPathBtn_->setProperty("variant", QStringLiteral("ghost"));
  dataRow->addWidget(revealPathBtn_);

  root->addWidget(dataRowWidget_);

  connect(copyPathBtn_, &QPushButton::clicked, this, [this]() {
    if (dataLocation_.isEmpty()) return;
    if (QClipboard* cb = QApplication::clipboard()) {
      cb->setText(QDir::toNativeSeparators(dataLocation_));
    }
    copyPathBtn_->setText(L("Copied", "已复制"));
    QTimer::singleShot(1500, this, [this]() {
      if (copyPathBtn_) copyPathBtn_->setText(L("Copy path", "复制路径"));
    });
  });
  connect(revealPathBtn_, &QPushButton::clicked, this, [this]() {
    if (dataLocation_.isEmpty()) return;
    const QFileInfo fi(dataLocation_);
#ifdef Q_OS_MACOS
    if (QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-R"), fi.absoluteFilePath()})) return;
#elif defined(Q_OS_WIN)
    QProcess explorer;
    explorer.setProgram(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("explorer.exe")));
    explorer.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(fi.absoluteFilePath())));
    if (explorer.startDetached()) return;
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
  });

  creditsLabel_ = new QLabel(this);
  creditsLabel_->setAlignment(Qt::AlignCenter);
  root->addWidget(creditsLabel_);
  root->addSpacing(8);

  auto* buttons = new QHBoxLayout();
  aboutQtBtn_ = new QPushButton(this);
  aboutQtBtn_->setAutoDefault(false);
  closeBtn_ = new QPushButton(this);
  closeBtn_->setDefault(true);
  buttons->addWidget(aboutQtBtn_);
  buttons->addStretch(1);
  buttons->addWidget(closeBtn_);
  root->addLayout(buttons);

  connect(aboutQtBtn_, &QPushButton::clicked, this, [this]() { QMessageBox::aboutQt(this); });
  connect(closeBtn_, &QPushButton::clicked, this, &QDialog::accept);
  connect(&I18n::instance(), &I18n::languageChanged, this, &AboutDialog::retranslateUi);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &AboutDialog::refreshTheme);
  retranslateUi();
  refreshTheme();
}

void AboutDialog::retranslateUi() {
  setWindowTitle(L("About WeakKey", "关于 WeakKey"));
  versionLabel_->setText(L("Version %1", "版本 %1").arg(QApplication::applicationVersion()));
  taglineLabel_->setText(L("Find the keys that slow you down — and practice exactly those.",
                           "找出拖慢你的按键，只练真正需要练的部分。"));
  const QString repo = QString::fromLatin1(kRepoUrl);
  linksLabel_->setText(QStringLiteral("<a href='%1'>GitHub</a> &nbsp;·&nbsp; <a href='%1/issues'>%2</a>"
                                      " &nbsp;·&nbsp; <a href='%1/blob/main/LICENSE'>%3</a>")
                           .arg(repo, L("Issues", "问题反馈"), L("License", "许可证")));
  const bool hasPath = !dataLocation_.isEmpty();
  if (!hasPath) {
    dataLabel_->setAlignment(Qt::AlignCenter);
    dataLabel_->setText(L("This session keeps data in memory only.", "当前会话的数据仅保存在内存中。"));
  } else {
    dataLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    dataLabel_->setText(L("Local storage: %1", "本地存储：%1").arg(QDir::toNativeSeparators(dataLocation_)));
  }
  copyPathBtn_->setVisible(hasPath);
  revealPathBtn_->setVisible(hasPath);
  copyPathBtn_->setText(L("Copy path", "复制路径"));
#ifdef Q_OS_MACOS
  revealPathBtn_->setText(L("Reveal in Finder", "在访达中打开"));
#else
  revealPathBtn_->setText(L("Open folder", "在文件夹中打开"));
#endif
  creditsLabel_->setText(QStringLiteral("Built with Qt 6 (LGPLv3) · SQLite"));
  aboutQtBtn_->setText(L("About Qt", "关于 Qt"));
  closeBtn_->setText(L("Close", "关闭"));
  adjustSize();
}

void AboutDialog::refreshTheme() {
  const auto& pal = ThemeManager::instance().palette();
  nameLabel_->setStyleSheet(QStringLiteral("font-size: 22px; font-weight: 700; color: %1;").arg(pal.text.name()));
  versionLabel_->setStyleSheet(QStringLiteral("font-size: 12px; color: %1;").arg(pal.textMuted.name()));
  taglineLabel_->setStyleSheet(QStringLiteral("font-size: 13px; color: %1;").arg(pal.text.name()));
  linksLabel_->setStyleSheet(QStringLiteral("font-size: 13px;"));
  dataLabel_->setStyleSheet(QStringLiteral("font-size: 11px; color: %1;").arg(pal.textMuted.name()));
  creditsLabel_->setStyleSheet(QStringLiteral("font-size: 11px; color: %1;").arg(pal.textFaint.name()));
}

} // namespace weakkey::ui
