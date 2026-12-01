#include "guiding_graph_widget.hpp"

#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace planetcapture::ui {

GuidingGraphWidget::GuidingGraphWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(0, 0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void GuidingGraphWidget::setHistory(std::vector<QPointF> values)
{
    values_ = std::move(values);
    update();
}

void GuidingGraphWidget::clear()
{
    values_.clear();
    update();
}

void GuidingGraphWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#0b1118"));
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF graph = QRectF(rect()).adjusted(44, 22, -10, -24);
    painter.setPen(QColor("#263441"));
    painter.drawRect(graph);
    painter.setPen(QColor("#657786"));
    painter.drawText(8, 16, tr("导星误差（像素）"));

    double range = 2.0;
    for (const auto& value : values_) {
        range = std::max({range, std::abs(value.x()), std::abs(value.y())});
    }
    range = std::ceil(range);
    const auto mapY = [&](double value) {
        return graph.center().y() - value / range * graph.height() * 0.5;
    };
    painter.setPen(QPen(QColor("#304251"), 1, Qt::DashLine));
    painter.drawLine(QPointF(graph.left(), mapY(0)), QPointF(graph.right(), mapY(0)));
    painter.setPen(QColor("#657786"));
    painter.drawText(4, static_cast<int>(graph.top() + 5), QString::number(range, 'f', 0));
    painter.drawText(4, static_cast<int>(graph.bottom()), QString::number(-range, 'f', 0));
    if (values_.size() < 2) {
        return;
    }

    const auto drawAxis = [&](bool ra, const QColor& color) {
        QPainterPath path;
        for (std::size_t index = 0; index < values_.size(); ++index) {
            const qreal x = graph.left() + graph.width() *
                static_cast<qreal>(index) / static_cast<qreal>(values_.size() - 1);
            const qreal y = mapY(ra ? values_[index].x() : values_[index].y());
            if (index == 0) path.moveTo(x, y); else path.lineTo(x, y);
        }
        painter.setPen(QPen(color, 1.5));
        painter.drawPath(path);
    };
    drawAxis(true, QColor("#49d5c5"));
    drawAxis(false, QColor("#ffb454"));
    painter.setPen(QColor("#49d5c5"));
    painter.drawText(static_cast<int>(graph.left()), height() - 6, tr("RA"));
    painter.setPen(QColor("#ffb454"));
    painter.drawText(static_cast<int>(graph.left() + 28), height() - 6, tr("DEC"));
}

} // namespace planetcapture::ui
