#include "ui/widgets/keyboard_heatmap.hpp"

#include "core/pinyin_tables.hpp"
#include "ui/display_formatter.hpp"
#include "ui/generated_tokens.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace weakkey::ui {

namespace {

constexpr int kFlashFrames = 11;  // ≈180 ms key-press flash
constexpr double kMaxKeyH = static_cast<double>(tokens::kKeyShuangpinH);  // 48.0
constexpr double kLegendH = 26.0;
constexpr double kMaxBoardW = static_cast<double>(tokens::kPracticeMaxWidth);
constexpr double kHighHeatContrastThreshold = 0.52;

constexpr double kMinBumpKeyH = 28.0;  // below this the 2px bar would touch the legend

// The two keys that carry a physical homing bump (same table as the Web `bumpKeys`).
bool isBumpKey(core::KeyboardLayoutId layout, char code) {
  switch (layout) {
    case core::KeyboardLayoutId::QwertyUs: return code == 'f' || code == 'j';
    case core::KeyboardLayoutId::Colemak:
    case core::KeyboardLayoutId::ColemakDh: return code == 't' || code == 'n';
    case core::KeyboardLayoutId::Dvorak: return code == 'u' || code == 'h';
  }
  return false;
}

QColor mix(const QColor& a, const QColor& b, double t) {
  t = std::clamp(t, 0.0, 1.0);
  const auto lerp = [t](float x, float y) { return x + (y - x) * static_cast<float>(t); };
  QColor out;
  out.setRgbF(lerp(a.redF(), b.redF()), lerp(a.greenF(), b.greenF()), lerp(a.blueF(), b.blueF()),
              lerp(a.alphaF(), b.alphaF()));
  return out;
}

// Opaque composite of `top` (with its own alpha) over `base`.
QColor over(const QColor& base, const QColor& top) {
  return mix(base, QColor(top.red(), top.green(), top.blue()), top.alphaF());
}

struct ShiftedKeyInfo {
  bool needsShift = false;
  char baseKey = '\0';
};

ShiftedKeyInfo resolveShiftedKey(char ch) {
  if (ch >= 'A' && ch <= 'Z') {
    return {true, static_cast<char>(ch - 'A' + 'a')};
  }
  switch (ch) {
    case '~': return {true, '`'};
    case '!': return {true, '1'};
    case '@': return {true, '2'};
    case '#': return {true, '3'};
    case '$': return {true, '4'};
    case '%': return {true, '5'};
    case '^': return {true, '6'};
    case '&': return {true, '7'};
    case '*': return {true, '8'};
    case '(': return {true, '9'};
    case ')': return {true, '0'};
    case '_': return {true, '-'};
    case '+': return {true, '='};
    case '{': return {true, '['};
    case '}': return {true, ']'};
    case '|': return {true, '\\'};
    case ':': return {true, ';'};
    case '"': return {true, '\''};
    case '<': return {true, ','};
    case '>': return {true, '.'};
    case '?': return {true, '/'};
    default: return {false, ch};
  }
}

QColor alpha(QColor c, double a) {
  c.setAlphaF(static_cast<float>(std::clamp(a, 0.0, 1.0)));
  return c;
}

// Normalisation bounds for every heat mode, computed in one O(K) pass per paint.
struct HeatBounds {
  double sessionErrHi = 0.0;
  double latLo = std::numeric_limits<double>::max();
  double latHi = std::numeric_limits<double>::lowest();
  double errHi = 0.0;
};

std::optional<double> latencyOf(const core::RawKeyStat& s) {
  if (s.n < 5 || s.latN < 3) {
    return std::nullopt;
  }
  return s.meanLat();
}

HeatBounds computeHeatBounds(const std::map<char, core::RawKeyStat>& agg,
                             const std::map<char, core::RawKeyStat>& session) {
  HeatBounds b;
  for (const auto& [k, st] : session) {
    if (st.n > 0 && !(st.n < 2 && st.err < 1)) {
      b.sessionErrHi = std::max(b.sessionErrHi, st.errRate());
    }
  }
  for (const auto& [k, st] : agg) {
    if (const auto l = latencyOf(st)) {
      b.latLo = std::min(b.latLo, *l);
      b.latHi = std::max(b.latHi, *l);
    }
    if (st.n >= 5) {
      b.errHi = std::max(b.errHi, st.errRate());
    }
  }
  return b;
}

double heatIntensity(char key, core::HeatmapMode mode, bool useSession,
                     const std::map<char, core::RawKeyStat>& agg,
                     const std::map<char, core::RawKeyStat>& session, const HeatBounds& b) {
  if (useSession) {
    auto it = session.find(key);
    if (it == session.end() || it->second.n <= 0 || (it->second.n < 2 && it->second.err < 1)) {
      return 0.0;
    }
    return b.sessionErrHi > 0.0 ? std::clamp(it->second.errRate() / b.sessionErrHi, 0.0, 1.0) : 0.0;
  }

  switch (mode) {
    case core::HeatmapMode::Off:
      return 0.0;
    case core::HeatmapMode::Latency: {
      auto it = agg.find(key);
      if (it == agg.end()) {
        return 0.0;
      }
      const auto lat = latencyOf(it->second);
      if (!lat || !(b.latHi > b.latLo)) {
        return 0.0;
      }
      return std::clamp((*lat - b.latLo) / (b.latHi - b.latLo), 0.0, 1.0);
    }
    case core::HeatmapMode::ErrorRate: {
      auto it = agg.find(key);
      if (it == agg.end() || it->second.n < 5 || !(b.errHi > 0.0)) {
        return 0.0;
      }
      return std::clamp(it->second.errRate() / b.errHi, 0.0, 1.0);
    }
  }
  return 0.0;
}

QColor heatColorFromIntensity(double v, const ThemePalette& pal) {
  // Heat tint = mix(heat, key background, 65% · v), v normalised to [lo, hi]
  // (lo = 0 for error rate, min latency for latency).
  return v > 0.0 ? mix(pal.keyBg, pal.heat, 0.65 * std::clamp(v, 0.0, 1.0)) : pal.keyBg;
}

QColor heatColor(char key, core::HeatmapMode mode, bool useSession,
                 const std::map<char, core::RawKeyStat>& agg,
                 const std::map<char, core::RawKeyStat>& session, const HeatBounds& b,
                 const ThemePalette& pal) {
  return heatColorFromIntensity(heatIntensity(key, mode, useSession, agg, session, b), pal);
}

// Caption for a non-printable key cap; platform legends come directly from KeyboardLayout::ansiRows().
QString platformKeyLabel(const std::string& raw) {
  return QString::fromStdString(raw);
}

QString keyDisplayName(char k) {
  return fmt::visibleChar(static_cast<unsigned char>(k));
}

QFont fittedFont(double targetPx, double minPx, QFont::Weight weight, const QString& text, double maxW) {
  QFont f;
  f.setWeight(weight);
  double px = std::max(minPx, targetPx);
  f.setPixelSize(static_cast<int>(std::lround(px)));
  if (maxW > 4.0) {
    while (px > minPx && QFontMetricsF(f).horizontalAdvance(text) > maxW) {
      px -= 0.5;
      f.setPixelSize(static_cast<int>(std::floor(px)));
      if (f.pixelSize() <= static_cast<int>(std::ceil(minPx))) break;
    }
  }
  return f;
}

// Collapse redundant "ue"+"ve" pairs to "üe" and pack up to 2 crisp display lines for crowded keys.
std::vector<QString> compactFinalLines(const std::vector<QString>& rawFinals) {
  std::vector<QString> cleaned;
  bool hasUe = false;
  bool hasVe = false;
  for (const auto& f : rawFinals) {
    if (f == QStringLiteral("ue")) hasUe = true;
    if (f == QStringLiteral("ve")) hasVe = true;
  }
  bool emittedUeVe = false;
  for (const auto& f : rawFinals) {
    if (hasUe && hasVe && (f == QStringLiteral("ue") || f == QStringLiteral("ve"))) {
      if (!emittedUeVe) {
        cleaned.push_back(QStringLiteral("üe"));
        emittedUeVe = true;
      }
      continue;
    }
    if (std::find(cleaned.begin(), cleaned.end(), f) == cleaned.end()) {
      cleaned.push_back(f);
    }
  }
  if (cleaned.size() <= 2) {
    return cleaned;
  }
  // Pack 3+ finals into 2 lines so Zone C (y=18..38) never clips.
  std::vector<QString> lines;
  lines.push_back(cleaned[0] + QLatin1Char('/') + cleaned[1]);
  QString second = cleaned[2];
  for (size_t i = 3; i < cleaned.size(); ++i) {
    second += QLatin1Char('/') + cleaned[i];
  }
  lines.push_back(second);
  return lines;
}

} // namespace

KeyboardHeatmapWidget::KeyboardHeatmapWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setAttribute(Qt::WA_Hover, true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
          qOverload<>(&QWidget::update));
  connect(&I18n::instance(), &I18n::languageChanged, this, [this]() {
    rebuildKeyGeometry();
    updateGeometry();
    update();
  });

  flashTimer_ = new QTimer(this);
  flashTimer_->setInterval(16);
  connect(flashTimer_, &QTimer::timeout, this, [this]() {
    --flashFrames_;
    if (flashFrames_ <= 0) {
      flashFrames_ = 0;
      flashTimer_->stop();
    }
    update();
  });

  fadeDelayTimer_ = new QTimer(this);
  fadeDelayTimer_->setSingleShot(true);
  connect(fadeDelayTimer_, &QTimer::timeout, this, [this]() {
    fadeRevealed_ = true;
    update();
  });

  rebuildKeyGeometry();
}

void KeyboardHeatmapWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  rebuildKeyGeometry();
}

void KeyboardHeatmapWidget::setHeatmapMode(core::HeatmapMode mode) {
  heatMode_ = mode;
  update();
}

void KeyboardHeatmapWidget::setAggregateStats(const core::AggregateStats& agg) {
  aggLetters_ = agg.letters;
  update();
}

void KeyboardHeatmapWidget::setSessionLetterStats(const std::map<char, core::RawKeyStat>* sessionLetters) {
  if (sessionLetters != nullptr) {
    sessionLetters_ = *sessionLetters;
    useSessionLetters_ = true;
  } else {
    sessionLetters_.clear();
    useSessionLetters_ = false;
  }
  update();
}

void KeyboardHeatmapWidget::setNextExpectedKey(std::optional<char> nextKey) {
  if (nextExpectedKey_ == nextKey) {
    return;
  }
  nextExpectedKey_ = nextKey;
  update();
}

void KeyboardHeatmapWidget::setFocusKeys(const std::vector<std::string>& focus, core::Mode mode) {
  focus_ = focus;
  mode_ = mode;
  update();
}

void KeyboardHeatmapWidget::setLayoutId(core::KeyboardLayoutId layout) {
  if (layout_ == layout) return;
  layout_ = layout;
  rebuildKeyGeometry();
  update();
}

void KeyboardHeatmapWidget::setDimmed(bool dimmed) {
  if (dimmed_ == dimmed) return;
  dimmed_ = dimmed;
  update();
}

void KeyboardHeatmapWidget::setShiftGuideEnabled(bool enabled) {
  if (shiftGuideEnabled_ == enabled) return;
  shiftGuideEnabled_ = enabled;
  update();
}

void KeyboardHeatmapWidget::populateDefaultShuangpinOverlays(weakkey::v3::SchemeId scheme) {
  shuangpinOverlays_.clear();
  if (!v3::isShuangpinScheme(scheme)) return;

  std::vector<char> keys;
  keys.reserve(27);
  for (char c = 'a'; c <= 'z'; ++c) keys.push_back(c);
  if (v3::schemeUsesSemicolon(scheme)) keys.push_back(';');

  for (char key : keys) {
    ShuangpinKeyOverlay ov;
    ov.key = key;
    for (const std::uint8_t initId : v3::keyToInitials(scheme, key)) {
      if (initId < v3::kInitialCount) {
        const std::string_view ini = v3::kInitials23[initId];
        if (ini.size() == 2) {  // zh / ch / sh
          ov.initialTag = QString::fromLatin1(ini.data(), static_cast<qsizetype>(ini.size()));
          break;
        }
      }
    }
    std::vector<QString> finals;
    for (const std::uint8_t finId : v3::keyToFinals(scheme, key)) {
      if (finId < v3::kFinalCount) {
        const std::string_view fin = v3::kFinals34[finId];
        finals.push_back(QString::fromLatin1(fin.data(), static_cast<qsizetype>(fin.size())));
      }
    }
    // Keep self-mapped single vowels only when they are the sole final on the key (e.g. a/e/i/u),
    // or retain all finals when there are compound finals (e.g. o -> o/uo, v -> v/ui).
    ov.finals = compactFinalLines(finals);
    shuangpinOverlays_[key] = std::move(ov);
  }
}

void KeyboardHeatmapWidget::setShuangpinMode(weakkey::v3::SchemeId scheme,
                                             const std::vector<ShuangpinKeyOverlay>& overlays) {
  shuangpinScheme_ = scheme;
  shuangpinOverlays_.clear();
  if (v3::isShuangpinScheme(scheme)) {
    if (overlays.empty()) {
      populateDefaultShuangpinOverlays(scheme);
    } else {
      for (auto ov : overlays) {
        ov.finals = compactFinalLines(ov.finals);
        shuangpinOverlays_[ov.key] = std::move(ov);
      }
      // Guarantee 27th ';' key overlay when scheme uses semicolon.
      if (v3::schemeUsesSemicolon(scheme) && !shuangpinOverlays_.contains(';')) {
        ShuangpinKeyOverlay semi;
        semi.key = ';';
        semi.finals = {QStringLiteral("ing")};
        shuangpinOverlays_[';'] = std::move(semi);
      }
    }
  }
  restartFadeDelayTimer();
  update();
}

void KeyboardHeatmapWidget::setShuangpinFadeLevel(ShuangpinFadeLevel level) {
  if (fadeLevel_ == level) return;
  fadeLevel_ = level;
  restartFadeDelayTimer();
  update();
}

void KeyboardHeatmapWidget::setPerKeyFadeOverrides(
    const std::unordered_map<char, ShuangpinFadeLevel>& overrides) {
  if (perKeyFadeOverrides_ == overrides) return;
  perKeyFadeOverrides_ = overrides;
  update();
}

void KeyboardHeatmapWidget::notifyShuangpinKeyActivity() {
  if (!v3::isShuangpinScheme(shuangpinScheme_)) return;
  restartFadeDelayTimer();
  update();
}

void KeyboardHeatmapWidget::setAltRevealActive(bool active) {
  if (altReveal_ == active) return;
  altReveal_ = active;
  update();
}

void KeyboardHeatmapWidget::restartFadeDelayTimer() {
  fadeDelayTimer_->stop();
  switch (fadeLevel_) {
    case ShuangpinFadeLevel::L0_Always:
      fadeRevealed_ = true;
      break;
    case ShuangpinFadeLevel::L1_Delay400:
      fadeRevealed_ = false;
      fadeDelayTimer_->start(400);
      break;
    case ShuangpinFadeLevel::L2_Delay800:
      fadeRevealed_ = false;
      fadeDelayTimer_->start(800);
      break;
    case ShuangpinFadeLevel::L3_Hidden:
      fadeRevealed_ = false;
      break;
  }
}

void KeyboardHeatmapWidget::flashKey(char32_t key, bool correct) {
  flashChar_ = key;
  flashOk_ = correct;
  flashFrames_ = kFlashFrames;  // restart the fade for every new key press
  if (!flashTimer_->isActive()) {
    flashTimer_->start();
  }
  update();
}

QSize KeyboardHeatmapWidget::sizeHint() const {
  return {780, static_cast<int>(5 * kMaxKeyH + 4 * 6 + 4 + kLegendH)};
}

QSize KeyboardHeatmapWidget::minimumSizeHint() const {
  return {520, 190};
}

void KeyboardHeatmapWidget::rebuildKeyGeometry() {
  drawnKeys_.clear();
  const auto& rows = core::KeyboardLayout::ansiRows(core::KeyboardLayout::defaultPlatform(), layout_);
  if (rows.empty()) {
    return;
  }
  const double availW = std::min<double>(width() - 4.0, kMaxBoardW);
  const double availH = std::max(60.0, height() - 4.0 - kLegendH);
  const double gap = availW < 640.0 ? 5.0 : 6.0;
  const int nRows = static_cast<int>(rows.size());
  const double keyH = std::min(kMaxKeyH, (availH - gap * (nRows - 1)) / nRows);
  const double left = (width() - availW) / 2.0;
  const double top = 2.0;

  for (int r = 0; r < nRows; ++r) {
    const auto& row = rows[static_cast<size_t>(r)];
    double weightSum = 0.0;
    for (const auto& k : row) {
      weightSum += k.widthWeight;
    }
    if (weightSum <= 0.0) {
      continue;
    }
    const double unit = (availW - gap * (static_cast<double>(row.size()) - 1.0)) / weightSum;
    double x = left;
    const double y = top + r * (keyH + gap);
    for (size_t c = 0; c < row.size(); ++c) {
      const auto& k = row[c];
      const double w = unit * k.widthWeight;
      const bool isShift = (k.label == "shift");
      const bool isLShift = isShift && c == 0;
      const bool isRShift = isShift && c > 0;
      const bool isRet = (k.label == "return" || k.label == "enter");
      drawnKeys_.push_back({k, QRectF(x, y, w, keyH), platformKeyLabel(k.label), isLShift, isRShift, isRet});
      x += w + gap;
    }
  }
}

QColor KeyboardHeatmapWidget::heatColorForKey(char key) const {
  return heatColor(key, heatMode_, useSessionLetters_, aggLetters_, sessionLetters_,
                   computeHeatBounds(aggLetters_, sessionLetters_), ThemeManager::instance().palette());
}

QString KeyboardHeatmapWidget::tooltipForKey(char key) const {
  const QString finger = fmt::fingerForKey(static_cast<unsigned char>(key), layout_);
  QString title = keyDisplayName(key);
  if (!finger.isEmpty()) {
    title += QStringLiteral("  ·  ") + finger;
  }
  QStringList lines{title};

  if (v3::isShuangpinScheme(shuangpinScheme_)) {
    if (const auto ovIt = shuangpinOverlays_.find(key); ovIt != shuangpinOverlays_.end()) {
      QStringList parts;
      if (!ovIt->second.initialTag.isEmpty()) {
        parts << L("Initial %1", "声母 %1").arg(ovIt->second.initialTag);
      }
      if (!ovIt->second.finals.empty()) {
        QStringList finList;
        for (const auto& f : ovIt->second.finals) finList << f;
        parts << L("Finals %1", "韵母 %1").arg(finList.join(QStringLiteral(" / ")));
      }
      if (!parts.isEmpty()) {
        lines << parts.join(QStringLiteral("  ·  "));
      }
    }
  }

  const std::map<char, core::RawKeyStat>& src = useSessionLetters_ ? sessionLetters_ : aggLetters_;
  auto it = src.find(key);
  if (it == src.end() || it->second.n <= 0) {
    lines << (useSessionLetters_ ? L("No samples this round", "本组暂无样本") : L("No samples yet", "历史暂无样本"));
    return lines.join(QLatin1Char('\n'));
  }
  const auto& s = it->second;
  lines << (useSessionLetters_ ? L("This round  %1", "本组样本  %1") : L("Samples  %1", "历史样本  %1")).arg(timesText(s.n));
  if (const auto lat = s.meanLat()) {
    lines << L("Avg time  %1 ms", "平均耗时  %1 ms").arg(*lat, 0, 'f', 0);
  } else {
    lines << L("Avg time  —", "平均耗时  —");
  }
  lines << L("Error rate  %1% (%2 misses)", "出错率  %1%（错 %2 次）").arg(s.errRate() * 100.0, 0, 'f', 1).arg(s.err);
  return lines.join(QLatin1Char('\n'));
}

void KeyboardHeatmapWidget::paintEvent(QPaintEvent* /*event*/) {
  if (drawnKeys_.empty()) {
    rebuildKeyGeometry();  // lazy fallback (e.g. painted before the first resize)
  }
  const ThemePalette& pal = ThemeManager::instance().palette();
  const HeatBounds bounds = computeHeatBounds(aggLetters_, sessionLetters_);
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::TextAntialiasing);

  std::set<char> focusChars;
  for (const auto& f : focus_) {
    for (char c : f) {
      focusChars.insert(c);
    }
  }

  const double keyH = drawnKeys_.empty() ? kMaxKeyH : drawnKeys_.front().rect.height();
  const double scale = keyH / kMaxKeyH;
  const double shortFontScale = keyH < 36.0 ? (keyH / 38.0) : scale;
  QFont letterFont;  // letter legend: 17px at full key height
  letterFont.setPixelSize(std::max(11, static_cast<int>(std::lround(17.0 * scale))));
  QFont letterBold = letterFont;
  letterBold.setWeight(QFont::DemiBold);
  const int specialPx = std::max(9, static_cast<int>(std::lround(11.0 * scale)));

  const double radius = 6.0 * std::max(0.75, scale);
  const QColor keyInk = pal.keyInk;
  const bool spActive = v3::isShuangpinScheme(shuangpinScheme_);
  const bool spUsesSemi = spActive && v3::schemeUsesSemicolon(shuangpinScheme_);
  const bool altHeld = altReveal_ || ((QGuiApplication::keyboardModifiers() & Qt::AltModifier) != 0);

  // Opposite-hand Shift dual-key highlight state
  bool nextNeedsShift = false;
  char nextBaseKey = '\0';
  bool nextIsReturn = false;
  bool highlightLeftShift = false;
  bool highlightRightShift = false;
  if (nextExpectedKey_.has_value()) {
    const char rawNext = *nextExpectedKey_;
    if (rawNext == '\n' || rawNext == '\r') {
      nextIsReturn = true;
    } else {
      const ShiftedKeyInfo info = resolveShiftedKey(rawNext);
      nextNeedsShift = info.needsShift;
      nextBaseKey = info.baseKey;
      if (nextNeedsShift && shiftGuideEnabled_) {
        const auto h = core::KeyboardLayout::hand(static_cast<unsigned char>(nextBaseKey), layout_);
        if (h.has_value()) {
          if (*h == core::Hand::Right) {
            highlightLeftShift = true;
          } else {
            highlightRightShift = true;
          }
        }
      }
    }
  }

  for (const auto& dk : drawnKeys_) {
    const auto& spec = dk.spec;
    QRectF r = dk.rect.adjusted(0.5, 0.5, -0.5, -0.5);
    const bool hasCode = spec.printable && spec.code != '\0';
    const char code = spec.code;
    const bool isNext = (hasCode && nextExpectedKey_.has_value() && !nextIsReturn && code == nextBaseKey) ||
                        (nextIsReturn && dk.isReturn);
    const bool isLinkedShift = (dk.isLeftShift && highlightLeftShift) || (dk.isRightShift && highlightRightShift);
    const bool isFocus = hasCode && code != ' ' && focusChars.count(code) > 0;
    const bool flashing = hasCode && flashFrames_ > 0 && flashChar_ == static_cast<unsigned char>(code);
    const double flashT = flashing ? static_cast<double>(flashFrames_) / kFlashFrames : 0.0;
    const bool hovered = hasCode && hoveredChar_ == code;

    if (flashing) {
      const double press = 1.2 * flashT;
      r.adjust(press, press, -press, -press);
    }

    const double heatV = hasCode ? heatIntensity(code, heatMode_, useSessionLetters_, aggLetters_,
                                                 sessionLetters_, bounds)
                                 : 0.0;
    const bool highHeat = !isNext && heatV >= kHighHeatContrastThreshold;

    QColor fill = hasCode ? heatColorFromIntensity(heatV, pal) : pal.keySpecialBg;
    if (isNext) {
      // Next key: solid warm accent fill (#e8892f light) + inverted legend (#ffffff light)
      fill = pal.accent;
    } else if (isLinkedShift) {
      fill = ThemeManager::blendOver(pal.accentSoft, pal.surface);
    } else if (flashing && flashOk_) {
      fill = over(fill, alpha(pal.accent, 0.22 * flashT));
    } else if (hovered) {
      fill = over(fill, alpha(pal.text, pal.dark ? 0.06 : 0.035));
    }

    QColor border = isNext || isLinkedShift ? pal.accent : pal.keyBorder;
    if (dimmed_ && !isNext && !isLinkedShift && !flashing) {
      fill = mix(pal.surface, fill, 0.35);
      border = mix(pal.surface, border, 0.55);
    }
    p.setBrush(fill);
    p.setPen(QPen(border, isLinkedShift ? 1.5 : 1.0));
    p.drawRoundedRect(r, radius, radius);

    if (flashing && !flashOk_) {  // wrong key: 2px inset error ring
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(alpha(pal.err, std::min(1.0, 1.6 * flashT)), 2.0));
      p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), radius - 1.0, radius - 1.0);
    }

    // Homing bar geometry (14×2, 6px from bottom -> y=40..42 on 48px keycap)
    const double homingTop = r.bottom() - 6.0 * scale - 2.0;
    const bool hasBump = keyH >= kMinBumpKeyH && isBumpKey(layout_, spec.code);

    // Label
    const QColor nextInk = pal.accentInk;
    const QString& label = dk.label;
    const QColor baseInk = highHeat ? pal.keyHeatContrastInk : keyInk;
    const QColor inkNow = dimmed_ && !isNext ? mix(pal.surface, baseInk, 0.45) : baseInk;

    const bool isShuangpinGridKey =
        spActive && hasCode && ((code >= 'a' && code <= 'z') || (spUsesSemi && code == ';'));

    if (isShuangpinGridKey) {
      const auto ovIt = shuangpinOverlays_.find(code);
      const bool hasOverlay = ovIt != shuangpinOverlays_.end();
      ShuangpinFadeLevel effLevel = fadeLevel_;
      if (auto fit = perKeyFadeOverrides_.find(code); fit != perKeyFadeOverrides_.end()) {
        effLevel = fit->second;
      }
      const bool showOverlay =
          hovered || altHeld || effLevel == ShuangpinFadeLevel::L0_Always ||
          (fadeRevealed_ && effLevel != ShuangpinFadeLevel::L3_Hidden);

      // Zone A: top-left 11px Bold physical key (for ';', show ';' only and hide ':').
      const QString physLabel =
          (code == ';') ? QStringLiteral(";") : QString(QChar::fromLatin1(code).toUpper());
      const QFont zoneAFont = fittedFont(11.0 * shortFontScale, 8.0, QFont::Bold, physLabel, r.width() * 0.45);
      p.setFont(zoneAFont);
      p.setPen(isNext ? nextInk : inkNow);
      const QRectF zoneARect(r.left() + 4.5 * scale, r.top() + 2.0 * scale, r.width() * 0.45, 14.0 * scale);
      p.drawText(zoneARect, Qt::AlignLeft | Qt::AlignTop, physLabel);

      if (hasOverlay && showOverlay) {
        const auto& ov = ovIt->second;

        // Zone B: top-right 9.5px zh/ch/sh capsule.
        if (!ov.initialTag.isEmpty()) {
          const QFont tagFont = fittedFont(9.5 * shortFontScale, 7.0, QFont::DemiBold,
                                           ov.initialTag, r.width() * 0.48);
          const QFontMetricsF tfm(tagFont);
          const double padX = std::max(2.0, 3.0 * scale);
          const double capW = std::min(r.width() * 0.52, tfm.horizontalAdvance(ov.initialTag) + 2.0 * padX);
          const double capH = std::min(13.5 * scale, std::max(10.0, tfm.height() + 1.0));
          const QRectF capRect(r.right() - capW - 3.0 * scale, r.top() + 2.5 * scale, capW, capH);

          QColor badgeBg = pal.accentSoft;
          QColor badgeFg = pal.accentText;
          if (isNext) {
            badgeBg = pal.dark ? QColor(26, 26, 26, 42) : QColor(255, 255, 255, 58);
            badgeFg = nextInk;
          } else if (highHeat) {
            badgeBg = pal.keyHeatBadgeBg;
            badgeFg = pal.keyHeatContrastInk;
          } else if (dimmed_) {
            badgeBg = mix(pal.surface, badgeBg, 0.45);
            badgeFg = mix(pal.surface, badgeFg, 0.55);
          }

          p.save();
          p.setPen(Qt::NoPen);
          p.setBrush(badgeBg);
          p.drawRoundedRect(capRect, 3.0, 3.0);
          p.setFont(tagFont);
          p.setPen(badgeFg);
          p.drawText(capRect, Qt::AlignCenter, ov.initialTag);
          p.restore();
        }

        // Zone C: middle-bottom y=18..38 single-line 11px or two-line 9.5px×2 finals,
        // strictly clearing F/J homing bar (y=40..42) by >= tokens::kKeyHomingClearance (2px).
        if (!ov.finals.empty()) {
          const double zoneCTop = r.top() + 18.0 * scale;
          const double maxBottom =
              hasBump ? (homingTop - static_cast<double>(tokens::kKeyHomingClearance))
                           : (r.bottom() - 3.0 * scale);
          const double zoneCBottom = std::min(r.top() + 38.0 * scale, maxBottom);
          const double zoneCH = std::max(8.0, zoneCBottom - zoneCTop);
          const double textAvailW = std::max(10.0, r.width() - 4.0);

          QColor finColor = isNext ? nextInk : (highHeat ? pal.keyHeatContrastInk : pal.text2);
          if (dimmed_ && !isNext) finColor = mix(pal.surface, finColor, 0.45);
          p.setPen(finColor);

          if (ov.finals.size() == 1) {
            const QFont finFont =
                fittedFont(11.0 * shortFontScale, 7.0, QFont::Medium, ov.finals[0], textAvailW);
            p.setFont(finFont);
            p.drawText(QRectF(r.left() + 2.0, zoneCTop, textAvailW, zoneCH), Qt::AlignCenter, ov.finals[0]);
          } else {
            const double rowH = zoneCH / 2.0;
            for (int rowIdx = 0; rowIdx < 2; ++rowIdx) {
              const QString& lineText = ov.finals[static_cast<size_t>(rowIdx)];
              const QFont finFont =
                  fittedFont(9.5 * shortFontScale, 7.0, QFont::Medium, lineText, textAvailW);
              p.setFont(finFont);
              p.drawText(QRectF(r.left() + 2.0, zoneCTop + rowIdx * rowH, textAvailW, rowH),
                         Qt::AlignCenter, lineText);
            }
          }
        }
      }
    } else if (hasCode && code != ' ') {
      if (isNext && nextNeedsShift && nextExpectedKey_.has_value()) {
        // Shifted symbol prominently centered; unshifted base key dimmed bottom-left
        p.setFont(letterBold);
        p.setPen(nextInk);
        p.drawText(r.adjusted(0, -2.0 * scale, 0, -2.0 * scale), Qt::AlignCenter,
                   QString(QChar::fromLatin1(*nextExpectedKey_)));
        QFont baseFont = letterFont;
        baseFont.setPixelSize(std::max(8, static_cast<int>(std::lround(10.0 * scale))));
        p.setFont(baseFont);
        p.setPen(alpha(nextInk, 0.58));
        p.drawText(r.adjusted(7.0 * scale, 0, -2.0, -5.0 * scale), Qt::AlignLeft | Qt::AlignBottom,
                   QString(QChar::fromLatin1(code)));
      } else {
        p.setFont(isNext ? letterBold : letterFont);
        p.setPen(isNext ? nextInk : inkNow);
        p.drawText(r, Qt::AlignCenter, QString(QChar::fromLatin1(code)));
      }
    } else if (!label.trimmed().isEmpty()) {
      // Non-printable keys: small muted legend, bottom-left. Long legends (Backspace, Enter,
      // Shift on narrow boards) step the font down to 8px before eliding as a last resort.
      const QRectF textRect = r.adjusted(7.0 * scale, 0, -4.0, -5.0 * scale);
      QFont specialFont;
      int px = specialPx;
      specialFont.setPixelSize(px);
      if (isNext || isLinkedShift) specialFont.setWeight(QFont::DemiBold);
      while (px > 8 && QFontMetricsF(specialFont).horizontalAdvance(label) > textRect.width()) {
        specialFont.setPixelSize(--px);
      }
      const QString shown = QFontMetricsF(specialFont).elidedText(label, Qt::ElideRight, textRect.width());
      p.setFont(specialFont);
      p.setPen(isNext ? nextInk : (isLinkedShift ? pal.accentText : pal.textMuted));
      p.drawText(textRect, Qt::AlignLeft | Qt::AlignBottom, shown);
    }

    // Homing bar (14×2, 6px from the bottom, muted @ 0.6) on the two physical bump keys only
    if (hasBump) {
      p.setPen(Qt::NoPen);
      const QColor homeColor = isNext ? nextInk : (highHeat ? pal.keyHeatContrastInk : pal.textMuted);
      p.setBrush(alpha(homeColor, isNext ? 0.8 : 0.6));
      const double bw = 14.0 * std::max(0.8, scale);
      p.drawRoundedRect(QRectF(r.center().x() - bw / 2.0, homingTop, bw, 2.0), 1.0, 1.0);
    }
    (void)isFocus;
  }

  // Footer row: left = next key -> finger hint, right = heatmap gradient legend
  if (!drawnKeys_.empty()) {
    double boardLeft = drawnKeys_.front().rect.left();
    double boardBottom = 0.0;
    double boardRight = 0.0;
    for (const auto& dk : drawnKeys_) {
      boardLeft = std::min(boardLeft, dk.rect.left());
      boardBottom = std::max(boardBottom, dk.rect.bottom());
      boardRight = std::max(boardRight, dk.rect.right());
    }
    QFont lf;
    lf.setPixelSize(12);
    p.setFont(lf);
    const QFontMetricsF fm(lf);
    const double y = boardBottom + 8.0;

    if (nextExpectedKey_.has_value()) {
      const char nk = *nextExpectedKey_;
      QString nextHint;
      if (nextIsReturn) {
        nextHint = L("Next  Return · Right pinky", "下一键 ↵ · 右手小指");
      } else if (nextNeedsShift && shiftGuideEnabled_) {
        const QString finger = fmt::fingerForKey(static_cast<unsigned char>(nextBaseKey), layout_);
        const QString shiftLabel = highlightLeftShift
            ? L("Left Shift", "左 Shift")
            : (highlightRightShift ? L("Right Shift", "右 Shift") : QStringLiteral("Shift"));
        nextHint = finger.isEmpty()
            ? L("Next %1 · %2", "下一键 %1 · %2").arg(QString(QChar::fromLatin1(nk)), shiftLabel)
            : L("Next %1 · %2 + %3", "下一键 %1 · %2 + %3")
                  .arg(QString(QChar::fromLatin1(nk)), shiftLabel, finger);
      } else {
        const QString finger = fmt::fingerForKey(static_cast<unsigned char>(nextBaseKey), layout_);
        nextHint = finger.isEmpty()
            ? L("Next  %1", "下一键 %1").arg(keyDisplayName(nk))
            : L("Next  %1 → %2", "下一键 %1 → %2").arg(keyDisplayName(nk), finger);
      }
      p.setPen(pal.textMuted);
      p.drawText(QPointF(boardLeft, y + fm.ascent()), nextHint);
    }

    const bool heatActive = useSessionLetters_ || heatMode_ != core::HeatmapMode::Off;
    if (heatActive) {
      QString label;
      if (useSessionLetters_) {
        label = L("Error rate this round", "本组各键出错率");
      } else if (heatMode_ == core::HeatmapMode::Latency) {
        label = L("Avg in-word time", "历史平均耗时（词内）");
      } else {
        label = L("Error rate (history)", "历史出错率");
      }
      const double barW = 80.0;
      const QString hiTxt = L("High", "高");
      const QString loTxt = L("Low", "低");
      const double hiW = fm.horizontalAdvance(hiTxt);
      const double barX = boardRight - hiW - 6.0 - barW;
      const QString left = label + L(":  ", "：") + loTxt;
      const double leftW = fm.horizontalAdvance(left);
      p.setPen(pal.textMuted);
      p.drawText(QPointF(barX - 6.0 - leftW, y + fm.ascent()), left);
      p.drawText(QPointF(boardRight - hiW, y + fm.ascent()), hiTxt);

      const QRectF bar(barX, y + (fm.height() - 8.0) / 2.0, barW, 8.0);
      QLinearGradient g(bar.topLeft(), bar.topRight());
      g.setColorAt(0.0, pal.keyBg);
      g.setColorAt(1.0, pal.heat);
      p.setPen(QPen(pal.keyBorder, 1.0));
      p.setBrush(g);
      p.drawRoundedRect(bar, 4.0, 4.0);
    }
  }

  // Instant tooltip card
  if (hoveredChar_ != '\0') {
    const QStringList lines = tooltipForKey(hoveredChar_).split(QLatin1Char('\n'));
    QFont tf;
    tf.setPixelSize(12);
    QFont tb = tf;
    tb.setWeight(QFont::DemiBold);
    const QFontMetricsF fmN(tf);
    const QFontMetricsF fmB(tb);
    double w = 0.0;
    for (int i = 0; i < lines.size(); ++i) {
      w = std::max(w, (i == 0 ? fmB : fmN).horizontalAdvance(lines[i]));
    }
    const double lineH = 18.0;
    const double padX = 10.0;
    const double padY = 8.0;
    QRectF card(0, 0, w + 2 * padX, lines.size() * lineH + 2 * padY - 2.0);
    QPointF at(hoverPos_.x() + 14.0, hoverPos_.y() + 16.0);
    if (at.x() + card.width() > width() - 2) {
      at.setX(hoverPos_.x() - 14.0 - card.width());
    }
    if (at.y() + card.height() > height() - 2) {
      at.setY(hoverPos_.y() - 12.0 - card.height());
    }
    at.setX(std::clamp(at.x(), 2.0, std::max(2.0, width() - card.width() - 2.0)));
    at.setY(std::clamp(at.y(), 2.0, std::max(2.0, height() - card.height() - 2.0)));
    card.moveTopLeft(at);

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, pal.dark ? 60 : 30));
    p.drawRoundedRect(card.translated(0, 3), 6, 6);
    p.setBrush(pal.tooltipBg);
    p.drawRoundedRect(card, 6, 6);
    for (int i = 0; i < lines.size(); ++i) {
      p.setFont(i == 0 ? tb : tf);
      QColor c = pal.tooltipText;
      if (i > 0) {
        c.setAlphaF(0.86f);
      }
      p.setPen(c);
      p.drawText(QPointF(card.left() + padX, card.top() + padY + i * lineH + (i == 0 ? fmB : fmN).ascent()),
                 lines[i]);
    }
  }
}

void KeyboardHeatmapWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF pos = event->position();
  char hit = '\0';
  for (const auto& dk : drawnKeys_) {
    if (dk.spec.printable && dk.spec.code != '\0' && dk.rect.contains(pos)) {
      hit = dk.spec.code;
      break;
    }
  }
  const QPoint ip = pos.toPoint();
  if (hit != hoveredChar_ || (hit != '\0' && ip != hoverPos_)) {
    hoveredChar_ = hit;
    hoverPos_ = ip;
    update();
  }
  QWidget::mouseMoveEvent(event);
}

void KeyboardHeatmapWidget::leaveEvent(QEvent* event) {
  if (hoveredChar_ != '\0') {
    hoveredChar_ = '\0';
    update();
  }
  QWidget::leaveEvent(event);
}

} // namespace weakkey::ui
