#include "roi_overview.hpp"
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace planetcapture::ui {
RoiOverview::RoiOverview(QWidget* parent) : QWidget(parent)
{
    setObjectName("cameraRoiOverview");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setToolTip(tr("全传感器范围与当前硬件 ROI。拖动矩形或点击其他位置，松开后应用新起点。"));
    setCursor(Qt::OpenHandCursor);
}

void RoiOverview::setGeometryInfo(QSize sensor, Roi applied, QPoint alignment)
{
    if (sensor_ != sensor || roi_.x != applied.x || roi_.y != applied.y ||
        roi_.width != applied.width || roi_.height != applied.height) {
        dragging_ = false;
        sensor_ = sensor;
        roi_ = applied;
        pending_ = QPoint(int(roi_.x), int(roi_.y));
        setCursor(Qt::OpenHandCursor);
    }
    alignment_ = alignment;
    update();
}

QRectF RoiOverview::mapRect() const
{
    if (sensor_.isEmpty()) return {};
    const QSizeF area(std::max(1,width()-8), std::max(1,height()-25));
    const auto s = QSizeF(sensor_).scaled(area, Qt::KeepAspectRatio);
    return {(width()-s.width())/2., 4+(area.height()-s.height())/2., s.width(), s.height()};
}

QRectF RoiOverview::roiRect(QPoint origin) const
{
    auto r = mapRect();
    if (r.isEmpty()) return {};
    const auto sx = r.width()/sensor_.width(), sy = r.height()/sensor_.height();
    return {r.left()+origin.x()*sx, r.top()+origin.y()*sy, roi_.width*sx, roi_.height*sy};
}

QPoint RoiOverview::alignedOrigin(QPointF mouse) const
{
    const auto map = mapRect();
    const auto clampAligned = [](double desired, int limit, int step) {
        step = std::max(1,step);
        limit = std::max(0,limit)/step*step;
        return std::clamp(int(std::llround(desired/step))*step, 0, limit);
    };
    const auto pos = mouse - grabOffset_ - map.topLeft();
    return {clampAligned(pos.x()*sensor_.width()/map.width(), sensor_.width()-int(roi_.width), alignment_.x()),
            clampAligned(pos.y()*sensor_.height()/map.height(), sensor_.height()-int(roi_.height), alignment_.y())};
}

void RoiOverview::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    const auto map = mapRect();
    const auto textColor = palette().color(QPalette::Text);
    if (map.isEmpty()) {
        p.setPen(textColor);
        p.drawText(rect(), Qt::AlignCenter, tr("传感器 ROI · 未连接"));
        return;
    }
    p.setPen(QColor(91,111,126));
    p.setBrush(QColor(17,25,33));
    p.drawRect(map);
    p.save();
    p.setClipRect(map);
    p.setPen(QPen(QColor(54,69,80),1,Qt::DotLine));
    p.drawLine(QPointF(map.center().x(),map.top()),QPointF(map.center().x(),map.bottom()));
    p.drawLine(QPointF(map.left(),map.center().y()),QPointF(map.right(),map.center().y()));
    const auto region = roiRect(dragging_ ? pending_ : QPoint(int(roi_.x),int(roi_.y)));
    p.setBrush(QColor(45,155,190,75));
    p.setPen(QPen(dragging_ ? QColor(255,184,83) : QColor(90,214,235),1.5));
    p.drawRect(region);
    p.restore();
    p.setPen(textColor);
    const auto pos = dragging_ ? pending_ : QPoint(int(roi_.x),int(roi_.y));
    const auto caption = tr("ROI %1,%2 · %3×%4").arg(pos.x()).arg(pos.y()).arg(roi_.width).arg(roi_.height);
    p.drawText(QRect(0,height()-21,width(),20),Qt::AlignCenter,
               fontMetrics().elidedText(caption,Qt::ElideRight,width()));
}

void RoiOverview::mousePressEvent(QMouseEvent* event)
{
    if (event->button()!=Qt::LeftButton || !mapRect().contains(event->position()) ||
        roi_.width==0 || roi_.height==0 || !onMove) return;
    const auto r = roiRect(QPoint(int(roi_.x),int(roi_.y)));
    grabOffset_ = r.contains(event->position()) ? event->position()-r.topLeft()
        : QPointF(r.width()/2., r.height()/2.);
    dragging_ = true;
    setCursor(Qt::ClosedHandCursor);
    pending_ = alignedOrigin(event->position());
    update();
}

void RoiOverview::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_) return;
    pending_ = alignedOrigin(event->position());
    update();
}

void RoiOverview::mouseReleaseEvent(QMouseEvent* event)
{
    if (!dragging_ || event->button()!=Qt::LeftButton) return;
    pending_ = alignedOrigin(event->position());
    dragging_ = false;
    setCursor(Qt::OpenHandCursor);
    update();
    if (pending_ != QPoint(int(roi_.x),int(roi_.y))) onMove(pending_);
}

void RoiOverview::changeEvent(QEvent* event)
{
    if (event->type()==QEvent::EnabledChange && !isEnabled()) {
        dragging_ = false;
        setCursor(Qt::ArrowCursor);
        update();
    } else if (event->type()==QEvent::EnabledChange) setCursor(Qt::OpenHandCursor);
    QWidget::changeEvent(event);
}
}
