#include "spectrum_widget.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

#include <algorithm>
#include <cmath>

namespace planetcapture::ui {

SpectrumWidget::SpectrumWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(0, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void SpectrumWidget::setProfile(SpectrumProfile profile, std::uint64_t stackCount)
{
    profile_ = std::move(profile);
    stackCount_ = stackCount;
    update();
}

void SpectrumWidget::setReferenceLines(std::vector<SpectrumReferenceLine> lines)
{
    referenceLines_ = std::move(lines);
    update();
}

void SpectrumWidget::clear()
{
    profile_ = {};
    stackCount_ = 0;
    update();
}

void SpectrumWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), QColor("#081018"));
    const QRectF plot = QRectF(rect()).adjusted(48, 24, -18, -34);
    painter.setPen(QPen(QColor("#263746"), 1));
    painter.drawRect(plot);
    for (int part = 1; part < 4; ++part) {
        const qreal y = plot.top() + plot.height() * part / 4.0;
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    }

    if (profile_.intensity.size() < 2 ||
        profile_.wavelengthsNanometers.size() != profile_.intensity.size()) {
        painter.setPen(QColor("#7890a2"));
        painter.drawText(plot, Qt::AlignCenter,
                         tr("启用光谱扫描后显示实时强度曲线"));
        return;
    }
    double minimum = profile_.minimum;
    double maximum = profile_.maximum;
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || maximum <= minimum) {
        const auto values = std::minmax_element(
            profile_.intensity.begin(), profile_.intensity.end());
        minimum = *values.first;
        maximum = *values.second;
    }
    const double range = std::max(1.0e-9, maximum - minimum);
    const double wavelengthFirst = profile_.wavelengthsNanometers.front();
    const double wavelengthLast = profile_.wavelengthsNanometers.back();
    const double wavelengthMinimum = std::min(wavelengthFirst, wavelengthLast);
    const double wavelengthMaximum = std::max(wavelengthFirst, wavelengthLast);
    const double wavelengthRange = std::max(1.0e-9, wavelengthMaximum - wavelengthMinimum);
    const auto xForWavelength = [&](double wavelength) {
        return plot.left() + (wavelength - wavelengthMinimum) /
            wavelengthRange * plot.width();
    };
    const auto yForIntensity = [&](double intensity) {
        return plot.bottom() - (intensity - minimum) / range * plot.height();
    };

    painter.save();
    painter.setClipRect(plot);
    for (const auto& line : referenceLines_) {
        if (line.wavelengthNanometers < wavelengthMinimum ||
            line.wavelengthNanometers > wavelengthMaximum) continue;
        const qreal x = xForWavelength(line.wavelengthNanometers);
        painter.setPen(QPen(QColor(110, 160, 255, 115), 1, Qt::DashLine));
        painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
    }
    QPainterPath path;
    for (std::size_t index = 0; index < profile_.intensity.size(); ++index) {
        const QPointF point(
            xForWavelength(profile_.wavelengthsNanometers[index]),
            yForIntensity(profile_.intensity[index]));
        if (index == 0) path.moveTo(point); else path.lineTo(point);
    }
    painter.setPen(QPen(QColor("#49d5c5"), 1.6));
    painter.drawPath(path);
    painter.restore();

    painter.setFont(QFont(painter.font().family(), 8));
    for (const auto& line : referenceLines_) {
        if (line.wavelengthNanometers < wavelengthMinimum ||
            line.wavelengthNanometers > wavelengthMaximum) continue;
        const qreal x = xForWavelength(line.wavelengthNanometers);
        painter.setPen(QColor("#8db5ff"));
        painter.drawText(QRectF(x + 3, plot.top() + 2, 70, 18), line.label);
    }
    painter.setPen(QPen(QColor("#ffbf47"), 1.2));
    for (const auto& peak : profile_.peaks) {
        const qreal x = xForWavelength(peak.wavelengthNanometers);
        const qreal y = yForIntensity(peak.intensity);
        painter.drawEllipse(QPointF(x, y), 3.0, 3.0);
        painter.drawText(QRectF(x + 4, y - 18, 72, 18),
                         QString::number(peak.wavelengthNanometers, 'f', 1));
    }

    painter.setPen(QColor("#9db0bf"));
    painter.drawText(QRectF(plot.left(), plot.bottom() + 5, 90, 20),
                     QString::number(wavelengthFirst, 'f', 1) + QStringLiteral(" nm"));
    painter.drawText(QRectF(plot.right() - 90, plot.bottom() + 5, 90, 20),
                     Qt::AlignRight,
                     QString::number(wavelengthLast, 'f', 1) + QStringLiteral(" nm"));
    painter.drawText(QRectF(plot.left(), 2, plot.width(), 20),
                     tr("叠加 %1 帧 · 自动峰 %2 · 积分强度 %3")
                         .arg(stackCount_)
                         .arg(profile_.peaks.size())
                         .arg(profile_.integratedFlux, 0, 'f', 0));
}

} // namespace planetcapture::ui
