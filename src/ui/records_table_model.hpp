#pragma once

#include "core/types.hpp"

#include <QAbstractTableModel>

#include <unordered_map>
#include <vector>

namespace weakkey::ui {

class RecordsTableModel final : public QAbstractTableModel {
 public:
  using QAbstractTableModel::QAbstractTableModel;

  void setSessions(const std::vector<core::SessionRecord>& sessions,
                   const std::unordered_map<std::string, core::SessionSummary>& summaries);
  int rowCount(const QModelIndex& parent = {}) const override;
  int columnCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
  int rowForId(const QString& id) const;

 private:
  enum class Tag { None, Drill, Calibration, Manual, Custom };
  struct Row {
    QString id;
    std::string track;
    std::string schemeId;
    core::Mode mode;
    int64_t startedAt;
    QString focus;
    double wpm;
    double accuracy;
    double rhythm;
    int hesitations;
    Tag tag;
  };
  std::vector<Row> rows_;
};

}
