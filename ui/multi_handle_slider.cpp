#include "multi_handle_slider.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOption>

#include <algorithm>
#include <array>
#include <cmath>

namespace planetcapture::ui {
namespace {
constexpr double kMinimumSeparation = 0.001;
}

MultiHandleSlider::MultiHandleSlider(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setToolTip(tr("同一轨道上的阴影/中间调/高光手柄；拖动最近的手柄进行调整"));
}

void MultiHandleSlider::setValues(double shadows, double midtones,
                                  double highlights, bool notify)
{
    shadows_ = std::clamp(shadows, 0.0, 1.0 - 2.0 * kMinimumSeparation);
    midtones_ = std::clamp(midtones, shadows_ + kMinimumSeparation,
                          1.0 - kMinimumSeparation);
    highlights_ = std::clamp(highlights, midtones_ + kMinimumSeparation, 1.0);
    update();
    if (notify) emitChange();
}

void MultiHandleSlider::zoomToHandles()
{
    const double span = std::max(0.02, highlights_ - shadows_);
    const double padding = std::max(0.005, span * 0.12);
    visibleMinimum_ = std::clamp(shadows_ - padding, 0.0, 1.0);
    visibleMaximum_ = std::clamp(highlights_ + padding, 0.0, 1.0);
    if (visibleMaximum_ - visibleMinimum_ < 0.02) {
        const double center = (visibleMinimum_ + visibleMaximum_) * 0.5;
        visibleMinimum_ = std::max(0.0, center - 0.01);
        visibleMaximum_ = std::min(1.0, center + 0.01);
    }
    update();
}

void MultiHandleSlider::resetVisibleRange()
{
    visibleMinimum_ = 0.0;
    visibleMaximum_ = 1.0;
    update();
}

void MultiHandleSlider::setChangeHandler(ChangeHandler handler)
{
    changeHandler_ = std::move(handler);
}

QSize MultiHandleSlider::sizeHint() const { return {330, 42}; }
QSize MultiHandleSlider::minimumSizeHint() const { return {180, 38}; }

QRectF MultiHandleSlider::railRect() const
{
    return QRectF(13.0, height() * 0.5 - 3.0,
                  std::max(1, width() - 26), 6.0);
}

double MultiHandleSlider::xForValue(double value) const
{
    const auto rail = railRect();
    const double normalized = (value - visibleMinimum_) /
        std::max(1.0e-9, visibleMaximum_ - visibleMinimum_);
    return rail.left() + std::clamp(normalized, 0.0, 1.0) * rail.width();
}

double MultiHandleSlider::valueForX(double x) const
{
    const auto rail = railRect();
    const double normalized = (x - rail.left()) / std::max(1.0, rail.width());
    return visibleMinimum_ + std::clamp(normalized, 0.0, 1.0) *
        (visibleMaximum_ - visibleMinimum_);
}

MultiHandleSlider::Handle MultiHandleSlider::nearestHandle(double x) const
{
    const std::array<std::pair<Handle, double>, 3> handles{{
        {Handle::Shadows, xForValue(shadows_)},
        {Handle::Midtones, xForValue(midtones_)},
        {Handle::Highlights, xForValue(highlights_)},
    }};
    auto best = handles.front();
    for (const auto& candidate : handles) {
        if (std::abs(candidate.second - x) < std::abs(best.second - x)) best = candidate;
    }
    return best.first;
}

void MultiHandleSlider::paintEvent(QPaintEvent*)
{
    QStyleOption option;
    option.initFrom(this);
    QPainter painter(this);
    style()->drawPrimitive(QStyle::PE_Widget, &option, &painter, this);
    painter.setRenderHint(QPainter::Antialiasing);

    const auto rail = railRect();
    QLinearGradient gradient(rail.topLeft(), rail.topRight());
    gradient.setColorAt(0.0, QColor("#111820"));
    gradient.setColorAt(0.5, QColor("#71808d"));
    gradient.setColorAt(1.0, QColor("#e9f2f7"));
    painter.setPen(QPen(QColor("#526779"), 1));
    painter.setBrush(gradient);
    painter.drawRoundedRect(rail, 3, 3);

    const auto drawHandle = [&](double value, const QColor& color, bool upward) {
        const double x = xForValue(value);
        const double y = rail.center().y();
        QPainterPath marker;
        if (upward) {
            marker.moveTo(x, y - 13);
            marker.lineTo(x - 7, y - 4);
            marker.lineTo(x + 7, y - 4);
        } else {
            marker.moveTo(x, y + 13);
            marker.lineTo(x - 7, y + 4);
            marker.lineTo(x + 7, y + 4);
        }
        marker.closeSubpath();
        painter.setPen(QPen(color.lighter(135), 1));
        painter.setBrush(color);
        painter.drawPath(marker);
        painter.drawLine(QPointF(x, y - 4), QPointF(x, y + 4));
    };
    drawHandle(shadows_, QColor("#54b5ff"), false);
    drawHandle(midtones_, QColor("#f2bd4b"), true);
    drawHandle(highlights_, QColor("#f4f7fa"), false);

    painter.setPen(QColor("#8295a5"));
    painter.setFont(QFont(painter.font().family(), 7));
    painter.drawText(QRectF(rail.left(), 1, 70, 13), Qt::AlignLeft,
                     QString::number(visibleMinimum_, 'f', 3));
    painter.drawText(QRectF(rail.right() - 70, 1, 70, 13), Qt::AlignRight,
                     QString::number(visibleMaximum_, 'f', 3));
}

void MultiHandleSlider::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    activeHandle_ = nearestHandle(event->position().x());
    moveActiveHandle(event->position().x());
    event->accept();
}

void MultiHandleSlider::mouseMoveEvent(QMouseEvent* event)
{
    if (activeHandle_ == Handle::None) return QWidget::mouseMoveEvent(event);
    moveActiveHandle(event->position().x());
    event->accept();
}

void MultiHandleSlider::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        activeHandle_ = Handle::None;
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void MultiHandleSlider::moveActiveHandle(double x)
{
    const double value = valueForX(x);
    switch (activeHandle_) {
    case Handle::Shadows:
        shadows_ = std::clamp(value, 0.0, midtones_ - kMinimumSeparation);
        break;
    case Handle::Midtones:
        midtones_ = std::clamp(value, shadows_ + kMinimumSeparation,
                              highlights_ - kMinimumSeparation);
        break;
    case Handle::Highlights:
        highlights_ = std::clamp(value, midtones_ + kMinimumSeparation, 1.0);
        break;
    case Handle::None:
        return;
    }
    update();
    emitChange();
}

void MultiHandleSlider::emitChange()
{
    if (changeHandler_) changeHandler_(shadows_, midtones_, highlights_);
}

} // namespace planetcapture::ui
