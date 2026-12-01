#include "histogram_widget.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace planetcapture::ui {

HistogramWidget::HistogramWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(0, 0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void HistogramWidget::setFrame(const Frame& frame)
{
    bins_.fill(0);
    saturatedPercent_ = 0.0;
    hasData_ = frame.data && !frame.data->empty();
    if (!hasData_) {
        update();
        return;
    }

    const auto totalPixels =
        static_cast<std::size_t>(frame.descriptor.width) * frame.descriptor.height;
    const auto sampleStep = std::max<std::size_t>(1, totalPixels / 65'536U);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    std::uint64_t samples = 0;
    std::uint64_t saturated = 0;

    for (std::size_t pixel = 0; pixel < totalPixels; pixel += sampleStep) {
        std::uint8_t level{};
        switch (frame.descriptor.pixelFormat) {
        case PixelFormat::Mono8:
        case PixelFormat::Raw8:
            level = bytes[pixel];
            break;
        case PixelFormat::Mono16:
        case PixelFormat::Raw16:
            level = bytes[pixel * 2U + 1U];
            break;
        case PixelFormat::Rgb24:
        case PixelFormat::Bgr24: {
            const auto offset = pixel * 3U;
            level = static_cast<std::uint8_t>(
                (static_cast<std::uint32_t>(bytes[offset]) + bytes[offset + 1U] +
                 bytes[offset + 2U]) / 3U);
            break;
        }
        }
        ++bins_[level];
        ++samples;
        if (level >= 254) {
            ++saturated;
        }
    }
    saturatedPercent_ =
        samples == 0 ? 0.0 : 100.0 * static_cast<double>(saturated) / samples;
    update();
}

void HistogramWidget::setTransferFunction(
    double shadows, double midtones, double highlights)
{
    shadows_ = std::clamp(shadows, 0.0, 0.999);
    highlights_ = std::clamp(highlights, shadows_ + 0.001, 1.0);
    midtones_ = std::clamp(midtones, 0.0001, 0.9999);
    showTransferFunction_ = true;
    update();
}

void HistogramWidget::clear()
{
    bins_.fill(0);
    saturatedPercent_ = 0.0;
    hasData_ = false;
    update();
}

void HistogramWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#0b1118"));
    painter.setPen(QColor("#263441"));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));

    const QRect graph = rect().adjusted(8, 24, -8, -20);
    painter.setPen(QColor("#1b2934"));
    for (int division = 1; division < 4; ++division) {
        const int x = graph.left() + graph.width() * division / 4;
        painter.drawLine(x, graph.top(), x, graph.bottom());
    }

    if (hasData_) {
        const auto maximum = *std::max_element(bins_.begin(), bins_.end());
        if (maximum > 0) {
            QPainterPath path;
            path.moveTo(graph.left(), graph.bottom());
            for (std::size_t index = 0; index < bins_.size(); ++index) {
                const qreal x = graph.left() + graph.width() *
                    static_cast<qreal>(index) / 255.0;
                const qreal normalized = static_cast<qreal>(bins_[index]) /
                                         static_cast<qreal>(maximum);
                path.lineTo(x, graph.bottom() - normalized * graph.height());
            }
            path.lineTo(graph.right(), graph.bottom());
            path.closeSubpath();
            painter.fillPath(path, QColor(51, 198, 181, 90));
            painter.setPen(QPen(QColor("#49d5c5"), 1.5));
            painter.drawPath(path);
        }
    }


    if (showTransferFunction_) {
        const auto transfer = [this](double source) {
            const double clipped = std::clamp(
                (source - shadows_) / (highlights_ - shadows_), 0.0, 1.0);
            if (clipped <= 0.0 || clipped >= 1.0) return clipped;
            const double denominator =
                ((2.0 * midtones_ - 1.0) * clipped) - midtones_;
            if (std::abs(denominator) < 1.0e-12) return clipped;
            return std::clamp(
                ((midtones_ - 1.0) * clipped) / denominator, 0.0, 1.0);
        };
        QPainterPath curve;
        for (int sample = 0; sample <= 255; ++sample) {
            const qreal x = graph.left() + graph.width() * sample / 255.0;
            const qreal y = graph.bottom() - graph.height() * transfer(sample / 255.0);
            if (sample == 0) curve.moveTo(x, y);
            else curve.lineTo(x, y);
        }
        painter.setPen(QPen(QColor("#ffbf47"), 1.8));
        painter.drawPath(curve);
    }

    painter.setPen(QColor("#94a7b5"));
    painter.drawText(8, 17,
                     showTransferFunction_ ? tr("亮度分布与 STF 曲线") : tr("亮度分布"));
    painter.setPen(saturatedPercent_ > 1.0 ? QColor("#ff6b6b") : QColor("#94a7b5"));
    painter.drawText(rect().adjusted(8, 3, -8, 0), Qt::AlignRight | Qt::AlignTop,
                     tr("饱和 %1%").arg(saturatedPercent_, 0, 'f', 2));
    painter.setPen(QColor("#657786"));
    painter.drawText(graph.left(), height() - 4, "0");
    painter.drawText(graph.right() - 20, height() - 4, "255");
}

} // namespace planetcapture::ui
