#include "Charts.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <limits>

#include "Theme.h"

namespace kit::ui {

namespace {

QString compact(double v) {
    const double a = std::abs(v);
    if (a >= 1e9) return QString::number(v / 1e9, 'f', 1) + QStringLiteral("G");
    if (a >= 1e6) return QString::number(v / 1e6, 'f', 1) + QStringLiteral("M");
    if (a >= 1e4) return QString::number(v / 1e3, 'f', 1) + QStringLiteral("k");
    if (a >= 100) return QString::number(v, 'f', 0);
    if (a >= 1) return QString::number(v, 'f', 2);
    return QString::number(v, 'g', 3);
}

QColor seriesColor(int index) {
    return ThemeManager::instance().color(QStringLiteral("series%1").arg(index & 3));
}

}  // namespace

LineChart::LineChart(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setMinimumHeight(160);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

void LineChart::setSeries(std::vector<Series> series, QStringList xLabels) {
    series_ = std::move(series);
    xLabels_ = std::move(xLabels);
    hover_ = -1;
    update();
}

QRectF LineChart::plotRect() const {
    const double legend = series_.size() > 1 ? 22 : 0;
    return QRectF(56, 10 + legend, width() - 70, height() - 40 - legend);
}

void LineChart::paintEvent(QPaintEvent*) {
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto r = plotRect();
    std::size_t n = 0;
    double lo = std::numeric_limits<double>::max();
    double hi = std::numeric_limits<double>::lowest();
    for (const auto& s : series_) {
        n = std::max(n, s.values.size());
        for (double v : s.values) {
            if (!std::isfinite(v) || (logY_ && v <= 0)) continue;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    QFont small = font();
    small.setPointSizeF(8.5);
    p.setFont(small);
    if (n < 2 || lo > hi) {
        p.setPen(theme.color("on-surface-variant"));
        p.drawText(rect(), Qt::AlignCenter, tr("No data yet"));
        return;
    }
    auto tf = [this](double v) { return logY_ ? std::log10(v) : v; };
    double tlo = tf(lo);
    double thi = tf(hi);
    if (!logY_ && tlo > 0 && tlo < thi * 0.35) tlo = 0;
    if (thi - tlo < 1e-12) {
        thi += 0.5;
        tlo -= 0.5;
    }
    const double pad = (thi - tlo) * 0.06;
    thi += pad;
    if (tlo != 0 || logY_) tlo -= pad;
    auto ymap = [&](double v) { return r.bottom() - (tf(v) - tlo) / (thi - tlo) * r.height(); };
    auto xmap = [&](std::size_t i) { return r.left() + static_cast<double>(i) / static_cast<double>(n - 1) * r.width(); };

    p.setPen(QPen(theme.color("outline-variant"), 1));
    for (int g = 0; g <= 4; ++g) {
        const double y = r.bottom() - g / 4.0 * r.height();
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        const double t = tlo + g / 4.0 * (thi - tlo);
        p.save();
        p.setPen(theme.color("on-surface-variant"));
        p.drawText(QRectF(0, y - 8, r.left() - 6, 16), Qt::AlignRight | Qt::AlignVCenter, compact(logY_ ? std::pow(10.0, t) : t));
        p.restore();
    }
    p.setPen(theme.color("on-surface-variant"));
    const int ticks = std::min<int>(static_cast<int>(n), 6);
    for (int k = 0; k < ticks; ++k) {
        const auto i = static_cast<std::size_t>(std::lround(static_cast<double>(k) * static_cast<double>(n - 1) / std::max(1, ticks - 1)));
        const QString text = i < static_cast<std::size_t>(xLabels_.size()) ? xLabels_[static_cast<int>(i)] : QString::number(i);
        p.drawText(QRectF(xmap(i) - 40, r.bottom() + 4, 80, 16), Qt::AlignHCenter | Qt::AlignTop, text);
    }
    if (!yLabel_.isEmpty()) {
        p.save();
        p.translate(10, r.center().y());
        p.rotate(-90);
        p.drawText(QRectF(-r.height() / 2, -8, r.height(), 16), Qt::AlignCenter, yLabel_);
        p.restore();
    }
    for (const auto& s : series_) {
        QPainterPath path;
        bool started = false;
        for (std::size_t i = 0; i < s.values.size(); ++i) {
            const double v = s.values[i];
            if (!std::isfinite(v) || (logY_ && v <= 0)) continue;
            const QPointF pt(xmap(i), ymap(v));
            if (!started) {
                path.moveTo(pt);
                started = true;
            } else {
                path.lineTo(pt);
            }
        }
        p.setPen(QPen(seriesColor(s.colorIndex), 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }
    if (series_.size() > 1) {
        double x = r.left();
        for (const auto& s : series_) {
            p.setPen(Qt::NoPen);
            p.setBrush(seriesColor(s.colorIndex));
            p.drawRoundedRect(QRectF(x, 6, 10, 10), 3, 3);
            p.setPen(theme.color("on-surface-variant"));
            const double w = p.fontMetrics().horizontalAdvance(s.name);
            p.drawText(QRectF(x + 14, 2, w + 4, 18), Qt::AlignLeft | Qt::AlignVCenter, s.name);
            x += w + 32;
        }
    }
    if (hover_ >= 0 && static_cast<std::size_t>(hover_) < n) {
        const double x = xmap(static_cast<std::size_t>(hover_));
        p.setPen(QPen(theme.color("outline"), 1, Qt::DashLine));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        QStringList lines;
        lines << (hover_ < xLabels_.size() ? xLabels_[hover_] : QString::number(hover_));
        for (const auto& s : series_) {
            if (static_cast<std::size_t>(hover_) >= s.values.size()) continue;
            const double v = s.values[static_cast<std::size_t>(hover_)];
            lines << QStringLiteral("%1: %2").arg(s.name.isEmpty() ? tr("value") : s.name, compact(v));
            if (std::isfinite(v) && (!logY_ || v > 0)) {
                p.setPen(Qt::NoPen);
                p.setBrush(seriesColor(s.colorIndex));
                p.drawEllipse(QPointF(x, ymap(v)), 4, 4);
            }
        }
        const auto fm = p.fontMetrics();
        int w = 0;
        for (const auto& l : lines) w = std::max(w, fm.horizontalAdvance(l));
        const double bw = w + 16;
        const double bh = static_cast<double>(lines.size()) * fm.height() + 10;
        double bx = x + 10;
        if (bx + bw > width()) bx = x - 10 - bw;
        p.setPen(Qt::NoPen);
        p.setBrush(theme.color("inverse-surface"));
        p.drawRoundedRect(QRectF(bx, r.top(), bw, bh), 6, 6);
        p.setPen(theme.color("inverse-on-surface"));
        for (int i = 0; i < lines.size(); ++i) p.drawText(QPointF(bx + 8, r.top() + 5 + fm.ascent() + i * fm.height()), lines[i]);
    }
}

void LineChart::mouseMoveEvent(QMouseEvent* event) {
    std::size_t n = 0;
    for (const auto& s : series_) n = std::max(n, s.values.size());
    const auto r = plotRect();
    if (n < 2 || !r.adjusted(-8, 0, 8, 0).contains(event->position())) {
        leaveEvent(nullptr);
        return;
    }
    const double t = (event->position().x() - r.left()) / r.width();
    const int i = std::clamp(static_cast<int>(std::lround(t * static_cast<double>(n - 1))), 0, static_cast<int>(n) - 1);
    if (i != hover_) {
        hover_ = i;
        update();
    }
}

void LineChart::leaveEvent(QEvent*) {
    if (hover_ != -1) {
        hover_ = -1;
        update();
    }
}

BarChart::BarChart(QWidget* parent) : QWidget(parent) {
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

void BarChart::setBars(std::vector<Bar> bars) {
    bars_ = std::move(bars);
    updateGeometry();
    update();
}

void BarChart::paintEvent(QPaintEvent*) {
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (bars_.empty()) {
        p.setPen(theme.color("on-surface-variant"));
        p.drawText(rect(), Qt::AlignCenter, tr("No data yet"));
        return;
    }
    double hi = 0;
    int labelW = 0;
    int valueW = 0;
    for (const auto& b : bars_) {
        hi = std::max(hi, b.value);
        labelW = std::max(labelW, fontMetrics().horizontalAdvance(b.label));
        valueW = std::max(valueW, fontMetrics().horizontalAdvance(b.valueText.isEmpty() ? compact(b.value) : b.valueText));
    }
    labelW = std::min(labelW + 12, width() / 3);
    const double rowH = std::min(30.0, static_cast<double>(height()) / static_cast<double>(bars_.size()));
    const double maxW = std::max(10.0, width() - labelW - valueW - 20.0);
    for (std::size_t i = 0; i < bars_.size(); ++i) {
        const auto& b = bars_[i];
        const double y = static_cast<double>(i) * rowH;
        p.setPen(theme.color("on-surface-variant"));
        p.drawText(QRectF(0, y, labelW - 8, rowH), Qt::AlignRight | Qt::AlignVCenter,
                   fontMetrics().elidedText(b.label, Qt::ElideRight, labelW - 8));
        const double w = hi > 0 ? std::max(2.0, b.value / hi * maxW) : 2.0;
        p.setPen(Qt::NoPen);
        p.setBrush(theme.color("surface-container-highest"));
        p.drawRoundedRect(QRectF(labelW, y + rowH * 0.2, maxW, rowH * 0.6), 4, 4);
        p.setBrush(seriesColor(b.colorIndex));
        p.drawRoundedRect(QRectF(labelW, y + rowH * 0.2, w, rowH * 0.6), 4, 4);
        p.setPen(theme.color("on-surface"));
        p.drawText(QRectF(labelW + maxW + 6, y, valueW + 12, rowH), Qt::AlignLeft | Qt::AlignVCenter,
                   b.valueText.isEmpty() ? compact(b.value) : b.valueText);
    }
}

HeatMap::HeatMap(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

void HeatMap::setData(int rows, int cols, std::vector<double> values, QStringList rowLabels, QStringList colLabels) {
    rows_ = rows;
    cols_ = cols;
    values_ = std::move(values);
    rowLabels_ = std::move(rowLabels);
    colLabels_ = std::move(colLabels);
    update();
}

QRectF HeatMap::gridRect() const {
    const double left = rowLabels_.isEmpty() ? 4 : 64;
    const double bottom = colLabels_.isEmpty() ? 4 : 22;
    return QRectF(left, 4, width() - left - 4, height() - bottom - 4);
}

void HeatMap::paintEvent(QPaintEvent*) {
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    if (rows_ <= 0 || cols_ <= 0 || values_.size() < static_cast<std::size_t>(rows_ * cols_)) {
        p.setPen(theme.color("on-surface-variant"));
        p.drawText(rect(), Qt::AlignCenter, tr("No data yet"));
        return;
    }
    const auto r = gridRect();
    const double cw = r.width() / cols_;
    const double ch = r.height() / rows_;
    const QColor low = theme.color("surface-container-highest");
    const QColor high = theme.color("primary");
    for (int y = 0; y < rows_; ++y) {
        for (int x = 0; x < cols_; ++x) {
            const double v = std::clamp(values_[static_cast<std::size_t>(y * cols_ + x)], 0.0, 1.0);
            const QColor c = QColor::fromRgbF(static_cast<float>(low.redF() + (high.redF() - low.redF()) * v),
                                              static_cast<float>(low.greenF() + (high.greenF() - low.greenF()) * v),
                                              static_cast<float>(low.blueF() + (high.blueF() - low.blueF()) * v));
            p.fillRect(QRectF(r.left() + x * cw, r.top() + y * ch, cw + 0.5, ch + 0.5), c);
        }
    }
    QFont small = font();
    small.setPointSizeF(8);
    p.setFont(small);
    p.setPen(theme.color("on-surface-variant"));
    for (int y = 0; y < rows_ && y < rowLabels_.size(); ++y) {
        if (ch < 9 && y % static_cast<int>(std::ceil(9 / ch)) != 0) continue;
        p.drawText(QRectF(0, r.top() + y * ch, r.left() - 4, ch), Qt::AlignRight | Qt::AlignVCenter, rowLabels_[y]);
    }
    for (int x = 0; x < cols_ && x < colLabels_.size(); ++x) {
        if (cw < 24 && x % static_cast<int>(std::ceil(24 / cw)) != 0) continue;
        p.drawText(QRectF(r.left() + x * cw - 10, r.bottom() + 2, cw + 20, 18), Qt::AlignHCenter | Qt::AlignTop, colLabels_[x]);
    }
    if (hoverRow_ >= 0 && hoverCol_ >= 0) {
        p.setPen(QPen(theme.color("on-surface"), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(r.left() + hoverCol_ * cw, r.top() + hoverRow_ * ch, cw, ch));
        const double v = values_[static_cast<std::size_t>(hoverRow_ * cols_ + hoverCol_)];
        const QString text = QStringLiteral("%1 · %2: %3")
                                 .arg(hoverRow_ < rowLabels_.size() ? rowLabels_[hoverRow_] : QString::number(hoverRow_),
                                      hoverCol_ < colLabels_.size() ? colLabels_[hoverCol_] : QString::number(hoverCol_))
                                 .arg(v, 0, 'f', 3);
        const double w = p.fontMetrics().horizontalAdvance(text) + 14;
        const QRectF box(std::min(r.right() - w, r.left() + hoverCol_ * cw + cw), r.top() + 4, w, 22);
        p.setPen(Qt::NoPen);
        p.setBrush(theme.color("inverse-surface"));
        p.drawRoundedRect(box, 5, 5);
        p.setPen(theme.color("inverse-on-surface"));
        p.drawText(box, Qt::AlignCenter, text);
    }
}

void HeatMap::mouseMoveEvent(QMouseEvent* event) {
    const auto r = gridRect();
    int row = -1;
    int col = -1;
    if (rows_ > 0 && cols_ > 0 && r.contains(event->position())) {
        col = std::clamp(static_cast<int>((event->position().x() - r.left()) / r.width() * cols_), 0, cols_ - 1);
        row = std::clamp(static_cast<int>((event->position().y() - r.top()) / r.height() * rows_), 0, rows_ - 1);
    }
    if (row != hoverRow_ || col != hoverCol_) {
        hoverRow_ = row;
        hoverCol_ = col;
        update();
    }
}

void HeatMap::leaveEvent(QEvent*) {
    hoverRow_ = hoverCol_ = -1;
    update();
}

}  // namespace kit::ui
