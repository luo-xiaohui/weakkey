#pragma once
// AUTO-GENERATED from spec/ui-tokens.json via scripts/sync-tokens.mjs — DO NOT EDIT DIRECTLY

#include <QColor>
#include <QStringLiteral>

namespace weakkey::ui::tokens {

inline constexpr int kToolbarHeight = 50;
inline constexpr int kControlHeight = 30;
inline constexpr int kCompactControlHeight = 26;
inline constexpr int kPracticeMaxWidth = 1080;
inline constexpr int kStatsMaxWidth = 1280;
inline constexpr int kStatsNavWidth = 146;
inline constexpr int kCardRadius = 12;
inline constexpr int kPracticeCardRadius = 14;
inline constexpr int kSubCardRadius = 10;
inline constexpr int kControlRadius = 8;
inline constexpr int kChipRadius = 6;
inline constexpr int kScatterHeaderHeight = 32;
inline constexpr int kRecordRowHeight = 32;
inline constexpr int kBarHeight = 8;

struct TokenColors {
  QColor bg;
  QColor surface;
  QColor surfaceAlt;
  QColor pill;
  QColor border;
  QColor borderStrong;
  QColor hair;
  QColor text;
  QColor text2;
  QColor textMuted;
  QColor textFaint;
  QColor accent;
  QColor accentInk;
  QColor accentText;
  QColor accentHover;
  QColor accentPressed;
  QColor accentSoft;
  QColor focus;
  QColor focusSoft;
  QColor series;
  QColor seriesSoft;
  QColor bar;
  QColor barTrack;
  QColor ok;
  QColor okSoft;
  QColor err;
  QColor errSoft;
  QColor caret;
  QColor paceCaret;
  QColor keyBg;
  QColor keySpecialBg;
  QColor keyBorder;
  QColor keyInk;
  QColor toolbar;
  QColor grid;
  QColor axis;
  QColor dot;
  QColor heat;
  QColor tooltipBg;
  QColor tooltipText;
  QColor sel;
  QColor typingDone;
  QColor navSelected;
  QColor trendGrid;
};

inline TokenColors light() {
  TokenColors t;
  t.bg = QColor(QStringLiteral("#f2f2f0"));
  t.surface = QColor(QStringLiteral("#ffffff"));
  t.surfaceAlt = QColor(QStringLiteral("#f6f6f4"));
  t.pill = QColor(QStringLiteral("#ebebe8"));
  t.border = QColor(QStringLiteral("#e3e3e6"));
  t.borderStrong = QColor(QStringLiteral("#d2d2d6"));
  t.hair = QColor(QStringLiteral("#ededf0"));
  t.text = QColor(QStringLiteral("#1d1d1f"));
  t.text2 = QColor(QStringLiteral("#48484d"));
  t.textMuted = QColor(QStringLiteral("#6e6e73"));
  t.textFaint = QColor(QStringLiteral("#a8a8ae"));
  t.accent = QColor(QStringLiteral("#e8892f"));
  t.accentInk = QColor(QStringLiteral("#ffffff"));
  t.accentText = QColor(QStringLiteral("#a44e09"));
  t.accentHover = QColor(QStringLiteral("#d9772a"));
  t.accentPressed = QColor(QStringLiteral("#ce7225"));
  t.accentSoft = QColor(232, 137, 47, 36);
  t.focus = QColor(QStringLiteral("#d9772a"));
  t.focusSoft = QColor(QStringLiteral("#fff0d9"));
  t.series = QColor(QStringLiteral("#d9772a"));
  t.seriesSoft = QColor(QStringLiteral("#f3c79f"));
  t.bar = QColor(QStringLiteral("#e8892f"));
  t.barTrack = QColor(QStringLiteral("#f0f0f2"));
  t.ok = QColor(QStringLiteral("#2f9e5b"));
  t.okSoft = QColor(47, 158, 91, 36);
  t.err = QColor(QStringLiteral("#d33a3a"));
  t.errSoft = QColor(QStringLiteral("#fbe1e1"));
  t.caret = QColor(QStringLiteral("#e8892f"));
  t.paceCaret = QColor(134, 134, 139, 115);
  t.keyBg = QColor(QStringLiteral("#ffffff"));
  t.keySpecialBg = QColor(QStringLiteral("#f6f6f4"));
  t.keyBorder = QColor(QStringLiteral("#d2d2d6"));
  t.keyInk = QColor(QStringLiteral("#3a3a3c"));
  t.toolbar = QColor(QStringLiteral("#ffffff"));
  t.grid = QColor(QStringLiteral("#ececee"));
  t.axis = QColor(QStringLiteral("#c9c9ce"));
  t.dot = QColor(QStringLiteral("#e9e9ec"));
  t.heat = QColor(QStringLiteral("#e0412f"));
  t.tooltipBg = QColor(QStringLiteral("#1d1d1f"));
  t.tooltipText = QColor(QStringLiteral("#ffffff"));
  t.sel = QColor(QStringLiteral("#fff6ec"));
  t.typingDone = QColor(QStringLiteral("#a8a8ae"));
  t.navSelected = QColor(QStringLiteral("#ffffff"));
  t.trendGrid = QColor(QStringLiteral("#e6e6ea"));
  return t;
}

inline TokenColors dark() {
  TokenColors t;
  t.bg = QColor(QStringLiteral("#161719"));
  t.surface = QColor(QStringLiteral("#202124"));
  t.surfaceAlt = QColor(QStringLiteral("#26272a"));
  t.pill = QColor(QStringLiteral("#2f3034"));
  t.border = QColor(QStringLiteral("#303136"));
  t.borderStrong = QColor(QStringLiteral("#3b3c42"));
  t.hair = QColor(QStringLiteral("#2a2b2f"));
  t.text = QColor(QStringLiteral("#ececee"));
  t.text2 = QColor(QStringLiteral("#c4c4c8"));
  t.textMuted = QColor(QStringLiteral("#9a9aa0"));
  t.textFaint = QColor(QStringLiteral("#5b5c61"));
  t.accent = QColor(QStringLiteral("#f0953a"));
  t.accentInk = QColor(QStringLiteral("#1a1a1a"));
  t.accentText = QColor(QStringLiteral("#f0953a"));
  t.accentHover = QColor(QStringLiteral("#f5a553"));
  t.accentPressed = QColor(QStringLiteral("#d68230"));
  t.accentSoft = QColor(240, 149, 58, 46);
  t.focus = QColor(QStringLiteral("#f0953a"));
  t.focusSoft = QColor(240, 149, 58, 41);
  t.series = QColor(QStringLiteral("#f0953a"));
  t.seriesSoft = QColor(QStringLiteral("#7a5230"));
  t.bar = QColor(QStringLiteral("#f0953a"));
  t.barTrack = QColor(QStringLiteral("#2c2d31"));
  t.ok = QColor(QStringLiteral("#4cc47e"));
  t.okSoft = QColor(76, 196, 126, 41);
  t.err = QColor(QStringLiteral("#ff6b6b"));
  t.errSoft = QColor(QStringLiteral("#4a2224"));
  t.caret = QColor(QStringLiteral("#f0953a"));
  t.paceCaret = QColor(154, 154, 160, 115);
  t.keyBg = QColor(QStringLiteral("#2a2b2f"));
  t.keySpecialBg = QColor(QStringLiteral("#26272a"));
  t.keyBorder = QColor(QStringLiteral("#3b3c42"));
  t.keyInk = QColor(QStringLiteral("#d6d6da"));
  t.toolbar = QColor(QStringLiteral("#1c1d20"));
  t.grid = QColor(QStringLiteral("#2c2d31"));
  t.axis = QColor(QStringLiteral("#45464c"));
  t.dot = QColor(QStringLiteral("#34353a"));
  t.heat = QColor(QStringLiteral("#ff5a46"));
  t.tooltipBg = QColor(QStringLiteral("#ececee"));
  t.tooltipText = QColor(QStringLiteral("#1a1a1a"));
  t.sel = QColor(QStringLiteral("#33291d"));
  t.typingDone = QColor(QStringLiteral("#7a7b80"));
  t.navSelected = QColor(QStringLiteral("#3a3b40"));
  t.trendGrid = QColor(QStringLiteral("#2f3036"));
  return t;
}

}  // namespace weakkey::ui::tokens
