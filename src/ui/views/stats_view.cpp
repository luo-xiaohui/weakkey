#include "ui/views/stats_view.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "core/training_policy.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/records_table_model.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/calibration_bar.hpp"
#include "ui/widgets/metric_tile.hpp"
#include "ui/widgets/scatter_plot.hpp"
#include "ui/widgets/shift_diagnostics_card.hpp"
#include "ui/widgets/trend_chart.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QPainterPath>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTableWidget>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtGlobal>

// Shared Track 1 header: its QHoverEvent call uses a constructor deprecated in Qt 6.x.
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
#include "ui/control_metrics.hpp"
QT_WARNING_POP

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_set>

namespace weakkey::ui {

namespace {

constexpr int kSortValueRole = Qt::UserRole + 10;
constexpr int kSortNullRole = Qt::UserRole + 11;
constexpr int kSortTextRole = Qt::UserRole + 12;
constexpr int kKeyIdRole = Qt::UserRole + 13;
constexpr int kBarFractionRole = Qt::UserRole + 14;
constexpr int kCompactTextRole = Qt::UserRole + 15;
constexpr int kBarTextWidthRole = Qt::UserRole + 16;
constexpr int kFocusColumn = 8;
constexpr int kV3StatusColumn = 6;
constexpr int kV3FocusColumn = 7;
constexpr int kMatrixBgRole = Qt::UserRole + 20;
constexpr int kV3StatusRole = Qt::UserRole + 21;  // 0=none, 1=practicing, 2=retest, 3=mastered, 4=past
constexpr int kV3CanPinRole = Qt::UserRole + 22;
constexpr int kV3LowSampleRole = Qt::UserRole + 23;
const char* const kTrendMetricKey = "stats/trendMetric";
const char* const kWheelTargetProp = "wkWheelTarget";
constexpr int kFilterBarH = 32;
constexpr int kNavItemH = 32;
constexpr int kErrorsSideBySideMinW = 760;

QIcon makeNavIcon(int tabIndex, const QColor& color) {
  constexpr int kLogical = 15;
  constexpr double kDpr = 2.0;
  QPixmap pm(static_cast<int>(kLogical * kDpr), static_cast<int>(kLogical * kDpr));
  pm.setDevicePixelRatio(kDpr);
  pm.fill(Qt::transparent);

  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);

  switch (tabIndex) {
    case 0:  // Overview: 4 rounded 2x2 grid squares
      p.drawRoundedRect(QRectF(1.75, 1.75, 4.75, 4.75), 1.2, 1.2);
      p.drawRoundedRect(QRectF(8.5, 1.75, 4.75, 4.75), 1.2, 1.2);
      p.drawRoundedRect(QRectF(1.75, 8.5, 4.75, 4.75), 1.2, 1.2);
      p.drawRoundedRect(QRectF(8.5, 8.5, 4.75, 4.75), 1.2, 1.2);
      break;
    case 1: {  // Trend: rising polyline sparkline
      const QPointF pts[] = {{1.75, 11.25}, {5.25, 7.5}, {8.25, 9.5}, {13.25, 3.75}};
      p.drawPolyline(pts, 4);
      const QPointF arrow[] = {{10.25, 3.75}, {13.25, 3.75}, {13.25, 6.75}};
      p.drawPolyline(arrow, 3);
      break;
    }
    case 2: {  // Weakness: Focus Viewfinder (4 symmetric corners + center solid dot)
      auto drawCorner = [&](QPointF a, QPointF b, QPointF c) {
        QPainterPath path;
        path.moveTo(a);
        path.lineTo(b);
        path.lineTo(c);
        p.drawPath(path);
      };
      drawCorner({2.0, 5.2}, {2.0, 2.0}, {5.2, 2.0});
      drawCorner({9.8, 2.0}, {13.0, 2.0}, {13.0, 5.2});
      drawCorner({13.0, 9.8}, {13.0, 13.0}, {9.8, 13.0});
      drawCorner({5.2, 13.0}, {2.0, 13.0}, {2.0, 9.8});
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(7.5, 7.5), 1.85, 1.85);
      break;
    }
    case 3:  // Errors: subtle circle alert mark
      p.drawEllipse(QPointF(7.5, 7.5), 5.75, 5.75);
      p.drawLine(QPointF(7.5, 4.6), QPointF(7.5, 7.9));
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(7.5, 10.4), 0.9, 0.9);
      break;
    case 4:  // Records: 3-line list icon
      p.drawLine(QPointF(4.75, 3.5), QPointF(13.25, 3.5));
      p.drawLine(QPointF(4.75, 7.5), QPointF(13.25, 7.5));
      p.drawLine(QPointF(4.75, 11.5), QPointF(13.25, 11.5));
      p.setPen(Qt::NoPen);
      p.setBrush(color);
      p.drawEllipse(QPointF(2.1, 3.5), 0.95, 0.95);
      p.drawEllipse(QPointF(2.1, 7.5), 0.95, 0.95);
      p.drawEllipse(QPointF(2.1, 11.5), 0.95, 0.95);
      break;
    default:
      break;
  }

  QIcon icon;
  icon.addPixmap(pm, QIcon::Normal);
  icon.addPixmap(pm, QIcon::Selected);
  return icon;
}

QFrame* makeCard(QWidget* parent, QVBoxLayout** layoutOut) {
  auto* card = new QFrame(parent);
  card->setProperty("card", true);
  auto* lay = new QVBoxLayout(card);
  lay->setContentsMargins(14, 12, 14, 12);
  lay->setSpacing(8);
  if (layoutOut) *layoutOut = lay;
  return card;
}

QLabel* makeCardTitle(QWidget* parent) {
  auto* title = new QLabel(parent);
  title->setStyleSheet(QStringLiteral("font-size: 14px; font-weight: 600; background: transparent;"));
  title->setMinimumWidth(40);
  title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  return title;
}

QLabel* makeRichLabel(QWidget* parent) {
  auto* label = new QLabel(parent);
  label->setTextFormat(Qt::RichText);
  label->setWordWrap(true);
  label->setOpenExternalLinks(false);
  label->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
  label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  label->setMinimumWidth(40);
  return label;
}

// Every stats page (and the filter / sub-tab bars above it) ends its visible content this far from
// the right edge, so cards line up across tabs whether or not a scroll bar is showing.
constexpr int kPageGutter = 18;
constexpr int kScrollBarW = 10;  // matches QScrollBar:vertical in the global style sheet

// Natural vertical scroll page: one outer scroll area per tab, no nested scroll bars.
QScrollArea* makeScrollPage(QWidget* parent, QWidget** contentOut, QVBoxLayout** layoutOut) {
  auto* scroll = new QScrollArea(parent);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* content = new QWidget(scroll);
  auto* lay = new QVBoxLayout(content);
  lay->setContentsMargins(0, 0, kPageGutter, 8);
  lay->setSpacing(14);
  scroll->setWidget(content);
  // The scroll bar takes its width out of the gutter: the content width never changes.
  QObject::connect(scroll->verticalScrollBar(), &QScrollBar::rangeChanged, content, [lay](int, int maximum) {
    const int right = maximum > 0 ? kPageGutter - kScrollBarW : kPageGutter;
    if (lay->contentsMargins().right() != right) lay->setContentsMargins(0, 0, right, 8);
  });
  if (contentOut) *contentOut = content;
  if (layoutOut) *layoutOut = lay;
  return scroll;
}

// Pages that manage their own scrolling (trend chart, records table) share the same gutter.
QWidget* wrapInGutter(QWidget* parent, QWidget* card) {
  auto* page = new QWidget(parent);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(0, 0, kPageGutter, 0);
  lay->setSpacing(0);
  lay->addWidget(card);
  return page;
}

void drawBar(QPainter& painter, const QRectF& track, double fraction) {
  const auto& pal = ThemeManager::instance().palette();
  const double radius = track.height() / 2.0;
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(pal.barTrack);
  painter.drawRoundedRect(track, radius, radius);
  if (fraction <= 0.0) return;
  painter.setBrush(pal.bar);
  QRectF fill = track;
  fill.setWidth(track.width() * std::min(1.0, fraction));
  painter.drawRoundedRect(fill, radius, radius);
}
class KindBar final : public QWidget {
 public:
  explicit KindBar(double fraction, QWidget* parent = nullptr) : QWidget(parent), fraction_(std::clamp(fraction, 0.0, 1.0)) {
    setFixedHeight(tokens::kBarHeight);
    setMinimumWidth(60);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    drawBar(painter, QRectF(rect()), fraction_);
  }

 private:
  double fraction_ = 0.0;
};

// Single-line label that elides instead of clipping (full text belongs in the tooltip).
class ElidedLabel final : public QLabel {
 public:
  using QLabel::QLabel;
  QSize minimumSizeHint() const override { return {16, QLabel::minimumSizeHint().height()}; }
  QSize sizeHint() const override {
    const QSize s = QLabel::sizeHint();
    return {std::min(s.width(), 420), s.height()};
  }

 protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter p(this);
    const QRect r = contentsRect();
    p.setPen(palette().color(foregroundRole()));
    p.setFont(font());
    p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(text(), Qt::ElideRight, r.width()));
  }
};

void repolishWidget(QWidget* w) {
  if (w && w->style()) {
    w->style()->unpolish(w);
    w->style()->polish(w);
  }
}

class MatrixCellDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const auto& pal = ThemeManager::instance().palette();
    const QVariant bgVar = index.data(kMatrixBgRole);
    if (bgVar.isValid() && bgVar.canConvert<QColor>()) {
      const QColor bg = qvariant_cast<QColor>(bgVar);
      if (bg.isValid()) {
        painter->save();
        painter->fillRect(option.rect, bg);
        painter->setPen(pal.text);
        painter->setFont(option.font);
        painter->drawText(option.rect, Qt::AlignCenter, index.data(Qt::DisplayRole).toString());
        if (option.state & QStyle::State_Selected) {
          painter->setRenderHint(QPainter::Antialiasing, true);
          painter->setPen(QPen(pal.accent, 1.5));
          painter->setBrush(Qt::NoBrush);
          painter->drawRect(QRectF(option.rect).adjusted(1.0, 1.0, -1.0, -1.0));
        }
        painter->restore();
        return;
      }
    }
    QStyledItemDelegate::paint(painter, option, index);
    if (option.state & QStyle::State_Selected) {
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing, true);
      painter->setPen(QPen(pal.accent, 1.5));
      painter->setBrush(Qt::NoBrush);
      painter->drawRect(QRectF(option.rect).adjusted(1.0, 1.0, -1.0, -1.0));
      painter->restore();
    }
  }
};

bool v3SubTabIsLetter(v3::Track track, int subTab) {
  if (track == v3::Track::ZhQuanpin) return subTab == 0 || subTab == 1;
  if (track == v3::Track::ZhShuangpin) return subTab == 0;
  if (track == v3::Track::Code) return subTab == 0;
  return subTab == 0;
}

class V3WeaknessDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    const int col = index.column();
    const QVariant fraction = index.data(kBarFractionRole);
    const bool isStatusCol = (col == kV3StatusColumn);
    const bool isFocusCol = (col == kV3FocusColumn);
    if (!isStatusCol && !isFocusCol && !fraction.isValid()) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }

    QStyleOptionViewItem cell(option);
    initStyleOption(&cell, index);
    const QString text = cell.text;
    cell.text.clear();

    const auto& pal = ThemeManager::instance().palette();
    const bool lowSample = index.data(kV3LowSampleRole).toBool();
    painter->save();
    const QStyle* style = cell.widget ? cell.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, cell.widget);
    painter->setClipRect(cell.rect, Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing, true);

    if (isFocusCol) {
      const QRectF area = QRectF(cell.rect).adjusted(7, 0, -7, 0);
      if (index.data(kV3CanPinRole).toBool()) {
        const bool active = index.data(kSortValueRole).toBool();
        const QRectF chip(area.left() - 2, area.center().y() - 11, std::min(66.0, area.width() + 4), 22);
        painter->setPen(Qt::NoPen);
        painter->setBrush(active ? pal.accent : pal.pill);
        painter->drawRoundedRect(chip, tokens::kChipRadius, tokens::kChipRadius);
        cell.font.setWeight(QFont::DemiBold);
        cell.font.setPixelSize(12);
        painter->setFont(cell.font);
        painter->setPen(active ? pal.accentInk : pal.text2);
        painter->drawText(chip, Qt::AlignCenter, text);
      } else {
        painter->setFont(cell.font);
        painter->setPen(pal.textMuted);
        painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("—"));
      }
      painter->restore();
      return;
    }

    if (isStatusCol) {
      const int status = index.data(kV3StatusRole).toInt();
      const QRectF area = QRectF(cell.rect).adjusted(8, 0, -8, 0);
      const qreal cy = area.center().y();
      QFont f = cell.font;
      f.setPixelSize(12);

      if (status == 1) {  // Practicing: 6px solid accent dot
        painter->setPen(Qt::NoPen);
        painter->setBrush(pal.accent);
        painter->drawEllipse(QPointF(area.left() + 4.0, cy), 3.0, 3.0);
        f.setWeight(QFont::Medium);
        painter->setFont(f);
        painter->setPen(lowSample ? pal.textMuted : pal.text);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else if (status == 2) {  // Retest / Resting: 6px muted hollow ring
        painter->setPen(QPen(pal.textMuted, 1.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(QPointF(area.left() + 4.0, cy), 3.0, 3.0);
        f.setWeight(QFont::Normal);
        painter->setFont(f);
        painter->setPen(lowSample ? pal.textMuted : pal.text2);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else if (status == 3) {  // Mastered: green checkmark
        QPainterPath check;
        const qreal cx = area.left() + 4.5;
        check.moveTo(cx - 3.5, cy + 0.2);
        check.lineTo(cx - 1.0, cy + 2.8);
        check.lineTo(cx + 3.8, cy - 2.6);
        painter->setPen(QPen(pal.ok, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(check);
        f.setWeight(QFont::Medium);
        painter->setFont(f);
        painter->setPen(lowSample ? pal.textMuted : pal.ok);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else if (status == 4) {  // Practiced before: muted dot
        painter->setPen(Qt::NoPen);
        painter->setBrush(pal.textMuted);
        painter->drawEllipse(QPointF(area.left() + 4.0, cy), 2.5, 2.5);
        f.setWeight(QFont::Normal);
        painter->setFont(f);
        painter->setPen(pal.textMuted);
        painter->drawText(area.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
      } else {
        painter->setFont(f);
        painter->setPen(pal.textMuted);
        painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, text);
      }
      painter->restore();
      return;
    }

    // Inline bar cells (Cols 3, 4, 5)
    const QRectF area = QRectF(cell.rect).adjusted(7, 0, -7, 0);
    painter->setFont(cell.font);
    const int textWidth = index.data(kBarTextWidthRole).toInt();
    const double barWidth = std::min<double>(kBarWidth, area.width() - textWidth - 6);
    if (barWidth >= 12) {
      drawBar(*painter,
              QRectF(area.left(), area.center().y() - tokens::kBarHeight / 2.0, barWidth, tokens::kBarHeight),
              std::max(0.0, fraction.toDouble()));
    }
    painter->setPen(lowSample ? pal.textMuted : pal.text);
    painter->drawText(area, Qt::AlignRight | Qt::AlignVCenter, text);
    painter->restore();
  }

 private:
  static constexpr int kBarWidth = 48;
};

class NumericTableItem final : public QTableWidgetItem {
 public:
  NumericTableItem(const QString& displayText, double sortVal, bool isNull = false)
      : QTableWidgetItem(displayText) {
    setData(kSortValueRole, sortVal);
    setData(kSortNullRole, isNull);
    setData(kSortTextRole, false);
  }

  static NumericTableItem* makeText(const QString& displayText, const QString& sortKey = {}) {
    auto* item = new NumericTableItem(displayText, 0.0, false);
    item->setData(kSortValueRole, sortKey.isEmpty() ? displayText : sortKey);
    item->setData(kSortTextRole, true);
    return item;
  }

  bool operator<(const QTableWidgetItem& other) const override {
    const bool desc = tableWidget() && tableWidget()->horizontalHeader() &&
                      tableWidget()->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder;
    const bool myNull = data(kSortNullRole).toBool();
    const bool otherNull = other.data(kSortNullRole).toBool();
    if (myNull && otherNull) {
      return false;
    }
    if (myNull) {
      return desc;
    }
    if (otherNull) {
      return !desc;
    }
    if (data(kSortTextRole).toBool()) {
      return data(kSortValueRole).toString() < other.data(kSortValueRole).toString();
    }
    return data(kSortValueRole).toDouble() < other.data(kSortValueRole).toDouble();
  }
};

class FocusTableDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    if (option->rect.width() < option->fontMetrics.horizontalAdvance(option->text) + 20) {
      const auto compact = index.data(kCompactTextRole);
      if (compact.isValid()) option->text = compact.toString();
    }
  }

  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    const QVariant fraction = index.data(kBarFractionRole);
    if (!fraction.isValid() && index.column() != kFocusColumn) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }
    QStyleOptionViewItem cell(option);
    initStyleOption(&cell, index);
    const QString text = cell.text;
    cell.text.clear();
    const auto& pal = ThemeManager::instance().palette();
    painter->save();
    const QStyle* style = cell.widget ? cell.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, cell.widget);
    painter->setClipRect(cell.rect, Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(cell.rect).adjusted(7, 0, -7, 0);
    if (index.column() == kFocusColumn) {
      const bool active = index.data(kSortValueRole).toBool();
      const QRectF chip(area.left() - 2, area.center().y() - 11, std::min(66.0, area.width() + 4), 22);
      painter->setPen(Qt::NoPen);
      painter->setBrush(active ? pal.accent : pal.pill);
      painter->drawRoundedRect(chip, tokens::kChipRadius, tokens::kChipRadius);
      cell.font.setWeight(QFont::DemiBold);
      cell.font.setPixelSize(12);
      painter->setFont(cell.font);
      painter->setPen(active ? pal.accentInk : pal.text2);
      painter->drawText(chip, Qt::AlignCenter, text);
    } else {
      painter->setFont(cell.font);
      const int textWidth = index.data(kBarTextWidthRole).toInt();
      const double barWidth = std::min<double>(kBarWidth, area.width() - textWidth - 6);
      if (barWidth >= 12) {
        drawBar(*painter, QRectF(area.left(), area.center().y() - tokens::kBarHeight / 2.0,
                                 barWidth, tokens::kBarHeight), fraction.toDouble());
      }
      painter->setPen(pal.text);
      painter->drawText(area, Qt::AlignRight | Qt::AlignVCenter, text);
    }
    painter->restore();
  }

 private:
  static constexpr int kBarWidth = 52;
};

void fitFocusColumns(QTableWidget* table, bool letters) {
  if (table->columnCount() != 9) return;
  const int width = table->contentsRect().width();
  const bool compact = width < 940;
  const auto sizes = letters ? std::array{51, 48, 93, 69, 86, 72, 86, 77, 66}
                             : std::array{52, 78, 46, 92, 65, 82, 84, 76, 66};
  const QStringList brief = letters
      ? QStringList{L("Key", "字母"), L("N", "次数"), L("Time", "词内耗时"), L("Diff.", "差值"), L("Errors", "出错率"),
                    L("Start", "词首"), L("s/1k", "秒/千词"), L("Trend", "趋势"), L("Pin", "专练")}
      : QStringList{L("Pair", "组合"), L("Type", "类型"), L("N", "次数"), L("Time", "耗时"), L("Diff.", "差值"),
                    L("Errors", "出错率"), L("s/1k", "秒/千词"), L("Trend", "趋势"), L("Pin", "专练")};
  const int extra = std::max(0, width - 650) / 9;
  for (int column = 0; column < table->columnCount(); ++column) {
    auto* header = table->horizontalHeaderItem(column);
    if (!header) return;
    if (header->toolTip().isEmpty()) header->setToolTip(header->text());
    header->setText(compact ? brief[column] : header->toolTip());
    table->setColumnWidth(column, sizes[static_cast<size_t>(column)] + extra);
  }
}

void setBarFractions(QTableWidget* table, std::initializer_list<int> columns) {
  for (const int column : columns) {
    double maximum = 0.0;
    int textWidth = 0;
    const auto metrics = table->fontMetrics();
    for (int row = 0; row < table->rowCount(); ++row) {
      const auto* item = table->item(row, column);
      if (!item || item->data(kSortNullRole).toBool()) continue;
      maximum = std::max(maximum, std::max(0.0, item->data(kSortValueRole).toDouble()));
      textWidth = std::max(textWidth, metrics.horizontalAdvance(item->text()));
    }
    for (int row = 0; row < table->rowCount(); ++row) {
      auto* item = table->item(row, column);
      if (!item || item->data(kSortNullRole).toBool()) continue;
      const double value = item->data(kSortValueRole).toDouble();
      item->setData(kBarTextWidthRole, textWidth);
      item->setData(kBarFractionRole, (maximum > 0.0 && value > 0.0) ? (value / maximum) : 0.0);
    }
  }
}

void fitV3WeaknessColumns(QTableWidget* table, bool isShiftSub) {
  if (!table || table->columnCount() != 8) return;
  const int width = table->contentsRect().width();
  const std::array<int, 8> baseSizes = {112, 62, 84, 118, 108, 114, 112, 82};
  int visibleCount = 0;
  int baseSum = 0;
  for (int c = 0; c < 8; ++c) {
    if (isShiftSub && c == kV3FocusColumn) continue;
    ++visibleCount;
    baseSum += baseSizes[static_cast<std::size_t>(c)];
  }
  const int extra = visibleCount > 0 ? std::max(0, width - baseSum) / visibleCount : 0;
  for (int c = 0; c < 8; ++c) {
    if (isShiftSub && c == kV3FocusColumn) continue;
    table->setColumnWidth(c, baseSizes[static_cast<std::size_t>(c)] + extra);
  }
}

void updateFocusCells(QTableWidget* table, const std::unordered_set<std::string>& manual) {
  const bool sorting = table->isSortingEnabled() && table->horizontalHeader()->sortIndicatorSection() == kFocusColumn;
  if (sorting) table->setSortingEnabled(false);
  for (int row = 0; row < table->rowCount(); ++row) {
    const QString key = table->item(row, 0)->data(kKeyIdRole).toString();
    const bool pinned = manual.contains(key.toStdString());
    const auto* previous = table->item(row, kFocusColumn);
    if (previous && previous->data(kSortValueRole).toBool() == pinned) continue;
    auto* item = new NumericTableItem(pinned ? L("Pinned ×", "已选 ×") : L("+ Pin", "+ 专练"), pinned ? 1.0 : 0.0);
    item->setToolTip((pinned ? L("Unpin %1", "取消专练 %1") : L("Pin %1", "专练 %1")).arg(key));
    table->setItem(row, kFocusColumn, item);
  }
  if (sorting) table->setSortingEnabled(true);
}

QString htmlEsc(const QString& s) {
  return s.toHtmlEscaped();
}

QString fmtPct(double r) {
  return QStringLiteral("%1%").arg(r * 100.0, 0, 'f', 1);
}

QString fmtSignedMs(double ms) {
  const double r = std::round(ms);
  return QStringLiteral("%1%2 ms").arg(r >= 0.0 ? QStringLiteral("+") : QStringLiteral("−"))
      .arg(static_cast<int>(std::abs(r)));
}

QString fmtDuration(int64_t totalMs) {
  const int mins = static_cast<int>(std::round(static_cast<double>(totalMs) / 60000.0));
  if (mins >= 60) {
    return L("%1 h %2 min", "%1 小时 %2 分").arg(mins / 60).arg(mins % 60);
  }
  if (mins >= 1) {
    return L("%1 min", "%1 分钟").arg(mins);
  }
  return L("%1 s", "%1 秒").arg(std::round(static_cast<double>(totalMs) / 1000.0), 0, 'f', 0);
}

QString focusStatePillHtml(core::FocusState st, const ThemePalette& pal) {
  switch (st) {
    case core::FocusState::Active:
      return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>%2</span>")
          .arg(pal.accent.name(), L("Practicing", "练习中"));
    case core::FocusState::Done:
      return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>&#10003;&nbsp;%2</span>")
          .arg(pal.ok.name(), L("Mastered", "已攻克"));
    case core::FocusState::Rest:
      return QStringLiteral("<span style='color:%1;font-size:11px;font-weight:600;'>%2</span>")
          .arg(pal.text2.name(), L("Retest", "待复测"));
    case core::FocusState::Past:
      break;
  }
  return QStringLiteral("<span style='color:%1;font-size:11px;'>%2</span>")
      .arg(pal.textMuted.name(), L("Past", "以前练过"));
}

core::FocusState capsuleFocusState(const core::FocusCapsuleVM& cap) {
  if (cap.flags.stale) return core::FocusState::Past;
  if (cap.flags.resting) return core::FocusState::Rest;
  switch (cap.phase) {
    case core::Phase::Active:
    case core::Phase::Relapsed:
      return core::FocusState::Active;
    case core::Phase::Done:
      return core::FocusState::Done;
    case core::Phase::PendingVerify:
    case core::Phase::ReviewDue:
      return core::FocusState::Rest;
  }
  return core::FocusState::Past;
}

bool sessionMatchesSchemeFilter(v3::Track tr, const std::string& scopeScheme, const core::SessionRecord& s) {
  if ((tr != v3::Track::ZhShuangpin && tr != v3::Track::Code) || scopeScheme.empty()) return true;
  const auto sc = v3::parseSchemeId(s.schemeId);
  return sc && v3::isValidTrackScheme(tr, *sc) && v3::toString(*sc) == scopeScheme;
}

// Compact wrapping flow layout for clickable focus progress keycap chips.
class ChipFlowLayout final : public QLayout {
 public:
  explicit ChipFlowLayout(QWidget* parent = nullptr, int hSpace = 6, int vSpace = 6)
      : QLayout(parent), hSpace_(hSpace), vSpace_(vSpace) {
    setContentsMargins(0, 0, 0, 0);
  }
  ~ChipFlowLayout() override {
    while (QLayoutItem* item = takeAt(0)) delete item;
  }

  void addItem(QLayoutItem* item) override { items_.push_back(item); }
  int count() const override { return static_cast<int>(items_.size()); }
  QLayoutItem* itemAt(int index) const override {
    return (index >= 0 && index < count()) ? items_[static_cast<std::size_t>(index)] : nullptr;
  }
  QLayoutItem* takeAt(int index) override {
    if (index < 0 || index >= count()) return nullptr;
    auto it = items_.begin() + index;
    QLayoutItem* item = *it;
    items_.erase(it);
    return item;
  }
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
  void setGeometry(const QRect& rect) override {
    QLayout::setGeometry(rect);
    doLayout(rect, false);
  }
  QSize sizeHint() const override { return minimumSize(); }
  QSize minimumSize() const override {
    QSize sz;
    for (QLayoutItem* item : items_) sz = sz.expandedTo(item->minimumSize());
    const QMargins m = contentsMargins();
    sz += QSize(m.left() + m.right(), m.top() + m.bottom());
    return sz;
  }

 private:
  int doLayout(const QRect& rect, bool testOnly) const {
    const QMargins m = contentsMargins();
    const QRect eff = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = eff.x();
    int y = eff.y();
    int lineH = 0;
    for (QLayoutItem* item : items_) {
      const QSize hint = item->sizeHint();
      int nextX = x + hint.width() + hSpace_;
      if (nextX - hSpace_ > eff.right() + 1 && lineH > 0) {
        x = eff.x();
        y += lineH + vSpace_;
        nextX = x + hint.width() + hSpace_;
        lineH = 0;
      }
      if (!testOnly) item->setGeometry(QRect(QPoint(x, y), hint));
      x = nextX;
      lineH = std::max(lineH, hint.height());
    }
    return y + lineH - rect.y() + m.bottom();
  }

  std::vector<QLayoutItem*> items_;
  int hSpace_ = 6;
  int vSpace_ = 6;
};

struct FocusProgressEntry {
  QString key;
  QString label;
  QString deltaText;
  core::FocusState state = core::FocusState::Past;
};

class FocusKeyChipWidget final : public QWidget {
 public:
  FocusKeyChipWidget(const QString& keyText, const QString& deltaText, core::FocusState /*state*/,
                     std::function<void()> onClick, QWidget* parent = nullptr)
      : QWidget(parent),
        keyText_(keyText),
        deltaText_(deltaText),
        onClick_(std::move(onClick)) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setMouseTracking(true);
    setFixedHeight(22);
    recalcWidth();
  }

  QSize sizeHint() const override { return QSize(widthHint_, 22); }
  QSize minimumSizeHint() const override { return sizeHint(); }

 protected:
  void enterEvent(QEnterEvent* event) override {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
  }
  void leaveEvent(QEvent* event) override {
    hovered_ = false;
    pressed_ = false;
    update();
    QWidget::leaveEvent(event);
  }
  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      pressed_ = true;
      update();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }
  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton && pressed_) {
      pressed_ = false;
      const bool inside = rect().contains(event->pos());
      update();
      if (inside && onClick_) onClick_();
      event->accept();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

  void paintEvent(QPaintEvent* /*event*/) override {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (hovered_ || pressed_) {
      p.setPen(Qt::NoPen);
      p.setBrush(pressed_ ? pal.pill : pal.surfaceAlt);
      p.drawRoundedRect(QRectF(rect()), 4.0, 4.0);
    }

    const QFont kf = ThemeManager::monoFont(12, QFont::Bold);
    const QFontMetricsF kfm(kf);
    const qreal kw = kfm.horizontalAdvance(keyText_);

    p.setFont(kf);
    p.setPen(pal.text);
    p.drawText(QRectF(4.0, 0.0, kw + 2.0, height()), Qt::AlignLeft | Qt::AlignVCenter, keyText_);

    if (!deltaText_.isEmpty()) {
      QFont df = font();
      df.setPixelSize(11);
      df.setWeight(QFont::Normal);
      p.setFont(df);
      p.setPen(pal.textMuted);
      const qreal dx = 4.0 + kw + 4.0;
      p.drawText(QRectF(dx, 0.0, width() - dx - 4.0, height()), Qt::AlignLeft | Qt::AlignVCenter, deltaText_);
    }
  }

 private:
  void recalcWidth() {
    const QFont kf = ThemeManager::monoFont(12, QFont::Bold);
    QFont df = font();
    df.setPixelSize(11);
    const int kw = static_cast<int>(std::ceil(QFontMetricsF(kf).horizontalAdvance(keyText_)));
    const int dw = deltaText_.isEmpty() ? 0 : static_cast<int>(std::ceil(QFontMetricsF(df).horizontalAdvance(deltaText_)));
    widthHint_ = 4 + kw + (dw > 0 ? 4 + dw : 0) + 5;
    setFixedWidth(widthHint_);
  }

  QString keyText_;
  QString deltaText_;
  std::function<void()> onClick_;
  int widthHint_ = 52;
  bool hovered_ = false;
  bool pressed_ = false;
};

}  // namespace

class FocusProgressGroupWidget final : public QWidget {
 public:
  explicit FocusProgressGroupWidget(QWidget* parent = nullptr) : QWidget(parent) {
    root_ = new QVBoxLayout(this);
    root_->setContentsMargins(0, 0, 0, 0);
    root_->setSpacing(6);
  }

  void setEntries(const QString& title,
                  const std::vector<FocusProgressEntry>& entries,
                  const std::function<void(const QString&)>& onOpen) {
    while (QLayoutItem* item = root_->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->setParent(nullptr);
        w->deleteLater();
      }
      delete item;
    }

    const auto& pal = ThemeManager::instance().palette();
    auto* hdr = new QLabel(title, this);
    hdr->setStyleSheet(
        QStringLiteral("QLabel { color: %1; font-size: 12.5px; font-weight: 600; padding-bottom: 2px; background: transparent; }")
            .arg(pal.text.name()));
    root_->addWidget(hdr);

    const core::FocusState order[] = {
        core::FocusState::Active, core::FocusState::Done, core::FocusState::Rest, core::FocusState::Past};
    constexpr std::size_t kMaxChipsPerRow = 6;
    int addedRows = 0;

    for (auto st : order) {
      std::vector<FocusProgressEntry> items;
      for (const auto& entry : entries) {
        if (entry.state == st) items.push_back(entry);
      }
      if (items.empty()) continue;

      if (addedRows > 0) {
        auto* div = new QFrame(this);
        div->setFrameShape(QFrame::HLine);
        div->setFixedHeight(1);
        div->setStyleSheet(QStringLiteral("QFrame { background: %1; border: none; }").arg(pal.hair.name()));
        root_->addWidget(div);
      }

      auto* rowWidget = new QWidget(this);
      auto* rowLay = new QHBoxLayout(rowWidget);
      rowLay->setContentsMargins(0, 2, 0, 2);
      rowLay->setSpacing(10);

      QString pillText;
      QString pillBgCss = QStringLiteral("transparent");
      QColor pillFg = pal.textMuted;
      int pillWeight = 600;
      switch (st) {
        case core::FocusState::Active:
          pillText = L("Practicing", "练习中");
          pillBgCss = ThemeManager::blendOver(pal.accentSoft, pal.surface).name();
          pillFg = pal.accent;
          break;
        case core::FocusState::Done:
          pillText = L("Mastered", "已攻克");
          pillBgCss = ThemeManager::blendOver(pal.okSoft, pal.surface).name();
          pillFg = pal.ok;
          break;
        case core::FocusState::Rest:
          pillText = L("Retest", "待复测");
          pillBgCss = pal.pill.name();
          pillFg = pal.text2;
          break;
        case core::FocusState::Past:
          pillText = L("Past", "以前练过");
          pillBgCss = QStringLiteral("transparent");
          pillFg = pal.textMuted;
          pillWeight = 500;
          break;
      }

      const int badgeW = I18n::instance().isChinese() ? 60 : 72;
      auto* pillHost = new QWidget(rowWidget);
      pillHost->setFixedWidth(badgeW + 4);
      auto* pillHostLay = new QVBoxLayout(pillHost);
      pillHostLay->setContentsMargins(0, 1, 0, 0);
      pillHostLay->setSpacing(0);
      auto* pillLbl = new QLabel(pillText, pillHost);
      pillLbl->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
      pillLbl->setFixedSize(badgeW, 20);
      pillLbl->setStyleSheet(
          QStringLiteral("QLabel { background: %1; color: %2; border: none; border-radius: 4px; "
                         "padding: 0px 6px; font-size: 11px; font-weight: %3; }")
              .arg(pillBgCss, pillFg.name())
              .arg(pillWeight));
      pillHostLay->addWidget(pillLbl, 0, Qt::AlignLeft | Qt::AlignTop);
      pillHostLay->addStretch(1);
      rowLay->addWidget(pillHost, 0, Qt::AlignTop);

      auto* chipsHost = new QWidget(rowWidget);
      auto* flow = new ChipFlowLayout(chipsHost, 8, 4);
      const std::size_t shown = std::min(kMaxChipsPerRow, items.size());
      for (std::size_t i = 0; i < shown; ++i) {
        const auto& item = items[i];
        const QString keyCopy = item.key;
        auto* chip = new FocusKeyChipWidget(
            item.label, item.deltaText, st,
            [onOpen, keyCopy]() {
              if (onOpen) onOpen(keyCopy);
            },
            chipsHost);
        flow->addWidget(chip);
      }
      if (items.size() > kMaxChipsPerRow) {
        auto* more = new QLabel(QStringLiteral("+%1").arg(items.size() - kMaxChipsPerRow), chipsHost);
        more->setFixedHeight(22);
        more->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        more->setStyleSheet(
            QStringLiteral("QLabel { color: %1; font-size: 11px; padding: 0px 4px; background: transparent; }")
                .arg(pal.textMuted.name()));
        QStringList allTip;
        allTip.reserve(static_cast<qsizetype>(items.size()));
        for (const auto& item : items) {
          allTip << (item.deltaText.isEmpty() ? item.label : QStringLiteral("%1 %2").arg(item.label, item.deltaText));
        }
        more->setToolTip(allTip.join(L(", ", "、")));
        flow->addWidget(more);
      }
      rowLay->addWidget(chipsHost, 1);
      root_->addWidget(rowWidget);
      ++addedRows;
    }

    if (addedRows == 0) {
      auto* empty = new QLabel(L("No focus practiced in this scope yet", "当前维度还没有练习过重点"), this);
      empty->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 12px; padding: 2px 0; background: transparent; }")
                               .arg(pal.textMuted.name()));
      root_->addWidget(empty);
    }
    root_->addStretch(1);
  }

 private:
  QVBoxLayout* root_ = nullptr;
};

namespace {

int tabNameToIndex(const std::string& name) {
  if (name == "overview") return 0;
  if (name == "trend") return 1;
  if (name == "weakness" || name == "letters" || name == "bigrams") return 2;
  if (name == "errors") return 3;
  if (name == "records") return 4;
  return 0;
}

std::string tabIndexToName(int idx) {
  switch (idx) {
    case 0: return "overview";
    case 1: return "trend";
    case 2: return "weakness";
    case 3: return "errors";
    case 4: return "records";
    default: return "overview";
  }
}

QString trendText(double change) {
  if (change == 0.0) return {};
  return (change < 0 ? L("%1% faster", "快了 %1%") : L("%1% slower", "慢了 %1%"))
      .arg(std::round(std::abs(change) * 100.0), 0, 'f', 0);
}

QTableWidgetItem* trendItem(const LatencyTrend& trend) {
  const double change = trend.change;
  if (change == 0.0) return new NumericTableItem(QStringLiteral("—"), 0, true);
  auto* item = new NumericTableItem(trendText(change), change);
  item->setToolTip(item->text() + QStringLiteral(" · ") + fmtSignedMs(trend.deltaMs));
  item->setData(kCompactTextRole, QStringLiteral("%1 %2%").arg(change < 0 ? QStringLiteral("↑") : QStringLiteral("↓"))
                                     .arg(std::round(std::abs(change) * 100.0), 0, 'f', 0));
  return item;
}

QTableWidgetItem* categoryItem(core::BigramCategory category) {
  auto* item = NumericTableItem::makeText(fmt::category(category));
  item->setToolTip(item->text());
  switch (category) {
    case core::BigramCategory::SameKey: item->setData(kCompactTextRole, L("Repeat", "同键")); break;
    case core::BigramCategory::SameFinger: item->setData(kCompactTextRole, L("SFB", "同指")); break;
    case core::BigramCategory::SameHand: item->setData(kCompactTextRole, L("One hand", "同手")); break;
    case core::BigramCategory::Alternate: item->setData(kCompactTextRole, L("Alt.", "交替")); break;
  }
  return item;
}

std::map<std::string, LatencyTrend> computeTrendMap(const std::vector<core::SessionRecord>& filtered,
                                                    bool isLetter) {
  std::map<std::string, LatencyTrend> out;
  const auto eligible = [](const auto& s) { return core::trainingPolicy(s).contributesImpact; };
  const auto count = std::count_if(filtered.begin(), filtered.end(), eligible);
  if (count < 8) return out;
  std::vector<core::SessionRecord> earlier, recent;
  const auto split = static_cast<size_t>(count - 5);
  earlier.reserve(split);
  recent.reserve(5);
  for (const auto& s : filtered) {
    if (eligible(s)) (earlier.size() < split ? earlier : recent).push_back(s);
  }
  const auto aggA = core::MetricsEngine::aggregate(earlier);
  const auto aggB = core::MetricsEngine::aggregate(recent);

  if (isLetter) {
    for (const auto& [ch, y] : aggB.letters) {
      auto it = aggA.letters.find(ch);
      if (it == aggA.letters.end()) continue;
      const auto& x = it->second;
      if (x.latN < 8 || y.latN < 5) continue;
      const double meanA = x.latSum / x.latN;
      const double meanB = y.latSum / y.latN;
      if (!(meanA > 0.0) || !std::isfinite(meanA) || !std::isfinite(meanB)) continue;
      const double d = meanB / meanA - 1.0;
      if (!std::isfinite(d)) continue;
      if (std::abs(d) >= 0.05) {
        out[std::string(1, ch)] = {d, meanB - meanA};
      }
    }
  } else {
    for (const auto& [bk, y] : aggB.bigrams) {
      auto it = aggA.bigrams.find(bk);
      if (it == aggA.bigrams.end()) continue;
      const auto& x = it->second;
      if (x.latN < 8 || y.latN < 5) continue;
      const double meanA = x.latSum / x.latN;
      const double meanB = y.latSum / y.latN;
      if (!(meanA > 0.0) || !std::isfinite(meanA) || !std::isfinite(meanB)) continue;
      const double d = meanB / meanA - 1.0;
      if (!std::isfinite(d)) continue;
      if (std::abs(d) >= 0.05) {
        out[bk] = {d, meanB - meanA};
      }
    }
  }
  return out;
}

// Automatic focus the next round would use (empty during cold start or with no candidates).
std::vector<std::string> nextRoundAutoFocus(core::Mode mode, const std::vector<core::SessionRecord>& sessions,
                                                   const core::ImpactModel& impact, core::HistoryCache* cache) {
  const auto normal = std::count_if(sessions.begin(), sessions.end(),
                                    [](const auto& s) { return core::trainingPolicy(s).contributesColdStart; });
  if (normal < core::kColdSessions) return {};
  return core::AdaptiveEngine::selectAutoFocus(mode, sessions, impact, cache);
}

// Flags the `n` highest-impact points (impact > 0) so the plot can label them.
void markTopImpact(std::vector<ScatterDatum>& data, std::size_t n) {
  std::vector<std::size_t> order(data.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&data](std::size_t a, std::size_t b) { return data[a].impactSec > data[b].impactSec; });
  for (std::size_t i = 0; i < std::min(n, order.size()); ++i) {
    if (data[order[i]].impactSec > 0.0) data[order[i]].isTopImpact = true;
  }
}

// Laid-out header height when available (minimumSizeHint() can overshoot by a line).
int headerHeightOf(const QHeaderView* hh) {
  if (hh == nullptr || hh->isHidden()) return 0;
  if (hh->isVisible() && hh->height() > 0) return hh->height();
  return std::max(hh->minimumHeight(), hh->sizeHint().height());
}

QStackedWidget* makeFocusStack(QWidget* header) {
  auto* stack = new QStackedWidget(header);
  stack->setFixedHeight(tokens::kScatterHeaderHeight);
  stack->setFixedWidth(352);
  auto* autoLabel = new QLabel(stack);
  autoLabel->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
  autoLabel->setProperty("role", QStringLiteral("muted"));
  stack->addWidget(autoLabel);
  auto* pins = new QWidget(stack);
  auto* layout = new QHBoxLayout(pins);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(5);
  layout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  stack->addWidget(pins);
  return stack;
}

void configureDataTable(QTableView* tbl) {
  tbl->setProperty("innerTable", true);
  tbl->setEditTriggers(QAbstractItemView::NoEditTriggers);
  tbl->setSelectionBehavior(QAbstractItemView::SelectRows);
  tbl->setSelectionMode(QAbstractItemView::SingleSelection);
  tbl->setAlternatingRowColors(true);
  tbl->verticalHeader()->setVisible(false);
  tbl->horizontalHeader()->setStretchLastSection(true);
  tbl->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  tbl->horizontalHeader()->setHighlightSections(false);
  tbl->setShowGrid(false);
}

// Tables inside a scroll page expand to their full content height: no inner vertical scroll bar.
void configureExpandedTable(QTableWidget* tbl) {
  tbl->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  tbl->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  tbl->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  tbl->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
}

} // namespace

StatsView::StatsView(QWidget* parent) : QWidget(parent) {
  tabDirty_.fill(true);
  setupUi();
  // Theme switches only restyle colour-bearing rich text from cached results; charts repaint
  // themselves and keep their zoom / pinned state.
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &StatsView::restyleForTheme);
  connect(&I18n::instance(), &I18n::languageChanged, this, &StatsView::retranslateUi);
  retranslateUi();
  restyleForTheme();
}

void StatsView::setDemoMode(bool demo) {
  if (demoMode_ != demo) resetRecordScroll_ = true;
  demoMode_ = demo;
}

void StatsView::setWordBanks(const std::vector<core::WordBankRecord>& banks) {
  wordBanks_ = banks;
  syncScopeCombos();
}

void StatsView::retranslateUi() {
  const core::StatsRange ranges[] = {core::StatsRange::All, core::StatsRange::Today, core::StatsRange::Last7Days,
                                     core::StatsRange::Last30Days, core::StatsRange::Last10Sessions,
                                     core::StatsRange::Last30Sessions};
  for (int i = 0; i < rangeCombo_->count() && i < 6; ++i) rangeCombo_->setItemText(i, fmt::statsRange(ranges[i]));
  rangeCombo_->setItemText(0, L("All time", "全部时间"));
  rangeCombo_->setToolTip(L("Time range", "时间范围"));
  syncScopeCombos();
  syncSourceCombos();
  if (sandboxBadge_) {
    sandboxBadge_->setText(T("sandbox.view"));
    sandboxBadge_->setToolTip(L("Viewing an isolated sandbox deck", "当前正在查看沙盒隔离词库的统计"));
  }
  resetFilterBtn_->setText(L("Reset", "重置"));
  resetFilterBtn_->setToolTip(L("Reset all scope filters", "恢复默认统计范围"));
  filterCountLabel_->setToolTip(L("Rounds matching the filters", "符合筛选条件的组数"));

  const char* tabKeys[] = {"stats.tab.overview", "stats.tab.trend", "stats.tab.weakness",
                           "stats.tab.errors", "stats.tab.records"};
  for (int i = 0; i < statsNav_->count() && i < kTabCount; ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      item->setText(T(tabKeys[i]));
      item->setToolTip(QStringLiteral("%1  (Ctrl+Shift+%2)").arg(T(tabKeys[i])).arg(i + 1));
    }
  }
  updateNavHint();
  syncNavFonts();
  updateWeaknessSubTabs();
  if (weaknessLimitedBadge_) {
    weaknessLimitedBadge_->setText(T("stats.limited_coverage"));
    weaknessLimitedBadge_->setToolTip(L("Current deck has limited coverage for some focus units",
                                        "当前词库样本覆盖受限，部分弱点维度可能缺少例词"));
  }
  if (crossTrackTitle_) crossTrackTitle_->setText(L("Cross-track summary", "跨轨道汇总"));
  if (zhPhoneticTitle_) zhPhoneticTitle_->setText(L("Chinese Phonetic Confusions", "中文音系混淆诊断"));
  if (spTransferTitle_) spTransferTitle_->setText(L("Shuangpin Cross-Scheme Transfer", "双拼跨方案迁移干扰"));

  trendMetricGroup_->button(0)->setText(QStringLiteral("WPM"));
  trendMetricGroup_->button(0)->setToolTip(
      L("Words per minute (5 chars = 1 word)", "每分钟词数（5 个字符 = 1 词）"));
  trendMetricGroup_->button(1)->setText(L("Accuracy", "准确率"));
  trendMetricGroup_->button(1)->setToolTip(
      L("First-try correct keystroke rate", "首次即按对的击键比例"));
  trendMetricGroup_->button(2)->setText(L("Rhythm", "节奏"));
  trendMetricGroup_->button(2)->setToolTip(
      L("Keystroke interval spread (IQR); lower is steadier", "击键间隔离散度（IQR），越低越稳"));
  trendMetricGroup_->button(3)->setText(L("Word start", "词首"));
  trendMetricGroup_->button(3)->setToolTip(
      L("Extra pause before each word's first letter vs in-word letters", "词首字母比词内字母多停顿的时间（ms）"));
  trendBasisGroup_->button(0)->setText(L("Full", "全组"));
  trendBasisGroup_->button(1)->setText(L("Probe", "随机词"));
  trendBasisGroup_->button(0)->parentWidget()->setToolTip(L("Full Session: every character of the round.\nProbe Only: just the random common words mixed "
                                 "into focused rounds — a fairer view of real progress (WPM / accuracy only).",
                                 "整组：整组所有字符\n探针：只算重点组里随机常用词部分，更能反映真实进步（仅影响 WPM / 准确率）"));
  trendResetZoomBtn_->setText(L("Reset zoom", "重置缩放"));
  updateTrendHint();

  letterMapTitle_->setText(L("Letter map", "字母分布"));
  letterTableTitle_->setText(L("All letters", "全部字母"));
  bigramMapTitle_->setText(L("Bigram map", "组合分布"));
  bigramMapTitle_->setToolTip(L("Top 40 by impact and pinned bigrams", "按影响取前 40 项及手动专练组合"));
  bigramTableTitle_->setText(L("Bigram details", "组合明细"));
  minBigramLabel_->setText(L("Samples ≥", "样本 ≥"));
  minBigramNSpin_->setSuffix(I18n::instance().isChinese() ? QStringLiteral(" 次") : QStringLiteral("×"));
  minBigramNSpin_->setToolTip(L("Only bigrams typed at least this many times", "只显示样本数不少于此值的组合"));
  if (v3HideLowSampleCheck_) {
    v3HideLowSampleCheck_->setText(L("Hide low samples (<5)", "隐藏样本不足 (<5)"));
    v3HideLowSampleCheck_->setToolTip(L("Hide items with fewer than 5 samples", "隐藏样本数少于 5 次的诊断项"));
  }
  if (v3ShiftNoticeLabel_) {
    v3ShiftNoticeLabel_->setText(
        L("Shift diagnostics show left/right and same-hand posture only — click a frequent symbol below to focus.",
          "移位诊断仅用于观察左右手与同手 Shift 手法，请点击下方高频符号加入专练"));
  }

  errorKindsTitle_->setText(L("Error types", "错误类型"));
  matrixTitle_->setText(L("Confusion matrix (rows = expected top 12 · columns = typed top 10 + other)",
                          "错键矩阵（行 = 应打 Top 12 · 列 = 实打 Top 10 + 其他）"));
  matrixCornerLabel_->setText(L("typed →\nexpected ↓", "实打 →\n应打 ↓"));
  matrixCornerLabel_->setToolTip(L("Rows = key you meant · columns = key you hit", "行 = 应该打的键，列 = 实际按下的键"));
  pairsTitle_->setText(L("Most common confusions", "最常见混淆对"));
  recordReplayBtn_->setText(L("Replay", "回放"));
  recordDrillBtn_->setText(L("Drill misses", "错词短训"));
  recordDeleteBtn_->setText(L("Delete…", "删除…"));
  recordDeleteBtn_->setToolTip(L("Delete the selected round (Delete)", "删除选中的记录（Delete）"));
  recordsHint_->setText(L("Double-click to replay · right-click for more", "双击回放 · 右键更多操作"));

  progressTitle_->setText(L("Progress", "进步对比"));
  focusTitle_->setText(L("Focus progress", "攻破进度"));
  bnLetterTitle_->setText(L("Letters to work on", "最该练的字母"));
  bnBigramTitle_->setText(L("Bigrams to work on", "最该练的组合"));
  errMixTitle_->setText(L("Error mix", "最近错误分布"));

  firstRunStartBtn_->setText(L("Start practicing", "开始练习"));
  firstRunDemoBtn_->setText(T("demo.try_sample"));
  firstRunDemoBtn_->setToolTip(L("Loads a synthetic two-week history in memory only — nothing is written to your data.",
                                 "在内存中载入两周的合成示例记录，不会写入你的本地数据。"));
  refitFilterControls();
  updateNavWidth();
  // Re-render every data-driven view from the cached snapshot (no recomputation of the filter).
  repopulateViews();
}

void StatsView::setCurrentTab(int index) {
  if (statsNav_ && index >= 0 && index < kTabCount) {
    selectTab(index, /*silent=*/false);
  }
}

int StatsView::currentTab() const {
  return statsNav_ ? std::max(0, statsNav_->currentRow()) : 0;
}

void StatsView::selectTab(int index, bool silent) {
  index = std::clamp(index, 0, kTabCount - 1);
  if (silent) {
    const QSignalBlocker block(statsNav_);
    statsNav_->setCurrentRow(index);
    pages_->setCurrentIndex(index);
    syncNavFonts();
    return;
  }
  // Non-silent: currentRowChanged switches the page, refreshes it lazily and persists the tab.
  if (statsNav_->currentRow() != index) {
    statsNav_->setCurrentRow(index);
  } else {
    pages_->setCurrentIndex(index);
    refreshTabIfDirty(index);
  }
}

void StatsView::syncNavFonts() {
  for (int i = 0; i < statsNav_->count(); ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      QFont f = statsNav_->font();
      f.setBold(i == statsNav_->currentRow());
      item->setFont(f);
    }
  }
  refreshNavIcons();
}

void StatsView::emitFilterChanges() {
  emit filterSettingsChanged(settings_.statsRange, QString::fromStdString(settings_.statsMode),
                             QString::fromStdString(settings_.statsTab), settings_.minBigramN);
  emit settingsChanged(settings_);
}

void StatsView::setupUi() {
  auto* outer = new QHBoxLayout(this);
  outer->setContentsMargins(14, 12, 16, 16);
  outer->setSpacing(0);

  rootStack_ = new QStackedWidget(this);
  outer->addWidget(rootStack_, 1);

  auto* pageHost = new QWidget(rootStack_);
  auto* body = new QHBoxLayout(pageHost);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(16);
  rootStack_->addWidget(pageHost);

  // Unified first-run page: no history at all -> no empty tabs, one clear next step.
  {
    auto* firstRun = new QWidget(rootStack_);
    auto* fl = new QVBoxLayout(firstRun);
    fl->setContentsMargins(40, 40, 40, 40);
    fl->setSpacing(12);
    fl->addStretch(2);
    firstRunTitle_ = new QLabel(firstRun);
    firstRunTitle_->setAlignment(Qt::AlignCenter);
    firstRunTitle_->setProperty("role", QStringLiteral("headline"));
    firstRunProgress_ = new QLabel(firstRun);
    firstRunProgress_->setAlignment(Qt::AlignCenter);
    firstRunProgress_->setTextFormat(Qt::PlainText);
    firstRunProgress_->setProperty("role", QStringLiteral("muted"));
    auto* firstRunBar = new CalibrationBarWidget(firstRun, 120);
    firstRunBar->setObjectName(QStringLiteral("firstRunCalibrationBar"));
    firstRunBar->setProperty("done", 0);
    firstRunBar->setProperty("total", core::kColdSessions);
    firstRunBody_ = new QLabel(firstRun);
    firstRunBody_->setAlignment(Qt::AlignCenter);
    firstRunBody_->setWordWrap(true);
    firstRunBody_->setFixedWidth(500);
    firstRunBody_->setProperty("role", QStringLiteral("muted"));
    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(12);
    firstRunStartBtn_ = new QPushButton(firstRun);
    firstRunStartBtn_->setProperty("variant", QStringLiteral("primary"));
    firstRunStartBtn_->setCursor(Qt::PointingHandCursor);
    firstRunDemoBtn_ = new QPushButton(firstRun);
    firstRunDemoBtn_->setCursor(Qt::PointingHandCursor);
    btnRow->addStretch(1);
    btnRow->addWidget(firstRunStartBtn_);
    btnRow->addWidget(firstRunDemoBtn_);
    btnRow->addStretch(1);
    for (QWidget* w : {static_cast<QWidget*>(firstRunTitle_), static_cast<QWidget*>(firstRunProgress_),
                       static_cast<QWidget*>(firstRunBody_),
                       static_cast<QWidget*>(firstRunStartBtn_), static_cast<QWidget*>(firstRunDemoBtn_)}) {
      repolishWidget(w);
    }
    fl->addWidget(firstRunTitle_);
    fl->addWidget(firstRunBar, 0, Qt::AlignHCenter);
    fl->addWidget(firstRunProgress_);
    fl->addWidget(firstRunBody_, 0, Qt::AlignHCenter);
    fl->addSpacing(6);
    fl->addLayout(btnRow);
    fl->addStretch(3);
    rootStack_->addWidget(firstRun);
    connect(firstRunStartBtn_, &QPushButton::clicked, this, &StatsView::startPracticeRequested);
    connect(firstRunDemoBtn_, &QPushButton::clicked, this, &StatsView::exploreDemoRequested);
  }

  // ---- Left: 6-item vertical navigation + faint Esc hint ----
  auto* navCol = new QVBoxLayout();
  navCol->setContentsMargins(0, 0, 0, 0);
  navCol->setSpacing(0);
  statsNav_ = new QListWidget(pageHost);
  statsNav_->setObjectName(QStringLiteral("statsNav"));
  statsNav_->setFrameShape(QFrame::NoFrame);
  statsNav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  statsNav_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  statsNav_->setSelectionMode(QAbstractItemView::SingleSelection);
  statsNav_->setUniformItemSizes(true);
  statsNav_->setIconSize(QSize(15, 15));
  statsNav_->setCursor(Qt::PointingHandCursor);
  for (int i = 0; i < kTabCount; ++i) {
    auto* item = new QListWidgetItem(statsNav_);
    item->setSizeHint(QSize(0, kNavItemH));
  }
  statsNav_->setFixedHeight(kTabCount * (kNavItemH + 2) + 4);
  navCol->addWidget(statsNav_);
  navCol->addStretch(1);
  navHint_ = new QWidget(pageHost);
  auto* nhLy = new QHBoxLayout(navHint_);
  nhLy->setContentsMargins(10, 0, 4, 2);
  nhLy->setSpacing(6);
  navHintKey_ = new QLabel(QStringLiteral("Esc"), navHint_);
  navHintKey_->setObjectName(QStringLiteral("navHintEscBadge"));
  navHintKey_->setAlignment(Qt::AlignCenter);
  navHintText_ = new QLabel(navHint_);
  navHintText_->setTextFormat(Qt::PlainText);
  nhLy->addWidget(navHintKey_);
  nhLy->addWidget(navHintText_, 1);
  navCol->addWidget(navHint_);
  body->addLayout(navCol);

  // ---- Right: one-line filter bar + page stack ----
  auto* right = new QVBoxLayout();
  right->setContentsMargins(0, 0, 0, 0);
  right->setSpacing(8);
  body->addLayout(right, 1);

  auto* filterBar = new QWidget(pageHost);
  filterBar->setFixedHeight(kFilterBarH);
  auto* filterRow = new QHBoxLayout(filterBar);
  filterRow->setContentsMargins(0, 0, kPageGutter, 0);
  filterRow->setSpacing(8);
  trackCombo_ = new QComboBox(filterBar);
  trackCombo_->setObjectName(QStringLiteral("statsTrack"));
  trackCombo_->hide();  // shown only when >= 2 tracks have history
  filterRow->addWidget(trackCombo_);
  schemeCombo_ = new QComboBox(filterBar);
  schemeCombo_->setObjectName(QStringLiteral("statsScheme"));
  schemeCombo_->hide();  // shown dynamically for zh-shuangpin / code when >= 2 schemes
  filterRow->addWidget(schemeCombo_);
  layoutCombo_ = new QComboBox(filterBar);
  layoutCombo_->setObjectName(QStringLiteral("statsLayout"));
  filterRow->addWidget(layoutCombo_);
  bankCombo_ = new QComboBox(filterBar);
  bankCombo_->setObjectName(QStringLiteral("statsBank"));
  filterRow->addWidget(bankCombo_);
  sandboxBadge_ = new QLabel(filterBar);
  sandboxBadge_->setObjectName(QStringLiteral("statsSandboxBadge"));
  sandboxBadge_->hide();
  filterRow->addWidget(sandboxBadge_);
  rangeCombo_ = new QComboBox(filterBar);
  rangeCombo_->setObjectName(QStringLiteral("statsRange"));
  for (auto r : {core::StatsRange::All, core::StatsRange::Today, core::StatsRange::Last7Days,
                 core::StatsRange::Last30Days, core::StatsRange::Last10Sessions, core::StatsRange::Last30Sessions}) {
    rangeCombo_->addItem(QString(), static_cast<int>(r));
  }
  filterRow->addWidget(rangeCombo_);
  filterRow->addStretch(1);
  filterCountLabel_ = new QLabel(filterBar);
  filterCountLabel_->setObjectName(QStringLiteral("filterCount"));
  filterCountLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(filterCountLabel_);
  filterRow->addWidget(filterCountLabel_);
  resetFilterBtn_ = new QPushButton(filterBar);
  resetFilterBtn_->setProperty("variant", QStringLiteral("ghost"));
  resetFilterBtn_->setCursor(Qt::PointingHandCursor);
  resetFilterBtn_->setMaximumHeight(kFilterBarH);
  resetFilterBtn_->setVisible(false);
  repolishWidget(resetFilterBtn_);
  filterRow->addWidget(resetFilterBtn_);
  right->addWidget(filterBar);

  pages_ = new QStackedWidget(pageHost);
  right->addWidget(pages_, 1);
  pages_->addWidget(buildOverviewPage());
  pages_->addWidget(buildTrendPage());
  pages_->addWidget(buildWeaknessPage());
  pages_->addWidget(buildErrorsPage());
  pages_->addWidget(buildRecordsPage());
  statsNav_->setCurrentRow(0);

  // ---- Signal connections ----
  connect(trackCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeTrack_ = trackCombo_->itemData(idx).toString().toStdString();
    scopeScheme_.clear();
    weaknessSubIdx_ = 0;
    syncScopeCombos();
    syncSourceCombos();
    updateWeaknessSubTabs();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(schemeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeScheme_ = schemeCombo_->itemData(idx).toString().toStdString();
    syncScopeCombos();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(layoutCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeLayout_ = layoutCombo_->itemData(idx).toString().toStdString();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(bankCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (idx < 0) return;
    scopeBank_ = bankCombo_->itemData(idx).toString().toStdString();
    if (scopeBank_ != "default") {
      const auto& [base,partition]=bankScopes_.at(scopeBank_);
      bool hasCurrentTrack = false;
      std::string fallbackTrack;
      for (const auto& s : allSessions_) {
        if (core::bankKey(s)==base && core::trainingScope(s).partitionId==partition) {
          const std::string t = s.track.empty() ? std::string("en") : s.track;
          if (t == scopeTrack_) {
            hasCurrentTrack = true;
            break;
          }
          fallbackTrack = t;
        }
      }
      if (!hasCurrentTrack && !fallbackTrack.empty()) {
        scopeTrack_ = fallbackTrack;
      }
    }
    syncScopeCombos();
    resetRecordScroll_ = true;
    rebuildFilteredViews();
  });
  connect(rangeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
    settings_.statsRange = static_cast<core::StatsRange>(rangeCombo_->itemData(idx).toInt());
    resetRecordScroll_ = true;
    emitFilterChanges();
    rebuildFilteredViews();
  });
  auto onSourceChanged = [this](const QString& modeData) {
    settings_.statsMode = modeData.toStdString();
    syncSourceCombos();
    resetRecordScroll_ = true;
    emitFilterChanges();
    rebuildFilteredViews();
  };
  connect(trendSourceCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, onSourceChanged](int idx) {
            if (idx >= 0) onSourceChanged(trendSourceCombo_->itemData(idx).toString());
          });
  connect(recordsSourceCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this, onSourceChanged](int idx) {
            if (idx >= 0) onSourceChanged(recordsSourceCombo_->itemData(idx).toString());
          });
  connect(resetFilterBtn_, &QPushButton::clicked, this, [this]() {
    settings_.statsRange = core::StatsRange::All;
    settings_.statsMode = "all";
    scopeTrack_ = settings_.track.empty() ? "en" : settings_.track;
    scopeScheme_.clear();
    scopeLayout_ = "all";
    scopeBank_ = "default";
    resetRecordScroll_ = true;
    {
      const QSignalBlocker b1(rangeCombo_);
      const int rIdx = rangeCombo_->findData(static_cast<int>(core::StatsRange::All));
      if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);
    }
    syncScopeCombos();
    syncSourceCombos();
    updateWeaknessSubTabs();
    emitFilterChanges();
    rebuildFilteredViews();
  });
  connect(statsNav_, &QListWidget::currentRowChanged, this, [this](int idx) {
    if (idx < 0) return;
    pages_->setCurrentIndex(idx);
    syncNavFonts();
    refreshTabIfDirty(idx);
    settings_.statsTab = tabIndexToName(idx);
    emitFilterChanges();
  });

  {
    const int savedMetric = QSettings().value(QString::fromLatin1(kTrendMetricKey), 0).toInt();
    if (auto* button = trendMetricGroup_->button(savedMetric)) button->setChecked(true);
  }
  connect(trendMetricGroup_, &QButtonGroup::idClicked, this, [this](int metric) {
    if (I18n::instance().isPersistEnabled()) {
      QSettings().setValue(QString::fromLatin1(kTrendMetricKey), metric);
    }
    populateTrendTab(cachedFiltered_);
  });
  connect(trendBasisGroup_, &QButtonGroup::idClicked, this, [this](int idx) {
    const QString basis = idx == 1 ? QStringLiteral("probe") : QStringLiteral("all");
    settings_.basis = basis.toStdString();
    trendChart_->setProbeBasis(basis == QStringLiteral("probe"));
    emit basisChanged(basis);
  });
  updateTrendHint();

  connect(emptyActionBtn_, &QPushButton::clicked, this, [this]() {
    if (!allSessions_.empty() && cachedScopeTotal_ > 0) {
      resetFilterBtn_->click();
    } else {
      emit startPracticeRequested();
    }
  });

  connect(recordsTable_->selectionModel(), &QItemSelectionModel::selectionChanged, this, &StatsView::updateRecordActions);
  connect(recordsTable_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
    const QString id = index.data(Qt::UserRole).toString();
    if (!id.isEmpty()) emit replaySessionRequested(id);
  });
  connect(recordReplayBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = selectedRecordId();
    if (!id.isEmpty()) {
      emit replaySessionRequested(id);
    }
  });
  connect(recordDrillBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = selectedRecordId();
    if (!id.isEmpty()) {
      emit startDrillRequested(id);
    }
  });
  connect(recordDeleteBtn_, &QPushButton::clicked, this, [this]() {
    const QString id = selectedRecordId();
    if (!id.isEmpty()) {
      confirmDeleteRecord(id);
    }
  });

  connect(trendChart_, &TrendChartWidget::zoomChanged, this,
          [this](bool zoomed, const QString& rangeLabel) {
            if (trendRangeLabel_) {
              trendRangeLabel_->setText(rangeLabel.section(QStringLiteral(" ("), 0, 0).section(QStringLiteral("（"), 0, 0));
              trendRangeLabel_->setToolTip(rangeLabel);
            }
            if (trendResetZoomBtn_) {
              trendResetZoomBtn_->setVisible(zoomed);
            }
          });
  connect(trendResetZoomBtn_, &QPushButton::clicked, trendChart_, &TrendChartWidget::resetZoom);

  connect(letterScatter_, &ScatterPlotWidget::itemToggledFocus, this,
          [this](const QString& key) { emit toggleManualFocusRequested(true, key, currentStatsScope()); });
  connect(letterScatter_, &ScatterPlotWidget::itemClicked, this,
          [this](const QString& key, const QStringList& nearby) {
            emit openDetailRequested(true, key, nearby);
          });
  connect(letterTable_, &QTableWidget::cellClicked, this, [this](int row, int column) {
    if (auto* item = letterTable_->item(row, 0)) {
      const QString key = item->data(kKeyIdRole).toString();
      if (!key.isEmpty()) {
        if (column == kFocusColumn) emit toggleManualFocusRequested(true, key, currentStatsScope());
        else emit openDetailRequested(true, key, {});
      }
    }
  });

  connect(minBigramNSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
    settings_.minBigramN = val;
    bigramShowAll_ = false;
    emitFilterChanges();
    populateBigramsTab(cachedAgg_, cachedImp_);
    tabDirty_[2] = false;
  });
  connect(bigramScatter_, &ScatterPlotWidget::itemToggledFocus, this,
          [this](const QString& key) { emit toggleManualFocusRequested(false, key, currentStatsScope()); });
  connect(bigramScatter_, &ScatterPlotWidget::itemClicked, this,
          [this](const QString& key, const QStringList& nearby) {
            emit openDetailRequested(false, key, nearby);
          });
  connect(bigramTable_, &QTableWidget::cellClicked, this, [this](int row, int column) {
    if (auto* item = bigramTable_->item(row, 0)) {
      const QString key = item->data(kKeyIdRole).toString();
      if (!key.isEmpty()) {
        if (column == kFocusColumn) emit toggleManualFocusRequested(false, key, currentStatsScope());
        else emit openDetailRequested(false, key, {});
      }
    }
  });
  connect(bigramShowAllBtn_, &QPushButton::clicked, this, [this]() {
    bigramShowAll_ = !bigramShowAll_;
    applyBigramRowLimit();
  });
}

// Tab 0 · Overview: one natural scroll page (tiles + native rounded cards).
QWidget* StatsView::buildOverviewPage() {
  overviewStack_ = new QStackedWidget(pages_);

  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  auto* scroll = makeScrollPage(overviewStack_, &content, &lay);

  QVBoxLayout* metricsLayout = nullptr;
  auto* metricsCard = makeCard(content, &metricsLayout);
  auto* tileRow = new QHBoxLayout();
  tileRow->setSpacing(12);
  for (int i = 0; i < 5; ++i) {
    auto* tile = new MetricTile(QString(), metricsCard);
    tileRow->addWidget(tile, 1);
    overviewTiles_.push_back(tile);
  }
  metricsLayout->addLayout(tileRow);
  lay->addWidget(metricsCard);

  auto onLink = [this](const QString& link) { handleOverviewLink(link); };

  QVBoxLayout* cl = nullptr;
  progressCard_ = makeCard(content, &cl);
  progressTitle_ = makeCardTitle(progressCard_);
  progressBody_ = makeRichLabel(progressCard_);
  progressNote_ = new QLabel(progressCard_);
  progressNote_->setProperty("role", QStringLiteral("muted"));
  progressNote_->setWordWrap(true);
  repolishWidget(progressNote_);
  cl->addWidget(progressTitle_);
  cl->addWidget(progressBody_);
  cl->addWidget(progressNote_);
  lay->addWidget(progressCard_);

  auto* focusCard = makeCard(content, &cl);
  focusTitle_ = makeCardTitle(focusCard);
  cl->addWidget(focusTitle_);
  auto* focusRow = new QHBoxLayout();
  focusRow->setSpacing(24);
  focusLetterWidget_ = new FocusProgressGroupWidget(focusCard);
  focusBigramWidget_ = new FocusProgressGroupWidget(focusCard);
  focusRow->addWidget(focusLetterWidget_, 1);
  focusRow->addWidget(focusBigramWidget_, 1);
  cl->addLayout(focusRow);
  lay->addWidget(focusCard);

  auto* bnRow = new QHBoxLayout();
  bnRow->setSpacing(12);
  auto makeBnCard = [&](QLabel** title, QLabel** bodyLabel, QLabel** link) {
    QVBoxLayout* bl = nullptr;
    auto* card = makeCard(content, &bl);
    *title = makeCardTitle(card);
    *bodyLabel = makeRichLabel(card);
    *link = makeRichLabel(card);
    bl->addWidget(*title);
    bl->addWidget(*bodyLabel);
    bl->addStretch(1);
    bl->addWidget(*link);
    bnRow->addWidget(card, 1);
  };
  makeBnCard(&bnLetterTitle_, &bnLetterBody_, &bnLetterLink_);
  makeBnCard(&bnBigramTitle_, &bnBigramBody_, &bnBigramLink_);
  makeBnCard(&errMixTitle_, &errMixBody_, &errMixLink_);
  lay->addLayout(bnRow);

  crossTrackCard_ = new QFrame(content);
  crossTrackCard_->setObjectName(QStringLiteral("crossTrackStrip"));
  crossTrackCard_->setFrameShape(QFrame::NoFrame);
  crossTrackLayout_ = new QHBoxLayout(crossTrackCard_);
  crossTrackLayout_->setContentsMargins(2, 6, 2, 2);
  crossTrackLayout_->setSpacing(4);
  crossTrackTitle_ = nullptr;
  crossTrackBody_ = nullptr;
  crossTrackCard_->hide();
  lay->addWidget(crossTrackCard_);

  lay->addStretch(1);

  for (QLabel* l : {progressBody_, bnLetterBody_, bnLetterLink_, bnBigramBody_,
                    bnBigramLink_, errMixBody_, errMixLink_}) {
    connect(l, &QLabel::linkActivated, this, onLink);
  }
  overviewStack_->addWidget(scroll);

  // First-run / empty-filter guidance
  auto* emptyPage = new QWidget(overviewStack_);
  auto* emptyLay = new QVBoxLayout(emptyPage);
  emptyLay->setContentsMargins(24, 24, 24, 24);
  emptyLay->setSpacing(10);
  emptyLay->addStretch(1);
  emptyTitle_ = new QLabel(emptyPage);
  emptyTitle_->setAlignment(Qt::AlignCenter);
  emptyTitle_->setProperty("role", QStringLiteral("title"));
  emptyBody_ = new QLabel(emptyPage);
  emptyBody_->setAlignment(Qt::AlignCenter);
  emptyBody_->setWordWrap(true);
  emptyBody_->setProperty("role", QStringLiteral("muted"));
  emptyActionBtn_ = new QPushButton(emptyPage);
  emptyActionBtn_->setProperty("variant", QStringLiteral("primary"));
  emptyActionBtn_->setCursor(Qt::PointingHandCursor);
  repolishWidget(emptyTitle_);
  repolishWidget(emptyBody_);
  repolishWidget(emptyActionBtn_);
  emptyLay->addWidget(emptyTitle_);
  emptyLay->addWidget(emptyBody_);
  emptyLay->addWidget(emptyActionBtn_, 0, Qt::AlignHCenter);
  emptyLay->addStretch(2);
  overviewStack_->addWidget(emptyPage);
  return overviewStack_;
}

// Tab 1 · Trend: fills the whole viewport (no outer scroll) so wheel zoom / swipe / pan / pin
// never fight a scroll area.
QWidget* StatsView::buildTrendPage() {
  QVBoxLayout* trLayout = nullptr;
  auto* trendTab = makeCard(pages_, &trLayout);
  auto* trTop = new QHBoxLayout();
  trTop->setSpacing(8);
  const auto segments = [trendTab, trTop](int count) {
    auto* frame = new QFrame(trendTab);
    frame->setProperty("segmented", true);
    frame->setFixedHeight(kFilterBarH);
    auto* layout = new QHBoxLayout(frame);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* group = new QButtonGroup(frame);
    for (int index = 0; index < count; ++index) {
      auto* button = new QPushButton(frame);
      button->setCursor(Qt::PointingHandCursor);
      button->setCheckable(true);
      button->setChecked(index == 0);
      button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
      group->addButton(button, index);
      layout->addWidget(button);
    }
    trTop->addWidget(frame);
    return group;
  };
  trendMetricGroup_ = segments(4);
  trendBasisGroup_ = segments(2);
  trTop->addSpacing(4);
  trendHintLabel_ = new ElidedLabel(trendTab);
  trendHintLabel_->setProperty("role", QStringLiteral("muted"));
  trendHintLabel_->setMinimumWidth(0);
  trendHintLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  repolishWidget(trendHintLabel_);
  trTop->addWidget(trendHintLabel_, 1);
  trendRangeLabel_ = new ElidedLabel(trendTab);
  trendRangeLabel_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
  trendRangeLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(trendRangeLabel_);
  trTop->addWidget(trendRangeLabel_);
  trendResetZoomBtn_ = new QPushButton(trendTab);
  trendResetZoomBtn_->setProperty("variant", QStringLiteral("ghost"));
  trendResetZoomBtn_->setCursor(Qt::PointingHandCursor);
  trendResetZoomBtn_->setMaximumHeight(kFilterBarH);
  trendResetZoomBtn_->setObjectName(QStringLiteral("trendResetZoom"));
  trendResetZoomBtn_->hide();  // only offered while zoomed
  repolishWidget(trendResetZoomBtn_);
  trTop->addWidget(trendResetZoomBtn_);
  trendSourceCombo_ = new QComboBox(trendTab);
  trendSourceCombo_->setObjectName(QStringLiteral("trendSourceCombo"));
  for (const char* m : {"all", "letter", "bigram", "test", "custom"}) {
    trendSourceCombo_->addItem(QString(), QString::fromLatin1(m));
  }
  trTop->addWidget(trendSourceCombo_);
  trLayout->addLayout(trTop);

  trendChart_ = new TrendChartWidget(trendTab);
  trendChart_->setMinimumHeight(260);
  trLayout->addWidget(trendChart_, 1);
  return wrapInGutter(pages_, trendTab);
}

// Tab 2 · Weakness: unified Letters + Bigrams + v3 diagnostics with equal-width navSeg bar.
QWidget* StatsView::buildWeaknessPage() {
  auto* container = new QWidget(pages_);
  auto* root = new QVBoxLayout(container);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(10);

  auto* subBar = new QHBoxLayout();
  subBar->setContentsMargins(0, 0, kPageGutter, 0);
  subBar->setSpacing(10);

  weaknessSegFrame_ = new QFrame(container);
  weaknessSegFrame_->setObjectName(QStringLiteral("weaknessNavSeg"));
  weaknessSegFrame_->setFixedHeight(kFilterBarH);
  auto* segLay = new QHBoxLayout(weaknessSegFrame_);
  segLay->setContentsMargins(3, 3, 3, 3);
  segLay->setSpacing(3);
  weaknessSubGroup_ = new QButtonGroup(weaknessSegFrame_);
  for (int i = 0; i < 3; ++i) {
    auto* btn = new QPushButton(weaknessSegFrame_);
    btn->setObjectName(QStringLiteral("weaknessSub%1").arg(i));
    btn->setCursor(Qt::PointingHandCursor);
    btn->setCheckable(true);
    btn->setChecked(i == 0);
    btn->setAutoDefault(false);
    btn->setMinimumWidth(68);
    btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    weaknessSubGroup_->addButton(btn, i);
    segLay->addWidget(btn, 1);
    weaknessSubBtns_[static_cast<std::size_t>(i)] = btn;
  }
  subBar->addWidget(weaknessSegFrame_);

  weaknessLimitedBadge_ = new QLabel(container);
  weaknessLimitedBadge_->setObjectName(QStringLiteral("weaknessLimitedBadge"));
  weaknessLimitedBadge_->hide();
  subBar->addWidget(weaknessLimitedBadge_);

  subBar->addStretch(1);

  weaknessSummaryLabel_ = new QLabel(container);
  weaknessSummaryLabel_->setObjectName(QStringLiteral("weaknessSummaryLabel"));
  weaknessSummaryLabel_->setTextFormat(Qt::PlainText);
  weaknessSummaryLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  weaknessSummaryLabel_->hide();
  subBar->addWidget(weaknessSummaryLabel_);

  root->addLayout(subBar);

  weaknessStack_ = new QStackedWidget(container);
  weaknessStack_->addWidget(buildLettersPage());
  weaknessStack_->addWidget(buildBigramsPage());
  weaknessStack_->addWidget(buildV3WeaknessPage());
  root->addWidget(weaknessStack_, 1);

  connect(weaknessSubGroup_, &QButtonGroup::idClicked, this, [this](int id) {
    weaknessSubIdx_ = id;
    v3ShowAll_ = false;
    v3ScatterShowAll_ = false;
    populateWeaknessTab(cachedAgg_, cachedImp_, false);
  });

  return container;
}

QWidget* StatsView::buildV3WeaknessPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  v3WeaknessScroll_ = makeScrollPage(weaknessStack_, &content, &lay);
  v3WeaknessScroll_->viewport()->installEventFilter(this);

  // 1. Top Focus Control Bar (aligned with English rebuildFocusChips; no redundant sub-tab title)
  {
    QVBoxLayout* fl = nullptr;
    v3FocusBarCard_ = makeCard(content, &fl);
    v3FocusBarCard_->setObjectName(QStringLiteral("v3FocusBarCard"));
    fl->setContentsMargins(14, 8, 14, 8);
    fl->setSpacing(0);

    v3FocusChipsHost_ = new QWidget(v3FocusBarCard_);
    v3FocusChipsHost_->setObjectName(QStringLiteral("v3FocusChipsHost"));
    v3FocusChipsHost_->setFixedHeight(30);
    auto* chipsLay = new QHBoxLayout(v3FocusChipsHost_);
    chipsLay->setContentsMargins(0, 0, 0, 0);
    chipsLay->setSpacing(6);
    chipsLay->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    fl->addWidget(v3FocusChipsHost_);

    v3ShiftNoticeLabel_ = new QLabel(v3FocusBarCard_);
    v3ShiftNoticeLabel_->setObjectName(QStringLiteral("v3ShiftNoticeLabel"));
    v3ShiftNoticeLabel_->setWordWrap(true);
    v3ShiftNoticeLabel_->hide();
    fl->addWidget(v3ShiftNoticeLabel_);

    lay->addWidget(v3FocusBarCard_);
  }

  // 2. Shared Visualization Area: ScatterPlotWidget (8 focusable sub-tabs) vs ShiftDiagnosticsCard (Code Shift)
  {
    QVBoxLayout* sl = nullptr;
    v3ScatterCard_ = makeCard(content, &sl);
    v3ScatterCard_->setObjectName(QStringLiteral("v3ScatterCard"));

    auto* sHead = new QHBoxLayout();
    sHead->setContentsMargins(0, 0, 0, 0);
    sHead->setSpacing(8);
    v3ScatterSubtitle_ = new QLabel(v3ScatterCard_);
    v3ScatterSubtitle_->setProperty("role", QStringLiteral("muted"));
    repolishWidget(v3ScatterSubtitle_);
    sHead->addWidget(v3ScatterSubtitle_, 1);

    v3ScatterTopToggleBtn_ = new QPushButton(v3ScatterCard_);
    v3ScatterTopToggleBtn_->setObjectName(QStringLiteral("v3ScatterTopToggleBtn"));
    v3ScatterTopToggleBtn_->setProperty("variant", QStringLiteral("ghost"));
    v3ScatterTopToggleBtn_->setCursor(Qt::PointingHandCursor);
    v3ScatterTopToggleBtn_->setFocusPolicy(Qt::NoFocus);
    v3ScatterTopToggleBtn_->setMaximumHeight(24);
    v3ScatterTopToggleBtn_->hide();
    repolishWidget(v3ScatterTopToggleBtn_);
    connect(v3ScatterTopToggleBtn_, &QPushButton::clicked, this, [this]() {
      v3ScatterShowAll_ = !v3ScatterShowAll_;
      populateV3WeaknessTab(effectiveStatsTrack(), weaknessSubIdx_, false);
    });
    sHead->addWidget(v3ScatterTopToggleBtn_, 0);
    sl->addLayout(sHead);

    v3Scatter_ = new ScatterPlotWidget(v3ScatterCard_);
    v3Scatter_->setObjectName(QStringLiteral("v3ScatterPlot"));
    v3Scatter_->setFixedHeight(360);
    connect(v3Scatter_, &ScatterPlotWidget::itemClicked, this,
            [this](const QString& key, const QStringList&) { openScopedDetail(key); });
    connect(v3Scatter_, &ScatterPlotWidget::itemToggledFocus, this, [this](const QString& key) {
      const bool isLetterSub = v3SubTabIsLetter(effectiveStatsTrack(), weaknessSubIdx_);
      emit toggleManualFocusRequested(isLetterSub, key, currentStatsScope());
    });
    sl->addWidget(v3Scatter_);
    lay->addWidget(v3ScatterCard_);

    v3ShiftCard_ = new ShiftDiagnosticsCard(content);
    v3ShiftCard_->setObjectName(QStringLiteral("v3ShiftDiagnosticsCard"));
    v3ShiftCard_->hide();
    lay->addWidget(v3ShiftCard_);
  }

  // 3. 8-Column Rich Interactive Diagnostics Table Card
  {
    QVBoxLayout* cl = nullptr;
    v3TableCard_ = makeCard(content, &cl);
    v3TableCard_->setObjectName(QStringLiteral("v3TableCard"));

    auto* tHead = new QHBoxLayout();
    tHead->setContentsMargins(0, 0, 0, 0);
    tHead->setSpacing(10);
    v3TableTitle_ = makeCardTitle(v3TableCard_);
    tHead->addWidget(v3TableTitle_, 1);

    v3HideLowSampleCheck_ = new QCheckBox(v3TableCard_);
    v3HideLowSampleCheck_->setObjectName(QStringLiteral("v3HideLowSampleCheck"));
    v3HideLowSampleCheck_->setCursor(Qt::PointingHandCursor);
    v3HideLowSampleCheck_->setChecked(false);
    connect(v3HideLowSampleCheck_, &QCheckBox::toggled, this, [this](bool checked) {
      v3HideLowSamples_ = checked;
      v3ShowAll_ = false;
      populateV3WeaknessTab(effectiveStatsTrack(), weaknessSubIdx_, false);
    });
    tHead->addWidget(v3HideLowSampleCheck_, 0);
    cl->addLayout(tHead);

    v3WeaknessTable_ = new QTableWidget(v3TableCard_);
    v3WeaknessTable_->setObjectName(QStringLiteral("v3WeaknessTable"));
    configureDataTable(v3WeaknessTable_);
    configureExpandedTable(v3WeaknessTable_);
    v3WeaknessTable_->setItemDelegate(new V3WeaknessDelegate(v3WeaknessTable_));
    v3WeaknessTable_->verticalHeader()->setDefaultSectionSize(tokens::kRecordRowHeight);
    v3WeaknessTable_->setProperty("clickableRows", true);
    repolishWidget(v3WeaknessTable_);
    v3WeaknessTable_->viewport()->setCursor(Qt::PointingHandCursor);
    connect(v3WeaknessTable_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
            [this](int col, Qt::SortOrder order) {
              if (col >= 0) {
                v3SortCol_ = col;
                v3SortOrder_ = order;
              }
            });
    connect(v3WeaknessTable_->model(), &QAbstractItemModel::layoutChanged, this, [this]() { applyV3RowLimit(); });
    connect(v3WeaknessTable_, &QTableWidget::cellClicked, this, [this](int row, int column) {
      if (auto* item = v3WeaknessTable_->item(row, 0)) {
        const QString key = item->data(kKeyIdRole).toString();
        if (key.isEmpty()) return;
        if (column == kV3FocusColumn) {
          if (auto* fItem = v3WeaknessTable_->item(row, kV3FocusColumn);
              fItem && fItem->data(kV3CanPinRole).toBool()) {
            const bool isLetterSub = v3SubTabIsLetter(effectiveStatsTrack(), weaknessSubIdx_);
            emit toggleManualFocusRequested(isLetterSub, key, currentStatsScope());
          }
          return;
        }
        openScopedDetail(key);
      }
    });
    forwardWheelToOuterScroll(v3WeaknessTable_, v3WeaknessScroll_);
    cl->addWidget(v3WeaknessTable_);

    v3ShowAllBtn_ = new QPushButton(v3TableCard_);
    v3ShowAllBtn_->setObjectName(QStringLiteral("v3ShowAllBtn"));
    v3ShowAllBtn_->setProperty("variant", QStringLiteral("ghost"));
    v3ShowAllBtn_->setCursor(Qt::PointingHandCursor);
    v3ShowAllBtn_->hide();
    repolishWidget(v3ShowAllBtn_);
    connect(v3ShowAllBtn_, &QPushButton::clicked, this, [this]() {
      v3ShowAll_ = !v3ShowAll_;
      applyV3RowLimit();
    });
    cl->addWidget(v3ShowAllBtn_, 0, Qt::AlignHCenter);

    lay->addWidget(v3TableCard_);
  }

  lay->addStretch(1);
  return v3WeaknessScroll_;
}

// Sub-page 0 · Letters: scatter card (comfortable height) + fully expanded 26-letter table card.
QWidget* StatsView::buildLettersPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  lettersScroll_ = makeScrollPage(pages_, &content, &lay);
  lettersScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;
  auto* mapCard = makeCard(content, &cl);
  auto* header = new QWidget(mapCard);
  header->setFixedHeight(tokens::kScatterHeaderHeight);
  auto* head = new QHBoxLayout(header);
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(8);
  letterMapTitle_ = makeCardTitle(header);
  head->addWidget(letterMapTitle_, 1);
  letterChipsStack_ = makeFocusStack(header);
  head->addWidget(letterChipsStack_);
  cl->addWidget(header);
  letterScatter_ = new ScatterPlotWidget(mapCard);
  letterScatter_->setFixedHeight(360);
  cl->addWidget(letterScatter_);
  lay->addWidget(mapCard);

  auto* tableCard = makeCard(content, &cl);
  letterTableTitle_ = makeCardTitle(tableCard);
  cl->addWidget(letterTableTitle_);
  letterTable_ = new QTableWidget(tableCard);
  configureDataTable(letterTable_);
  configureExpandedTable(letterTable_);
  letterTable_->setItemDelegate(new FocusTableDelegate(letterTable_));
  letterTable_->verticalHeader()->setDefaultSectionSize(tokens::kRecordRowHeight);
  letterTable_->setProperty("clickableRows", true);
  repolishWidget(letterTable_);
  letterTable_->viewport()->setCursor(Qt::PointingHandCursor);
  letterTable_->setProperty("savedSortCol", 6);
  letterTable_->setProperty("savedSortOrder", static_cast<int>(Qt::DescendingOrder));
  connect(letterTable_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
          [this](int col, Qt::SortOrder order) {
            if (col >= 0) {
              letterTable_->setProperty("savedSortCol", col);
              letterTable_->setProperty("savedSortOrder", static_cast<int>(order));
            }
          });
  forwardWheelToOuterScroll(letterTable_, lettersScroll_);
  cl->addWidget(letterTable_);
  lay->addWidget(tableCard);
  lay->addStretch(1);
  return lettersScroll_;
}

// Tab 3 · Bigrams: "Samples ≥ N" lives in the scatter card header (no extra row); the table is
// sorted on the full data but shows the first 60 rows until "Show all".
QWidget* StatsView::buildBigramsPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  bigramsScroll_ = makeScrollPage(pages_, &content, &lay);
  bigramsScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;
  auto* mapCard = makeCard(content, &cl);
  auto* header = new QWidget(mapCard);
  header->setFixedHeight(tokens::kScatterHeaderHeight);
  auto* head = new QHBoxLayout(header);
  head->setContentsMargins(0, 0, 0, 0);
  head->setSpacing(8);
  bigramMapTitle_ = makeCardTitle(header);
  head->addWidget(bigramMapTitle_, 1);
  minBigramLabel_ = new QLabel(mapCard);
  minBigramLabel_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(minBigramLabel_);
  head->addWidget(minBigramLabel_);
  minBigramNSpin_ = new QSpinBox(mapCard);
  minBigramNSpin_->setRange(1, 200);
  minBigramNSpin_->setValue(10);
  head->addWidget(minBigramNSpin_);
  bigramChipsStack_ = makeFocusStack(header);
  head->addWidget(bigramChipsStack_);
  cl->addWidget(header);
  bigramScatter_ = new ScatterPlotWidget(mapCard);
  bigramScatter_->setFixedHeight(360);
  cl->addWidget(bigramScatter_);
  lay->addWidget(mapCard);

  auto* tableCard = makeCard(content, &cl);
  bigramTableTitle_ = makeCardTitle(tableCard);
  cl->addWidget(bigramTableTitle_);
  bigramTable_ = new QTableWidget(tableCard);
  configureDataTable(bigramTable_);
  configureExpandedTable(bigramTable_);
  bigramTable_->setItemDelegate(new FocusTableDelegate(bigramTable_));
  bigramTable_->verticalHeader()->setDefaultSectionSize(tokens::kRecordRowHeight);
  bigramTable_->setProperty("clickableRows", true);
  repolishWidget(bigramTable_);
  bigramTable_->viewport()->setCursor(Qt::PointingHandCursor);
  bigramTable_->setProperty("savedSortCol", 6);
  bigramTable_->setProperty("savedSortOrder", static_cast<int>(Qt::DescendingOrder));
  connect(bigramTable_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this,
          [this](int col, Qt::SortOrder order) {
            if (col >= 0) {
              bigramTable_->setProperty("savedSortCol", col);
              bigramTable_->setProperty("savedSortOrder", static_cast<int>(order));
            }
          });
  // Header sorting reorders the full row set; re-apply the 60-row window afterwards.
  connect(bigramTable_->model(), &QAbstractItemModel::layoutChanged, this, [this]() { applyBigramRowLimit(); });
  forwardWheelToOuterScroll(bigramTable_, bigramsScroll_);
  cl->addWidget(bigramTable_);
  bigramShowAllBtn_ = new QPushButton(tableCard);
  bigramShowAllBtn_->setProperty("variant", QStringLiteral("ghost"));
  bigramShowAllBtn_->setCursor(Qt::PointingHandCursor);
  bigramShowAllBtn_->hide();
  repolishWidget(bigramShowAllBtn_);
  cl->addWidget(bigramShowAllBtn_, 0, Qt::AlignHCenter);
  lay->addWidget(tableCard);
  lay->addStretch(1);
  return bigramsScroll_;
}

// Tab 4 · Errors: compact type-distribution bars, then matrix + common pairs side by side on
// wide windows (6:4) and stacked on narrow ones — no splitters.
QWidget* StatsView::buildErrorsPage() {
  QWidget* content = nullptr;
  QVBoxLayout* lay = nullptr;
  errorsScroll_ = makeScrollPage(pages_, &content, &lay);
  errorsScroll_->viewport()->installEventFilter(this);

  QVBoxLayout* cl = nullptr;

  // Chinese Phonetic Confusion Card (4 fixed symmetric axes, shown on Chinese tracks)
  zhPhoneticCard_ = makeCard(content, &cl);
  zhPhoneticCard_->setObjectName(QStringLiteral("zhPhoneticCard"));
  zhPhoneticTitle_ = makeCardTitle(zhPhoneticCard_);
  cl->addWidget(zhPhoneticTitle_);
  auto* phHost = new QWidget(zhPhoneticCard_);
  zhPhoneticGrid_ = new QGridLayout(phHost);
  zhPhoneticGrid_->setContentsMargins(0, 0, 0, 0);
  zhPhoneticGrid_->setHorizontalSpacing(12);
  zhPhoneticGrid_->setVerticalSpacing(6);
  cl->addWidget(phHost);
  zhPhoneticCard_->hide();
  lay->addWidget(zhPhoneticCard_);

  // Shuangpin Cross-Scheme Transfer Card (shown only when data > 0 on Shuangpin)
  spTransferCard_ = makeCard(content, &cl);
  spTransferTitle_ = makeCardTitle(spTransferCard_);
  spTransferBody_ = makeRichLabel(spTransferCard_);
  cl->addWidget(spTransferTitle_);
  cl->addWidget(spTransferBody_);
  spTransferCard_->hide();
  lay->addWidget(spTransferCard_);

  errorKindsCard_ = makeCard(content, &cl);
  auto* kindsCard = errorKindsCard_;
  auto* head = new QHBoxLayout();
  head->setSpacing(10);
  errorKindsTitle_ = makeCardTitle(kindsCard);
  errorKindsTitle_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  head->addWidget(errorKindsTitle_);
  errorKindsNote_ = new ElidedLabel(kindsCard);
  errorKindsNote_->setProperty("role", QStringLiteral("muted"));
  errorKindsNote_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  repolishWidget(errorKindsNote_);
  head->addWidget(errorKindsNote_, 1);
  cl->addLayout(head);
  auto* kindsHost = new QWidget(kindsCard);
  errorKindsGrid_ = new QGridLayout(kindsHost);
  errorKindsGrid_->setContentsMargins(0, 0, 0, 0);
  errorKindsGrid_->setHorizontalSpacing(12);
  errorKindsGrid_->setVerticalSpacing(6);
  cl->addWidget(kindsHost);
  lay->addWidget(kindsCard);

  errorsPairCard_ = makeCard(content, &cl);
  auto* pairCard = errorsPairCard_;
  auto* pairHost = new QWidget(pairCard);
  errorsPairLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, pairHost);
  errorsPairLayout_->setContentsMargins(0, 0, 0, 0);
  errorsPairLayout_->setSpacing(16);

  auto* mxBox = new QWidget(pairHost);
  auto* mxLayout = new QVBoxLayout(mxBox);
  mxLayout->setContentsMargins(0, 0, 0, 0);
  mxLayout->setSpacing(6);
  matrixTitle_ = makeCardTitle(mxBox);
  matrixTitle_->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px; background: transparent;"));
  mxLayout->addWidget(matrixTitle_);
  confusionMatrixTable_ = new QTableWidget(mxBox);
  confusionMatrixTable_->setObjectName(QStringLiteral("confusionMatrix"));
  configureDataTable(confusionMatrixTable_);
  configureExpandedTable(confusionMatrixTable_);
  confusionMatrixTable_->horizontalHeader()->setStretchLastSection(false);
  confusionMatrixTable_->horizontalHeader()->setMinimumSectionSize(24);
  confusionMatrixTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  confusionMatrixTable_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
  // The corner caption owns the table's top-left rounding, so the first column header is square.
  confusionMatrixTable_->horizontalHeader()->setStyleSheet(
      QStringLiteral("QHeaderView { border-top-left-radius: 0px; } "
                     "QHeaderView::section { padding-left: 2px; padding-right: 2px; } "
                     "QHeaderView::section:first { border-top-left-radius: 0px; }"));
  confusionMatrixTable_->setShowGrid(true);
  confusionMatrixTable_->setItemDelegate(new MatrixCellDelegate(confusionMatrixTable_));
  auto* expectedHeader = confusionMatrixTable_->verticalHeader();
  expectedHeader->setMinimumWidth(48);
  expectedHeader->setSectionsClickable(true);
  expectedHeader->setSectionResizeMode(QHeaderView::Fixed);
  expectedHeader->viewport()->setMouseTracking(true);
  expectedHeader->viewport()->installEventFilter(this);
  const auto openExpected = [this](const QTableWidgetItem* item) {
    if (!item) return;
    const QString key = item->data(kKeyIdRole).toString();
    if (!key.isEmpty()) emit openDetailRequested(true, key, {});
  };
  connect(expectedHeader, &QHeaderView::sectionClicked, this, [this, openExpected](int row) {
    openExpected(confusionMatrixTable_->verticalHeaderItem(row));
  });
  confusionMatrixTable_->horizontalHeader()->setMinimumHeight(36);
  confusionMatrixTable_->installEventFilter(this);
  matrixCornerLabel_ = new QLabel(confusionMatrixTable_);
  matrixCornerLabel_->setAlignment(Qt::AlignCenter);
  matrixCornerLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
  forwardWheelToOuterScroll(confusionMatrixTable_, errorsScroll_);
  mxLayout->addWidget(confusionMatrixTable_);
  mxLayout->addStretch(1);

  auto* pairBox = new QWidget(pairHost);
  auto* pairLayout = new QVBoxLayout(pairBox);
  pairLayout->setContentsMargins(0, 0, 0, 0);
  pairLayout->setSpacing(6);
  pairsTitle_ = makeCardTitle(pairBox);
  pairsTitle_->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 13px; background: transparent;"));
  pairLayout->addWidget(pairsTitle_);
  confusionPairsTable_ = new QTableWidget(pairBox);
  confusionPairsTable_->setObjectName(QStringLiteral("confusionPairs"));
  configureDataTable(confusionPairsTable_);
  configureExpandedTable(confusionPairsTable_);
  confusionPairsTable_->setProperty("clickableRows", true);
  confusionPairsTable_->setMouseTracking(true);
  repolishWidget(confusionPairsTable_);
  connect(confusionPairsTable_, &QTableWidget::cellClicked, this, [this, openExpected](int row, int) {
    openExpected(confusionPairsTable_->item(row, 0));
  });
  confusionPairsTable_->installEventFilter(this);
  forwardWheelToOuterScroll(confusionPairsTable_, errorsScroll_);
  pairLayout->addWidget(confusionPairsTable_);
  pairLayout->addStretch(1);

  errorsPairLayout_->addWidget(mxBox, 6);
  errorsPairLayout_->addWidget(pairBox, 4);
  cl->addWidget(pairHost);
  lay->addWidget(pairCard);
  lay->addStretch(1);
  return errorsScroll_;
}

QWidget* StatsView::buildRecordsPage() {
  QVBoxLayout* recLayout = nullptr;
  auto* recordsTab = makeCard(pages_, &recLayout);
  auto* recTop = new QHBoxLayout();
  recTop->setContentsMargins(0, 0, 0, 0);
  recTop->setSpacing(8);
  recTop->addStretch(1);
  recordsSourceCombo_ = new QComboBox(recordsTab);
  recordsSourceCombo_->setObjectName(QStringLiteral("recordsSourceCombo"));
  for (const char* m : {"all", "letter", "bigram", "test", "custom"}) {
    recordsSourceCombo_->addItem(QString(), QString::fromLatin1(m));
  }
  recTop->addWidget(recordsSourceCombo_);
  recLayout->addLayout(recTop);

  recordsTable_ = new QTableView(recordsTab);
  recordsModel_ = new RecordsTableModel(recordsTable_);
  recordsTable_->setModel(recordsModel_);
  configureDataTable(recordsTable_);
  recordsTable_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  auto* vertical = recordsTable_->verticalHeader();
  vertical->setSectionResizeMode(QHeaderView::Fixed);
  vertical->setMinimumSectionSize(tokens::kRecordRowHeight);
  vertical->setDefaultSectionSize(tokens::kRecordRowHeight);
  auto* horizontal = recordsTable_->horizontalHeader();
  horizontal->setStretchLastSection(false);
  horizontal->setMinimumSectionSize(64);
  horizontal->setSectionResizeMode(0, QHeaderView::Fixed);
  horizontal->resizeSection(0, 158);
  horizontal->setSectionResizeMode(1, QHeaderView::Fixed);
  horizontal->resizeSection(1, 102);
  horizontal->setSectionResizeMode(2, QHeaderView::Stretch);
  horizontal->setSectionResizeMode(3, QHeaderView::Fixed);
  horizontal->resizeSection(3, 102);
  horizontal->setSectionResizeMode(4, QHeaderView::Fixed);
  horizontal->resizeSection(4, 72);
  horizontal->setSectionResizeMode(5, QHeaderView::Fixed);
  horizontal->resizeSection(5, 136);
  horizontal->setSectionResizeMode(6, QHeaderView::Fixed);
  horizontal->resizeSection(6, 92);
  recordsTable_->setProperty("clickableRows", true);
  repolishWidget(recordsTable_);
  recordsTable_->setContextMenuPolicy(Qt::DefaultContextMenu);
  recordsTable_->installEventFilter(this);
  recordsTable_->viewport()->installEventFilter(this);
  recLayout->addWidget(recordsTable_, 1);

  auto* actionRow = new QHBoxLayout();
  actionRow->setSpacing(6);
  recordReplayBtn_ = new QPushButton(recordsTab);
  recordDrillBtn_ = new QPushButton(recordsTab);
  recordDeleteBtn_ = new QPushButton(recordsTab);
  for (QPushButton* b : {recordReplayBtn_, recordDrillBtn_, recordDeleteBtn_}) {
    b->setProperty("variant", QStringLiteral("ghost"));
    b->setCursor(Qt::PointingHandCursor);
    b->setEnabled(false);
    repolishWidget(b);
    actionRow->addWidget(b);
  }
  recordsHint_ = new ElidedLabel(recordsTab);
  recordsHint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  recordsHint_->setProperty("role", QStringLiteral("muted"));
  repolishWidget(recordsHint_);
  actionRow->addSpacing(6);
  actionRow->addWidget(recordsHint_, 1);
  recordsCountLabel_ = new QLabel(recordsTab);
  recordsCountLabel_->setProperty("role", QStringLiteral("muted"));
  actionRow->addWidget(recordsCountLabel_);
  recLayout->addLayout(actionRow);
  return wrapInGutter(pages_, recordsTab);
}

void StatsView::refreshData(
    const core::AppSettings& settings,
    const std::vector<core::SessionRecord>& allSessions,
    const std::unordered_map<std::string, core::SessionSummary>& summaries,
    const core::AggregateStats& globalAgg,
    const core::ImpactModel& globalImpact) {
  if (settings_.statsRange != settings.statsRange || settings_.statsMode != settings.statsMode) resetRecordScroll_ = true;
  const std::string incomingTrack = settings.track.empty() ? "en" : settings.track;
  if (scopeTrack_.empty() || incomingTrack != lastSettingsTrack_) {
    scopeTrack_ = incomingTrack;
    lastSettingsTrack_ = incomingTrack;
    scopeScheme_.clear();
    weaknessSubIdx_ = 0;
  }
  if (settings.schemeId != lastSettingsScheme_) {
    lastSettingsScheme_ = settings.schemeId;
    const v3::Track curTr = v3::parseTrack(scopeTrack_).value_or(v3::Track::En);
    if (auto sc = v3::parseSchemeId(settings.schemeId); sc && v3::isValidTrackScheme(curTr, *sc)) {
      scopeScheme_ = std::string(v3::toString(*sc));
    }
  }
  settings_ = settings;
  allSessions_ = allSessions;
  summaries_ = summaries;
  globalAgg_ = globalAgg;
  globalImpact_ = globalImpact;

  {
    const QSignalBlocker b1(rangeCombo_);
    const int rIdx = rangeCombo_->findData(static_cast<int>(settings_.statsRange));
    if (rIdx >= 0) rangeCombo_->setCurrentIndex(rIdx);

    const QSignalBlocker b3(minBigramNSpin_);
    minBigramNSpin_->setValue(std::clamp(settings_.minBigramN, 1, 200));

    selectTab(tabNameToIndex(settings_.statsTab), /*silent=*/true);

    trendBasisGroup_->button(settings_.basis == "probe" ? 1 : 0)->setChecked(true);
    trendChart_->setProbeBasis(settings_.basis == "probe");
  }
  syncScopeCombos();
  syncSourceCombos();
  updateWeaknessSubTabs();

  rebuildFilteredViews();
}

void StatsView::syncScopeCombos() {
  if (!trackCombo_ || !layoutCombo_ || !bankCombo_) return;
  std::set<std::string> tracks;
  std::set<core::KeyboardLayoutId> layouts;
  std::map<std::string, std::pair<QString, bool>> banks;  // bankId -> (name, isSandbox)
  bankScopes_.clear();
  auto addBank=[&](const std::string& base,const QString& label,const std::string& partition) {
    std::string id=base;
    if(bankScopes_.contains(base) && bankScopes_.at(base).second!=partition)
      id=base+"|partition:"+partition;
    bankScopes_[id]={base,partition};
    banks[id]={label,!partition.empty()};
  };
  for(const auto& b:wordBanks_)addBank(core::bankKey(b),QString::fromStdString(b.name.empty()?b.id:b.name),
                                      b.sandbox?(b.hash.empty()?b.id:b.hash):"");
  for(const auto& s:allSessions_) {
    tracks.insert(s.track.empty()?"en":s.track);
    layouts.insert(s.layout);
    if(s.bankId && !s.bankId->empty()) {
      const auto base=core::bankKey(s);
      addBank(base,banks.contains(base)?banks.at(base).first:QString::fromStdString(*s.bankId),
              core::trainingScope(s).partitionId);
    }
  }

  // Track combo: independent track selector (En / Quanpin / Shuangpin / Code), never mixing WPM & CPM.
  {
    const QSignalBlocker blk(trackCombo_);
    trackCombo_->clear();
    const std::array<v3::Track, 4> kOrder = {
        v3::Track::En, v3::Track::ZhQuanpin, v3::Track::ZhShuangpin, v3::Track::Code};
    for (v3::Track tr : kOrder) {
      const QString id = QString::fromUtf8(v3::toString(tr).data(), static_cast<qsizetype>(v3::toString(tr).size()));
      trackCombo_->addItem(trackLabel(tr), id);
    }
    if (scopeTrack_.empty() || scopeTrack_ == "all") {
      scopeTrack_ = settings_.track.empty() ? "en" : settings_.track;
    }
    int idx = trackCombo_->findData(QString::fromStdString(scopeTrack_));
    if (idx < 0) {
      scopeTrack_ = "en";
      idx = 0;
    }
    trackCombo_->setCurrentIndex(idx);
    trackCombo_->setVisible(true);
  }

  // Bank combo: resolve bank partition first so scheme & layout lock to this scope accurately.
  bool viewingSandbox = false;
  {
    const QSignalBlocker blk(bankCombo_);
    bankCombo_->clear();
    bankCombo_->addItem(L("Standard decks", "常规词库"), QStringLiteral("default"));
    for (const auto& [bid, info] : banks) {
      const QString label = info.second ? QStringLiteral("%1 (%2)").arg(info.first, T("sandbox.badge")) : info.first;
      bankCombo_->addItem(label, QString::fromStdString(bid));
    }
    int idx = bankCombo_->findData(QString::fromStdString(scopeBank_));
    if (idx < 0) {
      scopeBank_ = "default";
      idx = 0;
    }
    bankBase_.clear();
    bankPartition_.clear();
    if(bankScopes_.contains(scopeBank_))std::tie(bankBase_,bankPartition_)=bankScopes_.at(scopeBank_);
    bankCombo_->setCurrentIndex(idx);
    bankCombo_->setVisible(!banks.empty());
    if (scopeBank_ != "default") {
      if (auto it = banks.find(scopeBank_); it != banks.end() && it->second.second) {
        viewingSandbox = true;
      }
    }
  }
  if (sandboxBadge_) {
    sandboxBadge_->setVisible(viewingSandbox);
  }

  const v3::Track curTrack = effectiveStatsTrack();
  const auto matchesBank = [this](const core::SessionRecord& s) {
    if (scopeBank_ == "default") return s.source != "sandbox";
    return s.bankId && core::bankKey(s) == bankBase_ && core::trainingScope(s).partitionId == bankPartition_;
  };

  // Dynamic Scheme / Pack combo: shown only for zh-shuangpin / code when >= 2 valid schemes exist;
  // never offers "All schemes" so every ScopeKey remains single and valid.
  if (schemeCombo_) {
    const QSignalBlocker blk(schemeCombo_);
    schemeCombo_->clear();
    if (curTrack == v3::Track::ZhShuangpin || curTrack == v3::Track::Code) {
      std::set<v3::SchemeId> historySchemes;
      std::optional<v3::SchemeId> latestHistoryScheme;
      for (const auto& s : allSessions_) {
        const std::string st = s.track.empty() ? "en" : s.track;
        if (st != scopeTrack_ || !matchesBank(s)) continue;
        if (auto sc = v3::parseSchemeId(s.schemeId); sc && v3::isValidTrackScheme(curTrack, *sc)) {
          historySchemes.insert(*sc);
          latestHistoryScheme = *sc;
        }
      }
      std::set<v3::SchemeId> candidates = historySchemes;
      const auto cfgSc = v3::parseSchemeId(settings_.schemeId);
      const bool cfgValid = cfgSc && v3::isValidTrackScheme(curTrack, *cfgSc);
      if (cfgValid) candidates.insert(*cfgSc);

      const v3::SchemeId defaultSc =
          (cfgValid && historySchemes.count(*cfgSc) > 0) ? *cfgSc
          : latestHistoryScheme                          ? *latestHistoryScheme
          : cfgValid                                     ? *cfgSc
                                                         : v3::defaultSchemeForTrack(curTrack);

      if (candidates.size() >= 2) {
        for (v3::SchemeId sc : v3::kAllSchemeIds) {
          if (!candidates.count(sc)) continue;
          const std::string_view sv = v3::toString(sc);
          schemeCombo_->addItem(schemeLabel(sc), QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size())));
        }
        int idx = scopeScheme_.empty() ? -1 : schemeCombo_->findData(QString::fromStdString(scopeScheme_));
        if (idx < 0) {
          scopeScheme_ = std::string(v3::toString(defaultSc));
          idx = schemeCombo_->findData(QString::fromStdString(scopeScheme_));
        }
        if (idx < 0) idx = 0;
        schemeCombo_->setCurrentIndex(idx);
        scopeScheme_ = schemeCombo_->itemData(idx).toString().toStdString();
        schemeCombo_->setToolTip(curTrack == v3::Track::Code ? L("Code language pack", "编程练习包")
                                                             : L("Shuangpin scheme", "双拼方案"));
        schemeCombo_->setVisible(true);
      } else {
        scopeScheme_ = historySchemes.empty() ? std::string() : std::string(v3::toString(defaultSc));
        schemeCombo_->setVisible(false);
      }
    } else {
      scopeScheme_.clear();
      schemeCombo_->setVisible(false);
    }
  }

  // Layout combo: non-EN tracks lock to a single valid layout when >= 2 layouts exist (no "All layouts").
  {
    const QSignalBlocker blk(layoutCombo_);
    layoutCombo_->clear();
    if (curTrack != v3::Track::En) {
      const bool filterByScheme =
          (curTrack == v3::Track::ZhShuangpin || curTrack == v3::Track::Code) && !scopeScheme_.empty();
      std::set<core::KeyboardLayoutId> trackLayouts;
      std::optional<core::KeyboardLayoutId> latestTrackLayout;
      for (const auto& s : allSessions_) {
        const std::string st = s.track.empty() ? "en" : s.track;
        if (st != scopeTrack_ || !matchesBank(s)) continue;
        if (filterByScheme && !sessionMatchesSchemeFilter(curTrack, scopeScheme_, s)) continue;
        trackLayouts.insert(s.layout);
        latestTrackLayout = s.layout;
      }
      if (trackLayouts.size() >= 2) {
        for (auto lid : trackLayouts) {
          layoutCombo_->addItem(fmt::layout(lid), QString::fromStdString(core::layoutToString(lid)));
        }
        int idx = layoutCombo_->findData(QString::fromStdString(scopeLayout_));
        if (idx < 0) {
          const core::KeyboardLayoutId defLayout =
              trackLayouts.count(settings_.layout) > 0 ? settings_.layout
              : latestTrackLayout                      ? *latestTrackLayout
                                                       : *trackLayouts.begin();
          scopeLayout_ = core::layoutToString(defLayout);
          idx = layoutCombo_->findData(QString::fromStdString(scopeLayout_));
        }
        if (idx < 0) idx = 0;
        layoutCombo_->setCurrentIndex(idx);
        scopeLayout_ = layoutCombo_->itemData(idx).toString().toStdString();
        layoutCombo_->setVisible(true);
      } else {
        scopeLayout_ = "all";
        layoutCombo_->setVisible(false);
      }
    } else {
      layoutCombo_->addItem(L("All layouts", "全部布局"), QStringLiteral("all"));
      for (auto lid : layouts) {
        layoutCombo_->addItem(fmt::layout(lid), QString::fromStdString(core::layoutToString(lid)));
      }
      int idx = layoutCombo_->findData(QString::fromStdString(scopeLayout_));
      if (idx < 0) {
        scopeLayout_ = "all";
        idx = 0;
      }
      layoutCombo_->setCurrentIndex(idx);
      layoutCombo_->setVisible(layouts.size() >= 2);
    }
  }
  refitFilterControls();
}

void StatsView::syncSourceCombos() {
  const v3::Track tr = effectiveStatsTrack();
  auto fill = [this, tr](QComboBox* combo) {
    if (!combo) return;
    const QSignalBlocker blk(combo);
    if (combo->count() >= 5) {
      combo->setItemText(0, L("All sources", "全部来源"));
      combo->setItemText(1, fmt::modeForTrack(core::Mode::Letter, tr));
      combo->setItemText(2, fmt::modeForTrack(core::Mode::Bigram, tr));
      combo->setItemText(3, fmt::modeForTrack(core::Mode::Test, tr));
      combo->setItemText(4, fmt::modeForTrack(core::Mode::Custom, tr));
    }
    combo->setToolTip(L("Training source", "训练来源"));
    const int idx = combo->findData(QString::fromStdString(settings_.statsMode));
    if (idx >= 0) combo->setCurrentIndex(idx);
  };
  fill(trendSourceCombo_);
  fill(recordsSourceCombo_);
}

v3::Track StatsView::effectiveStatsTrack() const {
  if (scopeTrack_ != "all") {
    return v3::parseTrack(scopeTrack_).value_or(v3::Track::En);
  }
  // If only one track exists in history, use it; otherwise fall back to active settings track.
  std::set<std::string> tracks;
  for (const auto& s : allSessions_) tracks.insert(s.track.empty() ? "en" : s.track);
  if (tracks.size() == 1) {
    return v3::parseTrack(*tracks.begin()).value_or(v3::Track::En);
  }
  return v3::parseTrack(settings_.track).value_or(v3::Track::En);
}

v3::SchemeId StatsView::effectiveStatsScheme() const {
  const v3::Track tr = effectiveStatsTrack();
  if (tr == v3::Track::En) return v3::SchemeId::None;
  if (tr == v3::Track::ZhQuanpin) return v3::SchemeId::Quanpin;
  if (!scopeScheme_.empty()) {
    if (auto sc = v3::parseSchemeId(scopeScheme_); sc && v3::isValidTrackScheme(tr, *sc)) {
      return *sc;
    }
  }
  for (auto it = cachedFiltered_.rbegin(); it != cachedFiltered_.rend(); ++it) {
    const v3::SchemeId sc = v3::parseSchemeId(it->schemeId).value_or(v3::SchemeId::None);
    if (v3::isValidTrackScheme(tr,sc)) return sc;
  }
  const v3::SchemeId cfg = v3::parseSchemeId(settings_.schemeId).value_or(v3::SchemeId::None);
  return v3::isValidTrackScheme(tr,cfg) ? cfg : v3::defaultSchemeForTrack(tr);
}

core::ScopeKey StatsView::effectiveV3ScopeKey(v3::Track tr, v3::SchemeId sc) const {
  core::KeyboardLayoutId layout = settings_.layout;
  if (scopeLayout_ != "all") {
    layout = core::tryParseLayout(scopeLayout_).value_or(settings_.layout);
  } else if (!cachedFiltered_.empty()) {
    std::set<core::KeyboardLayoutId> layouts;
    for (const auto& s : cachedFiltered_) layouts.insert(s.layout);
    if (layouts.size() == 1) layout = *layouts.begin();
  }

  if(scopeLayout_=="all") {
    for(auto it=cachedFiltered_.rbegin();it!=cachedFiltered_.rend();++it)
      if(it->schemeId==v3::toString(sc)) {layout=it->layout;break;}
  }
  return core::ScopeKey{layout, std::string(v3::toString(tr)), std::string(v3::toString(sc)), bankPartition_};
}

core::ScopeKey StatsView::currentStatsScope() const {
  return effectiveV3ScopeKey(effectiveStatsTrack(), effectiveStatsScheme());
}

std::vector<core::SessionRecord> StatsView::applyStatsModeFilter(const std::vector<core::SessionRecord>& in) const {
  if (settings_.statsMode == "all") return in;
  std::vector<core::SessionRecord> out;
  out.reserve(in.size());
  for (const auto& s : in) {
    if (core::modeToString(s.mode) == settings_.statsMode) out.push_back(s);
  }
  return out;
}

void StatsView::updateWeaknessSubTabs() {
  if (!weaknessSubGroup_) return;
  const v3::Track tr = effectiveStatsTrack();
  if (tr == v3::Track::En) {
    weaknessSubBtns_[0]->setText(L("Letters", "字母"));
    weaknessSubBtns_[1]->setText(L("Bigrams", "组合"));
    weaknessSubBtns_[2]->hide();
    if (weaknessSubIdx_ > 1) weaknessSubIdx_ = 0;
  } else if (tr == v3::Track::ZhQuanpin) {
    weaknessSubBtns_[0]->setText(L("Keys", "键位"));
    weaknessSubBtns_[1]->setText(L("Sounds", "声韵"));
    weaknessSubBtns_[2]->setText(L("Syllables", "音节"));
    weaknessSubBtns_[2]->show();
  } else if (tr == v3::Track::Code) {
    weaknessSubBtns_[0]->setText(L("Symbols", "符号"));
    weaknessSubBtns_[1]->setText(L("Pairs", "组合"));
    weaknessSubBtns_[2]->setText(L("Shift", "移位"));
    weaknessSubBtns_[2]->show();
  } else {
    weaknessSubBtns_[0]->setText(L("Keys", "键位"));
    weaknessSubBtns_[1]->setText(L("In-char", "字内"));
    weaknessSubBtns_[2]->setText(L("Cross-char", "跨字"));
    weaknessSubBtns_[2]->show();
  }
  if (auto* btn = weaknessSubGroup_->button(weaknessSubIdx_)) {
    const QSignalBlocker blk(weaknessSubGroup_);
    btn->setChecked(true);
  }
}

void StatsView::refreshManualFocus(const core::AppSettings& settings) {
  settings_.manualFocusByScope=settings.manualFocusByScope;
  settings_.manualLetter = settings.manualLetter;
  settings_.manualBigram = settings.manualBigram;
  tabDirty_[2] = true;
  if (currentTab() == 2) {
    populateWeaknessTab(cachedAgg_, cachedImp_, true);
    tabDirty_[2] = false;
  }
}

void StatsView::jumpToRecord(const QString& sessionId) {
  selectTab(4, /*silent=*/false);
  const int row = recordsModel_->rowForId(sessionId);
  if (row < 0) return;
  recordsTable_->selectRow(row);
  recordsTable_->scrollTo(recordsModel_->index(row, 0), QAbstractItemView::PositionAtCenter);
}

std::vector<core::SessionRecord> StatsView::activeFilteredSessions() const {
  return filterSessions();
}

std::vector<core::SessionRecord> StatsView::filterSessionsForScope(bool applyRange) const {
  const v3::Track curTrack = effectiveStatsTrack();
  const bool filterByScheme =
      (scopeTrack_ == "zh-shuangpin" || scopeTrack_ == "code") && !scopeScheme_.empty();
  std::vector<core::SessionRecord> scoped;
  scoped.reserve(allSessions_.size());
  for (const auto& s : allSessions_) {
    const std::string sTrack = s.track.empty() ? "en" : s.track;
    if (scopeTrack_ != "all" && sTrack != scopeTrack_) continue;
    if (filterByScheme && !sessionMatchesSchemeFilter(curTrack, scopeScheme_, s)) continue;
    if (scopeLayout_ != "all" && core::layoutToString(s.layout) != scopeLayout_) continue;
    if (scopeBank_ == "default") {
      if (s.source == "sandbox") continue;
    } else {
      if (!s.bankId || core::bankKey(s)!=bankBase_ || core::trainingScope(s).partitionId!=bankPartition_) continue;
    }
    scoped.push_back(s);
  }
  if (!applyRange) return scoped;
  const auto lastN = [&scoped](std::size_t n) -> std::vector<core::SessionRecord> {
    if (scoped.size() <= n) return scoped;
    return {scoped.end() - static_cast<std::ptrdiff_t>(n), scoped.end()};
  };
  const auto since = [&scoped](int64_t cutoff) {
    std::vector<core::SessionRecord> out;
    for (const auto& s : scoped) {
      if (s.startedAtMs >= cutoff) out.push_back(s);
    }
    return out;
  };
  const QDateTime now = QDateTime::currentDateTime();
  switch (settings_.statsRange) {
    case core::StatsRange::All: return scoped;
    case core::StatsRange::Today: return since(QDateTime(now.date(), QTime(0, 0)).toMSecsSinceEpoch());
    case core::StatsRange::Last7Days: return since(now.toMSecsSinceEpoch() - 7LL * 86400000LL);
    case core::StatsRange::Last30Days: return since(now.toMSecsSinceEpoch() - 30LL * 86400000LL);
    case core::StatsRange::Last10Sessions: return lastN(10);
    case core::StatsRange::Last30Sessions: return lastN(30);
  }
  return scoped;
}

std::vector<core::SessionRecord> StatsView::filterSessions() const {
  return filterSessionsForScope(true);
}

void StatsView::rebuildFilteredViews() {
  const auto scopeAll = filterSessionsForScope(false);
  cachedScopeTotal_ = scopeAll.size();
  auto filtered = filterSessionsForScope(true);
  const bool isUnfiltered = (filtered.size() == allSessions_.size());
  cachedAgg_ = isUnfiltered ? globalAgg_ : core::MetricsEngine::aggregate(filtered);
  cachedImp_ = isUnfiltered ? globalImpact_ : core::MetricsEngine::computeImpact(filtered);
  cachedEngine_.reset();
  cachedFullEngine_.reset();
  cachedFiltered_ = std::move(filtered);
  bigramShowAll_ = false;
  repopulateViews();
}

void StatsView::repopulateViews() {
  // No history at all: one unified first-run page instead of empty tabs.
  if (allSessions_.empty()) {
    rootStack_->setCurrentIndex(1);
    firstRunTitle_->setText(L("Your stats will appear here", "这里会显示你的统计"));
    firstRunProgress_->setText(L("0 of %1 calibration rounds", "已完成 0 / %1 组校准").arg(core::kColdSessions));
    firstRunBody_->setText(L("Type three short calibration rounds and WeakKey will reveal the keys, combinations and "
                             "error patterns that cost you the most time.",
                             "先完成 3 组简短的校准练习，WeakKey 就会揭示最耗时间的键位、组合与错误模式。"));
    // Reserve the wrapped height explicitly (stylesheet fonts arrive after the cached size hint).
    firstRunBody_->ensurePolished();
    firstRunBody_->setMinimumHeight(
        QFontMetrics(firstRunBody_->font())
            .boundingRect(QRect(0, 0, firstRunBody_->width(), 10000), Qt::TextWordWrap | Qt::AlignCenter,
                          firstRunBody_->text())
            .height() + 4);
    return;
  }
  rootStack_->setCurrentIndex(0);
  if (filterCountLabel_) {
    const auto count = static_cast<long long>(cachedFiltered_.size());
    const auto total = static_cast<long long>(cachedScopeTotal_);
    filterCountLabel_->setText(count < total
        ? L("%1 / %2 sessions", "%1 / %2 组").arg(groupedNumber(count), groupedNumber(total))
        : sessionsText(count));
  }
  if (resetFilterBtn_) {
    const std::string defaultTrack = settings_.track.empty() ? "en" : settings_.track;
    const bool schemeModified = schemeCombo_ && !schemeCombo_->isHidden() && !settings_.schemeId.empty() &&
                                scopeScheme_ != settings_.schemeId;
    const bool layoutModified = layoutCombo_ && !layoutCombo_->isHidden() &&
                                ((effectiveStatsTrack() == v3::Track::En && scopeLayout_ != "all") ||
                                 (effectiveStatsTrack() != v3::Track::En &&
                                  scopeLayout_ != core::layoutToString(settings_.layout)));
    resetFilterBtn_->setVisible(settings_.statsRange != core::StatsRange::All ||
                                settings_.statsMode != "all" ||
                                scopeTrack_ != defaultTrack ||
                                schemeModified ||
                                layoutModified ||
                                scopeBank_ != "default");
  }
  // Only the visible page is rebuilt now; the others refresh when they are first shown.
  markAllTabsDirty();
  refreshTabIfDirty(currentTab());
}

void StatsView::markAllTabsDirty() {
  tabDirty_.fill(true);
}

void StatsView::refreshTabIfDirty(int index) {
  if (index < 0 || index >= kTabCount || !tabDirty_[static_cast<size_t>(index)]) {
    return;
  }
  if (allSessions_.empty()) {
    return;  // first-run page is showing; nothing to populate yet
  }
  tabDirty_[static_cast<size_t>(index)] = false;
  populateTab(index);
}

void StatsView::populateTab(int index) {
  switch (index) {
    case 0: populateOverviewTab(cachedFiltered_, cachedAgg_, cachedImp_); break;
    case 1: populateTrendTab(cachedFiltered_); break;
    case 2: populateWeaknessTab(cachedAgg_, cachedImp_); break;
    case 3: populateErrorsTab(cachedAgg_); break;
    case 4: populateRecordsTab(cachedFiltered_); break;
    default: break;
  }
}

void StatsView::restyleForTheme() {
  const auto& pal = ThemeManager::instance().palette();
  confusionMatrixTable_->verticalHeader()->setStyleSheet(
      QStringLiteral("QHeaderView { border-radius: 0px; } QHeaderView::section:first { border-top-left-radius: 0px; } "
                     "QHeaderView::section:hover { background: %1; color: %2; }")
          .arg(ThemeManager::blendOver(pal.accentSoft, pal.surface).name(), pal.text.name()));
  if (statsNav_) {
    statsNav_->setStyleSheet(
        QStringLiteral("QListWidget#statsNav { background: transparent; border: none; padding: 0px; }"
                       "QListWidget#statsNav::item { height: %1px; padding: 0px 10px; margin: 0px 0px 2px 0px;"
                       "  border: none; border-radius: 8px; color: %2; background: transparent; }"
                       "QListWidget#statsNav::item:hover { background: %3; color: %4; }"
                       "QListWidget#statsNav::item:selected { background: %5; color: %4; }")
            .arg(kNavItemH)
            .arg(pal.textMuted.name(), pal.surfaceAlt.name(), pal.text.name(), pal.pill.name()));
  }
  refreshNavIcons();
  updateNavHint();
  refitFilterControls();
  // Static chrome is styled before the empty-history return: on a cold start nothing else would
  // style it until the user switches themes.
  if (sandboxBadge_) {
    sandboxBadge_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; padding:2px 8px; border-radius:9px; font-size:11px; font-weight:600;")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.focus.name()));
  }
  if (weaknessSegFrame_) {
    weaknessSegFrame_->setStyleSheet(
        QStringLiteral("QFrame#weaknessNavSeg { background: %1; border-radius: 8px; } "
                       "QFrame#weaknessNavSeg QPushButton { background: transparent; border: none; "
                       "border-radius: 6px; color: %2; font-size: 12px; font-weight: 500; padding: 0 12px; min-height: 0px; } "
                       "QFrame#weaknessNavSeg QPushButton:hover { color: %4; } "
                       "QFrame#weaknessNavSeg QPushButton:checked { background: %3; color: %4; font-weight: 600; }")
            .arg(pal.pill.name(), pal.text2.name(), pal.navSelected.name(), pal.text.name()));
  }
  if (weaknessSummaryLabel_) {
    weaknessSummaryLabel_->setStyleSheet(
        QStringLiteral("QLabel#weaknessSummaryLabel { color: %1; font-size: 12px; background: transparent; }")
            .arg(pal.textMuted.name()));
  }
  if (weaknessLimitedBadge_) {
    weaknessLimitedBadge_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; padding:2px 8px; border-radius:9px; font-size:11px; font-weight:600;")
            .arg(ThemeManager::blendOver(pal.focusSoft, pal.surface).name(), pal.focus.name()));
  }
  if (v3ShiftNoticeLabel_) {
    v3ShiftNoticeLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; background: transparent; padding: 2px 0;")
            .arg(pal.textMuted.name()));
  }
  if (v3ShiftCard_) {
    v3ShiftCard_->restyleForTheme();
  }
  if (allSessions_.empty()) {
    repopulateViews();
    return;
  }
  // Only views that bake palette colours into rich text / item brushes need a re-render; they are
  // rebuilt from the cached filtered snapshot (no aggregation or impact recomputation), the
  // visible one now and the others on first show.
  for (int idx : {0, 2, 3, 4}) tabDirty_[static_cast<size_t>(idx)] = true;
  refreshTabIfDirty(currentTab());
  positionMatrixCorner();
}

void StatsView::updateTrendHint() {
  if (trendHintLabel_) {
    const QString fullHint = TrendChartWidget::interactionHint();
    const QString shortHint = L("Pinch or scroll to zoom · Drag to pan", "捏合或滚轮缩放 · 拖拽平移");
    trendHintLabel_->setText(shortHint);
    trendHintLabel_->setToolTip(fullHint);
  }
}

void StatsView::positionMatrixCorner() {
  if (!confusionMatrixTable_ || !matrixCornerLabel_) {
    return;
  }
  const int fw = confusionMatrixTable_->frameWidth();
  // The corner caption sets the row-header width so "typed → / expected ↓" never clips.
  {
    QFont cf = matrixCornerLabel_->font();
    cf.setPixelSize(10);
    const QFontMetrics fm(cf);
    int textW = 0;
    for (const auto& line : matrixCornerLabel_->text().split(QLatin1Char('\n'))) textW = std::max(textW, fm.horizontalAdvance(line));
    confusionMatrixTable_->verticalHeader()->setMinimumWidth(std::max(48, textW + 14));
    confusionMatrixTable_->horizontalHeader()->setMinimumHeight(std::max(36, 2 * fm.height() + 8));
  }
  const int w = confusionMatrixTable_->verticalHeader()->isVisible() ? confusionMatrixTable_->verticalHeader()->width() : 0;
  const int h = confusionMatrixTable_->horizontalHeader()->height();
  const auto& pal = ThemeManager::instance().palette();
  matrixCornerLabel_->setStyleSheet(
      QStringLiteral("QLabel { background: %1; color: %2; font-size: 10px; border-top-left-radius: 7px;"
                     " border-bottom: 1px solid %3; }")
          .arg(pal.surfaceAlt.name(), pal.textMuted.name(), pal.border.name()));
  matrixCornerLabel_->setGeometry(fw, fw, std::max(0, w), std::max(0, h));
  matrixCornerLabel_->setVisible(w > 0 && h > 0 && confusionMatrixTable_->rowCount() > 0);
  matrixCornerLabel_->raise();
}

bool StatsView::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() == QEvent::MouseMove && confusionMatrixTable_ && confusionPairsTable_) {
    auto* header = confusionMatrixTable_->verticalHeader();
    const bool onHeader = watched == header->viewport();
    if (onHeader || watched == confusionPairsTable_->viewport()) {
      const int y = static_cast<QMouseEvent*>(event)->position().toPoint().y();
      const auto* item = onHeader ? confusionMatrixTable_->verticalHeaderItem(header->logicalIndexAt(y))
                                  : confusionPairsTable_->item(confusionPairsTable_->rowAt(y), 0);
      const bool clickable = item && item->data(kKeyIdRole).isValid();
      static_cast<QWidget*>(watched)->setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
  }
  // Expanded tables inside a scroll page: vertical wheel scrolls the page, not the table.
  if (event->type() == QEvent::Wheel) {
    if (QVariant target = watched->property(kWheelTargetProp); target.isValid()) {
      auto* we = static_cast<QWheelEvent*>(event);
      const QPoint d = we->pixelDelta().isNull() ? we->angleDelta() : we->pixelDelta();
      if (std::abs(d.y()) >= std::abs(d.x())) {
        if (auto* bar = qobject_cast<QScrollBar*>(target.value<QObject*>())) {
          QCoreApplication::sendEvent(bar, event);
          return true;
        }
      }
    }
  }
  if (event->type() == QEvent::Resize) {
    if ((lettersScroll_ && watched == lettersScroll_->viewport()) ||
        (bigramsScroll_ && watched == bigramsScroll_->viewport()) ||
        (v3WeaknessScroll_ && watched == v3WeaknessScroll_->viewport())) {
      updateScatterHeights();
    } else if (errorsScroll_ && watched == errorsScroll_->viewport()) {
      updateErrorsLayoutDirection();
    } else if (auto* tbl = qobject_cast<QTableWidget*>(watched); tbl && tbl->property("wkExpanded").toBool()) {
      if (tbl == letterTable_ || tbl == bigramTable_) fitFocusColumns(tbl, tbl == letterTable_);
      else if (tbl == v3WeaknessTable_) fitV3WeaknessColumns(tbl, effectiveStatsTrack() == v3::Track::Code && weaknessSubIdx_ == 2);
      fitTableHeight(tbl);
    }
  }
  if (watched == confusionMatrixTable_ &&
      (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show)) {
    QTimer::singleShot(0, this, &StatsView::positionMatrixCorner);
  } else if (recordsTable_ && watched == recordsTable_ && event->type() == QEvent::KeyPress) {
    auto* ke = static_cast<QKeyEvent*>(event);
    const QString id = selectedRecordId();
    if (!id.isEmpty() && (ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace)) {
      confirmDeleteRecord(id);
      return true;
    }
    if (!id.isEmpty() && (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)) {
      emit replaySessionRequested(id);
      return true;
    }
  } else if (recordsTable_ && watched == recordsTable_->viewport() && event->type() == QEvent::ContextMenu) {
    auto* ce = static_cast<QContextMenuEvent*>(event);
    const int row = recordsTable_->rowAt(ce->pos().y());
    if (row < 0) {
      return false;
    }
    recordsTable_->selectRow(row);
    const QString id = selectedRecordId();
    if (id.isEmpty()) {
      return false;
    }
    QMenu menu(this);
    QAction* replayAct = menu.addAction(L("Replay this round", "回放这一组"));
    QAction* drillAct = menu.addAction(L("Drill misses", "错词短训"));
    drillAct->setEnabled(recordDrillBtn_->isEnabled());
    menu.addSeparator();
    QAction* delAct = menu.addAction(L("Delete round…", "删除记录…"));
    QAction* chosen = menu.exec(ce->globalPos());
    if (chosen == replayAct) {
      emit replaySessionRequested(id);
    } else if (chosen == drillAct) {
      emit startDrillRequested(id);
    } else if (chosen == delAct) {
      confirmDeleteRecord(id);
    }
    return true;
  }
  return QWidget::eventFilter(watched, event);
}

QString StatsView::selectedRecordId() const {
  if (!recordsTable_) {
    return {};
  }
  const auto rows = recordsTable_->selectionModel() ? recordsTable_->selectionModel()->selectedRows()
                                                    : QModelIndexList{};
  if (rows.isEmpty()) {
    return {};
  }
  return rows.front().data(Qt::UserRole).toString();
}

void StatsView::updateRecordActions() {
  bool hasDrill = false;
  const auto selected = recordsTable_->selectionModel()->selectedRows();
  const QString id = selected.isEmpty() ? QString() : selected.front().data(Qt::UserRole).toString();
  const auto it=std::find_if(cachedFiltered_.begin(),cachedFiltered_.end(),
      [&](const auto& s){return s.id==id.toStdString();});
  if (!id.isEmpty() && it!=cachedFiltered_.end()) {
    const auto& session=*it;
    const auto summary = summaries_.find(session.id);
    if (session.mode != core::Mode::Custom && summary != summaries_.end()) {
      const std::string recTrack = session.track.empty() ? "en" : session.track;
      if (recTrack == "en" && !session.bankId) {
        hasDrill = !core::MetricsEngine::extractDrillWords(session, summary->second).empty();
      } else {
        hasDrill = !core::generateDrillV3(session, summary->second).drillWords.empty();
      }
    }
  }
  recordReplayBtn_->setEnabled(!id.isEmpty());
  recordDrillBtn_->setVisible(hasDrill);
  recordDrillBtn_->setEnabled(!id.isEmpty() && hasDrill);
  recordDrillBtn_->setToolTip(!id.isEmpty() && !hasDrill ? L("No clear missed or slow words in this round", "本组无明显错慢词")
                                                         : QString());
  recordDeleteBtn_->setEnabled(!id.isEmpty());
}

void StatsView::confirmDeleteRecord(const QString& recId) {
  const std::string idStd = recId.toStdString();
  const core::SessionRecord* rec = nullptr;
  for (const auto& s : allSessions_) {
    if (s.id == idStd) {
      rec = &s;
      break;
    }
  }
  if (rec == nullptr) {
    return;
  }
  core::SessionSummary m;
  if (auto it = summaries_.find(rec->id); it != summaries_.end()) {
    m = it->second;
  }
  QMessageBox box(this);
  box.setIcon(QMessageBox::Warning);
  box.setWindowTitle(L("Delete round", "删除练习记录"));
  box.setText(L("Delete this practice round?", "确定删除这组练习记录吗？"));
  const v3::Track delTr = v3::parseTrack(rec->track).value_or(v3::Track::En);
  const QString delUnit = v3::capabilities(delTr).isChinese
                              ? L("CPM", "字/分")
                              : (delTr == v3::Track::Code ? L("CPM", "字符/分") : QStringLiteral("WPM"));
  box.setInformativeText(
      L("%1 · %2 · %3 %4 · accuracy %5\nThis can't be undone.", "%1 · %2 · %3 %4 · 准确率 %5\n删除后无法恢复。")
          .arg(QDateTime::fromMSecsSinceEpoch(rec->startedAtMs).toString(QStringLiteral("yyyy-MM-dd HH:mm")),
               fmt::modeForTrack(rec->mode, delTr), QString::number(m.speed, 'f', 1), delUnit, fmtPct(m.acc)));
  QPushButton* cancelBtn = box.addButton(L("Cancel", "取消"), QMessageBox::RejectRole);
  QPushButton* confirmBtn = box.addButton(L("Delete", "确认删除"), QMessageBox::DestructiveRole);
  confirmBtn->setProperty("variant", QStringLiteral("danger"));
  repolishWidget(confirmBtn);
  box.setDefaultButton(cancelBtn);
  box.setEscapeButton(cancelBtn);
  box.exec();
  if (box.clickedButton() == confirmBtn) {
    emit deleteSessionRequested(recId);
  }
}

void StatsView::populateOverviewTab(const std::vector<core::SessionRecord>& filtered,
                                    const core::AggregateStats& agg,
                                    const core::ImpactModel& imp) {
  const auto& pal = ThemeManager::instance().palette();
  overviewTiles_[0]->setTitle(L("Avg WPM", "平均 WPM"));
  overviewTiles_[1]->setTitle(L("Accuracy", "平均准确率"));
  overviewTiles_[2]->setTitle(L("Rounds", "练习组数"));
  overviewTiles_[3]->setTitle(T("metric.rhythm_iqr"), L("Spread of keystroke intervals (IQR) — lower is steadier",
                                                        "击键间隔的稳健波动（IQR），越低越稳"));
  overviewTiles_[4]->setTitle(L("In-word time", "词内均值"), L("Average time per letter inside words, and the extra pause at word starts",
                                                             "词内字母的平均耗时，以及词首额外停顿"));
  if (filtered.empty()) {
    if (cachedScopeTotal_ == 0) {
      emptyTitle_->setText(L("No rounds on this track yet", "当前轨道还没有练习记录"));
      emptyBody_->setText(L("Switch back to practice to start building stats for %1.",
                            "前往练习页面完成第一组 %1 练习，这里就会开始生成统计。")
                              .arg(trackLabel(effectiveStatsTrack())));
      emptyActionBtn_->setText(L("Start practicing", "开始练习"));
    } else {
      emptyTitle_->setText(L("No rounds in this range", "这个范围内没有记录"));
      emptyBody_->setText(L("Nothing matches the current time range — widen the filter to see your history.",
                            "当前时间范围下没有练习记录，可以放宽筛选再看。"));
      emptyActionBtn_->setText(L("Reset filters", "重置筛选"));
    }
    overviewStack_->setCurrentIndex(1);
    return;
  }
  overviewStack_->setCurrentIndex(0);

  double sumWpm = 0.0;
  double bestWpm = 0.0;
  int64_t totalDurMs = 0;
  int totalKeys = 0;
  int totalOk = 0;
  double sumRhy = 0.0;
  int rhyCount = 0;
  double sumHes = 0.0;
  int count = 0;
  std::vector<const core::SessionSummary*> probes;  // chronological probe rounds

  for (const auto& s : filtered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    const auto& m = it->second;
    sumWpm += m.wpm;
    bestWpm = std::max(bestWpm, m.wpm);
    totalDurMs += m.durationMs;
    totalKeys += m.keys;
    totalOk += m.ok;
    if (m.rhythmIqr > 0.0) {
      sumRhy += m.rhythmIqr;
      ++rhyCount;
    }
    sumHes += static_cast<double>(m.hesitations);
    ++count;
    if (core::trainingPolicy(s).contributesProbe && m.hasProbe && m.probeSpeed > 0.0 && m.probeAcc) probes.push_back(&m);
  }

  const double avgWpm = count > 0 ? sumWpm / count : 0.0;
  const double avgAcc = totalKeys > 0 ? static_cast<double>(totalOk) / totalKeys : 0.0;
  const double avgRhy = rhyCount > 0 ? sumRhy / rhyCount : 0.0;
  const double avgHes = count > 0 ? sumHes / count : 0.0;
  const QString startGapStr = (agg.startLat > 0.0 && agg.meanLat > 0.0)
                                  ? QStringLiteral("+%1 ms").arg(std::round(agg.startLat - agg.meanLat), 0, 'f', 0)
                                  : QStringLiteral("—");

  // Single-track speed isolation (EN WPM vs ZH CPM) + multi-track cross-track summary.
  struct TrackAgg {
    int rounds = 0;
    int64_t durMs = 0;
    double sumSpeed = 0.0;
    double bestSpeed = 0.0;
    bool isZh = false;
  };
  std::map<std::string, TrackAgg> byTrack;
  for (const auto& s : filtered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    const std::string tr = s.track.empty() ? "en" : s.track;
    auto& ta = byTrack[tr];
    ta.isZh = v3::capabilities(tr).speedUnit!=v3::SpeedUnit::Wpm;
    ta.rounds += 1;
    ta.durMs += it->second.durationMs;
    double sp = it->second.speed;
    ta.sumSpeed += sp;
    ta.bestSpeed = std::max(ta.bestSpeed, sp);
  }
  const bool hasEn = byTrack.count("en") > 0;
  const bool hasZh = byTrack.count("code") > 0 || byTrack.count("zh-quanpin") > 0 || byTrack.count("zh-shuangpin") > 0;
  const bool mixedUnits = (hasEn && hasZh) || (byTrack.contains("code") && byTrack.size()>1);

  // Lightweight bottom cross-track strip (hidden when only 1 track has history).
  if (crossTrackCard_ && crossTrackLayout_) {
    while (QLayoutItem* item = crossTrackLayout_->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->setParent(nullptr);
        w->deleteLater();
      }
      delete item;
    }
    std::map<std::string, TrackAgg> allByTrack;
    for (const auto& s : allSessions_) {
      if (s.source == "sandbox") continue;
      auto it = summaries_.find(s.id);
      if (it == summaries_.end()) continue;
      const std::string tr = s.track.empty() ? "en" : s.track;
      auto& ta = allByTrack[tr];
      ta.isZh = v3::capabilities(tr).speedUnit != v3::SpeedUnit::Wpm;
      ta.rounds += 1;
      ta.durMs += it->second.durationMs;
      const double sp = it->second.speed;
      ta.sumSpeed += sp;
      ta.bestSpeed = std::max(ta.bestSpeed, sp);
    }
    const std::string curTrackStr = std::string(v3::toString(effectiveStatsTrack()));
    std::vector<std::pair<std::string, TrackAgg>> otherTracks;
    for (const auto& [tr, ta] : allByTrack) {
      if (tr != curTrackStr) otherTracks.emplace_back(tr, ta);
    }
    if (allByTrack.size() >= 2 && !otherTracks.empty()) {
      crossTrackCard_->setStyleSheet(
          QStringLiteral("QFrame#crossTrackStrip { border: none; border-top: 1px solid %1; background: transparent; }")
              .arg(pal.hair.name()));
      auto* prefix = new QLabel(L("Other tracks:", "其他轨道："), crossTrackCard_);
      prefix->setStyleSheet(
          QStringLiteral("QLabel { color: %1; font-size: 12px; background: transparent; padding-right: 2px; }")
              .arg(pal.textMuted.name()));
      crossTrackLayout_->addWidget(prefix);

      const QString btnStyle =
          QStringLiteral("QPushButton { background: transparent; border: none; border-radius: 5px; "
                         "padding: 3px 7px; color: %1; font-size: 12px; font-weight: 500; } "
                         "QPushButton:hover { background: %2; color: %3; }")
              .arg(pal.text2.name(), pal.pill.name(), pal.text.name());

      for (std::size_t i = 0; i < otherTracks.size(); ++i) {
        if (i > 0) {
          auto* sep = new QLabel(QStringLiteral("·"), crossTrackCard_);
          sep->setStyleSheet(
              QStringLiteral("QLabel { color: %1; font-size: 12px; background: transparent; }")
                  .arg(pal.textMuted.name()));
          crossTrackLayout_->addWidget(sep);
        }
        const auto& [tr, ta] = otherTracks[i];
        const double avgSp = ta.rounds > 0 ? ta.sumSpeed / ta.rounds : 0.0;
        const v3::Track parsedTr = v3::parseTrack(tr).value_or(v3::Track::En);
        const QString unit = v3::capabilities(parsedTr).isChinese
                                 ? L("CPM", "字/分")
                                 : (parsedTr == v3::Track::Code ? L("CPM", "字符/分") : QStringLiteral("WPM"));
        const QString label = QStringLiteral("%1 %2 · %3 %4 →")
                                  .arg(trackLabel(parsedTr), sessionsText(ta.rounds),
                                       QString::number(avgSp, 'f', 1), unit);
        auto* btn = new QPushButton(label, crossTrackCard_);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFlat(true);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setStyleSheet(btnStyle);
        btn->setToolTip(L("Switch to %1 stats", "切换到%1统计").arg(trackLabel(parsedTr)));
        const QString trLink = QStringLiteral("track:") + QString::fromStdString(tr);
        connect(btn, &QPushButton::clicked, this, [this, trLink]() { handleOverviewLink(trLink); });
        crossTrackLayout_->addWidget(btn);
      }
      crossTrackLayout_->addStretch(1);
      crossTrackCard_->show();
    } else {
      crossTrackCard_->hide();
    }
  }

  // Focus progress across the full history of the current ScopeKey (unaffected by time range filter).
  const v3::Track effTr = effectiveStatsTrack();
  const v3::SchemeId effSc = effectiveStatsScheme();
  const core::ScopeKey effScope = effectiveV3ScopeKey(effTr, effSc);
  const auto scopeAllSessions = filterSessionsForScope(false);
  std::map<std::string, core::FocusItemStatus> fsl;
  std::map<std::string, core::FocusItemStatus> fsb;

  focusTitle_->parentWidget()->setVisible(!mixedUnits && bankPartition_.empty());
  if (effTr == v3::Track::En) {
    if (scopeAllSessions.size() == allSessions_.size()) {
      fsl = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, allSessions_, globalImpact_, historyCache_);
      fsb = core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, allSessions_, globalImpact_, historyCache_);
    } else {
      const auto scopeImp = core::MetricsEngine::computeImpact(scopeAllSessions);
      fsl = core::AdaptiveEngine::computeFocusStatus(core::Mode::Letter, scopeAllSessions, scopeImp, nullptr);
      fsb = core::AdaptiveEngine::computeFocusStatus(core::Mode::Bigram, scopeAllSessions, scopeImp, nullptr);
    }
    auto toEntries = [](const std::map<std::string, core::FocusItemStatus>& fs) {
      std::vector<FocusProgressEntry> out;
      out.reserve(fs.size());
      for (const auto& [k, info] : fs) {
        const QString kq = QString::fromStdString(k);
        const QString delta = info.startExcess
                                  ? QStringLiteral("%1→%2 ms")
                                        .arg(std::round(*info.startExcess), 0, 'f', 0)
                                        .arg(std::round(info.excess), 0, 'f', 0)
                                  : QStringLiteral("%1 ms").arg(std::round(info.excess), 0, 'f', 0);
        out.push_back({kq, kq, delta, info.status});
      }
      return out;
    };
    if (focusLetterWidget_) {
      focusLetterWidget_->setEntries(fmt::mode(core::Mode::Letter), toEntries(fsl),
                                     [this](const QString& key) { emit openDetailRequested(true, key, {}); });
    }
    if (focusBigramWidget_) {
      focusBigramWidget_->setEntries(fmt::mode(core::Mode::Bigram), toEntries(fsb),
                                     [this](const QString& key) { emit openDetailRequested(false, key, {}); });
    }
  } else {
    const auto& fullEng = fullHistoryEngine(effScope);
    const auto fullImp = fullEng.metrics.impact();
    const auto& capsules = fullEng.capsules();

    std::vector<FocusProgressEntry> leftEntries;
    std::vector<FocusProgressEntry> rightEntries;
    std::unordered_set<std::string> seenKeys;

    auto classifyAndPush = [&](const std::string& k, core::FocusState st) {
      if (!seenKeys.insert(k).second) return;
      double curExcess = 0.0;
      if (auto uit = fullImp.units.find(k); uit != fullImp.units.end()) {
        curExcess = std::max(0.0, uit->second.latencyDeltaMs) + uit->second.errorCostMs;
      }
      QString delta;
      if (auto sit = fullEng.startExcess.find(k); sit != fullEng.startExcess.end()) {
        delta = QStringLiteral("%1→%2 ms")
                    .arg(std::round(sit->second), 0, 'f', 0)
                    .arg(std::round(curExcess), 0, 'f', 0);
      } else {
        delta = QStringLiteral("%1 ms").arg(std::round(curExcess), 0, 'f', 0);
      }
      FocusProgressEntry entry{QString::fromStdString(k), fmt::v3UnitLabel(k, effTr), delta, st};
      const bool isSingleKey = (k.size() == 1 && k != " ");
      if (effTr == v3::Track::ZhQuanpin) {
        if (isSingleKey || k.rfind("dim:", 0) == 0) leftEntries.push_back(std::move(entry));
        else if (k.rfind("syl:", 0) == 0) rightEntries.push_back(std::move(entry));
      } else if (effTr == v3::Track::ZhShuangpin) {
        if (isSingleKey || k.rfind("final:", 0) == 0) leftEntries.push_back(std::move(entry));
        else if (k.rfind("in_syllable:", 0) == 0 || k.rfind("cross_syllable:", 0) == 0) rightEntries.push_back(std::move(entry));
      } else if (effTr == v3::Track::Code) {
        if (k.rfind("sym:", 0) == 0) leftEntries.push_back(std::move(entry));
        else if (k.rfind("cpair:", 0) == 0) rightEntries.push_back(std::move(entry));
      }
    };

    for (const auto& [k, cap] : capsules) {
      classifyAndPush(k, capsuleFocusState(cap));
    }
    for (const auto& s : scopeAllSessions) {
      if (s.mode == core::Mode::Custom) continue;
      for (const auto& fk : s.focus) {
        if (!seenKeys.count(fk) && fullImp.units.contains(fk)) {
          classifyAndPush(fk, core::FocusState::Past);
        }
      }
    }

    QString leftTitle, rightTitle;
    if (effTr == v3::Track::ZhQuanpin) {
      leftTitle = L("Keys & Sounds", "键位与声韵");
      rightTitle = L("Syllables", "音节");
    } else if (effTr == v3::Track::ZhShuangpin) {
      leftTitle = L("Scheme keys", "方案键位");
      rightTitle = L("In- & Cross-char", "字内与跨字");
    } else {
      leftTitle = L("Symbols", "符号");
      rightTitle = L("Symbol pairs", "符号组合");
    }
    const auto openV3Focus = [this](const QString& key) { openScopedDetail(key); };
    if (focusLetterWidget_) focusLetterWidget_->setEntries(leftTitle, leftEntries, openV3Focus);
    if (focusBigramWidget_) focusBigramWidget_->setEntries(rightTitle, rightEntries, openV3Focus);
  }

  // Top bottlenecks
  const auto topLetters = core::AdaptiveEngine::rankImpact(core::Mode::Letter, imp);
  const auto topBigrams = core::AdaptiveEngine::rankImpact(core::Mode::Bigram, imp);

  auto renderBottlenecks = [&pal](const QString& typeStr, const std::vector<core::RankedImpact>& items,
                                  const std::map<std::string, core::FocusItemStatus>& fs) {
    if (items.empty()) {
      return QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough data yet", "数据还不够"));
    }
    QString html = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
    const size_t n = std::min<size_t>(5, items.size());
    for (size_t i = 0; i < n; ++i) {
      const auto& it = items[i];
      const QString kq = QString::fromStdString(it.key);
      QString pill;
      if (auto fit = fs.find(it.key); fit != fs.end() && fit->second.status != core::FocusState::Past) {
        pill = QStringLiteral(" ") + focusStatePillHtml(fit->second.status, pal);
      }
      html += QStringLiteral(
                  "<tr><td><a href='detail:%1:%2' style=\"font-family:%6;font-weight:700;color:%3;text-decoration:none;\">%2</a>%4</td>"
                  "<td align='right'>%5</td></tr>")
                  .arg(typeStr, htmlEsc(kq), pal.text.name(), pill,
                       L("+%1 ms · %2", "综合多 %1 ms · %2").arg(std::round(it.excess), 0, 'f', 0)
                           .arg(fmt::secondsPerThousand(it.impact / 1000.0)),
                       ThemeManager::monoCss());
    }
    html += QStringLiteral("</table>");
    return html;
  };

  // Recent error distribution
  std::vector<std::pair<core::ErrorKind, int>> kinds(agg.errorKinds.begin(), agg.errorKinds.end());
  std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  int totalErrs = 0;
  for (const auto& [k, c] : kinds) totalErrs += c;
  QString errHtml;
  if (kinds.empty() || totalErrs == 0) {
    errHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No misses recorded", "没有错误记录"));
  } else {
    errHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
    const size_t n = std::min<size_t>(5, kinds.size());
    for (size_t i = 0; i < n; ++i) {
      errHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2 · %3%</td></tr>")
                     .arg(htmlEsc(fmt::errorKind(kinds[i].first)), timesText(kinds[i].second))
                     .arg(std::round(100.0 * kinds[i].second / totalErrs), 0, 'f', 0);
    }
    errHtml += QStringLiteral("</table>");
  }

  const bool isSingleCode = (byTrack.size() == 1 && byTrack.count("code") > 0);
  const bool isSingleZh = !mixedUnits && hasZh && !hasEn && !isSingleCode;
  const QString singleUnit = isSingleZh ? L("CPM", "字/分")
                           : isSingleCode ? L("CPM", "字符/分")
                                          : QStringLiteral("WPM");

  // Progress card: earliest vs latest probe rounds (random common words only = fair comparison).
  if (probes.size() >= 4 && !mixedUnits) {
    const std::size_t k = std::min<std::size_t>(5, probes.size() / 2);
    double w0 = 0, a0 = 0, w1 = 0, a1 = 0;
    for (std::size_t i = 0; i < k; ++i) {
      w0 += probes[i]->probeSpeed;
      a0 += *probes[i]->probeAcc;
      w1 += probes[probes.size() - 1 - i]->probeSpeed;
      a1 += *probes[probes.size() - 1 - i]->probeAcc;
    }
    w0 /= static_cast<double>(k);
    w1 /= static_cast<double>(k);
    a0 /= static_cast<double>(k);
    a1 /= static_cast<double>(k);
    const auto delta = [&pal](double d, const QString& text) {
      const QColor c = d > 0.0 ? pal.ok : (d < 0.0 ? pal.err : pal.textMuted);
      return QStringLiteral("<span style='color:%1;font-weight:600;'>%2</span>").arg(c.name(), text);
    };
    const double dw = w1 - w0;
    const double da = (a1 - a0) * 100.0;
    progressBody_->setText(
        QStringLiteral("<table width='100%' cellspacing='0' cellpadding='2'><tr>"
                       "<td width='50%'><span style='font-size:20px;font-weight:700;'>%1 → %2</span> %7 &nbsp;%3</td>"
                       "<td width='50%'><span style='font-size:20px;font-weight:700;'>%4 → %5</span> &nbsp;%6</td>"
                       "</tr></table>")
            .arg(std::round(w0), 0, 'f', 0)
            .arg(std::round(w1), 0, 'f', 0)
            .arg(delta(dw, QStringLiteral("%1%2").arg(dw >= 0 ? QStringLiteral("+") : QString()).arg(dw, 0, 'f', 1)))
            .arg(fmtPct(a0), fmtPct(a1),
                 delta(da, L("%1%2 pts", "%1%2 个百分点").arg(da >= 0 ? QStringLiteral("+") : QString()).arg(da, 0, 'f', 1)),
                 singleUnit));
    progressNote_->setText(L("First %1 vs latest %1 probe rounds (random common words only)",
                             "最早 %1 组 vs 最近 %1 组探针（只算随机常用词部分）").arg(k));
    progressCard_->show();
  } else {
    progressCard_->hide();
  }

  if (mixedUnits) {
    overviewTiles_[0]->setTitle(L("Speed (by track)", "均速（分轨道）"));
    overviewTiles_[0]->setValue(QStringLiteral("—"));
    overviewTiles_[0]->setSubtitle(L("See cross-track rows below", "不混算 WPM/CPM，见下方汇总"));
  } else if (hasZh && !hasEn) {
    double sumCpm = 0.0;
    double bestCpm = 0.0;
    int zhRounds = 0;
    for (const auto& [_, ta] : byTrack) {
      sumCpm += ta.sumSpeed;
      bestCpm = std::max(bestCpm, ta.bestSpeed);
      zhRounds += ta.rounds;
    }
    const double avgCpm = zhRounds > 0 ? sumCpm / zhRounds : 0.0;
    overviewTiles_[0]->setTitle(isSingleCode ? L("Avg CPM", "平均字符/分") : L("Avg CPM", "平均净字/分"));
    overviewTiles_[0]->setValue(QString::number(avgCpm, 'f', 1));
    overviewTiles_[0]->setSubtitle(L("best %1", "最好一组 %1").arg(std::round(bestCpm), 0, 'f', 0));
  } else {
    overviewTiles_[0]->setTitle(L("Avg WPM", "平均 WPM"));
    overviewTiles_[0]->setValue(QString::number(avgWpm, 'f', 1));
    overviewTiles_[0]->setSubtitle(L("best %1", "最好一组 %1").arg(std::round(bestWpm), 0, 'f', 0));
  }
  overviewTiles_[1]->setValue(fmtPct(avgAcc),
                              core::isAccOk(avgAcc, settings_.targetAcc) ? MetricTile::Tone::Ok : MetricTile::Tone::Normal);
  overviewTiles_[1]->setSubtitle(L("target %1%", "目标 %1%").arg(settings_.targetAcc));
  overviewTiles_[2]->setValue(QString::number(filtered.size()));
  overviewTiles_[2]->setSubtitle(fmtDuration(totalDurMs));
  overviewTiles_[3]->setValue(rhyCount > 0 ? QStringLiteral("%1%").arg(std::round(avgRhy * 100.0), 0, 'f', 0)
                                           : QStringLiteral("—"));
  overviewTiles_[3]->setSubtitle(L("%1 hesitations / round", "平均卡顿 %1 处/组").arg(avgHes, 0, 'f', 1));
  const auto overviewBase = (isSingleZh || isSingleCode) ? core::computeTrackBaseStats(filtered) : core::TrackBaseStats{};
  if (isSingleZh || isSingleCode) {
    overviewTiles_[4]->setTitle(L("Avg keystroke", "平均击键间隔"),
                                L("Average interval between valid keystrokes", "有效击键之间的平均耗时"));
    const auto& base = overviewBase;
    overviewTiles_[4]->setValue(base.meanKeyLatMs
                                    ? QStringLiteral("%1 ms").arg(std::round(*base.meanKeyLatMs), 0, 'f', 0)
                                    : QStringLiteral("—"));
    if (isSingleCode) {
      overviewTiles_[4]->setSubtitle(
          base.symbolExtraMs ? L("symbols %1", "符号 %1").arg(fmtSignedMs(*base.symbolExtraMs))
                             : L("code rhythm baseline", "编程击键基准"));
    } else {
      QString zhSub;
      if (base.firstKeyExtraMs) {
        zhSub = L("first key %1", "首键 %1").arg(fmtSignedMs(*base.firstKeyExtraMs));
      } else {
        int unitCount = 0;
        int keyChars = 0;
        for (const auto& s : filtered) {
          if (s.mode == core::Mode::Custom) continue;
          for (const auto& u : core::decodedUnits(s)) {
            if (u.length > 0) {
              ++unitCount;
              keyChars += u.length;
            }
          }
        }
        if (unitCount > 0) {
          zhSub = L("avg %1 keys/char", "均码长 %1").arg(static_cast<double>(keyChars) / unitCount, 0, 'f', 1);
        } else {
          zhSub = L("pinyin input baseline", "拼音击键基准");
        }
      }
      overviewTiles_[4]->setSubtitle(zhSub);
    }
  } else {
    overviewTiles_[4]->setValue(agg.meanLat > 0.0 ? QStringLiteral("%1 ms").arg(std::round(agg.meanLat), 0, 'f', 0)
                                                  : QStringLiteral("—"));
    overviewTiles_[4]->setSubtitle(L("word start %1", "词首多停 %1").arg(startGapStr));
  }

  // Native rounded cards; rich text only inside them (no nested text browsers / scroll bars).
  const QString css = QStringLiteral(
                          "<style>"
                          ".muted { color:%1; font-size:12px; }"
                          "table.mini { width:100%; border-collapse:collapse; margin-top:2px; }"
                          "table.mini td { padding:4px 2px; border-top:1px solid %2; font-size:12px; }"
                          "</style>")
                          .arg(pal.textMuted.name(), pal.hair.name());
  const auto linkHtml = [&pal](const QString& href, const QString& text) {
    return QStringLiteral("<a href='%1' style='color:%2;text-decoration:none;font-size:12px;font-weight:600;'>%3</a>")
        .arg(href, pal.text.name(), text);
  };
  // Focus progress widgets already populated above.

  if (isSingleZh || isSingleCode) {
    const auto& eng = filteredEngine(effScope);
    const auto v3Imp = eng.metrics.impact();
    std::vector<std::pair<std::string, core::CausalReasonVM>> v3Ranked(v3Imp.units.begin(), v3Imp.units.end());
    std::sort(v3Ranked.begin(), v3Ranked.end(), [](const auto& a, const auto& b) {
      return core::impactBefore(a.second, a.first, b.second, b.first);
    });
    std::vector<std::pair<std::string, core::CausalReasonVM>> topWeak;
    std::unordered_set<std::string> seenWeakLabels;
    for (const auto& [k, vm] : v3Ranked) {
      if (!vm.hasSamples || !(vm.savedSecPerK > 0.0)) continue;
      bool matches = false;
      if (isSingleCode) {
        matches = (k.rfind("sym:", 0) == 0 || k.rfind("cpair:", 0) == 0);
      } else {
        for (int i = 0; i < 3; ++i) {
          if (core::matchesWeaknessSubTab(effTr, i, k)) {
            matches = true;
            break;
          }
        }
      }
      if (!matches) continue;
      const std::string lblKey = fmt::v3UnitLabel(k, effTr).toStdString();
      if (!seenWeakLabels.insert(lblKey).second) continue;
      topWeak.emplace_back(k, vm);
      if (topWeak.size() >= 5) break;
    }

    const auto& fullCapsules = fullHistoryEngine(effScope).capsules();
    QString v3Html;
    if (topWeak.empty()) {
      v3Html = QStringLiteral("<div class='muted'>%1</div>").arg(L("Not enough data yet", "数据还不够"));
    } else {
      v3Html = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
      for (const auto& [k, vm] : topWeak) {
        QString pill;
        if (auto cit = fullCapsules.find(k); cit != fullCapsules.end()) {
          const core::FocusState st = capsuleFocusState(cit->second);
          if (st == core::FocusState::Active || st == core::FocusState::Rest) {
            pill = QStringLiteral(" ") + focusStatePillHtml(st, pal);
          }
        }
        // Put font styling inside <a> (not on <td>) so table.mini td border-top hairline stays unbroken.
        QString savedCompact = fmt::secondsPerThousand(vm.savedSecPerK, v3::capabilities(effTr).speedUnit);
        savedCompact.replace(QStringLiteral(" / "), QStringLiteral("/"));
        v3Html += QStringLiteral("<tr><td><a href='%5' style=\"font-family:%1;font-weight:700;color:%2;text-decoration:none;\">%3</a>%6</td>"
                                 "<td align='right' style='white-space:nowrap;'>%4</td></tr>")
                      .arg(ThemeManager::monoCss(), pal.text.name(),
                           htmlEsc(fmt::v3UnitLabel(k, effTr)),
                           QStringLiteral("+%1 ms · %2")
                               .arg(std::round(vm.excessLowMs), 0, 'f', 0)
                               .arg(savedCompact),
                           fmt::detailHref(true, QString::fromStdString(k)),
                           pill);
      }
      v3Html += QStringLiteral("</table>");
    }
    bnLetterTitle_->setText(isSingleCode ? L("Core weaknesses", "核心弱项")
                                         : L("Core weaknesses", "核心弱项"));
    bnLetterBody_->setText(css + v3Html);
    bnLetterLink_->setText(linkHtml(QStringLiteral("tab:weakness"), L("All weaknesses →", "看全部弱项 →")));

    if (isSingleZh) {
      bnBigramTitle_->setText(L("Most missed words", "高频错词"));
      const auto zhErr = core::zhErrorCounts(filtered, "", effScope);
      std::vector<std::pair<std::string, int>> zhVec(zhErr.begin(), zhErr.end());
      std::sort(zhVec.begin(), zhVec.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
      });
      QString zhWordHtml;
      if (zhVec.empty()) {
        zhWordHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No missed words yet", "暂无打错的中文词"));
      } else {
        zhWordHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        for (size_t i = 0; i < std::min<size_t>(5, zhVec.size()); ++i) {
          zhWordHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                            .arg(htmlEsc(QString::fromStdString(zhVec[i].first)), timesText(zhVec[i].second));
        }
        zhWordHtml += QStringLiteral("</table>");
      }
      bnBigramBody_->setText(css + zhWordHtml);
      bnBigramLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Phonetic errors →", "看声韵混淆 →")));

      // Right column: phonetic/transfer axes first, fallback to physical key confusions (never contradict missed words).
      errMixTitle_->setText(L("Phonetic & key slips", "声韵与错误分布"));
      std::vector<std::pair<std::string, int>> phRows;
      for (const auto& [ax, cnt] : overviewBase.phonetic.counts) {
        if (cnt > 0) phRows.emplace_back(ax, cnt);
      }
      std::sort(phRows.begin(), phRows.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
      });
      if (!phRows.empty()) {
        errHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        for (std::size_t i = 0; i < std::min<std::size_t>(5, phRows.size()); ++i) {
          errHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
                         .arg(htmlEsc(fmt::phoneticAxis(phRows[i].first)), timesText(phRows[i].second));
        }
        errHtml += QStringLiteral("</table>");
      } else if (!overviewBase.confusions.empty()) {
        std::vector<std::pair<core::ConfusionKey, int>> pairs(overviewBase.confusions.begin(), overviewBase.confusions.end());
        std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        errHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        for (std::size_t i = 0; i < std::min<std::size_t>(5, pairs.size()); ++i) {
          const auto& [k, n] = pairs[i];
          errHtml += QStringLiteral("<tr><td><span style=\"font-family:%4;font-weight:600;\">%1 → %2</span></td><td align='right'>%3</td></tr>")
                         .arg(htmlEsc(fmt::visibleChar(static_cast<unsigned char>(k.target))),
                              htmlEsc(fmt::visibleChar(k.typed)), timesText(n), ThemeManager::monoCss());
        }
        errHtml += QStringLiteral("</table>");
      } else if (!zhVec.empty()) {
        errHtml = QStringLiteral("<div class='muted'>%1</div>")
                      .arg(L("Missed words did not map to a specific phonetic axis", "错词未归类到特定声韵混淆轴"));
      } else {
        errHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No misses recorded", "没有错误记录"));
      }
    } else {
      bnBigramTitle_->setText(L("Shift & bracket slips", "Shift 与括号痛点"));
      const auto& codeStats = overviewBase;
      const int ms = codeStats.shiftMissed, es = codeStats.shiftExtra, bm = codeStats.bracketMismatch;
      const int shiftedKnown = codeStats.leftShift + codeStats.rightShift;
      const bool hasPosture = shiftedKnown >= 3;
      QString codeErrHtml;
      if (ms + es + bm == 0 && !hasPosture) {
        codeErrHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No Shift or bracket slips", "暂无 Shift 或括号痛点"));
      } else {
        codeErrHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        if (ms > 0) codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(L("Missing Shift", "漏按 Shift"), timesText(ms));
        if (es > 0) codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(L("Extra Shift", "多按 Shift"), timesText(es));
        if (bm > 0) codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(L("Bracket mismatch", "括号错配"), timesText(bm));
        if (hasPosture) {
          const double ratio = static_cast<double>(codeStats.sameHandShift) / static_cast<double>(shiftedKnown);
          codeErrHtml += QStringLiteral("<tr><td>%1</td><td align='right'>%2 (%3/%4)</td></tr>")
                             .arg(L("Same-hand Shift", "同手 Shift 占比"), fmtPct(ratio))
                             .arg(codeStats.sameHandShift)
                             .arg(shiftedKnown);
        }
        codeErrHtml += QStringLiteral("</table>");
      }
      bnBigramBody_->setText(css + codeErrHtml);
      bnBigramLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Code error analysis →", "看编程错误分析 →")));

      errMixTitle_->setText(L("Top symbol slips", "高频误击符号对"));
      if (!overviewBase.confusions.empty()) {
        std::vector<std::pair<core::ConfusionKey, int>> pairs(overviewBase.confusions.begin(), overviewBase.confusions.end());
        std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        errHtml = QStringLiteral("<table class='mini' width='100%' cellspacing='0'>");
        for (std::size_t i = 0; i < std::min<std::size_t>(5, pairs.size()); ++i) {
          const auto& [k, n] = pairs[i];
          errHtml += QStringLiteral("<tr><td><span style=\"font-family:%4;font-weight:600;\">%1 → %2</span></td><td align='right'>%3</td></tr>")
                         .arg(htmlEsc(fmt::visibleChar(static_cast<unsigned char>(k.target))),
                              htmlEsc(fmt::visibleChar(k.typed)), timesText(n), ThemeManager::monoCss());
        }
        errHtml += QStringLiteral("</table>");
      } else {
        errHtml = QStringLiteral("<div class='muted'>%1</div>").arg(L("No symbol slips recorded", "暂无误击符号对"));
      }
    }
  } else {
    bnLetterTitle_->setText(L("Letters to work on", "最该练的字母"));
    bnBigramTitle_->setText(L("Bigrams to work on", "最该练的组合"));
    errMixTitle_->setText(L("Error mix", "最近错误分布"));
    bnLetterBody_->setText(css + renderBottlenecks(QStringLiteral("letter"), topLetters, fsl));
    bnBigramBody_->setText(css + renderBottlenecks(QStringLiteral("bigram"), topBigrams, fsb));
    bnLetterLink_->setText(linkHtml(QStringLiteral("tab:letters"), L("All letters →", "看全部字母 →")));
    bnBigramLink_->setText(linkHtml(QStringLiteral("tab:bigrams"), L("All bigrams →", "看全部组合 →")));
  }
  errMixBody_->setText(css + errHtml);
  errMixLink_->setText(linkHtml(QStringLiteral("tab:errors"), L("Error types →", "看错误类型 →")));
}

void StatsView::handleOverviewLink(const QString& link) {
  const QUrl url(link);
  const QString scheme = url.scheme();
  const QString path = url.path(QUrl::FullyDecoded);
  if (scheme == QStringLiteral("detail")) {
    if(auto parsed=fmt::parseDetailPath(path)) {
      if(effectiveStatsTrack()!=v3::Track::En)openScopedDetail(parsed->second);
      else emit openDetailRequested(parsed->first,parsed->second,{});
    }
  } else if (scheme == QStringLiteral("track")) {
    if (trackCombo_) {
      const int idx = trackCombo_->findData(path);
      if (idx >= 0) {
        trackCombo_->setCurrentIndex(idx);
      }
    }
  } else if (scheme == QStringLiteral("tab")) {
    if (path == QStringLiteral("letters")) {
      weaknessSubIdx_ = 0;
      updateWeaknessSubTabs();
      tabDirty_[2] = true;
    } else if (path == QStringLiteral("bigrams")) {
      weaknessSubIdx_ = 1;
      updateWeaknessSubTabs();
      tabDirty_[2] = true;
    }
    selectTab(tabNameToIndex(path.toStdString()), /*silent=*/false);
  }
}

void StatsView::populateTrendTab(const std::vector<core::SessionRecord>& filtered) {
  const auto modeFiltered = applyStatsModeFilter(filtered);
  bool allZh = !modeFiltered.empty();
  bool allCode = !modeFiltered.empty();
  bool allEn = !modeFiltered.empty();
  if (!modeFiltered.empty()) {
    for (const auto& s : modeFiltered) {
      const v3::Track tr = v3::parseTrack(s.track).value_or(v3::Track::En);
      if (!v3::capabilities(tr).isChinese) allZh = false;
      if (tr != v3::Track::Code) allCode = false;
      if (tr != v3::Track::En) allEn = false;
    }
  } else {
    const v3::Track eff = effectiveStatsTrack();
    allZh = v3::capabilities(eff).isChinese;
    allCode = (eff == v3::Track::Code);
    allEn = (eff == v3::Track::En);
  }
  const QString speedUnit = allZh ? L("CPM", "字/分")
                          : allCode ? L("CPM", "字符/分")
                          : allEn ? QStringLiteral("WPM")
                                  : L("Speed", "速度");
  if (trendMetricGroup_ && trendMetricGroup_->button(0)) {
    trendMetricGroup_->button(0)->setText(allZh ? L("CPM", "字/分 (CPM)")
                                        : allCode ? L("CPM", "字符/分 (CPM)")
                                        : allEn ? QStringLiteral("WPM")
                                                : L("Speed", "速度"));
  }
  trendChart_->setSpeedUnit(speedUnit);

  auto bankDisplayName = [this](const core::SessionRecord& row) -> QString {
    const auto& bankId=row.bankId;
    if (!bankId || bankId->empty()) return {};
    for (const auto& b : wordBanks_) {
      if (core::bankKey(b)==core::bankKey(row)) return QString::fromStdString(b.name);
    }
    return QString::fromStdString(*bankId);
  };

  std::vector<TrendPoint> pts;
  pts.reserve(modeFiltered.size());
  for (const auto& s : modeFiltered) {
    auto it = summaries_.find(s.id);
    if (it == summaries_.end()) continue;
    const v3::Track tr = v3::parseTrack(s.track).value_or(v3::Track::En);
    const bool isCpm = v3::capabilities(tr).speedUnit != v3::SpeedUnit::Wpm;
    TrendPoint tp;
    tp.sessionId = QString::fromStdString(s.id);
    tp.startedAtMs = s.startedAtMs;
    tp.wpm = isCpm ? it->second.speed : it->second.wpm;
    tp.pointSpeedUnit = v3::capabilities(tr).isChinese
                            ? L("CPM", "字/分")
                            : (tr == v3::Track::Code ? L("CPM", "字符/分") : QStringLiteral("WPM"));
    tp.accPct = it->second.acc * 100.0;
    tp.rhythmIqrPct = it->second.rhythmIqr * 100.0;
    if(it->second.hasProbe) tp.probeWpm=it->second.probeSpeed;
    if (it->second.hasProbe && it->second.probeAcc) {
      tp.probeAccPct = *it->second.probeAcc * 100.0;
    }
    tp.hesitations = it->second.hesitations;
    if (it->second.startLat && it->second.inLat && it->second.startN >= 5) {
      tp.wordInitialMs = *it->second.startLat - *it->second.inLat;
    }
    tp.keys = it->second.keys;
    tp.errors = it->second.errors;
    if (!s.focus.empty()) {
      QStringList focusList;
      focusList.reserve(static_cast<qsizetype>(s.focus.size()));
      for (const auto& f : s.focus) {
        focusList.push_back(fmt::v3UnitLabel(f,tr));
      }
      tp.focusSummary = focusList.join(QStringLiteral(" · "));
    }
    tp.paceWpm = s.pace;
    tp.modeLabel = fmt::modeForTrack(s.mode, tr);
    QStringList ctxParts;
    ctxParts << trackLabel(tr);
    if (tr == v3::Track::ZhShuangpin && !s.schemeId.empty()) {
      ctxParts << QString::fromStdString(s.schemeId);
    }
    if (const QString bn = bankDisplayName(s); !bn.isEmpty()) {
      ctxParts << bn;
    }
    tp.contextLabel = ctxParts.join(QStringLiteral(" · "));
    tp.drill = s.drill;
    pts.push_back(std::move(tp));
  }

  const auto metric = static_cast<TrendChartWidget::Metric>(trendMetricGroup_->checkedId());
  trendChart_->setMetric(metric);
  if (metric == TrendChartWidget::Metric::Accuracy) {
    trendChart_->setTargetLine(static_cast<double>(settings_.targetAcc),
                               L("Target %1%", "目标 %1%").arg(settings_.targetAcc));
  } else {
    trendChart_->setTargetLine(std::nullopt);
  }
  trendChart_->setPoints(pts);
}

const core::TrainingEngineV3& StatsView::filteredEngine(const core::ScopeKey& scope) {
  if(!cachedEngine_ || cachedEngine_->metrics.scope()!=scope) {
    cachedEngine_=std::make_shared<core::TrainingEngineV3>(scope);
    for(const auto& s:cachedFiltered_)cachedEngine_->append(s);
    if(syncClock)syncClock(*cachedEngine_);
  }
  return *cachedEngine_;
}

const core::TrainingEngineV3& StatsView::fullHistoryEngine(const core::ScopeKey& scope) {
  if (!cachedFullEngine_ || cachedFullEngine_->metrics.scope() != scope) {
    cachedFullEngine_ = std::make_shared<core::TrainingEngineV3>(scope);
    for (const auto& s : filterSessionsForScope(false)) cachedFullEngine_->append(s);
    if (syncClock) syncClock(*cachedFullEngine_);
  }
  return *cachedFullEngine_;
}

void StatsView::openScopedDetail(const QString& key) {
  DetailDialog::V3Context ctx;
  ctx.scope = currentStatsScope();
  ctx.track = effectiveStatsTrack();
  ctx.scheme = effectiveStatsScheme();
  const auto id = key.toStdString();
  const auto& fullEng = fullHistoryEngine(ctx.scope);
  const auto fullSnap = fullEng.metrics.impact();
  const auto& filtEng = filteredEngine(ctx.scope);
  const auto filtSnap = filtEng.metrics.impact();
  if (auto fit = filtSnap.units.find(id); fit != filtSnap.units.end()) {
    ctx.causal = fit->second;
  } else if (auto fullIt = fullSnap.units.find(id); fullIt != fullSnap.units.end()) {
    ctx.causal = fullIt->second;
  } else {
    return;
  }
  ctx.displayLabel = fmt::v3UnitLabel(id, ctx.track);
  // Mastery / focus capsule state always comes from full history (never lost on narrow time ranges).
  if (auto cit = fullEng.capsules().find(id); cit != fullEng.capsules().end()) {
    ctx.capsule = cit->second;
  }
  if (ctx.track == v3::Track::ZhShuangpin && id.rfind("final:", 0) == 0) {
    if (auto mit = fullSnap.mastery.levels.find(id); mit != fullSnap.mastery.levels.end()) {
      ctx.shuangpinFadeLevel = mit->second;
    } else if (auto mit2 = filtSnap.mastery.levels.find(id); mit2 != filtSnap.mastery.levels.end()) {
      ctx.shuangpinFadeLevel = mit2->second;
    } else {
      ctx.shuangpinFadeLevel = 0;
    }
    ctx.shuangpinSlotKey = key;
  }
  emit openV3DetailRequested(key, ctx);
}

void StatsView::populateWeaknessTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly) {
  updateWeaknessSubTabs();
  const v3::Track tr = effectiveStatsTrack();
  const v3::SchemeId sc = effectiveStatsScheme();

  // Compute v3 TrainingEngineV3 capsules & scope health from full history (independent of time range).
  const core::ScopeKey scope = effectiveV3ScopeKey(tr, sc);
  const auto& fullEng = fullHistoryEngine(scope);
  const auto& capsules = fullEng.capsules();

  bool anyLimited = false;
  QStringList practicingUnits;
  int practicingCount = 0;
  int retestCount = 0;
  constexpr int kSummaryUnits = 3;
  const auto addPracticing = [&](const QString& unit) {
    if (practicingCount++ < kSummaryUnits) practicingUnits << unit;
  };
  for (const auto& [unitKey, cap] : capsules) {
    if (!core::matchesWeaknessSubTab(tr, weaknessSubIdx_, unitKey)) continue;
    if (cap.flags.limitedCoverage) anyLimited = true;
    if (tr == v3::Track::En) continue;  // English status comes from computeFocusStatus below
    const core::FocusState st = capsuleFocusState(cap);
    if (st == core::FocusState::Rest) {
      ++retestCount;
    } else if (st == core::FocusState::Active) {
      addPracticing(fmt::v3UnitLabel(unitKey, tr));
    }
  }
  if (tr == v3::Track::En) {
    // Same source as the overview's focus-progress card, so both pages always agree.
    const auto status = core::AdaptiveEngine::computeFocusStatus(
        weaknessSubIdx_ == 0 ? core::Mode::Letter : core::Mode::Bigram, allSessions_, globalImpact_, historyCache_);
    for (const auto& [key, info] : status) {
      if (info.status == core::FocusState::Active) addPracticing(QString::fromStdString(key));
      else if (info.status == core::FocusState::Rest) ++retestCount;
    }
  }
  if (weaknessLimitedBadge_) {
    weaknessLimitedBadge_->setVisible(anyLimited);
  }
  if (weaknessSummaryLabel_) {
    QStringList parts;
    if (!practicingUnits.isEmpty()) {
      const QString names = practicingUnits.join(L(", ", "、"));
      const bool sharedPool = (tr == v3::Track::ZhQuanpin && (weaknessSubIdx_ == 0 || weaknessSubIdx_ == 1)) ||
                              (tr == v3::Track::ZhShuangpin && (weaknessSubIdx_ == 1 || weaknessSubIdx_ == 2));
      if (practicingCount > practicingUnits.size()) {
        const int countArg = I18n::instance().isChinese()
                                 ? practicingCount
                                 : practicingCount - static_cast<int>(practicingUnits.size());
        parts << (sharedPool ? L("In progress here · %1 and %2 more", "本页练习中 · %1 等 %2 项")
                             : L("Practicing %1 and %2 more", "正在练 %1 等 %2 项"))
                     .arg(names)
                     .arg(countArg);
      } else {
        parts << (sharedPool ? L("In progress here · %1", "本页练习中 · %1")
                             : L("Practicing %1", "正在练 %1"))
                     .arg(names);
      }
    }
    if (retestCount > 0) {
      parts << L("%1 to retest", "%1 项待复测").arg(retestCount);
    }
    weaknessSummaryLabel_->setText(parts.join(QStringLiteral(" · ")));
    weaknessSummaryLabel_->setVisible(!parts.isEmpty());
  }

  if (tr == v3::Track::En) {
    if (weaknessSubIdx_ == 0) {
      weaknessStack_->setCurrentIndex(0);
      populateLettersTab(agg, imp, focusOnly);
    } else {
      weaknessStack_->setCurrentIndex(1);
      populateBigramsTab(agg, imp, focusOnly);
    }
    return;
  }
  weaknessStack_->setCurrentIndex(2);
  populateV3WeaknessTab(tr, weaknessSubIdx_, focusOnly);
}

void StatsView::scrollWeaknessToTable() {
  if (!weaknessStack_) return;
  const int idx = weaknessStack_->currentIndex();
  QScrollArea* area = (idx == 0) ? lettersScroll_ : (idx == 1) ? bigramsScroll_ : v3WeaknessScroll_;
  QTableWidget* tbl = (idx == 0) ? letterTable_ : (idx == 1) ? bigramTable_ : v3WeaknessTable_;
  if (!area || !tbl) return;
  area->ensureWidgetVisible(tbl, 0, 24);
  if (QScrollBar* sb = area->verticalScrollBar()) {
    const int y = tbl->mapTo(area->widget(), QPoint(0, 0)).y();
    sb->setValue(std::max(0, y - 44));
  }
}

void StatsView::populateV3WeaknessTab(v3::Track track, int subTab, bool focusOnly) {
  if (!v3WeaknessTable_) return;
  const v3::SchemeId sc = effectiveStatsScheme();
  const core::ScopeKey scope = effectiveV3ScopeKey(track, sc);
  const bool isShiftSub = (track == v3::Track::Code && subTab == 2);
  const bool isLetterSub = v3SubTabIsLetter(track, subTab);
  const core::Mode subMode = isLetterSub ? core::Mode::Letter : core::Mode::Bigram;
  const bool isZh = v3::capabilities(track).isChinese;
  const QString unitSuffix = isZh ? T("metric.saved_per_1k_zh") : L("s / 1k chars", "秒 / 千字符");

  // Full-history engine drives mastery status, auto-focus recommendations, and manual focus state.
  const auto& fullEng = fullHistoryEngine(scope);
  const auto fullImpact = fullEng.metrics.impact();
  const auto& fullCapsules = fullEng.capsules();

  // Filtered engine drives period-scoped samples, latencies, error rates, and impact.
  const auto& filtEng = filteredEngine(scope);
  const auto impactV3 = filtEng.metrics.impact();

  const std::vector<std::string> recommended =
      isShiftSub ? std::vector<std::string>{}
                 : core::selectFocusV3Filtered(fullImpact, fullCapsules, subMode);
  const std::unordered_set<std::string> autoSet(recommended.begin(), recommended.end());
  const std::vector<std::string> emptyManual;
  const std::vector<std::string>& manual =
      isShiftSub ? emptyManual : settings_.manualFor(scope, subMode);
  const std::unordered_set<std::string> manualSet(manual.begin(), manual.end());

  // 1. Update Top Focus Control Bar (or Shift posture notice)
  rebuildV3FocusBar(track, subTab, scope, recommended);

  // 2. Shared Visualization Area: ShiftDiagnosticsCard vs ScatterPlotWidget
  if (isShiftSub) {
    if (v3ScatterCard_) v3ScatterCard_->hide();
    if (v3ShiftCard_) {
      v3ShiftCard_->show();
      if (!focusOnly) {
        const auto baseStats = core::computeTrackBaseStats(cachedFiltered_);
        v3ShiftCard_->setData(baseStats, [this](const QString& unitKey) { openScopedDetail(unitKey); });
      }
    }
    if (focusOnly) return;
  } else {
    if (v3ShiftCard_) v3ShiftCard_->hide();
    if (v3ScatterCard_) v3ScatterCard_->show();
  }

  // Collect matching filtered rows (needed for both scatter plot and full table rebuild)
  struct V3Row {
    std::string key;
    QString label;
    core::CausalReasonVM causal;
    std::optional<core::FocusCapsuleVM> capsule;
    bool wasPastFocus = false;
    std::optional<int> fadeLevel;
    bool canPin = false;
  };

  std::unordered_set<std::string> pastFocusSet;
  if (!focusOnly) {
    for (const auto& s : filterSessionsForScope(false)) {
      if (s.mode == core::Mode::Custom) continue;
      for (const auto& fk : s.focus) {
        if (!fullCapsules.contains(fk)) pastFocusSet.insert(fk);
      }
    }
  }

  std::vector<V3Row> rows;
  if (!focusOnly) cachedV3Details_.clear();

  for (const auto& [k, causal] : impactV3.units) {
    if (!core::matchesWeaknessSubTab(track, subTab, k)) continue;
    if (!causal.hasSamples && causal.attempts <= 0.0) continue;
    if (v3HideLowSamples_ && causal.rawAttempts < 5) continue;

    V3Row r;
    r.key = k;
    r.label = fmt::v3UnitLabel(k, track);
    r.causal = causal;
    if (auto cit = fullCapsules.find(k); cit != fullCapsules.end()) r.capsule = cit->second;
    r.wasPastFocus = (!r.capsule.has_value() && pastFocusSet.contains(k));
    if (track == v3::Track::ZhShuangpin && k.rfind("final:", 0) == 0) {
      if (auto mit = fullImpact.mastery.levels.find(k); mit != fullImpact.mastery.levels.end()) {
        r.fadeLevel = mit->second;
      } else if (auto mit2 = impactV3.mastery.levels.find(k); mit2 != impactV3.mastery.levels.end()) {
        r.fadeLevel = mit2->second;
      } else {
        r.fadeLevel = 0;
      }
    }
    r.canPin = !isShiftSub && core::validFocus(v3::toString(track), subMode, k);

    if (!focusOnly) {
      DetailDialog::V3Context ctx;
      ctx.scope = scope;
      ctx.track = track;
      ctx.scheme = sc;
      ctx.displayLabel = r.label;
      ctx.capsule = r.capsule;
      ctx.causal = r.causal;
      ctx.shuangpinFadeLevel = r.fadeLevel;
      if (r.fadeLevel) ctx.shuangpinSlotKey = QString::fromStdString(k);
      cachedV3Details_[k] = std::move(ctx);
    }
    rows.push_back(std::move(r));
  }

  std::sort(rows.begin(), rows.end(), [](const V3Row& a, const V3Row& b) {
    return core::impactBefore(a.causal, a.key, b.causal, b.key);
  });

  // Update ScatterPlotWidget for the 8 focusable sub-tabs
  if (!isShiftSub && v3Scatter_) {
    constexpr std::size_t kScatterCap = 40;
    const std::size_t totalEligible = rows.size();
    std::unordered_set<std::string> plotKeys;
    if (v3ScatterShowAll_ || totalEligible <= kScatterCap) {
      for (const auto& r : rows) plotKeys.insert(r.key);
    } else {
      for (std::size_t i = 0; i < std::min(kScatterCap, rows.size()); ++i) {
        plotKeys.insert(rows[i].key);
      }
      for (const auto& mk : manualSet) plotKeys.insert(mk);
      for (const auto& ak : autoSet) plotKeys.insert(ak);
    }

    std::vector<ScatterDatum> scatterData;
    scatterData.reserve(plotKeys.size());
    for (const auto& r : rows) {
      if (!plotKeys.contains(r.key)) continue;
      const double errRate = r.causal.attempts > 0.0 ? (r.causal.errors / r.causal.attempts) : 0.0;
      ScatterDatum sd;
      sd.key = QString::fromStdString(r.key);
      sd.label = r.label;
      sd.shortLabel = fmt::v3ShortLabel(r.key, track);
      sd.xMs = r.causal.latencyDeltaMs;
      sd.yErrPct = errRate * 100.0;
      sd.impactSec = r.causal.savedSecPerK;
      sd.sampleN = static_cast<int>(r.causal.rawAttempts);
      sd.isManual = manualSet.contains(r.key);
      sd.isAutoRecommended = autoSet.contains(r.key);
      sd.isFocus = sd.isManual || (manualSet.empty() && sd.isAutoRecommended);
      sd.errPenaltyMs = r.causal.errorCostMs;
      sd.unitSuffix = unitSuffix;
      sd.canPin = r.canPin;
      scatterData.push_back(std::move(sd));
    }
    markTopImpact(scatterData, 3);

    const QString subtitle = L("Latency vs. baseline × error rate", "比基线耗时 × 出错率");
    if (v3ScatterSubtitle_) {
      v3ScatterSubtitle_->setText(
          totalEligible > kScatterCap && !v3ScatterShowAll_
              ? L("%1 · Top %2 + focused", "%1 · 显示影响前 %2 项及已聚焦项").arg(subtitle).arg(kScatterCap)
              : subtitle);
    }
    if (v3ScatterTopToggleBtn_) {
      v3ScatterTopToggleBtn_->setVisible(totalEligible > kScatterCap);
      v3ScatterTopToggleBtn_->setText(
          v3ScatterShowAll_ ? L("Top %1 only", "仅看 Top %1").arg(kScatterCap)
                            : L("Show all (%1)", "查看全部 (%1)").arg(totalEligible));
    }
    v3Scatter_->setData(scatterData, QString(), !manualSet.empty());
  }

  // Fast path: focusOnly updates only focus bar, scatter highlights, and Col 7 cells — never rebuilds table or resets scroll!
  if (focusOnly) {
    updateV3FocusCells(track, subMode, manualSet);
    return;
  }

  // 3. Full rebuild of the 8-column rich interactive diagnostics table
  if (v3TableTitle_) {
    v3TableTitle_->setText(L("Diagnostic breakdown (%1)", "诊断明细（%1 项）").arg(rows.size()));
  }

  const auto& pal = ThemeManager::instance().palette();
  const QString lowSampleTip = L("Few samples (<5) — interpret with caution", "样本较少（< 5），仅供参考");

  {
    const QSignalBlocker hdrBlock(v3WeaknessTable_->horizontalHeader());
    v3WeaknessTable_->setSortingEnabled(false);
    v3WeaknessTable_->clear();
    v3WeaknessTable_->setColumnCount(8);
    v3WeaknessTable_->setHorizontalHeaderLabels({
        L("Unit", "诊断维度"),
        L("Samples", "样本"),
        L("Avg time", "平均耗时"),
        L("vs Baseline", "比基线耗时"),
        L("Errors", "出错率"),
        unitSuffix,
        L("Status", "状态"),
        L("Focus", "专练"),
    });
    v3WeaknessTable_->setRowCount(static_cast<int>(rows.size()));

    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      const auto& r = rows[static_cast<std::size_t>(i)];
      const bool lowSample = (r.causal.rawAttempts < 5);

      // Col 0: Unit
      auto* kItem = NumericTableItem::makeText(r.label, r.label);
      kItem->setData(kKeyIdRole, QString::fromStdString(r.key));
      kItem->setFont(ThemeManager::monoFont(12, QFont::Bold));

      // Col 1: Samples
      auto* nItem = new NumericTableItem(QString::number(r.causal.rawAttempts),
                                         static_cast<double>(r.causal.rawAttempts));

      // Col 2: Avg time
      const bool hasPred = r.causal.hasSamples && r.causal.predicted > 0.0;
      auto* avgItem = new NumericTableItem(
          hasPred ? QStringLiteral("%1 ms").arg(std::round(r.causal.predicted), 0, 'f', 0) : QStringLiteral("—"),
          hasPred ? r.causal.predicted : 0.0, !hasPred);

      // Col 3: vs Baseline (inline bar; negative values get 0.0 fraction -> no filled bar)
      auto* deltaItem = new NumericTableItem(fmtSignedMs(r.causal.latencyDeltaMs), r.causal.latencyDeltaMs);

      // Col 4: Error rate (shift:same_hand displays "—")
      const bool hideErr = (r.key == "shift:same_hand");
      const double errRate = r.causal.attempts > 0.0 ? (r.causal.errors / r.causal.attempts) : 0.0;
      auto* errItem = new NumericTableItem(hideErr ? QStringLiteral("—") : fmtPct(errRate),
                                           hideErr ? 0.0 : errRate, hideErr);

      // Col 5: Saved per 1k (eliminate walls of "0.0 s")
      const double impSec = r.causal.savedSecPerK;
      QString impText;
      bool impNull = false;
      if (impSec <= 0.0) {
        impText = QStringLiteral("—");
        impNull = true;
      } else if (impSec < 0.05) {
        impText = QStringLiteral("<0.1 s");
      } else {
        impText = QStringLiteral("%1 s").arg(impSec, 0, 'f', 1);
      }
      auto* impItem = new NumericTableItem(impText, impNull ? 0.0 : impSec, impNull);

      // Col 6: Status (from fullHistoryEngine capsules; 4 unified states + Shuangpin L0-L3)
      int statusCode = 0;
      QString stStr = QStringLiteral("—");
      if (r.capsule) {
        if (r.capsule->flags.stale) {
          statusCode = 4;
          stStr = L("Practiced before", "以前练过");
        } else if (r.capsule->flags.resting) {
          statusCode = 2;
          stStr = L("Retest", "待复测");
        } else {
          switch (r.capsule->phase) {
            case core::Phase::Active:
            case core::Phase::Relapsed:
              statusCode = 1;
              stStr = L("Practicing", "练习中");
              break;
            case core::Phase::PendingVerify:
            case core::Phase::ReviewDue:
              statusCode = 2;
              stStr = L("Retest", "待复测");
              break;
            case core::Phase::Done:
              statusCode = 3;
              stStr = L("Mastered", "已攻克");
              break;
          }
        }
      } else if (r.wasPastFocus) {
        statusCode = 4;
        stStr = L("Practiced before", "以前练过");
      }
      if (r.fadeLevel) {
        const QString lvl = QStringLiteral("L%1").arg(std::clamp(*r.fadeLevel, 0, 3));
        stStr = (statusCode == 0) ? lvl : (stStr + QStringLiteral(" · ") + lvl);
      }
      auto* stItem = NumericTableItem::makeText(stStr, stStr);
      stItem->setData(kV3StatusRole, statusCode);

      v3WeaknessTable_->setItem(i, 0, kItem);
      v3WeaknessTable_->setItem(i, 1, nItem);
      v3WeaknessTable_->setItem(i, 2, avgItem);
      v3WeaknessTable_->setItem(i, 3, deltaItem);
      v3WeaknessTable_->setItem(i, 4, errItem);
      v3WeaknessTable_->setItem(i, 5, impItem);
      v3WeaknessTable_->setItem(i, 6, stItem);

      if (lowSample) {
        for (int c = 0; c < 7; ++c) {
          if (auto* it = v3WeaknessTable_->item(i, c)) {
            it->setForeground(pal.textMuted);
            it->setData(kV3LowSampleRole, true);
            it->setToolTip(lowSampleTip);
          }
        }
      }
    }

    setBarFractions(v3WeaknessTable_, {3, 4, 5});
    updateV3FocusCells(track, subMode, manualSet);
    v3WeaknessTable_->setColumnHidden(kV3FocusColumn, isShiftSub);

    const int effectiveSortCol = (isShiftSub && v3SortCol_ == kV3FocusColumn) ? 5 : std::clamp(v3SortCol_, 0, 7);
    v3WeaknessTable_->setSortingEnabled(true);
    v3WeaknessTable_->sortByColumn(effectiveSortCol, v3SortOrder_);
  }

  fitV3WeaknessColumns(v3WeaknessTable_, isShiftSub);
  applyV3RowLimit();
  updateScatterHeights();
}

void StatsView::populateLettersTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly) {
  if (!focusOnly) letterTrends_ = computeTrendMap(cachedFiltered_, true);
  const auto& trends = letterTrends_;
  // What the next Letter round will actually practise: pinned items if any, else the automatic
  // recommendation computed on the full history (exactly as the session generator does).
  const auto recommended = nextRoundAutoFocus(core::Mode::Letter, allSessions_, globalImpact_, historyCache_);
  const std::unordered_set<std::string> autoSet(recommended.begin(), recommended.end());
  const auto& manualLetters = settings_.manualFor(currentStatsScope(), core::Mode::Letter);
  const std::unordered_set<std::string> manualSet(manualLetters.begin(), manualLetters.end());

  std::vector<ScatterDatum> scatterData;
  struct RowData {
    char key;
    int n;
    std::optional<double> lat;
    std::optional<double> exLat;
    double err;
    std::optional<double> sLat;
    double impSec;
    LatencyTrend trend;
    bool manual;
  };
  std::vector<RowData> rows;

  for (const auto& [ch, st] : agg.letters) {
    if (!core::isLowerLetter(ch) || st.n < 10) continue;
    const std::string ks(1, ch);
    RowData rd;
    rd.key = ch;
    rd.n = st.n;
    rd.lat = st.meanLat();
    rd.err = st.errRate();
    rd.sLat = (st.sLatN >= 3) ? st.wordInitialLat() : std::nullopt;
    rd.manual = manualSet.count(ks) > 0;
    if (auto it = trends.find(ks); it != trends.end()) rd.trend = it->second;

    double exErr = 0.0;
    if (auto it = imp.letters.find(ch); it != imp.letters.end()) {
      rd.exLat = it->second.exLatSigned;
      rd.impSec = it->second.impact / 1000.0;
      exErr = it->second.exErr;
    } else {
      rd.impSec = 0.0;
    }
    rows.push_back(rd);

    if (rd.exLat) {
      ScatterDatum sd;
      sd.key = QString(QChar(ch));
      sd.xMs = *rd.exLat;
      sd.yErrPct = rd.err * 100.0;
      sd.impactSec = rd.impSec;
      sd.sampleN = rd.n;
      sd.isAutoRecommended = autoSet.count(ks) > 0;
      sd.isManual = rd.manual;
      sd.errPenaltyMs = exErr;
      sd.categoryLabel = fmt::fingerForKey(static_cast<unsigned char>(ch), settings_.layout);
      // Samples / error rate / impact are already in the plot's own tooltip; only add the trend.
      sd.detailHint = trendText(rd.trend.change);
      scatterData.push_back(std::move(sd));
    }
  }
  markTopImpact(scatterData, 3);

  letterScatter_->setData(scatterData, L("Time vs. similar keys × error rate", "相对同类耗时 × 出错率"), !manualSet.empty());
  rebuildFocusChips(true, recommended);
  if (focusOnly) {
    updateFocusCells(letterTable_, manualSet);
    return;
  }

  const int sortCol = letterTable_->property("savedSortCol").isValid()
                          ? letterTable_->property("savedSortCol").toInt()
                          : 6;
  const auto sortOrd = letterTable_->property("savedSortOrder").isValid()
                           ? static_cast<Qt::SortOrder>(letterTable_->property("savedSortOrder").toInt())
                           : Qt::DescendingOrder;

  {
    const QSignalBlocker hdrBlock(letterTable_->horizontalHeader());
    letterTable_->setSortingEnabled(false);
    letterTable_->clear();
    letterTable_->setColumnCount(9);
    letterTable_->setHorizontalHeaderLabels(
        {L("Letter", "字母"), L("Count", "次数"), L("In-word", "词内耗时"), L("vs similar", "比同类耗时"),
         L("Errors", "出错率"), T("metric.word_initial"), T("metric.saved_per_1k"), L("Trend", "趋势"),
         L("Focus", "专练")});
    letterTable_->setRowCount(static_cast<int>(rows.size()));

    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
      const auto& rd = rows[static_cast<size_t>(r)];
      const QString kq(QChar(rd.key));
      auto* kItem = NumericTableItem::makeText(kq, kq);
      kItem->setData(kKeyIdRole, kq);
      kItem->setFont(ThemeManager::monoFont(13, QFont::Bold));

      letterTable_->setItem(r, 0, kItem);
      letterTable_->setItem(r, 1, new NumericTableItem(QString::number(rd.n), static_cast<double>(rd.n)));
      letterTable_->setItem(
          r, 2,
          new NumericTableItem(rd.lat ? QStringLiteral("%1 ms").arg(std::round(*rd.lat), 0, 'f', 0) : QStringLiteral("—"),
                               rd.lat.value_or(0.0), !rd.lat.has_value()));
      letterTable_->setItem(
          r, 3,
          new NumericTableItem(rd.exLat ? fmtSignedMs(*rd.exLat) : QStringLiteral("—"),
                               rd.exLat.value_or(0.0), !rd.exLat.has_value()));
      letterTable_->setItem(r, 4, new NumericTableItem(fmtPct(rd.err), rd.err));
      letterTable_->setItem(
          r, 5,
          new NumericTableItem(rd.sLat ? QStringLiteral("%1 ms").arg(std::round(*rd.sLat), 0, 'f', 0) : QStringLiteral("—"),
                               rd.sLat.value_or(0.0), !rd.sLat.has_value()));
      letterTable_->setItem(
          r, 6, new NumericTableItem(QStringLiteral("%1 s").arg(rd.impSec, 0, 'f', 1), rd.impSec));
      letterTable_->setItem(r, 7, trendItem(rd.trend));
    }

    setBarFractions(letterTable_, {2, 4, 6});
    updateFocusCells(letterTable_, manualSet);
    letterTable_->setSortingEnabled(true);
    letterTable_->sortByColumn(sortCol, sortOrd);
  }
  fitFocusColumns(letterTable_, true);
  fitTableHeight(letterTable_);
  updateScatterHeights();
}

void StatsView::populateBigramsTab(const core::AggregateStats& agg, const core::ImpactModel& imp, bool focusOnly) {
  const int minN = minBigramNSpin_->value();
  if (!focusOnly) bigramTrends_ = computeTrendMap(cachedFiltered_, false);
  const auto& trends = bigramTrends_;
  const auto recommended = nextRoundAutoFocus(core::Mode::Bigram, allSessions_, globalImpact_, historyCache_);
  const std::unordered_set<std::string> autoSet(recommended.begin(), recommended.end());
  const auto& manualBigrams = settings_.manualFor(currentStatsScope(), core::Mode::Bigram);
  const std::unordered_set<std::string> manualSet(manualBigrams.begin(), manualBigrams.end());

  struct RowData {
    std::string key;
    core::BigramCategory cat;
    int n;
    std::optional<double> lat;
    std::optional<double> exLat;
    double exErr;
    double err;
    double impSec;
    LatencyTrend trend;
    bool manual;
  };
  std::vector<RowData> rows;

  for (const auto& [bk, st] : agg.bigrams) {
    if (st.n < minN || bk.size() < 2) continue;
    RowData rd;
    rd.key = bk;
    rd.cat = core::KeyboardLayout::bigramCategory(bk[0], bk[1], settings_.layout);
    rd.n = st.n;
    rd.lat = st.meanLat();
    rd.err = st.errRate();
    rd.manual = manualSet.count(bk) > 0;
    rd.exErr = 0.0;
    rd.impSec = 0.0;
    if (auto it = trends.find(bk); it != trends.end()) rd.trend = it->second;
    if (auto it = imp.bigrams.find(bk); it != imp.bigrams.end()) {
      if (it->second.latN > 0.0) {
        rd.exLat = it->second.exLatSigned;
      }
      rd.exErr = it->second.exErr;
      rd.impSec = it->second.impact / 1000.0;
      if (!it->second.categoryWeights.empty()) rd.cat = it->second.cat;  // dominant category across layouts
    }
    rows.push_back(std::move(rd));
  }

  // Pick top 40 by impact + manual items for scatter
  std::vector<size_t> order(rows.size());
  for (size_t i = 0; i < rows.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&rows](size_t a, size_t b) {
    return rows[a].impSec > rows[b].impSec;
  });
  std::unordered_set<std::string> topPlot;
  for (size_t i = 0; i < std::min<size_t>(40, order.size()); ++i) {
    topPlot.insert(rows[order[i]].key);
  }
  for (const auto& mk : manualSet) topPlot.insert(mk);

  std::vector<ScatterDatum> scatterData;
  for (const auto& rd : rows) {
    if (!rd.exLat || !topPlot.count(rd.key)) continue;
    ScatterDatum sd;
    sd.key = QString::fromStdString(rd.key);
    sd.xMs = *rd.exLat;
    sd.yErrPct = rd.err * 100.0;
    sd.impactSec = rd.impSec;
    sd.sampleN = rd.n;
    sd.isAutoRecommended = autoSet.count(rd.key) > 0;
    sd.isManual = rd.manual;
    sd.errPenaltyMs = rd.exErr;
    sd.categoryLabel = fmt::category(rd.cat);
    sd.detailHint = trendText(rd.trend.change);
    scatterData.push_back(std::move(sd));
  }
  markTopImpact(scatterData, 4);

  bigramScatter_->setData(scatterData, L("Time vs. similar keys × error rate", "相对同类耗时 × 出错率"), !manualSet.empty());
  rebuildFocusChips(false, recommended);
  if (focusOnly) {
    updateFocusCells(bigramTable_, manualSet);
    return;
  }

  const int sortCol = bigramTable_->property("savedSortCol").isValid()
                          ? bigramTable_->property("savedSortCol").toInt()
                          : 6;
  const auto sortOrd = bigramTable_->property("savedSortOrder").isValid()
                           ? static_cast<Qt::SortOrder>(bigramTable_->property("savedSortOrder").toInt())
                           : Qt::DescendingOrder;

  {
    const QSignalBlocker hdrBlock(bigramTable_->horizontalHeader());
    bigramTable_->setSortingEnabled(false);
    bigramTable_->clear();
    bigramTable_->setColumnCount(9);
    bigramTable_->setHorizontalHeaderLabels(
        {L("Bigram", "组合"), L("Type", "类型"), L("Count", "次数"), L("Time", "耗时"), L("vs similar", "比同类耗时"),
         L("Errors", "出错率"), T("metric.saved_per_1k"), L("Trend", "趋势"), L("Focus", "专练")});
    bigramTable_->setRowCount(static_cast<int>(rows.size()));

    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
      const auto& rd = rows[static_cast<size_t>(r)];
      const QString kq = QString::fromStdString(rd.key);
      auto* kItem = NumericTableItem::makeText(kq, kq);
      kItem->setData(kKeyIdRole, kq);
      kItem->setFont(ThemeManager::monoFont(13, QFont::Bold));

      bigramTable_->setItem(r, 0, kItem);
      bigramTable_->setItem(r, 1, categoryItem(rd.cat));
      bigramTable_->setItem(r, 2, new NumericTableItem(QString::number(rd.n), static_cast<double>(rd.n)));
      bigramTable_->setItem(
          r, 3,
          new NumericTableItem(rd.lat ? QStringLiteral("%1 ms").arg(std::round(*rd.lat), 0, 'f', 0) : QStringLiteral("—"),
                               rd.lat.value_or(0.0), !rd.lat.has_value()));
      bigramTable_->setItem(
          r, 4,
          new NumericTableItem(rd.exLat ? fmtSignedMs(*rd.exLat) : QStringLiteral("—"),
                               rd.exLat.value_or(0.0), !rd.exLat.has_value()));
      bigramTable_->setItem(r, 5, new NumericTableItem(fmtPct(rd.err), rd.err));
      bigramTable_->setItem(
          r, 6, new NumericTableItem(QStringLiteral("%1 s").arg(rd.impSec, 0, 'f', 1), rd.impSec));
      bigramTable_->setItem(r, 7, trendItem(rd.trend));
    }

    setBarFractions(bigramTable_, {3, 5, 6});
    updateFocusCells(bigramTable_, manualSet);
    bigramTable_->setSortingEnabled(true);
    bigramTable_->sortByColumn(sortCol, sortOrd);
  }
  fitFocusColumns(bigramTable_, false);
  applyBigramRowLimit();
  updateScatterHeights();
}

void StatsView::populateErrorsTab(const core::AggregateStats& agg) {
  const auto& pal = ThemeManager::instance().palette();
  const auto layoutId = currentStatsScope().layout;

  // 0. Chinese Phonetic Confusion Card (hide zero-sample axes + real missed hanzi examples) + Shuangpin Transfer
  const v3::Track effTrack = effectiveStatsTrack();
  const bool isZhErrors = v3::capabilities(effTrack).isChinese;
  const bool isCodeErrors = (effTrack == v3::Track::Code);
  const auto baseErrors=core::computeTrackBaseStats(cachedFiltered_);
  if (zhPhoneticCard_ && zhPhoneticGrid_) {
    while (QLayoutItem* item = zhPhoneticGrid_->takeAt(0)) {
      if (QWidget* w = item->widget()) {
        w->hide();
        w->deleteLater();
      }
      delete item;
    }
    if (isZhErrors) {
      const v3::SchemeId sc = effectiveStatsScheme();
      const core::ScopeKey scope = effectiveV3ScopeKey(effTrack, sc);
      const auto& eng=filteredEngine(scope);
      const auto& counts = eng.metrics.impact().phonetic.counts;

      const char* kFixedAxes[] = {"flat_retroflex", "front_back_nasal", "initial_nl", "initial_fh", "yu_v"};
      int maxAxis = 0;
      for (const char* ax : kFixedAxes) {
        if (auto it = counts.find(ax); it != counts.end()) maxAxis = std::max(maxAxis, it->second);
      }
      QWidget* host = zhPhoneticGrid_->parentWidget();
      int row = 0;
      for (const char* ax : kFixedAxes) {
        const std::string axKey = ax;
        const int cnt = counts.count(axKey) ? counts.at(axKey) : 0;
        if (cnt <= 0) continue;  // Hide zero-sample axes instead of empty rows
        auto* name = new QLabel(fmt::phoneticAxis(axKey), host);
        name->setStyleSheet(QStringLiteral("font-weight: 600; background: transparent;"));
        auto* bar = new KindBar(maxAxis > 0 ? static_cast<double>(cnt) / maxAxis : 0.0, host);
        bar->setFixedWidth(180);
        auto* countLbl = new QLabel(timesText(cnt), host);
        countLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        enableTabularDigits(countLbl);
        zhPhoneticGrid_->addWidget(name, row, 0);
        zhPhoneticGrid_->addWidget(bar, row, 1, Qt::AlignVCenter);
        zhPhoneticGrid_->addWidget(countLbl, row, 2);
        ++row;
      }
      // Show real missed Chinese words via Wave A zhErrorCounts
      const auto zhErrCounts = core::zhErrorCounts(cachedFiltered_, "", scope);
      std::vector<std::pair<std::string, int>> missedWords(zhErrCounts.begin(), zhErrCounts.end());
      std::sort(missedWords.begin(), missedWords.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
      });
      if (row == 0 && missedWords.empty()) {
        auto* none = new QLabel(L("No Chinese phonetic or word slips recorded in this range.",
                                  "当前范围内暂无中文声韵混淆或错词记录。"), host);
        none->setProperty("role", QStringLiteral("muted"));
        repolishWidget(none);
        zhPhoneticGrid_->addWidget(none, 0, 0, 1, 3);
      } else if (!missedWords.empty()) {
        QStringList exParts;
        for (size_t i = 0; i < std::min<size_t>(6, missedWords.size()); ++i) {
          exParts << QStringLiteral("%1 (%2)").arg(QString::fromStdString(missedWords[i].first)).arg(missedWords[i].second);
        }
        auto* exLbl = new QLabel(
            L("Most missed words: %1", "最常打错的词：%1").arg(exParts.join(L(", ", "、"))), host);
        exLbl->setWordWrap(true);
        exLbl->setProperty("role", QStringLiteral("muted"));
        repolishWidget(exLbl);
        zhPhoneticGrid_->addWidget(exLbl, row, 0, 1, 3);
      }
      zhPhoneticGrid_->setColumnStretch(1, 1);
      zhPhoneticCard_->show();

      if (spTransferCard_ && spTransferBody_) {
        const int crossCnt = counts.count("cross_scheme") ? counts.at("cross_scheme") : 0;
        const int variantCnt = counts.count("scheme_variant") ? counts.at("scheme_variant") : 0;
        if (effTrack == v3::Track::ZhShuangpin && (crossCnt + variantCnt) > 0) {
          spTransferBody_->setText(
              L("Cross-scheme transfer slips: <b>%1</b> · Scheme variant slips: <b>%2</b>",
                "跨双拼方案迁移误按：<b>%1</b> 次 · 同方案变体键位误按：<b>%2</b> 次")
                  .arg(crossCnt)
                  .arg(variantCnt));
          spTransferCard_->show();
        } else {
          spTransferCard_->hide();
        }
      }
    } else {
      zhPhoneticCard_->hide();
      if (spTransferCard_) spTransferCard_->hide();
    }
  }

  // 1. Error kinds summary (track-isolated: hidden for ZH; Code-native for Code; EN adjacent/transposition for EN)
  while (QLayoutItem* item = errorKindsGrid_->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }
  QWidget* gridHost = errorKindsGrid_->parentWidget();
  if (isZhErrors) {
    if (errorKindsCard_) errorKindsCard_->hide();
  } else if (isCodeErrors) {
    if (errorKindsCard_) errorKindsCard_->show();
    errorKindsTitle_->setText(L("Code error analysis", "编程错误分析"));
    const int ms = baseErrors.shiftMissed, es = baseErrors.shiftExtra, bm = baseErrors.bracketMismatch;
    const int otherCodeErr = baseErrors.other;
    const int leftShift = baseErrors.leftShift, rightShift = baseErrors.rightShift;
    const int shiftedKnown = leftShift + rightShift, sameHandShift = baseErrors.sameHandShift;
    const int totalCodeErr = ms + es + bm + otherCodeErr;
    errorKindsNote_->setText(L("%1 first-try misses across code sessions", "编程记录中共 %1 次首次出错").arg(totalCodeErr));
    struct CodeRow { QString name; int count; QString tip; };
    std::vector<CodeRow> codeRows;
    if (ms > 0) codeRows.push_back({L("Missing Shift", "漏按 Shift"), ms,
                                    L("Hold opposite-hand Shift slightly before pressing the symbol.", "先稳住异手 Shift，再敲击目标符号。")});
    if (es > 0) codeRows.push_back({L("Extra Shift", "多按 Shift"), es,
                                    L("Release Shift cleanly before returning to lowercase or unshifted symbols.", "敲完大写/符号后及时松开 Shift，避免带出多余符号。")});
    if (bm > 0) codeRows.push_back({L("Bracket mismatch", "括号错配"), bm,
                                    L("Anchor right pinky reach on () [] {} to avoid adjacent bracket slips.", "稳住右手小指在 () [] {} 的落点，减少相邻括号误击。")});
    if (otherCodeErr > 0) codeRows.push_back({L("Other slips", "其他误击"), otherCodeErr,
                                              L("Check the confusion matrix below for specific character pairs.", "可结合下方混淆矩阵定位高频错键。")});
    int row = 0;
    auto* errSectionLbl = new QLabel(L("First-try errors", "首次错误"), gridHost);
    errSectionLbl->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 11.5px; font-weight: 600; background: transparent; }")
                                     .arg(pal.textMuted.name()));
    errorKindsGrid_->addWidget(errSectionLbl, row++, 0, 1, 4);
    if (codeRows.empty()) {
      auto* none = new QLabel(L("No code misses in the current range.", "当前筛选范围内没有编程错误记录。"), gridHost);
      none->setProperty("role", QStringLiteral("muted"));
      repolishWidget(none);
      errorKindsGrid_->addWidget(none, row++, 0, 1, 4);
    } else {
      for (const auto& cr : codeRows) {
        auto* name = new QLabel(cr.name, gridHost);
        name->setStyleSheet(QStringLiteral("font-weight: 600; background: transparent;"));
        auto* bar = new KindBar(totalCodeErr > 0 ? static_cast<double>(cr.count) / totalCodeErr : 0.0, gridHost);
        bar->setFixedWidth(160);
        auto* count = new QLabel(QStringLiteral("%1 · %2%").arg(timesText(cr.count)).arg(100.0 * cr.count / totalCodeErr, 0, 'f', 1), gridHost);
        count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        enableTabularDigits(count);
        auto* note = new ElidedLabel(cr.tip, gridHost);
        note->setProperty("role", QStringLiteral("muted"));
        note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        repolishWidget(note);
        errorKindsGrid_->addWidget(name, row, 0);
        errorKindsGrid_->addWidget(bar, row, 1, Qt::AlignVCenter);
        errorKindsGrid_->addWidget(count, row, 2);
        errorKindsGrid_->addWidget(note, row, 3);
        ++row;
      }
    }
    const auto cpIt = settings_.trackPrefs.find("code");
    const bool sameHandWarnOn = (cpIt != settings_.trackPrefs.end()) ? cpIt->second.codeSameHandWarn : true;
    if (shiftedKnown > 0) {
      auto* sep = new QFrame(gridHost);
      sep->setFrameShape(QFrame::HLine);
      sep->setFixedHeight(1);
      sep->setStyleSheet(QStringLiteral("QFrame { background: %1; border: none; margin: 4px 0px; }").arg(pal.hair.name()));
      errorKindsGrid_->addWidget(sep, row++, 0, 1, 4);

      auto* postureHdr = new QLabel(L("Shift posture observations (correct shifted keys, not counted as errors)",
                                      "手法观察（正确按出的 Shift 组合，不计入错误）"),
                                    gridHost);
      postureHdr->setStyleSheet(QStringLiteral("QLabel { color: %1; font-size: 11.5px; font-weight: 600; background: transparent; }")
                                    .arg(pal.textMuted.name()));
      errorKindsGrid_->addWidget(postureHdr, row++, 0, 1, 4);

      const double ratio = static_cast<double>(sameHandShift) / static_cast<double>(shiftedKnown);
      const QString summary = L("Left Shift: %1 · Right Shift: %2 · Same-hand Shift: %3 (%4/%5)",
                                "左 Shift：%1 · 右 Shift：%2 · 同手 Shift 占比：%3（%4/%5）")
                                  .arg(timesText(leftShift), timesText(rightShift), fmtPct(ratio))
                                  .arg(sameHandShift)
                                  .arg(shiftedKnown);
      const QString tipText =
          (sameHandWarnOn && shiftedKnown >= 3)
              ? QStringLiteral(" — ") +
                    (ratio > 0.25 ? L("try alternating opposite-hand Shift for less wrist strain.", "建议改用异手 Shift 以降低手腕负担。")
                                  : L("solid opposite-hand Shift habit.", "异手 Shift 手法很规范。"))
              : QString();
      auto* postureLbl = new QLabel(summary + tipText, gridHost);
      postureLbl->setWordWrap(true);
      postureLbl->setProperty("role", QStringLiteral("muted"));
      repolishWidget(postureLbl);
      errorKindsGrid_->addWidget(postureLbl, row++, 0, 1, 4);
    }
    errorKindsGrid_->setColumnStretch(3, 1);
  } else {
    if (errorKindsCard_) errorKindsCard_->show();
    errorKindsTitle_->setText(L("Error types", "错误类型"));
    std::vector<std::pair<core::ErrorKind, int>> kinds(agg.errorKinds.begin(), agg.errorKinds.end());
    std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    int totalErr = 0;
    for (const auto& [k, c] : kinds) totalErr += c;

    errorKindsNote_->setText(L("%1 first-try misses, classified by how the wrong key relates to its neighbours",
                               "共 %1 次首次出错，按打错键与前后字母关系自动分类").arg(totalErr));
    errorKindsNote_->setToolTip(errorKindsNote_->text());
    if (kinds.empty() || totalErr == 0) {
      auto* none = new QLabel(L("No misses in the current range.", "当前筛选范围内没有错误记录。"), gridHost);
      none->setProperty("role", QStringLiteral("muted"));
      repolishWidget(none);
      errorKindsGrid_->addWidget(none, 0, 0, 1, 4);
    } else {
      int row = 0;
      for (const auto& [kind, cnt] : kinds) {
        QStringList exList;
        if (auto it = agg.errorExamples.find(kind); it != agg.errorExamples.end()) {
          for (const auto& ex : it->second) exList.push_back(fmt::errorExample(ex));
        }
        const QString tip = fmt::errorKindTip(kind);
        const QString fullTip = exList.isEmpty() ? tip
                                                 : QStringLiteral("%1\n%2 %3").arg(tip, L("e.g.", "例："), exList.join(L(", ", "，")));
        auto* name = new QLabel(fmt::errorKind(kind), gridHost);
        name->setStyleSheet(QStringLiteral("font-weight: 600; background: transparent;"));
        name->setToolTip(fullTip);
        auto* bar = new KindBar(static_cast<double>(cnt) / totalErr, gridHost);
        bar->setFixedWidth(160);
        bar->setToolTip(fullTip);
        auto* count = new QLabel(QStringLiteral("%1 · %2%").arg(timesText(cnt)).arg(100.0 * cnt / totalErr, 0, 'f', 1),
                                 gridHost);
        count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        enableTabularDigits(count);
        auto* note = new ElidedLabel(tip, gridHost);
        note->setProperty("role", QStringLiteral("muted"));
        note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        note->setToolTip(fullTip);
        repolishWidget(note);
        errorKindsGrid_->addWidget(name, row, 0);
        errorKindsGrid_->addWidget(bar, row, 1, Qt::AlignVCenter);
        errorKindsGrid_->addWidget(count, row, 2);
        errorKindsGrid_->addWidget(note, row, 3);
        ++row;
      }
      errorKindsGrid_->setColumnStretch(3, 1);
    }
  }

  // 2. Confusion matrix (Top 12 targets x Top 10 typed + "other")
  struct ConfEntry {
    char target;
    char32_t typed;
    int count;
    std::optional<core::ConfusionMeta> meta;
  };
  std::vector<ConfEntry> confList;
  std::map<char, int> byTarget;
  int maxCell = 1;

  for (const auto& [k, cnt] : (isZhErrors||isCodeErrors?baseErrors.confusions:agg.confusions)) {
    ConfEntry ce{k.target, k.typed, cnt, std::nullopt};
    if (auto mit = agg.confMeta.find(k); mit != agg.confMeta.end()) ce.meta = mit->second;
    confList.push_back(ce);
    byTarget[ce.target] += cnt;
    maxCell = std::max(maxCell, cnt);
  }

  if (errorsPairCard_) {
    errorsPairCard_->setVisible(!confList.empty());
  }
  if (confList.empty()) {
    confusionMatrixTable_->clear();
    confusionMatrixTable_->setRowCount(0);
    confusionMatrixTable_->setColumnCount(0);
    confusionPairsTable_->clear();
    confusionPairsTable_->setRowCount(0);
    return;
  }

  std::vector<std::pair<char, int>> targetVec(byTarget.begin(), byTarget.end());
  std::sort(targetVec.begin(), targetVec.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  if (targetVec.size() > 12) targetVec.resize(12);

  std::set<char> topTargetSet;
  for (const auto& [ch, _] : targetVec) topTargetSet.insert(ch);

  std::map<char32_t, int> byTyped;
  for (const auto& ce : confList) {
    if (topTargetSet.count(ce.target)) {
      byTyped[ce.typed] += ce.count;
    }
  }
  std::vector<std::pair<char32_t, int>> typedVec(byTyped.begin(), byTyped.end());
  std::sort(typedVec.begin(), typedVec.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

  std::vector<char32_t> topCols;
  std::set<char32_t> extraCols;
  for (size_t i = 0; i < typedVec.size(); ++i) {
    if (i < 10) {
      topCols.push_back(typedVec[i].first);
    } else {
      extraCols.insert(typedVec[i].first);
    }
  }
  std::sort(topCols.begin(), topCols.end());
  const bool hasOther = !extraCols.empty();
  const auto glyph = [](char32_t c) { return c == U' ' ? QStringLiteral("␣") : fmt::visibleChar(c); };

  confusionMatrixTable_->clear();
  confusionMatrixTable_->setRowCount(static_cast<int>(targetVec.size()));
  confusionMatrixTable_->setColumnCount(static_cast<int>(topCols.size()) + (hasOther ? 1 : 0));

  // Preserve the raw expected key separately from localized labels (e.g. Space).
  const auto expectedItem = [isZhErrors,isCodeErrors](char target, const QString& label) {
    auto* item = new QTableWidgetItem(label);
    if (!isZhErrors && !isCodeErrors && core::isLowerLetter(target)) {
      const QString key = QString(QChar::fromLatin1(target));
      item->setData(kKeyIdRole, key);
      item->setToolTip(L("View letter details · %1", "查看字母详情 · %1").arg(key));
    }
    return item;
  };
  QStringList colHeaders;
  for (char32_t ch : topCols) colHeaders.push_back(glyph(ch));
  if (hasOther) colHeaders.push_back(L("Other", "其他"));

  confusionMatrixTable_->verticalHeader()->setVisible(true);
  confusionMatrixTable_->setHorizontalHeaderLabels(colHeaders);

  for (int r = 0; r < static_cast<int>(targetVec.size()); ++r) {
    const char targetCh = targetVec[static_cast<size_t>(r)].first;
    const char32_t target32 = static_cast<unsigned char>(targetCh);
    confusionMatrixTable_->setVerticalHeaderItem(r, expectedItem(targetCh, glyph(target32)));
    for (int c = 0; c < static_cast<int>(topCols.size()); ++c) {
      const char32_t typedCh = topCols[static_cast<size_t>(c)];
      const auto it = std::find_if(confList.begin(), confList.end(), [&](const ConfEntry& ce) {
        return ce.target == targetCh && ce.typed == typedCh;
      });
      auto* item = new QTableWidgetItem();
      item->setTextAlignment(Qt::AlignCenter);
      if (it != confList.end()) {
        item->setText(QString::number(it->count));
        const double ratio = static_cast<double>(it->count) / maxCell;
        QColor fg = pal.err;
        fg.setAlphaF(static_cast<float>(pal.dark ? (0.12 + ratio * 0.34) : (0.14 + ratio * 0.45)));
        const QColor blended = ThemeManager::blendOver(fg, pal.surface);
        item->setBackground(blended);
        item->setData(kMatrixBgRole, blended);
        const QString rel = fmt::relationForPair(target32, typedCh, layoutId, it->meta);
        item->setToolTip(L("Expected %1 → typed %2: %3%4", "应打 %1 → 实打 %2：%3%4")
                             .arg(fmt::visibleChar(target32), fmt::visibleChar(typedCh), timesText(it->count),
                                  rel.isEmpty() ? QString() : L(" (%1)", "（%1）").arg(rel)));
      }
      confusionMatrixTable_->setItem(r, c, item);
    }

    if (hasOther) {
      int otherSum = 0;
      QStringList details;
      for (const auto& ce : confList) {
        if (ce.target == targetCh && extraCols.count(ce.typed)) {
          otherSum += ce.count;
          details.push_back(QStringLiteral("%1(%2)").arg(fmt::visibleChar(ce.typed)).arg(ce.count));
        }
      }
      auto* item = new QTableWidgetItem();
      item->setTextAlignment(Qt::AlignCenter);
      if (otherSum > 0) {
        item->setText(QString::number(otherSum));
        const double ratio = std::min(1.0, static_cast<double>(otherSum) / maxCell);
        QColor fg = pal.err;
        fg.setAlphaF(static_cast<float>(pal.dark ? (0.12 + ratio * 0.34) : (0.12 + ratio * 0.35)));
        const QColor blended = ThemeManager::blendOver(fg, pal.surface);
        item->setBackground(blended);
        item->setData(kMatrixBgRole, blended);
        item->setToolTip(L("Other keys, %1 in total: %2", "其他误按共 %1 次：%2").arg(otherSum).arg(details.join(L(", ", "、"))));
      }
      confusionMatrixTable_->setItem(r, static_cast<int>(topCols.size()), item);
    }
  }
  fitTableHeight(confusionMatrixTable_);
  positionMatrixCorner();

  // 3. Top confusion pairs table
  std::sort(confList.begin(), confList.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
  const int pairCount = std::min<int>(12, static_cast<int>(confList.size()));

  confusionPairsTable_->clear();
  confusionPairsTable_->setColumnCount(3);
  confusionPairsTable_->setHorizontalHeaderLabels(
      {L("Expected → typed", "应打 → 实际"), L("Count", "次数"), L("Relation", "关系")});
  confusionPairsTable_->setRowCount(pairCount);

  for (int i = 0; i < pairCount; ++i) {
    const auto& ce = confList[static_cast<size_t>(i)];
    const char32_t target32 = static_cast<unsigned char>(ce.target);
    const QString pairTxt = QStringLiteral("%1 → %2").arg(fmt::visibleChar(target32), fmt::visibleChar(ce.typed));
    confusionPairsTable_->setItem(i, 0, expectedItem(ce.target, pairTxt));
    confusionPairsTable_->setItem(i, 1, new QTableWidgetItem(QString::number(ce.count)));
    confusionPairsTable_->setItem(i, 2, new QTableWidgetItem(fmt::relationForPair(target32, ce.typed, layoutId, ce.meta)));
  }
  confusionPairsTable_->resizeColumnsToContents();
  fitTableHeight(confusionPairsTable_);
  updateErrorsLayoutDirection();
}

void StatsView::populateRecordsTab(const std::vector<core::SessionRecord>& filtered) {
  const auto modeFiltered = applyStatsModeFilter(filtered);
  const QString selected = selectedRecordId();
  const int oldRow = recordsTable_->currentIndex().row();
  auto* scroll = recordsTable_->verticalScrollBar();
  const int position = resetRecordScroll_ ? 0 : scroll->value();
  recordsModel_->setSessions(modeFiltered, summaries_);
  const int total = recordsModel_->rowCount();
  recordsCountLabel_->setText(I18n::instance().isChinese() ? QStringLiteral("共 %1 组").arg(total) : sessionsText(total));
  int row = recordsModel_->rowForId(selected);
  if (row < 0 && !resetRecordScroll_ && !selected.isEmpty()) row = std::min(oldRow, total - 1);
  if (row >= 0) recordsTable_->selectRow(row);
  recordsTable_->doItemsLayout();
  scroll->setValue(position);
  resetRecordScroll_ = false;
  updateRecordActions();
}

// ---------------------------------------------------------------------------------------------
// Layout helpers
// ---------------------------------------------------------------------------------------------

// Filter combos are sized to their longest item and re-fitted on language / theme change.
void StatsView::refitFilterControls() {
  if (trackCombo_) fitComboBoxWidth(trackCombo_, kFilterBarH);
  if (schemeCombo_) fitComboBoxWidth(schemeCombo_, kFilterBarH);
  if (layoutCombo_) fitComboBoxWidth(layoutCombo_, kFilterBarH);
  if (bankCombo_) fitComboBoxWidth(bankCombo_, kFilterBarH);
  fitComboBoxWidth(rangeCombo_, kFilterBarH);
  if (trendSourceCombo_) fitComboBoxWidth(trendSourceCombo_, kFilterBarH);
  if (recordsSourceCombo_) fitComboBoxWidth(recordsSourceCombo_, kFilterBarH);
  fitSpinBoxWidth(minBigramNSpin_, QStringLiteral("200"), 28);
}

void StatsView::updateNavWidth() {
  if (!statsNav_) return;
  QFont bold = statsNav_->font();
  bold.setBold(true);
  const QFontMetrics fm(bold);
  int maxW = 0;
  for (int i = 0; i < statsNav_->count(); ++i) {
    if (const QListWidgetItem* item = statsNav_->item(i)) maxW = std::max(maxW, fm.horizontalAdvance(item->text()));
  }
  const int w = std::clamp(std::max(tokens::kStatsNavWidth, maxW + 52), 136, 164);
  statsNav_->setFixedWidth(w);
  navHint_->setFixedWidth(w);
}

void StatsView::updateNavHint() {
  if (!navHint_ || !navHintKey_ || !navHintText_) return;
  const auto& pal = ThemeManager::instance().palette();
  navHintKey_->setStyleSheet(
      QStringLiteral("QLabel#navHintEscBadge { background: %1; border: 1px solid %2; border-radius: 4px; "
                     "padding: 1px 5px; color: %3; font-size: 10px; font-weight: 600; }")
          .arg(pal.surfaceAlt.name(), pal.border.name(), pal.text2.name()));
  navHintText_->setText(L("to practice", "返回练习"));
  navHintText_->setStyleSheet(
      QStringLiteral("QLabel { color: %1; font-size: 11px; background: transparent; }")
          .arg(pal.textMuted.name()));
}

void StatsView::refreshNavIcons() {
  if (!statsNav_) return;
  const auto& pal = ThemeManager::instance().palette();
  const int cur = statsNav_->currentRow();
  for (int i = 0; i < statsNav_->count() && i < kTabCount; ++i) {
    if (QListWidgetItem* item = statsNav_->item(i)) {
      item->setIcon(makeNavIcon(i, i == cur ? pal.text : pal.textMuted));
    }
  }
}

// Scatter cards get a comfortable height from the page viewport: clamp(viewport − 140, 300, 440).
void StatsView::updateScatterHeights() {
  const auto fit = [](QScrollArea* scroll, ScatterPlotWidget* plot) {
    if (!scroll || !plot) return;
    const int h = std::clamp(scroll->viewport()->height() - 140, 300, 440);
    if (plot->height() != h || plot->minimumHeight() != h) plot->setFixedHeight(h);
  };
  fit(lettersScroll_, letterScatter_);
  fit(bigramsScroll_, bigramScatter_);
  fit(v3WeaknessScroll_, v3Scatter_);
}

// Expanded tables report their whole content height (header + visible rows [+ h-scrollbar]).
void StatsView::fitTableHeight(QTableWidget* table) {
  if (!table) return;
  QHeaderView* hh = table->horizontalHeader();
  QHeaderView* vh = table->verticalHeader();
  int h = 2 * table->frameWidth() + headerHeightOf(hh) + vh->length();
  // Room for the horizontal scroll bar only while columns really overflow (range > 0);
  // rangeChanged re-runs this fit.
  if (table->horizontalScrollBar()->maximum() > 0) {
    h += table->horizontalScrollBar()->sizeHint().height();
  }
  if (table->rowCount() == 0) {
    h += vh->defaultSectionSize();  // keep a one-row placeholder instead of collapsing to the header
  }
  if (table->minimumHeight() != h || table->maximumHeight() != h) {
    table->setFixedHeight(h);
  }
  if (!table->property("wkFitQueued").toBool()) {
    table->setProperty("wkFitQueued", true);
    QTimer::singleShot(0, table, [table]() {
      table->setProperty("wkFitQueued", false);
      QHeaderView* header = table->horizontalHeader();
      // Re-apply the stretch after content-sized columns / sorting so the last column fills the row.
      if (header->stretchLastSection()) {
        header->setStretchLastSection(false);
        header->setStretchLastSection(true);
      }
      QHeaderView* hh2 = table->horizontalHeader();
      QHeaderView* vh2 = table->verticalHeader();
      int h2 = 2 * table->frameWidth() + vh2->length() + headerHeightOf(hh2);
      if (table->horizontalScrollBar()->maximum() > 0) h2 += table->horizontalScrollBar()->sizeHint().height();
      if (table->rowCount() == 0) h2 += vh2->defaultSectionSize();
      if (table->minimumHeight() != h2 || table->maximumHeight() != h2) table->setFixedHeight(h2);
    });
  }
}

// Bigram details: full data stays in the table (so header sorting is global) but only the first
// kBigramRowLimit rows are shown until "Show all".
void StatsView::applyBigramRowLimit() {
  if (!bigramTable_) return;
  const int rows = bigramTable_->rowCount();
  for (int r = 0; r < rows; ++r) {
    bigramTable_->setRowHidden(r, !bigramShowAll_ && r >= kBigramRowLimit);
  }
  if (bigramShowAllBtn_) {
    bigramShowAllBtn_->setVisible(rows > kBigramRowLimit);
    bigramShowAllBtn_->setText(bigramShowAll_ ? L("Show top %1 only", "只看前 %1 项").arg(kBigramRowLimit)
                                              : L("Show all %1", "显示全部 %1 项").arg(rows));
  }
  fitTableHeight(bigramTable_);
}

void StatsView::applyV3RowLimit() {
  if (!v3WeaknessTable_) return;
  const int rows = v3WeaknessTable_->rowCount();
  for (int r = 0; r < rows; ++r) {
    v3WeaknessTable_->setRowHidden(r, !v3ShowAll_ && r >= kV3RowLimit);
  }
  if (v3ShowAllBtn_) {
    v3ShowAllBtn_->setVisible(rows > kV3RowLimit);
    v3ShowAllBtn_->setText(v3ShowAll_ ? L("Collapse (top %1)", "收起（仅看前 %1 项）").arg(kV3RowLimit)
                                      : L("Show all %1", "显示全部 %1 项").arg(rows));
  }
  fitTableHeight(v3WeaknessTable_);
}

// Matrix + pairs sit side by side (6:4) when the content area is at least 860 px wide.
void StatsView::updateErrorsLayoutDirection() {
  if (!errorsPairLayout_ || !errorsScroll_) return;
  // Measured without the gutter so a scroll bar coming or going cannot flip the direction.
  const QWidget* content = errorsScroll_->widget();
  const int right = content && content->layout() ? content->layout()->contentsMargins().right() : 0;
  const bool wide = errorsScroll_->viewport()->width() - right >= kErrorsSideBySideMinW - 8;
  const auto dir = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
  if (errorsPairLayout_->direction() != dir) {
    errorsPairLayout_->setDirection(dir);
    errorsPairLayout_->setStretch(0, wide ? 6 : 0);
    errorsPairLayout_->setStretch(1, wide ? 4 : 0);
    errorsPairLayout_->setSpacing(wide ? 16 : 12);
  }
}

void StatsView::rebuildFocusChips(bool isLetter, const std::vector<std::string>& recommended) {
  auto* stack = isLetter ? letterChipsStack_ : bigramChipsStack_;
  const core::ScopeKey scope = currentStatsScope();
  const auto& manual = settings_.manualFor(scope, isLetter ? core::Mode::Letter : core::Mode::Bigram);
  stack->setCurrentIndex(manual.empty() ? 0 : 1);
  if (manual.empty()) {
    QStringList keys;
    for (const auto& key : recommended) keys.append(QString::fromStdString(key));
    auto* label = static_cast<QLabel*>(stack->widget(0));
    label->setText(keys.isEmpty()
                       ? L("Click dot to pin (max 4) · Hold for details", "单击圆点指定专练（最多 4 个）· 长按看详情")
                       : L("Auto focus · %1", "自动推荐 · %1").arg(keys.join(QLatin1Char(' '))));
    return;
  }
  QWidget* host = stack->widget(1);
  auto* lay = qobject_cast<QHBoxLayout*>(host->layout());
  if (!lay) return;
  while (QLayoutItem* item = lay->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }

  constexpr int kCapacity = 4;
  auto* count = new QLabel(L("Pinned %1/%2", "专练 %1/%2").arg(manual.size()).arg(kCapacity), host);
  count->setProperty("role", QStringLiteral("muted"));
  repolishWidget(count);
  lay->addWidget(count);
  for (const auto& k : manual) {
    const QString key = QString::fromStdString(k);
    auto* chip = new QPushButton(QStringLiteral("%1 ×").arg(key), host);
    chip->setProperty("variant", QStringLiteral("chip"));
    chip->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setCheckable(true);
    chip->setChecked(true);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setMaximumHeight(24);
    chip->setToolTip(L("Unpin %1", "取消专练 %1").arg(key));
    repolishWidget(chip);
    connect(chip, &QPushButton::clicked, this,
            [this, isLetter, key, scope]() { emit toggleManualFocusRequested(isLetter, key, scope); });
    lay->addWidget(chip);
  }
  auto* clear = new QPushButton(L("Clear", "清空"), host);
  clear->setProperty("variant", QStringLiteral("ghost"));
  clear->setCursor(Qt::PointingHandCursor);
  clear->setFocusPolicy(Qt::NoFocus);
  clear->setMaximumHeight(24);
  clear->setToolTip(L("Unpin all and let WeakKey pick again", "清除全部手动专练，改回自动选择重点"));
  repolishWidget(clear);
  connect(clear, &QPushButton::clicked, this,
          [this, isLetter, scope]() { emit clearManualFocusRequested(isLetter, scope); });
  lay->addWidget(clear);
}

void StatsView::rebuildV3FocusBar(v3::Track track, int subTab, const core::ScopeKey& scope,
                                  const std::vector<std::string>& recommended) {
  if (!v3FocusChipsHost_ || !v3ShiftNoticeLabel_) return;
  const bool isShiftSub = (track == v3::Track::Code && subTab == 2);
  v3FocusChipsHost_->setVisible(!isShiftSub);
  v3ShiftNoticeLabel_->setVisible(isShiftSub);
  if (isShiftSub) return;

  auto* lay = qobject_cast<QHBoxLayout*>(v3FocusChipsHost_->layout());
  if (!lay) return;
  while (QLayoutItem* item = lay->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }

  const bool isLetterSub = v3SubTabIsLetter(track, subTab);
  const core::Mode subMode = isLetterSub ? core::Mode::Letter : core::Mode::Bigram;
  const auto& manual = settings_.manualFor(scope, subMode);
  constexpr int kCapacity = 4;

  QString sharedPoolTag;
  QString otherSubTabName;
  if (track == v3::Track::ZhQuanpin && (subTab == 0 || subTab == 1)) {
    sharedPoolTag = L(" (keys + initials/finals)", "（键位+声韵共用）");
    otherSubTabName = (subTab == 0) ? L("Initials/Finals", "声韵") : L("Keys", "键位");
  } else if (track == v3::Track::ZhShuangpin && (subTab == 1 || subTab == 2)) {
    sharedPoolTag = L(" (in + cross-char)", "（字内+跨字共用）");
    otherSubTabName = (subTab == 1) ? L("Cross-char", "跨字连接") : L("In-syllable", "字内连接");
  }
  const auto addOtherTabNoteIfNeeded = [&](const std::vector<std::string>& items) {
    if (otherSubTabName.isEmpty() || items.empty()) return;
    const bool anyHere = std::any_of(items.begin(), items.end(), [&](const std::string& id) {
      return core::matchesWeaknessSubTab(track, subTab, id);
    });
    if (!anyHere) {
      auto* note = new QLabel(L("· all on %1 tab", "· 当前均在「%1」页").arg(otherSubTabName), v3FocusChipsHost_);
      note->setProperty("role", QStringLiteral("muted"));
      repolishWidget(note);
      lay->addWidget(note);
    }
  };

  if (manual.empty()) {
    if (recommended.empty()) {
      auto* hint = new QLabel(
          L("Click a dot or '+ Pin' to focus (max 4)", "单击散点或表格「+ 专练」指定重点（最多 4 项）"),
          v3FocusChipsHost_);
      hint->setProperty("role", QStringLiteral("muted"));
      repolishWidget(hint);
      lay->addWidget(hint);
      lay->addStretch(1);
      return;
    }
    auto* lbl = new QLabel(L("Auto focus%1", "自动推荐%1").arg(sharedPoolTag), v3FocusChipsHost_);
    lbl->setProperty("role", QStringLiteral("muted"));
    repolishWidget(lbl);
    lay->addWidget(lbl);

    for (const auto& id : recommended) {
      const QString key = QString::fromStdString(id);
      const QString label = fmt::v3UnitLabel(id, track);
      auto* chip = new QPushButton(label, v3FocusChipsHost_);
      chip->setProperty("variant", QStringLiteral("chip"));
      chip->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
      chip->setCursor(Qt::PointingHandCursor);
      chip->setFocusPolicy(Qt::NoFocus);
      chip->setMaximumHeight(24);
      chip->setToolTip(L("View details for %1", "查看 %1 详情").arg(label));
      repolishWidget(chip);
      connect(chip, &QPushButton::clicked, this, [this, key]() { openScopedDetail(key); });
      lay->addWidget(chip);
    }
    addOtherTabNoteIfNeeded(recommended);
    lay->addStretch(1);
    return;
  }

  auto* count = new QLabel(
      L("Pinned %1/%2%3", "手动专练 %1/%2%3").arg(manual.size()).arg(kCapacity).arg(sharedPoolTag),
      v3FocusChipsHost_);
  count->setProperty("role", QStringLiteral("muted"));
  repolishWidget(count);
  lay->addWidget(count);

  for (const auto& id : manual) {
    const QString key = QString::fromStdString(id);
    const QString label = fmt::v3UnitLabel(id, track);
    auto* chip = new QPushButton(QStringLiteral("%1 ×").arg(label), v3FocusChipsHost_);
    chip->setProperty("variant", QStringLiteral("chip"));
    chip->setFont(ThemeManager::monoFont(12, QFont::DemiBold));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setCheckable(true);
    chip->setChecked(true);
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setMaximumHeight(24);
    chip->setToolTip(L("Unpin %1", "取消专练 %1").arg(label));
    repolishWidget(chip);
    connect(chip, &QPushButton::clicked, this,
            [this, isLetterSub, key, scope]() { emit toggleManualFocusRequested(isLetterSub, key, scope); });
    lay->addWidget(chip);
  }
  addOtherTabNoteIfNeeded(manual);

  auto* restoreBtn = new QPushButton(L("Auto", "恢复自动"), v3FocusChipsHost_);
  restoreBtn->setObjectName(QStringLiteral("v3RestoreAutoBtn"));
  restoreBtn->setProperty("variant", QStringLiteral("ghost"));
  restoreBtn->setCursor(Qt::PointingHandCursor);
  restoreBtn->setFocusPolicy(Qt::NoFocus);
  restoreBtn->setMaximumHeight(24);
  restoreBtn->setToolTip(L("Unpin all and let WeakKey pick again", "清除全部手动专练，恢复自动推荐"));
  repolishWidget(restoreBtn);
  connect(restoreBtn, &QPushButton::clicked, this,
          [this, isLetterSub, scope]() { emit clearManualFocusRequested(isLetterSub, scope); });
  lay->addWidget(restoreBtn);
  lay->addStretch(1);
}

void StatsView::updateV3FocusCells(v3::Track track, core::Mode subMode,
                                   const std::unordered_set<std::string>& manual) {
  if (!v3WeaknessTable_ || v3WeaknessTable_->columnCount() <= kV3FocusColumn) return;
  const bool sorting = v3WeaknessTable_->isSortingEnabled() &&
                       v3WeaknessTable_->horizontalHeader()->sortIndicatorSection() == kV3FocusColumn;
  if (sorting) v3WeaknessTable_->setSortingEnabled(false);
  const std::string_view trackStr = v3::toString(track);
  for (int row = 0; row < v3WeaknessTable_->rowCount(); ++row) {
    const auto* keyItem = v3WeaknessTable_->item(row, 0);
    if (!keyItem) continue;
    const QString key = keyItem->data(kKeyIdRole).toString();
    const std::string keyStd = key.toStdString();
    const bool canPin = core::validFocus(trackStr, subMode, keyStd);
    const bool pinned = canPin && manual.contains(keyStd);
    const auto* prev = v3WeaknessTable_->item(row, kV3FocusColumn);
    if (prev && prev->data(kV3CanPinRole).toBool() == canPin && prev->data(kSortValueRole).toBool() == pinned) {
      continue;
    }
    const QString label = keyItem->text();
    auto* item = new NumericTableItem(
        canPin ? (pinned ? L("Pinned ×", "已选 ×") : L("+ Pin", "+ 专练")) : QStringLiteral("—"),
        pinned ? 1.0 : 0.0, !canPin);
    item->setData(kV3CanPinRole, canPin);
    if (canPin) {
      item->setToolTip((pinned ? L("Unpin %1", "取消专练 %1") : L("Pin %1", "专练 %1")).arg(label));
    }
    v3WeaknessTable_->setItem(row, kV3FocusColumn, item);
  }
  if (sorting) v3WeaknessTable_->setSortingEnabled(true);
}

void StatsView::forwardWheelToOuterScroll(QTableWidget* table, QScrollArea* outer) {
  if (!table || !outer) return;
  table->setProperty("wkExpanded", true);
  table->installEventFilter(this);
  connect(table->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this, table]() { fitTableHeight(table); });
  table->viewport()->setProperty(kWheelTargetProp, QVariant::fromValue<QObject*>(outer->verticalScrollBar()));
  table->viewport()->installEventFilter(this);
}

} // namespace weakkey::ui
