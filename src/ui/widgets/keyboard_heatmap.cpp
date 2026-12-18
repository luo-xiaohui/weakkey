#include "ui/widgets/keyboard_heatmap.hpp"

#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QFontMetricsF>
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
constexpr double kMaxKeyH = 48.0;
constexpr double kLegendH = 26.0;
constexpr double kMaxBoardW = 1000.0;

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

QColor alpha(QColor c, double a) {
  c.setAlphaF(static_cast<float>(std::clamp(a, 0.0, 1.0)));
  return c;
}

// Keyboard tokens not carried by ThemePalette
QColor heatToken(const ThemePalette& pal) { return pal.dark ? QColor("#ff5a46") : QColor("#e0412f"); }    // --heat
QColor keyInkToken(const ThemePalette& pal) { return pal.dark ? QColor("#d6d6da") : QColor("#3a3a3c"); }  // --key-ink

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

QColor heatColor(char key, core::HeatmapMode mode, bool useSession,
                 const std::map<char, core::RawKeyStat>& agg,
                 const std::map<char, core::RawKeyStat>& session, const HeatBounds& b,
                 const ThemePalette& pal);

// Caption for a non-printable key cap; platform legends come directly from KeyboardLayout::ansiRows().
QString platformKeyLabel(const std::string& raw) {
  return QString::fromStdString(raw);
}

QString keyDisplayName(char k) {
  return fmt::visibleChar(static_cast<unsigned char>(k));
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
    for (const auto& k : row) {
      const double w = unit * k.widthWeight;
      drawnKeys_.push_back({k, QRectF(x, y, w, keyH), platformKeyLabel(k.label)});
      x += w + gap;
    }
  }
}

QColor KeyboardHeatmapWidget::heatColorForKey(char key) const {
  return heatColor(key, heatMode_, useSessionLetters_, aggLetters_, sessionLetters_,
                   computeHeatBounds(aggLetters_, sessionLetters_), ThemeManager::instance().palette());
}

namespace {

QColor heatColor(char key, core::HeatmapMode mode, bool useSession,
                 const std::map<char, core::RawKeyStat>& agg,
                 const std::map<char, core::RawKeyStat>& session, const HeatBounds& b,
                 const ThemePalette& pal) {
  // Heat tint = mix(heat, key background, 65% · v), v normalised to [lo, hi]
  // (lo = 0 for error rate, min latency for latency).
  const QColor base = pal.keyBg;
  const QColor heat = heatToken(pal);
  auto tint = [&](double v) { return v > 0.0 ? mix(base, heat, 0.65 * std::clamp(v, 0.0, 1.0)) : base; };

  if (useSession) {
    auto it = session.find(key);
    if (it == session.end() || it->second.n <= 0 || (it->second.n < 2 && it->second.err < 1)) {
      return base;
    }
    return b.sessionErrHi > 0.0 ? tint(it->second.errRate() / b.sessionErrHi) : base;
  }

  switch (mode) {
    case core::HeatmapMode::Off:
      return base;
    case core::HeatmapMode::Latency: {
      auto it = agg.find(key);
      if (it == agg.end()) {
        return base;
      }
      const auto lat = latencyOf(it->second);
      if (!lat || !(b.latHi > b.latLo)) {
        return base;
      }
      return tint((*lat - b.latLo) / (b.latHi - b.latLo));
    }
    case core::HeatmapMode::ErrorRate: {
      auto it = agg.find(key);
      if (it == agg.end() || it->second.n < 5 || !(b.errHi > 0.0)) {
        return base;
      }
      return tint(it->second.errRate() / b.errHi);
    }
  }
  return base;
}

} // namespace

QString KeyboardHeatmapWidget::tooltipForKey(char key) const {
  const QString finger = fmt::fingerForKey(static_cast<unsigned char>(key), layout_);
  QString title = keyDisplayName(key);
  if (!finger.isEmpty()) {
    title += QStringLiteral("  ·  ") + finger;
  }
  QStringList lines{title};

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
  QFont letterFont;  // letter legend: 17px at full key height
  letterFont.setPixelSize(std::max(11, static_cast<int>(std::lround(17.0 * scale))));
  QFont letterBold = letterFont;
  letterBold.setWeight(QFont::DemiBold);
  const int specialPx = std::max(9, static_cast<int>(std::lround(11.0 * scale)));

  const double radius = 6.0 * std::max(0.75, scale);
  const QColor keyInk = keyInkToken(pal);

  for (const auto& dk : drawnKeys_) {
    const auto& spec = dk.spec;
    QRectF r = dk.rect.adjusted(0.5, 0.5, -0.5, -0.5);
    const bool hasCode = spec.printable && spec.code != '\0';
    const char code = spec.code;
    const bool isNext = hasCode && nextExpectedKey_.has_value() && *nextExpectedKey_ == code;
    const bool isFocus = hasCode && code != ' ' && focusChars.count(code) > 0;
    const bool flashing = hasCode && flashFrames_ > 0 && flashChar_ == static_cast<unsigned char>(code);
    const double flashT = flashing ? static_cast<double>(flashFrames_) / kFlashFrames : 0.0;
    const bool hovered = hasCode && hoveredChar_ == code;

    if (flashing) {
      const double press = 1.2 * flashT;
      r.adjust(press, press, -press, -press);
    }

    QColor fill = hasCode ? heatColor(code, heatMode_, useSessionLetters_, aggLetters_, sessionLetters_,
                                      bounds, pal)
                          : pal.keySpecialBg;
    if (isNext) {
      // Next key: solid warm accent fill + inverted legend
      fill = pal.accent;
    } else if (flashing && flashOk_) {
      fill = over(fill, alpha(pal.accent, 0.22 * flashT));
    } else if (hovered) {
      fill = over(fill, alpha(pal.text, pal.dark ? 0.06 : 0.035));
    }

    QColor border = isNext ? pal.accent : pal.keyBorder;
    if (dimmed_ && !isNext && !flashing) {
      fill = mix(pal.surface, fill, 0.35);
      border = mix(pal.surface, border, 0.55);
    }
    p.setBrush(fill);
    p.setPen(QPen(border, 1.0));
    p.drawRoundedRect(r, radius, radius);

    if (flashing && !flashOk_) {  // wrong key: 2px inset error ring
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(alpha(pal.err, std::min(1.0, 1.6 * flashT)), 2.0));
      p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), radius - 1.0, radius - 1.0);
    }

    // Label
    const QColor nextInk = pal.dark ? QColor("#1a1a1a") : QColor("#ffffff");
    const QString& label = dk.label;
    const QColor inkNow = dimmed_ && !isNext ? mix(pal.surface, keyInk, 0.45) : keyInk;
    if (hasCode && code != ' ') {
      p.setFont(isNext ? letterBold : letterFont);
      p.setPen(isNext ? nextInk : inkNow);
      p.drawText(r, Qt::AlignCenter, QString(QChar::fromLatin1(code)));
    } else if (!label.trimmed().isEmpty()) {
      // Non-printable keys: small muted legend, bottom-left. Long legends (Backspace, Enter,
      // Shift on narrow boards) step the font down to 8px before eliding as a last resort.
      const QRectF textRect = r.adjusted(7.0 * scale, 0, -4.0, -5.0 * scale);
      QFont specialFont;
      int px = specialPx;
      specialFont.setPixelSize(px);
      while (px > 8 && QFontMetricsF(specialFont).horizontalAdvance(label) > textRect.width()) {
        specialFont.setPixelSize(--px);
      }
      const QString shown = QFontMetricsF(specialFont).elidedText(label, Qt::ElideRight, textRect.width());
      p.setFont(specialFont);
      p.setPen(pal.textMuted);
      p.drawText(textRect, Qt::AlignLeft | Qt::AlignBottom, shown);
    }

    // Homing bar (14×2, 6px from the bottom, muted @ 0.6) on every home-row key
    if (spec.homeRow) {
      p.setPen(Qt::NoPen);
      p.setBrush(alpha(isNext ? nextInk : pal.textMuted, isNext ? 0.8 : 0.6));
      const double bw = 14.0 * std::max(0.8, scale);
      p.drawRoundedRect(QRectF(r.center().x() - bw / 2.0, r.bottom() - 6.0 * scale - 2.0, bw, 2.0), 1.0, 1.0);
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
      const QString finger = fmt::fingerForKey(static_cast<unsigned char>(nk), layout_);
      const QString nextHint = finger.isEmpty()
                                   ? L("Next  %1", "下一键 %1").arg(keyDisplayName(nk))
                                   : L("Next  %1 → %2", "下一键 %1 → %2").arg(keyDisplayName(nk), finger);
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
      g.setColorAt(1.0, heatToken(pal));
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
