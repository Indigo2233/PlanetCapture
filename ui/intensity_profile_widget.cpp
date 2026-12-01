#include "intensity_profile_widget.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>
#include <cmath>

namespace planetcapture::ui {

IntensityProfileWidget::IntensityProfileWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(0, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void IntensityProfileWidget::setProfile(IntensityProfile profile)
{
    profile_ = std::move(profile);
    update();
}

void IntensityProfileWidget::clear()
{
    profile_ = {};
    update();
}

void IntensityProfileWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), QColor("#081018"));
    const QRectF plot = QRectF(rect()).adjusted(45, 26, -18, -32);
    painter.setPen(QPen(QColor("#263746"), 1));
    painter.drawRect(plot);
    for (int part = 1; part < 4; ++part) {
        const qreal y = plot.top() + plot.height() * part / 4.0;
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    }
    if (profile_.intensity.size() < 2 ||
        profile_.positionsPixels.size() != profile_.intensity.size()) {
        painter.setPen(QColor("#7890a2"));
        painter.drawText(plot, Qt::AlignCenter,
                         tr("启用后显示画面亮度横截面"));
        return;
    }
    const double minimum = profile_.minimum;
    const double range = std::max(1.0e-9, profile_.maximum - minimum);
    const double positionRange = std::max(
        1.0, profile_.positionsPixels.back() - profile_.positionsPixels.front());
    const auto pointFor = [&](std::size_t index) {
        return QPointF(
            plot.left() + (profile_.positionsPixels[index] -
                           profile_.positionsPixels.front()) /
                              positionRange * plot.width(),
            plot.bottom() - (profile_.intensity[index] - minimum) /
                                range * plot.height());
    };
    QPainterPath curve;
    for (std::size_t index = 0; index < profile_.intensity.size(); ++index) {
        if (index == 0) curve.moveTo(pointFor(index));
        else curve.lineTo(pointFor(index));
    }
    painter.save();
    painter.setClipRect(plot);
    painter.setPen(QPen(QColor("#ffd166"), 1.5));
    painter.drawPath(curve);
    const qreal peakX = plot.left() + profile_.peakPositionPixels /
        positionRange * plot.width();
    painter.setPen(QPen(QColor(255, 105, 180, 150), 1, Qt::DashLine));
    painter.drawLine(QPointF(peakX, plot.top()), QPointF(peakX, plot.bottom()));
    painter.restore();
    painter.setPen(QColor("#9db0bf"));
    painter.drawText(QRectF(plot.left(), plot.bottom() + 4, 90, 20),
                     QStringLiteral("0 px"));
    painter.drawText(QRectF(plot.right() - 100, plot.bottom() + 4, 100, 20),
                     Qt::AlignRight,
                     tr("%1 px").arg(profile_.positionsPixels.back(), 0, 'f', 0));
    painter.drawText(QRectF(plot.left(), 2, plot.width(), 21),
                     tr("%1剖面 · 最小 %2 / 均值 %3 / 最大 %4 · 峰值 X/Y %5 px")
                         .arg(profile_.axis == SpectrumAxis::Horizontal
                                  ? tr("水平") : tr("垂直"))
                         .arg(profile_.minimum, 0, 'f', 1)
                         .arg(profile_.mean, 0, 'f', 1)
                         .arg(profile_.maximum, 0, 'f', 1)
                         .arg(profile_.peakPositionPixels, 0, 'f', 1));
}

} // namespace planetcapture::ui
