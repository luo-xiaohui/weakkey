#include "ui/records_table_model.hpp"

#include "core/canonical_v3.hpp"
#include "ui/display_formatter.hpp"
#include "ui/i18n.hpp"
#include "ui/theme_manager.hpp"

#include <QDateTime>
#include <QStringList>

namespace weakkey::ui {

void RecordsTableModel::setSessions(const std::vector<core::SessionRecord>& sessions,
                                    const std::unordered_map<std::string, core::SessionSummary>& summaries) {
  beginResetModel();
  rows_.clear();
  rows_.reserve(sessions.size());
  const core::SessionSummary empty;
  for (auto it = sessions.rbegin(); it != sessions.rend(); ++it) {
    const auto found = summaries.find(it->id);
    const auto& summary = found == summaries.end() ? empty : found->second;
    QStringList focus;
    for (const auto& key : it->focus) focus.append(fmt::v3UnitLabel(key,v3::parseTrack(it->track).value_or(v3::Track::En)));
    Tag tag = Tag::None;
    if (it->drill) tag = Tag::Drill;
    else if (it->cold) tag = Tag::Calibration;
    else if (it->manual) tag = Tag::Manual;
    else if (it->mode == core::Mode::Custom) tag = Tag::Custom;
    rows_.push_back({QString::fromStdString(it->id), it->track.empty() ? std::string("en") : it->track,
                     it->schemeId, it->mode, it->startedAtMs, focus.join(QStringLiteral(" · ")),
                     summary.speed, summary.acc, summary.rhythmIqr, summary.hesitations, tag});
  }
  endResetModel();
}

int RecordsTableModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int RecordsTableModel::columnCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : 7;
}

int RecordsTableModel::rowForId(const QString& id) const {
  if (!id.isEmpty()) {
    for (int row = 0; row < rowCount(); ++row) {
      if (rows_[static_cast<size_t>(row)].id == id) return row;
    }
  }
  return -1;
}

QVariant RecordsTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
    return QAbstractTableModel::headerData(section, orientation, role);
  }
  switch (section) {
    case 0: return L("Mode", "模式");
    case 1: return L("Time", "时间");
    case 2: return L("Focus", "重点");
    case 3: return L("Speed", "速度");
    case 4: return L("Accuracy", "准确率");
    case 5: return L("Rhythm / hesitations", "节奏波动 / 卡顿");
    case 6: return L("Tag", "标签");
    default: return {};
  }
}

QVariant RecordsTableModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() >= rowCount()) return {};
  const auto& row = rows_[static_cast<size_t>(index.row())];
  if (role == Qt::UserRole) return row.id;
  if (role == Qt::FontRole && index.column() == 2 && !row.focus.isEmpty()) {
    return ThemeManager::monoFont(12, QFont::DemiBold);
  }
  if (role == Qt::ToolTipRole) {
    return L("Double-click to replay · right-click: replay / drill / delete", "双击回放 · 右键：回放 / 错词短训 / 删除");
  }
  if (role != Qt::DisplayRole) return {};
  const v3::Track tr = v3::parseTrack(row.track).value_or(v3::Track::En);
  switch (index.column()) {
    case 0: {
      QString modeText = fmt::modeForTrack(row.mode, tr);
      if (tr == v3::Track::ZhShuangpin && !row.schemeId.empty()) {
        if (const auto sc = v3::parseSchemeId(row.schemeId); sc && v3::isShuangpinScheme(*sc)) {
          return QStringLiteral("%1 · %2").arg(modeText, schemeLabel(*sc));
        }
      } else if (tr == v3::Track::Code && !row.schemeId.empty()) {
        if (const auto sc = v3::parseSchemeId(row.schemeId);
            sc && (*sc == v3::SchemeId::CodeSymbols || *sc == v3::SchemeId::CodeCpp ||
                   *sc == v3::SchemeId::CodePython || *sc == v3::SchemeId::CodeJsts ||
                   *sc == v3::SchemeId::CodeJava)) {
          return QStringLiteral("%1 · %2").arg(modeText, schemeLabel(*sc));
        }
      }
      return modeText;
    }
    case 1: return QDateTime::fromMSecsSinceEpoch(row.startedAt).toString(QStringLiteral("MM/dd HH:mm"));
    case 2: return row.focus.isEmpty() ? QStringLiteral("—") : row.focus;
    case 3: {
      const QString val = QString::number(row.wpm, 'f', 1);
      if (v3::capabilities(tr).isChinese) {
        return QStringLiteral("%1 %2").arg(val, L("CPM", "字/分"));
      }
      if (tr == v3::Track::Code) {
        return QStringLiteral("%1 %2").arg(val, L("CPM", "字符/分"));
      }
      return QStringLiteral("%1 WPM").arg(val);
    }
    case 4: return QStringLiteral("%1%").arg(row.accuracy * 100.0, 0, 'f', 1);
    case 5: return L("%1% · %2", "%1% · %2 处").arg(row.rhythm * 100.0, 0, 'f', 0).arg(row.hesitations);
    case 6:
      switch (row.tag) {
        case Tag::Drill: return L("Drill", "错词短训");
        case Tag::Calibration: return L("Calibration", "校准");
        case Tag::Manual: return T("focus.manual");
        case Tag::Custom: return L("Not in model", "不计入模型");
        case Tag::None: return {};
      }
  }
  return {};
}

}
