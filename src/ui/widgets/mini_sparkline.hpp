#pragma once

#include <QColor>
#include <QString>
#include <QWidget>
#include <optional>
#include <vector>

namespace weakkey::ui {

class MiniSparklineWidget : public QWidget {
  Q_OBJECT

 public:
  explicit MiniSparklineWidget(QWidget* parent = nullptr);

  void setSeries(const QString& title,
                 const std::vector<std::optional<double>>& values,
                 const QString& unit,
                 const QColor& strokeColor,
                 std::optional<double> refValue = std::nullopt);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QString title_;
  std::vector<std::optional<double>> values_;
  QString unit_;
  QColor strokeColor_;
  std::optional<double> refValue_;
};

} // namespace weakkey::ui
