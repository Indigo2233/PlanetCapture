#include "quality_graph_widget.hpp"

#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace planetcapture::ui {

QualityGraphWidget::QualityGraphWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(0, 0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void QualityGraphWidget::setHistory(std::vector<double> values)
{
    values_ = std::move(values);
    update();
}

void QualityGraphWidget::setPresentation(
    QString title, bool autoScale, bool lowerIsBetter)
{
    title_ = std::move(title);
    autoScale_ = autoScale;
    lowerIsBetter_ = lowerIsBetter;
    update();
}

void QualityGraphWidget::clear()
{
    values_.clear();
    update();
}

void QualityGraphWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#0b1118"));
    painter.setPen(QColor("#263441"));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
    const QRect graph = rect().adjusted(8, 18, -8, -8);
    painter.setPen(QColor("#657786"));
    painter.drawText(8, 14, title_.isEmpty() ? tr("最近质量") : title_);
    if (values_.size() < 2) {
        return;
    }
    QPainterPath path;
    double minimum = 0.0;
    double maximum = 100.0;
    if (autoScale_) {
        const auto [minimumValue, maximumValue] = std::minmax_element(
            values_.cbegin(), values_.cend());
        const double span = std::max(1.0e-9, *maximumValue - *minimumValue);
        minimum = *minimumValue - span * 0.1;
        maximum = *maximumValue + span * 0.1;
        if (std::abs(maximum - minimum) < 1.0e-9) {
            minimum -= 0.5;
            maximum += 0.5;
        }
    }
    for (std::size_t index = 0; index < values_.size(); ++index) {
        const qreal x = graph.left() + graph.width() *
            static_cast<qreal>(index) / static_cast<qreal>(values_.size() - 1);
        double normalized = std::clamp(
            (values_[index] - minimum) / (maximum - minimum), 0.0, 1.0);
        if (lowerIsBetter_) normalized = 1.0 - normalized;
        const qreal y = graph.bottom() - graph.height() * normalized;
        if (index == 0) {
            path.moveTo(x, y);
        } else {
            path.lineTo(x, y);
        }
    }
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#49d5c5"), 1.5));
    painter.drawPath(path);
}

} // namespace planetcapture::ui
