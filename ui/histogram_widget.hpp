#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <QWidget>

#include <array>

namespace planetcapture::ui {

class HistogramWidget final : public QWidget {
public:
    explicit HistogramWidget(QWidget* parent = nullptr);

    void setFrame(const Frame& frame);
    void setTransferFunction(double shadows, double midtones, double highlights);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::array<std::uint32_t, 256> bins_{};
    double saturatedPercent_{};
    bool hasData_{false};
    bool showTransferFunction_{false};
    double shadows_{0.0};
    double midtones_{0.5};
    double highlights_{1.0};
};

} // namespace planetcapture::ui
