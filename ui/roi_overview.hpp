#pragma once
#include "planetcapture/core/camera_types.hpp"
#include <QWidget>
#include <functional>

namespace planetcapture::ui {
class RoiOverview final : public QWidget {
public:
    explicit RoiOverview(QWidget* parent = nullptr);
    void setGeometryInfo(QSize sensor, Roi applied, QPoint alignment);
    std::function<void(QPoint)> onMove;
    QSize sizeHint() const override { return {180, 94}; }
    QSize minimumSizeHint() const override { return {0, 74}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void changeEvent(QEvent*) override;
private:
    QRectF mapRect() const;
    QRectF roiRect(QPoint origin) const;
    QPoint alignedOrigin(QPointF mouse) const;
    QSize sensor_;
    Roi roi_{};
    QPoint alignment_{1,1};
    QPoint pending_;
    QPointF grabOffset_;
    bool dragging_{};
};
} // namespace planetcapture::ui
