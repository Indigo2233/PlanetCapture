#pragma once

#include <QWidget>

#include <functional>

namespace planetcapture::ui {

// A compact PixInsight-style transfer-function control.  Shadows, midtones
// and highlights share one rail; zooming changes only the visible adjustment
// range and never changes the three transfer values.
class MultiHandleSlider final : public QWidget {
public:
    using ChangeHandler = std::function<void(double, double, double)>;

    explicit MultiHandleSlider(QWidget* parent = nullptr);

    void setValues(double shadows, double midtones, double highlights,
                   bool notify = true);
    [[nodiscard]] double shadows() const noexcept { return shadows_; }
    [[nodiscard]] double midtones() const noexcept { return midtones_; }
    [[nodiscard]] double highlights() const noexcept { return highlights_; }
    [[nodiscard]] double visibleMinimum() const noexcept { return visibleMinimum_; }
    [[nodiscard]] double visibleMaximum() const noexcept { return visibleMaximum_; }

    void zoomToHandles();
    void resetVisibleRange();
    void setChangeHandler(ChangeHandler handler);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    enum class Handle { None, Shadows, Midtones, Highlights };

    [[nodiscard]] QRectF railRect() const;
    [[nodiscard]] double xForValue(double value) const;
    [[nodiscard]] double valueForX(double x) const;
    [[nodiscard]] Handle nearestHandle(double x) const;
    void moveActiveHandle(double x);
    void emitChange();

    double shadows_{0.0};
    double midtones_{0.5};
    double highlights_{1.0};
    double visibleMinimum_{0.0};
    double visibleMaximum_{1.0};
    Handle activeHandle_{Handle::None};
    ChangeHandler changeHandler_;
};

} // namespace planetcapture::ui
