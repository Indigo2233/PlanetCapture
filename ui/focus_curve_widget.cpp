#include "focus_curve_widget.hpp"

#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace planetcapture::ui {

FocusCurveWidget::FocusCurveWidget(QWidget* parent)
    : QWidget(parent)
{
    title_ = tr("对焦曲线 · 清晰度越高越好");
    metricLabel_ = tr("清晰度");
    setObjectName(QStringLiteral("autofocusCurve"));
    setMinimumSize(0, 190);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setToolTip(tr("横轴为调焦器位置，纵轴为画面清晰度；青色点是实测值，黄色曲线是拟合结果。"));
}

void FocusCurveWidget::setPresentation(const QString& title,
                                       const QString& metricLabel)
{
    title_ = title;
    metricLabel_ = metricLabel;
    update();
}

void FocusCurveWidget::clear()
{
    samples_.clear();
    result_.reset();
    currentPosition_.reset();
    compensatedPosition_.reset();
    update();
}

void FocusCurveWidget::setSamples(
    std::vector<FocusSample> samples,
    std::optional<std::int32_t> currentPosition)
{
    samples_ = std::move(samples);
    currentPosition_ = currentPosition;
    result_.reset();
    compensatedPosition_.reset();
    update();
}

void FocusCurveWidget::setResult(
    const AutofocusResult& result, std::int32_t compensatedPosition)
{
    result_ = result;
    compensatedPosition_ = compensatedPosition;
    currentPosition_ = compensatedPosition;
    update();
}

void FocusCurveWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), QColor("#0b1118"));
    painter.setPen(QColor("#263441"));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
    painter.setFont(QFont(painter.font().family(), 9));
    painter.setPen(QColor("#aebdca"));
    painter.drawText(QRect(8, 4, width() - 16, 20),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     title_);

    const QRectF graph = QRectF(rect()).adjusted(48, 28, -16, -34);
    if (graph.width() < 40 || graph.height() < 40) return;
    painter.setPen(QPen(QColor("#22313e"), 1));
    for (int division = 0; division <= 4; ++division) {
        const qreal x = graph.left() + graph.width() * division / 4.0;
        const qreal y = graph.top() + graph.height() * division / 4.0;
        painter.drawLine(QPointF(x, graph.top()), QPointF(x, graph.bottom()));
        painter.drawLine(QPointF(graph.left(), y), QPointF(graph.right(), y));
    }
    painter.setPen(QColor("#607483"));
    painter.drawText(QRectF(graph.left(), graph.bottom() + 8,
                            graph.width(), 18), Qt::AlignCenter,
                     tr("调焦器位置"));
    painter.save();
    painter.translate(13, graph.center().y());
    painter.rotate(-90.0);
    painter.drawText(QRectF(-graph.height() / 2.0, -9,
                            graph.height(), 18), Qt::AlignCenter,
                     metricLabel_);
    painter.restore();

    if (samples_.empty()) {
        painter.setPen(QColor("#607483"));
        painter.drawText(graph, Qt::AlignCenter,
                         tr("开始自动扫描后在这里显示采样点与拟合曲线"));
        return;
    }

    const auto [minimumPosition, maximumPosition] = std::minmax_element(
        samples_.begin(), samples_.end(), [](const auto& left, const auto& right) {
            return left.position < right.position;
        });
    const auto [minimumMetric, maximumMetric] = std::minmax_element(
        samples_.begin(), samples_.end(), [](const auto& left, const auto& right) {
            return left.metric < right.metric;
        });
    double xMinimum = minimumPosition->position;
    double xMaximum = maximumPosition->position;
    if (std::abs(xMaximum - xMinimum) < 1.0) {
        xMinimum -= 1.0;
        xMaximum += 1.0;
    }
    double yMinimum = minimumMetric->metric;
    double yMaximum = maximumMetric->metric;
    if (result_ && result_->valid) {
        yMinimum = std::min(yMinimum, result_->fittedMetric);
        yMaximum = std::max(yMaximum, result_->fittedMetric);
    }
    const double ySpan = std::max(1.0e-9, yMaximum - yMinimum);
    yMinimum -= ySpan * 0.15;
    yMaximum += ySpan * 0.15;

    const auto mapPoint = [&](double position, double metric) {
        return QPointF(
            graph.left() + (position - xMinimum) / (xMaximum - xMinimum) * graph.width(),
            graph.bottom() - (metric - yMinimum) / (yMaximum - yMinimum) * graph.height());
    };

    if (result_ && result_->valid) {
        QPainterPath fit;
        constexpr int segments = 160;
        for (int index = 0; index <= segments; ++index) {
            const double position = xMinimum + (xMaximum - xMinimum) *
                                    static_cast<double>(index) / segments;
            const double metric = result_->model == FocusCurveModel::Hyperbola
                ? result_->hyperbolaBaseline + result_->hyperbolaAmplitude *
                      std::hypot(position - result_->hyperbolaCenter,
                                 result_->hyperbolaWidth)
                : result_->curveA * position * position +
                      result_->curveB * position + result_->curveC;
            const auto point = mapPoint(position, metric);
            if (index == 0) fit.moveTo(point); else fit.lineTo(point);
        }
        painter.setClipRect(graph.adjusted(-1, -1, 1, 1));
        painter.setPen(QPen(QColor("#f2bd4b"), 1.8));
        painter.drawPath(fit);
        painter.setClipping(false);
        const auto best = mapPoint(result_->bestPosition, result_->fittedMetric);
        painter.setPen(QPen(QColor("#ffcf67"), 1.0, Qt::DashLine));
        painter.drawLine(QPointF(best.x(), graph.top()),
                         QPointF(best.x(), graph.bottom()));
        painter.setPen(QColor("#ffcf67"));
        painter.drawText(QRectF(best.x() - 75, graph.top() + 2, 150, 18),
                         Qt::AlignCenter,
                         tr("最佳 %1 · %2 · R² %3")
                             .arg(result_->bestPosition)
                             .arg(result_->model == FocusCurveModel::Hyperbola
                                      ? tr("双曲线") : tr("抛物线"))
                             .arg(result_->confidence, 0, 'f', 2));
    }

    painter.setPen(QPen(QColor("#49d5c5"), 1.6));
    painter.setBrush(QColor("#49d5c5"));
    for (const auto& sample : samples_) {
        const auto point = mapPoint(sample.position, sample.metric);
        painter.drawEllipse(point, 4.0, 4.0);
    }
    if (currentPosition_) {
        const double x = graph.left() + (*currentPosition_ - xMinimum) /
                         (xMaximum - xMinimum) * graph.width();
        if (x >= graph.left() && x <= graph.right()) {
            painter.setPen(QPen(QColor("#89a7ff"), 1.0, Qt::DotLine));
            painter.drawLine(QPointF(x, graph.top()), QPointF(x, graph.bottom()));
        }
    }
    if (compensatedPosition_ && result_ && result_->valid &&
        *compensatedPosition_ != result_->bestPosition) {
        painter.setPen(QColor("#9fb0bd"));
        painter.drawText(QRectF(graph.left() + 4, graph.bottom() - 21,
                                graph.width() - 8, 18),
                         Qt::AlignRight,
                         tr("温度/滤镜补偿后 %1").arg(*compensatedPosition_));
    }
}

} // namespace planetcapture::ui
