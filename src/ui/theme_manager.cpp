#include "ui/theme_manager.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QLibrary>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QScreen>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QWidget>

#include <algorithm>
#include <utility>
#include <vector>

namespace weakkey::ui {

namespace {

const char* const kThemedProp = "_wkThemeApplied";
constexpr int kPopupGapPx = 6;

#ifdef Q_OS_WIN
// DwmSetWindowAttribute resolved at run time so no import library / CMake change is needed.
using DwmSetWindowAttributeFn = long(__stdcall*)(void*, unsigned long, const void*, unsigned long);

DwmSetWindowAttributeFn dwmSetWindowAttribute() {
  static const auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
      QLibrary::resolve(QStringLiteral("dwmapi"), "DwmSetWindowAttribute"));
  return fn;
}

// Windows 11: ask DWM for small rounded popup corners (DWMWA_WINDOW_CORNER_PREFERENCE = 33,
// DWMWCP_ROUNDSMALL = 3). Fails harmlessly on Windows 10, which keeps square popups.
void requestRoundedPopupCorners(QWidget* popup) {
  if (popup == nullptr || !popup->testAttribute(Qt::WA_WState_Created)) {
    return;
  }
  if (const auto fn = dwmSetWindowAttribute()) {
    const int pref = 3;
    fn(reinterpret_cast<void*>(popup->winId()), 33UL, &pref, static_cast<unsigned long>(sizeof(pref)));
  }
}
#endif

// macOS / Linux: set the backing window's format before the native popup exists so rounded
// QSS corners stay truly transparent. Windows: keep opaque Fusion popups (translucent layered
// windows there show black fringes / clipped shadows). Every platform: unify the 6px vertical
// gap between a combo box and its list popup, clamped to the screen's available area.
class TranslucentPopupFilter : public QObject {
 public:
  explicit TranslucentPopupFilter(QObject* parent = nullptr) : QObject(parent) {}

 protected:
  bool eventFilter(QObject* obj, QEvent* event) override {
    if (event->type() == QEvent::Polish) {
      if (auto* combo = qobject_cast<QComboBox*>(obj)) {
        // QComboBox::showPopup() creates the native window before showing it.
        if (QWidget* container = combo->view() ? combo->view()->parentWidget() : nullptr) {
          configurePopup(container);
          container->setProperty("_wkComboPopup", true);
        }
      } else if (auto* menu = qobject_cast<QMenu*>(obj)) {
        configurePopup(menu);
      }
    } else if (event->type() == QEvent::Show) {
      auto* shown = qobject_cast<QWidget*>(obj);
#ifdef Q_OS_WIN
      if (shown != nullptr && shown->isWindow()) {
        const Qt::WindowType type = shown->windowType();
        if (type == Qt::Popup) {
          requestRoundedPopupCorners(shown);
        } else if (type == Qt::Window || type == Qt::Dialog) {
          ThemeManager::syncNativeTitleBar(shown);  // title bar matches the app theme from frame one
        }
      }
#endif
      if (auto* popup = shown; popup && popup->property("_wkComboPopup").toBool()) {
        if (auto* combo = qobject_cast<QComboBox*>(popup->parentWidget())) {
          const int comboTop = combo->mapToGlobal(QPoint(0, 0)).y();
          const int comboBottom = combo->mapToGlobal(QPoint(0, combo->height())).y();
          int targetY = popup->y();
          if (popup->y() >= comboBottom - 2) {
            targetY = comboBottom + kPopupGapPx;
          } else if (popup->y() + popup->height() <= comboTop + 2) {
            targetY = comboTop - popup->height() - kPopupGapPx;
          }
          if (QScreen* scr = combo->screen()) {
            const QRect avail = scr->availableGeometry();
            targetY = std::clamp(targetY, avail.top() + 4,
                                 std::max(avail.top() + 4, avail.bottom() - popup->height() - 4));
          }
          if (targetY != popup->y()) {
            popup->move(popup->x(), targetY);
          }
        }
      }
    }
    return QObject::eventFilter(obj, event);
  }

 private:
  static void configurePopup(QWidget* popup) {
    if (!popup || popup->property("_wkTranslucentPopup").toBool() || popup->isVisible()) {
      return;
    }
    popup->setProperty("_wkTranslucentPopup", true);
#ifdef Q_OS_WIN
    // Opaque, natively shadowed popup: no WA_TranslucentBackground / NoDropShadowWindowHint.
    popup->setWindowFlags(popup->windowFlags() | Qt::FramelessWindowHint);
#else
    popup->setWindowFlags(popup->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    popup->setAttribute(Qt::WA_TranslucentBackground, true);
    popup->setAutoFillBackground(false);
#endif
  }
};

QColor rgba(int r, int g, int b, double a = 1.0) {
  QColor c(r, g, b);
  c.setAlphaF(static_cast<float>(a));
  return c;
}

QColor withAlpha(QColor c, double a) {
  c.setAlphaF(static_cast<float>(a));
  return c;
}

QString css(const QColor& c) {
  return ThemeManager::cssColor(c);
}

// Light / dark design tokens. Muted text is tuned for >= 4.5:1 contrast on the card surface.
ThemePalette lightPalette() {
  ThemePalette p;
  p.dark = false;
  p.bg = QColor("#f2f2f0");            // --bg
  p.surface = QColor("#ffffff");       // --card
  p.surfaceAlt = QColor("#f6f6f4");    // --soft
  p.border = QColor("#e3e3e6");        // --border
  p.borderStrong = QColor("#d2d2d6");  // --key-border
  p.text = QColor("#1d1d1f");          // --text
  p.textMuted = QColor("#6e6e73");     // --muted (~5:1 on white)
  p.textFaint = QColor("#b4b4b9");     // --done
  p.accent = QColor("#e8892f");        // --accent
  p.accentInk = QColor("#1d1d1f");     // --accent-ink (6.45:1 on #e8892f)
  p.accentText = QColor("#a44e09");    // --accent-text (5.72:1 on white)
  p.accentPressed = QColor("#ce7225");
  p.accentSoft = rgba(232, 137, 47, 0.14);
  p.focus = QColor("#d9772a");         // --series
  p.focusSoft = QColor("#fff0d9");     // --focus-soft
  p.ok = QColor("#2f9e5b");            // --good
  p.okSoft = rgba(47, 158, 91, 0.14);
  p.err = QColor("#d33a3a");           // --err
  p.errSoft = QColor("#fbe1e1");       // --err-soft
  p.caret = QColor("#e8892f");
  p.paceCaret = rgba(134, 134, 139, 0.45);
  p.keyBg = QColor("#ffffff");         // --key
  p.keySpecialBg = QColor("#f6f6f4");
  p.keyBorder = QColor("#d2d2d6");     // --key-border
  p.tooltipBg = QColor("#1d1d1f");     // --tip
  p.tooltipText = QColor("#ffffff");   // --tip-ink
  return p;
}

ThemePalette darkPalette() {
  ThemePalette p;
  p.dark = true;
  p.bg = QColor("#161719");
  p.surface = QColor("#202124");
  p.surfaceAlt = QColor("#26272a");
  p.border = QColor("#303136");
  p.borderStrong = QColor("#3b3c42");
  p.text = QColor("#ececee");
  p.textMuted = QColor("#9a9aa0");
  p.textFaint = QColor("#5b5c61");
  p.accent = QColor("#f0953a");
  p.accentInk = QColor("#1a1a1a");     // --accent-ink (7.51:1 on #f0953a)
  p.accentText = QColor("#f0953a");    // --accent-text (6.96:1 on #202124)
  p.accentPressed = p.accent.darker(112);
  p.accentSoft = rgba(240, 149, 58, 0.18);
  p.focus = QColor("#f0953a");
  p.focusSoft = rgba(240, 149, 58, 0.15);
  p.ok = QColor("#4cc47e");
  p.okSoft = rgba(76, 196, 126, 0.16);
  p.err = QColor("#ff6b6b");
  p.errSoft = QColor("#4a2224");
  p.caret = QColor("#f0953a");
  p.paceCaret = rgba(154, 154, 160, 0.45);
  p.keyBg = QColor("#2a2b2f");
  p.keySpecialBg = QColor("#26272a");
  p.keyBorder = QColor("#3b3c42");
  p.tooltipBg = QColor("#ececee");
  p.tooltipText = QColor("#1a1a1a");
  return p;
}

// Renders small chevron / tick glyphs into a temp directory so that QSS sub-controls
// (combo drop-down, spin arrows) stay crisp on Retina without depending on the SVG plugin.
QString ensureGlyph(const QString& name, const QColor& color, bool up) {
  const QString dirPath =
      QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/weakkey-qss");
  QDir().mkpath(dirPath);
  const QString base = dirPath + QLatin1Char('/') + name + QLatin1Char('-') +
                       color.name(QColor::HexRgb).mid(1);
  for (int scale : {1, 2}) {
    const QString path = base + (scale == 2 ? QStringLiteral("@2x.png") : QStringLiteral(".png"));
    if (QFile::exists(path)) {
      continue;
    }
    QImage img(10 * scale, 10 * scale, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    QPainterPath path2;
    if (up) {
      path2.moveTo(2.0, 6.5);
      path2.lineTo(5.0, 3.5);
      path2.lineTo(8.0, 6.5);
    } else {
      path2.moveTo(2.0, 3.5);
      path2.lineTo(5.0, 6.5);
      path2.lineTo(8.0, 3.5);
    }
    p.drawPath(path2);
    p.end();
    if (!img.save(path)) {
      // Temp dir not writable: let the style draw without a custom arrow image.
      return QStringLiteral("none");
    }
  }
  return QStringLiteral("url(\"%1\")").arg(QDir::fromNativeSeparators(base + QStringLiteral(".png")));
}

} // namespace

QString ThemeManager::cssColor(const QColor& color) {
  if (!color.isValid()) {
    return QStringLiteral("transparent");
  }
  if (color.alpha() == 255) {
    return color.name(QColor::HexRgb);
  }
  return QStringLiteral("rgba(%1,%2,%3,%4)")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue())
      .arg(color.alpha());
}

QColor ThemeManager::blendOver(const QColor& fg, const QColor& bg) {
  const float a = fg.alphaF();
  const auto ch = [a](float f, float b) { return f * a + b * (1.0f - a); };
  QColor out;
  out.setRgbF(ch(fg.redF(), bg.redF()), ch(fg.greenF(), bg.greenF()), ch(fg.blueF(), bg.blueF()), 1.0f);
  return out;
}

QFont ThemeManager::monoFont(int pixelSize, QFont::Weight weight) {
  // Resolve the family exactly once against installed fonts. Never hand Qt a list of
  // possibly-missing families: that triggers the slow "Populating font family aliases" path.
  static const QFont base = []() {
    const QStringList installed = QFontDatabase::families();
    for (const char* name : {"JetBrains Mono", "SF Mono", "Cascadia Mono", "Menlo", "Monaco", "Consolas"}) {
      const QString fam = QString::fromLatin1(name);
      if (installed.contains(fam, Qt::CaseInsensitive)) {
        QFont f(fam);
        f.setStyleHint(QFont::Monospace, QFont::PreferAntialias);
        f.setFixedPitch(true);
        return f;
      }
    }
    return QFontDatabase::systemFont(QFontDatabase::FixedFont);
  }();
  QFont f = base;
  f.setPixelSize(std::max(1, pixelSize));
  f.setWeight(weight);
  f.setKerning(false);
  return f;
}

QString ThemeManager::monoCss() {
  return QStringLiteral("'%1', monospace").arg(monoFont().family());
}

void ThemeManager::syncNativeTitleBar(QWidget* window) {
#ifdef Q_OS_WIN
  if (window == nullptr || !window->isWindow() || !window->testAttribute(Qt::WA_WState_Created)) {
    return;
  }
  const auto fn = dwmSetWindowAttribute();
  if (fn == nullptr) {
    return;
  }
  const int dark = instance().isDark() ? 1 : 0;
  void* hwnd = reinterpret_cast<void*>(window->winId());
  // DWMWA_USE_IMMERSIVE_DARK_MODE is 20 on Windows 10 20H1+ / 11 and 19 on older 1809-1909 builds.
  if (fn(hwnd, 20UL, &dark, static_cast<unsigned long>(sizeof(dark))) != 0) {
    fn(hwnd, 19UL, &dark, static_cast<unsigned long>(sizeof(dark)));
  }
#else
  (void)window;
#endif
}

ThemeManager& ThemeManager::instance() {
  static ThemeManager mgr;
  return mgr;
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent) {
  rebuildPalette();
}

void ThemeManager::setThemeMode(core::ThemeMode mode) {
  mode_ = mode;
  rebuildPalette();
}

bool ThemeManager::resolveDark(core::ThemeMode mode) const {
  switch (mode) {
    case core::ThemeMode::Light:
      return false;
    case core::ThemeMode::Dark:
      return true;
    case core::ThemeMode::Auto:
      break;
  }
  if (QGuiApplication::instance() == nullptr) {
    return false;
  }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
  if (scheme == Qt::ColorScheme::Dark) {
    return true;
  }
  if (scheme == Qt::ColorScheme::Light) {
    return false;
  }
#endif
  // Unknown scheme: fall back to the platform palette lightness.
  const QColor window = QGuiApplication::palette().color(QPalette::Window);
  return window.lightnessF() < 0.5;
}

namespace {

void pushThemeToApplication(QApplication* app, const ThemeManager& tm) {
  // Fusion gives QSS a predictable, fully-styleable base on every platform.
  if (app->style() == nullptr ||
      app->style()->name().compare(QStringLiteral("fusion"), Qt::CaseInsensitive) != 0) {
    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
      app->setStyle(fusion);
    }
  }

  const ThemePalette& t = tm.palette();
  QPalette pal;
  pal.setColor(QPalette::Window, t.bg);
  pal.setColor(QPalette::WindowText, t.text);
  pal.setColor(QPalette::Base, t.surface);
  pal.setColor(QPalette::AlternateBase, t.surfaceAlt);
  pal.setColor(QPalette::Text, t.text);
  pal.setColor(QPalette::Button, t.surface);
  pal.setColor(QPalette::ButtonText, t.text);
  pal.setColor(QPalette::BrightText, t.err);
  pal.setColor(QPalette::Highlight, t.accent);
  pal.setColor(QPalette::HighlightedText, t.accentInk);
  pal.setColor(QPalette::ToolTipBase, t.tooltipBg);
  pal.setColor(QPalette::ToolTipText, t.tooltipText);
  pal.setColor(QPalette::PlaceholderText, t.textFaint);
  pal.setColor(QPalette::Link, t.accentText);
  pal.setColor(QPalette::LinkVisited, t.accentText);
  pal.setColor(QPalette::Light, t.surface);
  pal.setColor(QPalette::Midlight, t.surfaceAlt);
  pal.setColor(QPalette::Mid, t.border);
  pal.setColor(QPalette::Dark, t.borderStrong);
  pal.setColor(QPalette::Shadow, t.dark ? QColor("#000000") : QColor("#9aa0aa"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  pal.setColor(QPalette::Accent, t.accent);
#endif
  for (QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
    pal.setColor(QPalette::Disabled, role, t.textFaint);
  }
  app->setPalette(pal);
  app->setStyleSheet(tm.buildStyleSheet());
}

} // namespace

// A system light/dark switch reaches here via onSystemColorSchemeChanged() when mode_ == Auto.
void ThemeManager::rebuildPalette() {
  if (rebuilding_) {
    return;  // re-entered via colorSchemeChanged emitted by syncPlatformColorScheme()
  }
  rebuilding_ = true;
  syncPlatformColorScheme();
  palette_ = resolveDark(mode_) ? darkPalette() : lightPalette();
  auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (app != nullptr && app->property(kThemedProp).toBool()) {
    pushThemeToApplication(app, *this);
    for (QWidget* w : QApplication::topLevelWidgets()) {
      syncNativeTitleBar(w);
    }
  }
  rebuilding_ = false;
  emit themeChanged();
}

void ThemeManager::onSystemColorSchemeChanged() {
  if (mode_ == core::ThemeMode::Auto) {
    rebuildPalette();
  }
}

// Qt 6.8+: forward an explicit light/dark choice to the platform so native chrome (macOS title
// bar & menus, Windows title bar on supported builds) follows it; Auto hands control back to the OS.
void ThemeManager::syncPlatformColorScheme() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
  if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) == nullptr) {
    return;
  }
  Qt::ColorScheme wanted = Qt::ColorScheme::Unknown;
  if (mode_ == core::ThemeMode::Light) {
    wanted = Qt::ColorScheme::Light;
  } else if (mode_ == core::ThemeMode::Dark) {
    wanted = Qt::ColorScheme::Dark;
  }
  QGuiApplication::styleHints()->setColorScheme(wanted);
#endif
}

QString ThemeManager::buildStyleSheet() const {
  const ThemePalette& p = palette_;
  // Extra design tokens that are not part of ThemePalette.
  const QColor primaryFill = p.accent;
  const QColor accentHover = p.dark ? p.accent.lighter(108) : QColor("#d9772a");
  const QColor pill = p.dark ? QColor("#2f3034") : QColor("#ebebe8");        // --pill
  const QColor hair = p.dark ? QColor("#2a2b2f") : QColor("#ededf0");        // --hair
  const QColor toolbar = p.dark ? QColor("#1c1d20") : QColor("#ffffff");     // --toolbar
  const QColor sel = p.dark ? QColor("#33291d") : QColor("#fff6ec");         // --sel
  const QColor text2 = p.dark ? QColor("#c4c4c8") : QColor("#48484d");       // --text2
  const QColor scrollHandle = withAlpha(p.textMuted, p.dark ? 0.35 : 0.30);
  const QColor scrollHandleHover = withAlpha(p.textMuted, p.dark ? 0.55 : 0.50);
  const QColor dangerBorder = withAlpha(p.err, 0.35);
  const QColor dangerHover = p.errSoft;
  const QColor shadowLine = p.dark ? QColor("#0c0d0f") : QColor("#dcdcdf");

  const QString chevDown = ensureGlyph(QStringLiteral("chev-down"), p.textMuted, false);
  const QString chevUp = ensureGlyph(QStringLiteral("chev-up"), p.textMuted, true);
  const QString chevDownDis = ensureGlyph(QStringLiteral("chev-down"), p.textFaint, false);
  const QString chevUpDis = ensureGlyph(QStringLiteral("chev-up"), p.textFaint, true);

  QString qss = QStringLiteral(R"QSS(
* { outline: 0; }

QMainWindow, QDialog { background: @{bg}; }
QMainWindow::separator { background: @{border}; width: 1px; height: 1px; }
QWidget { color: @{text}; font-size: 13px; }
QLabel { background: transparent; }
QLabel[role="muted"], QLabel[muted="true"] { color: @{textMuted}; font-size: 12px; }
QLabel[role="faint"] { color: @{textFaint}; font-size: 12px; }
QLabel[role="title"] { font-size: 15px; font-weight: 600; }
QLabel[role="headline"] { font-size: 20px; font-weight: 600; }
QLabel[role="value"] { font-size: 26px; font-weight: 600; }
QLabel[role="error"] { color: @{err}; }
QLabel[role="ok"] { color: @{ok}; }
QLabel[role="banner"] { background: @{errSoft}; color: @{err}; border-radius: 8px; padding: 7px 12px; }
QLabel[role="tag"] { background: @{focusSoft}; color: @{text}; border-radius: 5px; padding: 0px 6px; }
QLabel[role="secondary"] { color: @{text2}; }

QFrame[card="true"], QWidget[card="true"], QFrame#card {
  background: @{surface}; border: 1px solid @{border}; border-radius: 12px;
}
QFrame[soft="true"], QWidget[soft="true"] { background: @{surfaceAlt}; border: none; border-radius: 10px; }
QFrame[toolbar="true"], QWidget[toolbar="true"] { background: @{toolbar}; border: none; border-bottom: 1px solid @{border}; }
QFrame[frameShape="4"] { color: @{border}; background: @{border}; border: none; max-height: 1px; }
QFrame[frameShape="5"] { color: @{border}; background: @{border}; border: none; max-width: 1px; }

QToolTip {
  background: @{tooltipBg}; color: @{tooltipText}; border: none;
  border-radius: 6px; padding: 6px 9px; font-size: 12px;
}

/* ---------- Buttons ---------- */
QPushButton, QToolButton {
  background: @{surface}; color: @{text};
  border: 1px solid @{border}; border-radius: 8px;
  padding: 5px 12px; min-height: 18px;
}
QPushButton:hover, QToolButton:hover { border-color: @{borderStrong}; }
QPushButton:pressed, QToolButton:pressed { background: @{pill}; }
QPushButton:checked, QToolButton:checked { background: @{pill}; color: @{text}; }
QPushButton:disabled, QToolButton:disabled { color: @{textFaint}; background: @{surfaceAlt}; border-color: @{hair}; }
QPushButton:default { border-color: @{accent}; }
QPushButton::menu-indicator { image: @{chevDown}; subcontrol-position: right center; subcontrol-origin: padding; right: 6px; }

QPushButton[variant="primary"] {
  background: @{primaryFill}; border: 1px solid @{primaryFill}; color: @{accentInk}; font-weight: 600;
}
QPushButton[variant="primary"]:hover { background: @{accentHover}; border-color: @{accentHover}; }
QPushButton[variant="primary"]:pressed { background: @{accentPressed}; border-color: @{accentPressed}; }
QPushButton[variant="primary"]:disabled { background: @{accentSoft}; border-color: transparent; color: @{textMuted}; }

QPushButton[variant="ghost"], QToolButton[variant="ghost"] {
  background: transparent; border: 1px solid transparent; color: @{textMuted};
}
QPushButton[variant="ghost"]:hover, QToolButton[variant="ghost"]:hover { background: @{surfaceAlt}; color: @{text}; }
QPushButton[variant="ghost"]:pressed, QToolButton[variant="ghost"]:pressed { background: @{pill}; }
QPushButton[variant="ghost"]:checked, QToolButton[variant="ghost"]:checked { background: @{pill}; color: @{text}; }

QPushButton[variant="chip"] {
  background: @{focusSoft}; border: 1px solid transparent; border-radius: 4px;
  padding: 1px 6px; min-height: 16px; font-size: 13px; color: @{text};
}
QPushButton[variant="chip"]:hover { border-color: @{accentSoft}; }
QPushButton[variant="chip"]:checked { background: @{focusSoft}; border-color: @{accent}; color: @{text}; }

QPushButton[variant="danger"] { background: @{surface}; border: 1px solid @{dangerBorder}; color: @{err}; }
QPushButton[variant="danger"]:hover { background: @{dangerHover}; border-color: @{err}; }
QPushButton[variant="danger"]:pressed { background: @{errSoft}; }

QPushButton[variant="link"] {
  background: transparent; border: none; color: @{accentText}; padding: 0px; text-decoration: underline;
}

/* Segmented group: put buttons in a QWidget[segmented="true"] */
QWidget[segmented="true"] { background: @{surface}; border: 1px solid @{border}; border-radius: 8px; }
QWidget[segmented="true"] QPushButton { border: none; border-radius: 6px; background: transparent; margin: 2px; padding: 3px 10px; }
QWidget[segmented="true"] QPushButton:hover { background: @{surfaceAlt}; }
QWidget[segmented="true"] QPushButton:checked { background: @{pill}; color: @{text}; }

/* ---------- Inputs ---------- */
QComboBox, QSpinBox, QDoubleSpinBox, QLineEdit, QDateEdit {
  background: @{surface}; color: @{text};
  border: 1px solid @{border}; border-radius: 8px;
  padding: 4px 10px; min-height: 20px;
  selection-background-color: @{accentSoft}; selection-color: @{text};
}
QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover, QLineEdit:hover { border-color: @{borderStrong}; }
QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QLineEdit:focus { border-color: @{accent}; }
QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QLineEdit:disabled { color: @{textFaint}; background: @{surfaceAlt}; }
/* Fusion's menu mode paints a square PE_PanelMenu and uses QComboMenuDelegate.
   List mode uses the item-view rules below and keeps Qt's popup handling. */
QComboBox { padding: 4px 6px 4px 10px; combobox-popup: 0; }
QComboBox::drop-down {
  subcontrol-origin: border; subcontrol-position: center right;
  width: 22px; right: 2px; border: none; background: transparent;
}
QComboBox::down-arrow { image: @{chevDown}; width: 10px; height: 10px; }
QComboBox::down-arrow:disabled { image: @{chevDownDis}; }
QComboBox QAbstractItemView, QMenu {
  background: @{surface}; color: @{text};
  border: 1px solid @{border}; border-radius: @{popupRadius}; padding: 5px;
}
QComboBox QAbstractItemView {
  selection-background-color: @{pill}; selection-color: @{text};
}
QComboBox QAbstractItemView::item {
  min-height: 20px; padding: 3px 9px; border-radius: @{popupItemRadius}; border: none; background: transparent;
}
QComboBox QAbstractItemView::item:selected:enabled,
QComboBox QAbstractItemView::item:hover:enabled, QMenu::item:selected:enabled {
  background: @{pill}; color: @{text}; border: none;
}

QSpinBox, QDoubleSpinBox { padding: 4px 22px 4px 10px; }
QSpinBox QLineEdit, QDoubleSpinBox QLineEdit,
QComboBox QLineEdit, QDateEdit QLineEdit {
  border: none; border-radius: 0px; padding: 0px; margin: 0px; min-height: 0px; background: transparent;
}
QSpinBox::up-button, QDoubleSpinBox::up-button {
  subcontrol-origin: border; subcontrol-position: top right;
  width: 20px; border: none; background: transparent; margin-top: 2px; margin-right: 2px;
}
QSpinBox::down-button, QDoubleSpinBox::down-button {
  subcontrol-origin: border; subcontrol-position: bottom right;
  width: 20px; border: none; background: transparent; margin-bottom: 2px; margin-right: 2px;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover,
QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover { background: @{surfaceAlt}; border-radius: 4px; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: @{chevUp}; width: 9px; height: 9px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: @{chevDown}; width: 9px; height: 9px; }
QSpinBox::up-arrow:disabled, QSpinBox::up-arrow:off,
QDoubleSpinBox::up-arrow:disabled, QDoubleSpinBox::up-arrow:off { image: @{chevUpDis}; }
QSpinBox::down-arrow:disabled, QSpinBox::down-arrow:off,
QDoubleSpinBox::down-arrow:disabled, QDoubleSpinBox::down-arrow:off { image: @{chevDownDis}; }

QCheckBox, QRadioButton { spacing: 8px; background: transparent; }

/* ---------- Tabs ---------- */
QTabWidget::pane {
  background: @{surface}; border: 1px solid @{border}; border-radius: 12px; top: -1px;
}
QTabWidget::tab-bar { alignment: left; }
QTabBar { background: transparent; qproperty-drawBase: 0; }
QTabBar::tab {
  background: transparent; color: @{textMuted};
  border: none; border-radius: 7px;
  padding: 6px 14px; margin: 0px 2px 6px 0px; min-width: 40px;
}
QTabBar::tab:hover:!selected { background: @{surfaceAlt}; color: @{text}; }
QTabBar::tab:selected { background: @{pill}; color: @{text}; font-weight: 600; }
QTabBar::tab:disabled { color: @{textFaint}; }
QTabBar::tab:west, QTabBar::tab:east { margin: 0px 0px 2px 0px; padding: 8px 12px; }

/* ---------- Lists & tables ---------- */
QTableView, QTableWidget, QTreeView, QListView, QListWidget {
  background: @{surface}; alternate-background-color: @{surfaceAlt};
  border: 1px solid @{border}; border-radius: 8px;
  gridline-color: @{hair};
  selection-background-color: @{sel}; selection-color: @{text};
  outline: 0;
}
/* Table items: padding only. Any border/background here would make QStyleSheetStyle paint the
   cell itself and ignore model Qt::BackgroundRole brushes (confusion-matrix heat cells). */
QTableView::item, QTableWidget::item { padding: 4px 6px; }
QTableWidget[clickableRows="true"]::item:hover { background: @{surfaceAlt}; }
QListView::item:hover { background: @{surfaceAlt}; }
QTableView::item:selected, QTableWidget::item:selected,
QListView::item:selected, QTreeView::item:selected { background: @{sel}; color: @{text}; }
QListView::item { padding: 6px 10px; border-radius: 6px; }
QHeaderView { background: @{surfaceAlt}; border: none; border-top-left-radius: 7px; border-top-right-radius: 7px; }
QHeaderView::section {
  background: @{surfaceAlt}; color: @{textMuted};
  font-size: 12px; font-weight: 500;
  border: none; border-bottom: 1px solid @{border};
  padding: 6px 8px;
}
QHeaderView::section:hover { color: @{text}; }
QHeaderView::section:first { border-top-left-radius: 7px; }
QHeaderView::section:last { border-top-right-radius: 7px; }
QHeaderView::down-arrow { image: @{chevDown}; width: 9px; height: 9px; subcontrol-position: center right; padding-right: 4px; }
QHeaderView::up-arrow { image: @{chevUp}; width: 9px; height: 9px; subcontrol-position: center right; padding-right: 4px; }
QTableCornerButton::section { background: @{surface}; border: none; }

/* ---------- Rich text ---------- */
QTextBrowser, QTextEdit, QPlainTextEdit {
  background: @{surface}; color: @{text};
  border: 1px solid @{border}; border-radius: 10px; padding: 8px;
  selection-background-color: @{accentSoft}; selection-color: @{text};
}
QTextBrowser[borderless="true"] {
  background: transparent; border: none; border-radius: 0px; padding: 0px;
}

/* ---------- Menus ---------- */
QMenuBar { background: @{bg}; border: none; }
QMenuBar::item { background: transparent; padding: 4px 10px; border-radius: 6px; }
QMenuBar::item:selected { background: @{surfaceAlt}; }
QMenu::item { padding: 6px 22px 6px 12px; border-radius: @{popupItemRadius}; background: transparent; }
QMenu::item:disabled { color: @{textFaint}; }
QMenu::separator { height: 1px; background: @{hair}; margin: 5px 8px; }
QMenu::indicator { width: 14px; height: 14px; left: 4px; }

/* ---------- Scrollbars ---------- */
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 1px; border: none; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 1px 2px; border: none; }
QScrollBar::handle:vertical { background: @{scrollHandle}; min-height: 32px; border-radius: 4px; margin: 0px 1px; }
QScrollBar::handle:horizontal { background: @{scrollHandle}; min-width: 32px; border-radius: 4px; margin: 1px 0px; }
QScrollBar::handle:hover, QScrollBar::handle:pressed { background: @{scrollHandleHover}; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px; border: none; background: none; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }

/* ---------- Misc ---------- */
QProgressBar {
  background: @{pill}; border: none; border-radius: 3px; max-height: 6px; text-align: center; color: transparent;
}
QProgressBar::chunk { background: @{accent}; border-radius: 3px; }
QSlider::groove:horizontal { height: 4px; background: @{pill}; border-radius: 2px; }
QSlider::sub-page:horizontal { background: @{accent}; border-radius: 2px; }
QSlider::handle:horizontal {
  background: @{surface}; border: 1px solid @{borderStrong};
  width: 14px; height: 14px; margin: -6px 0px; border-radius: 7px;
}
QGroupBox {
  background: @{surface}; border: 1px solid @{border}; border-radius: 12px;
  margin-top: 18px; padding: 12px 14px 12px 14px;
}
QGroupBox::title { subcontrol-origin: margin; left: 4px; padding: 0px 4px; color: @{textMuted}; font-weight: 600; }
QSplitter::handle { background: transparent; }
QSplitter::handle:horizontal { width: 10px; }
QSplitter::handle:vertical { height: 10px; }
QStatusBar { background: @{surface}; border-top: 1px solid @{border}; color: @{textMuted}; }
QStatusBar::item { border: none; }
QMessageBox, QInputDialog, QFileDialog { background: @{bg}; }
QDialogButtonBox QPushButton { min-width: 72px; }
QAbstractScrollArea::corner { background: transparent; border: none; }
QFrame[shadowLine="true"] { background: @{shadowLine}; max-height: 1px; border: none; }
)QSS");

#ifdef Q_OS_WIN
  // Opaque popups: square window edges (DWM rounds them on Windows 11), compact item pills.
  const QString popupRadius = QStringLiteral("0px");
  const QString popupItemRadius = QStringLiteral("4px");
#else
  const QString popupRadius = QStringLiteral("10px");
  const QString popupItemRadius = QStringLiteral("9px");
#endif

  const std::vector<std::pair<QString, QString>> tokens = {
      {QStringLiteral("popupItemRadius"), popupItemRadius},
      {QStringLiteral("popupRadius"), popupRadius},
      {QStringLiteral("bg"), css(p.bg)},
      {QStringLiteral("surfaceAlt"), css(p.surfaceAlt)},
      {QStringLiteral("surface"), css(p.surface)},
      {QStringLiteral("borderStrong"), css(p.borderStrong)},
      {QStringLiteral("border"), css(p.border)},
      {QStringLiteral("textMuted"), css(p.textMuted)},
      {QStringLiteral("textFaint"), css(p.textFaint)},
      {QStringLiteral("text"), css(p.text)},
      {QStringLiteral("accentSoft"), css(p.accentSoft)},
      {QStringLiteral("accentInk"), css(p.accentInk)},
      {QStringLiteral("accentText"), css(p.accentText)},
      {QStringLiteral("primaryFill"), css(primaryFill)},
      {QStringLiteral("accentHover"), css(accentHover)},
      {QStringLiteral("accentPressed"), css(p.accentPressed)},
      {QStringLiteral("accent"), css(p.accent)},
      {QStringLiteral("focusSoft"), css(p.focusSoft)},
      {QStringLiteral("errSoft"), css(p.errSoft)},
      {QStringLiteral("err"), css(p.err)},
      {QStringLiteral("ok"), css(p.ok)},
      {QStringLiteral("tooltipBg"), css(p.tooltipBg)},
      {QStringLiteral("tooltipText"), css(p.tooltipText)},
      {QStringLiteral("pill"), css(pill)},
      {QStringLiteral("toolbar"), css(toolbar)},
      {QStringLiteral("sel"), css(sel)},
      {QStringLiteral("text2"), css(text2)},
      {QStringLiteral("hair"), css(hair)},
      {QStringLiteral("scrollHandleHover"), css(scrollHandleHover)},
      {QStringLiteral("scrollHandle"), css(scrollHandle)},
      {QStringLiteral("dangerBorder"), css(dangerBorder)},
      {QStringLiteral("dangerHover"), css(dangerHover)},
      {QStringLiteral("shadowLine"), css(shadowLine)},
      {QStringLiteral("chevDownDis"), chevDownDis},
      {QStringLiteral("chevUpDis"), chevUpDis},
      {QStringLiteral("chevDown"), chevDown},
      {QStringLiteral("chevUp"), chevUp},
  };
  // Tokens are delimited as @{name}, so no prefix collisions are possible.
  for (const auto& [name, value] : tokens) {
    qss.replace(QStringLiteral("@{") + name + QLatin1Char('}'), value);
  }
  return qss;
}

void ThemeManager::applyToApplication(QApplication* app) {
  if (app == nullptr) {
    return;
  }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
                   &ThemeManager::onSystemColorSchemeChanged, Qt::UniqueConnection);
#endif
  if (!app->property("_wkPopupFilterInstalled").toBool()) {
    app->setProperty("_wkPopupFilterInstalled", true);
    app->installEventFilter(new TranslucentPopupFilter(app));
  }
  app->setProperty(kThemedProp, true);
  rebuildPalette();
}

} // namespace weakkey::ui
