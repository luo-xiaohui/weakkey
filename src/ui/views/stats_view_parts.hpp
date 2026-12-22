// Table items, cards and labels used by more than one statistics page.
#pragma once

#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"
#include "ui/widgets/scatter_plot.hpp"

#include <QAbstractItemView>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QTableView>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace weakkey::ui::stats {

inline constexpr int kSortValueRole = Qt::UserRole + 10;
inline constexpr int kSortNullRole = Qt::UserRole + 11;
inline constexpr int kSortTextRole = Qt::UserRole + 12;
inline constexpr int kKeyIdRole = Qt::UserRole + 13;
inline constexpr int kBarFractionRole = Qt::UserRole + 14;
inline constexpr int kBarTextWidthRole = Qt::UserRole + 16;
inline constexpr int kFocusColumn = 8;
inline constexpr int kV3FocusColumn = 7;
inline constexpr int kFilterBarH = 32;

inline QFrame* makeCard(QWidget* parent, QVBoxLayout** layoutOut) {
  auto* card = new QFrame(parent);
  card->setProperty("card", true);
  auto* lay = new QVBoxLayout(card);
  lay->setContentsMargins(14, 12, 14, 12);
  lay->setSpacing(8);
  if (layoutOut) *layoutOut = lay;
  return card;
}

inline QLabel* makeCardTitle(QWidget* parent) {
  auto* title = new QLabel(parent);
  title->setStyleSheet(QStringLiteral("font-size: 14px; font-weight: 600; background: transparent;"));
  title->setMinimumWidth(40);
  title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  return title;
}

inline QLabel* makeRichLabel(QWidget* parent) {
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
inline constexpr int kPageGutter = 18;
inline constexpr int kScrollBarW = 10;  // matches QScrollBar:vertical in the global style sheet

// Natural vertical scroll page: one outer scroll area per tab, no nested scroll bars.
inline QScrollArea* makeScrollPage(QWidget* parent, QWidget** contentOut, QVBoxLayout** layoutOut) {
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

inline void drawBar(QPainter& painter, const QRectF& track, double fraction) {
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

inline void repolishWidget(QWidget* w) {
  if (w && w->style()) {
    w->style()->unpolish(w);
    w->style()->polish(w);
  }
}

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

inline void fitFocusColumns(QTableWidget* table, bool letters) {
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

inline void setBarFractions(QTableWidget* table, std::initializer_list<int> columns) {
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

inline void fitV3WeaknessColumns(QTableWidget* table, bool isShiftSub) {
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

inline QString fmtPct(double r) {
  return QStringLiteral("%1%").arg(r * 100.0, 0, 'f', 1);
}

inline QString fmtSignedMs(double ms) {
  const double r = std::round(ms);
  return QStringLiteral("%1%2 ms").arg(r >= 0.0 ? QStringLiteral("+") : QStringLiteral("−"))
      .arg(static_cast<int>(std::abs(r)));
}

inline core::FocusState capsuleFocusState(const core::FocusCapsuleVM& cap) {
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

inline int tabNameToIndex(const std::string& name) {
  if (name == "overview") return 0;
  if (name == "trend") return 1;
  if (name == "weakness" || name == "letters" || name == "bigrams") return 2;
  if (name == "errors") return 3;
  if (name == "records") return 4;
  return 0;
}

// Flags the `n` highest-impact points (impact > 0) so the plot can label them.
inline void markTopImpact(std::vector<ScatterDatum>& data, std::size_t n) {
  std::vector<std::size_t> order(data.size());
  for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(), [&data](std::size_t a, std::size_t b) { return data[a].impactSec > data[b].impactSec; });
  for (std::size_t i = 0; i < std::min(n, order.size()); ++i) {
    if (data[order[i]].impactSec > 0.0) data[order[i]].isTopImpact = true;
  }
}

inline void configureDataTable(QTableView* tbl) {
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
inline void configureExpandedTable(QTableWidget* tbl) {
  tbl->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  tbl->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  tbl->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  tbl->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
}

}  // namespace weakkey::ui::stats
