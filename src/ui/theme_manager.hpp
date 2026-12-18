#pragma once

#include "core/types.hpp"

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>

class QApplication;
class QWidget;

namespace weakkey::ui {

struct ThemePalette {
  bool dark = false;
  QColor bg;
  QColor surface;
  QColor surfaceAlt;
  QColor border;
  QColor borderStrong;
  QColor text;
  QColor textMuted;
  QColor textFaint;
  QColor accent;       // Primary brand orange
  QColor accentInk;    // High-contrast ink over accent fills
  QColor accentText;   // High-contrast accent text over light/dark surfaces
  QColor accentPressed;
  QColor accentSoft;
  QColor focus;        // Focus highlight amber/gold
  QColor focusSoft;
  QColor ok;           // Target met emerald
  QColor okSoft;
  QColor err;          // Bottleneck / error coral red
  QColor errSoft;
  QColor caret;
  QColor paceCaret;
  QColor keyBg;
  QColor keySpecialBg;
  QColor keyBorder;
  QColor tooltipBg;
  QColor tooltipText;
};

class ThemeManager : public QObject {
  Q_OBJECT

 public:
  static ThemeManager& instance();

  void setThemeMode(core::ThemeMode mode);
  core::ThemeMode themeMode() const { return mode_; }
  bool isDark() const { return palette_.dark; }
  const ThemePalette& palette() const { return palette_; }

  QString buildStyleSheet() const;
  void applyToApplication(QApplication* app);

  static QString cssColor(const QColor& color);
  static QColor blendOver(const QColor& fg, const QColor& bg);
  static QFont monoFont(int pixelSize = 13, QFont::Weight weight = QFont::Normal);
  // CSS font-family value for rich text (QTextBrowser / QLabel HTML), e.g. "'SF Mono', monospace".
  static QString monoCss();
  // Sync the native title bar of a top-level window with the current light/dark palette.
  // Windows: DWMWA_USE_IMMERSIVE_DARK_MODE via run-time loaded dwmapi; no-op elsewhere.
  static void syncNativeTitleBar(QWidget* window);

 signals:
  void themeChanged();

 private:
  explicit ThemeManager(QObject* parent = nullptr);
  bool resolveDark(core::ThemeMode mode) const;
  void rebuildPalette();
  void onSystemColorSchemeChanged();
  void syncPlatformColorScheme();

  core::ThemeMode mode_ = core::ThemeMode::Auto;
  ThemePalette palette_;
  bool rebuilding_ = false;
};

} // namespace weakkey::ui
