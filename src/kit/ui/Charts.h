#pragma once

#include <QColor>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <vector>

namespace kit::ui {

// Charts painted with QPainter so they follow the theme without a plotting library.

struct Series {
    QString name;
    std::vector<double> values;
    int colorIndex = 0;  // series0..series3 from the theme tokens
};

class LineChart : public QWidget {
    Q_OBJECT

public:
    explicit LineChart(QWidget* parent = nullptr);
    void setSeries(std::vector<Series> series, QStringList xLabels = {});
    void setYLabel(const QString& label) {
        yLabel_ = label;
        update();
    }
    void setLogY(bool on) {
        logY_ = on;
        update();
    }
    [[nodiscard]] const std::vector<Series>& series() const { return series_; }
    [[nodiscard]] QSize sizeHint() const override { return {480, 220}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    [[nodiscard]] QRectF plotRect() const;
    std::vector<Series> series_;
    QStringList xLabels_;
    QString yLabel_;
    bool logY_ = false;
    int hover_ = -1;
};

struct Bar {
    QString label;
    double value = 0;
    QString valueText;  // optional override for the printed value
    int colorIndex = 0;
};

class BarChart : public QWidget {
    Q_OBJECT

public:
    explicit BarChart(QWidget* parent = nullptr);
    void setBars(std::vector<Bar> bars);
    [[nodiscard]] QSize sizeHint() const override { return {420, 40 + 30 * static_cast<int>(bars_.size())}; }
    [[nodiscard]] QSize minimumSizeHint() const override { return {200, 20 + 26 * static_cast<int>(bars_.size())}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<Bar> bars_;
};

class HeatMap : public QWidget {
    Q_OBJECT

public:
    explicit HeatMap(QWidget* parent = nullptr);
    // values are row-major rows x cols in [0, 1]; labels optional.
    void setData(int rows, int cols, std::vector<double> values, QStringList rowLabels = {}, QStringList colLabels = {});
    [[nodiscard]] QSize sizeHint() const override { return {360, 240}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    [[nodiscard]] QRectF gridRect() const;
    int rows_ = 0;
    int cols_ = 0;
    std::vector<double> values_;
    QStringList rowLabels_;
    QStringList colLabels_;
    int hoverRow_ = -1;
    int hoverCol_ = -1;
};

}  // namespace kit::ui
