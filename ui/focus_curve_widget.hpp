#pragma once

#include "planetcapture/automation/autofocus.hpp"

#include <QWidget>

#include <optional>
#include <vector>

namespace planetcapture::ui {

class FocusCurveWidget final : public QWidget {
public:
    explicit FocusCurveWidget(QWidget* parent = nullptr);

    void setPresentation(const QString& title, const QString& metricLabel);
    void clear();
    void setSamples(std::vector<FocusSample> samples,
                    std::optional<std::int32_t> currentPosition = std::nullopt);
    void setResult(const AutofocusResult& result,
                   std::int32_t compensatedPosition);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<FocusSample> samples_;
    std::optional<AutofocusResult> result_;
    std::optional<std::int32_t> currentPosition_;
    std::optional<std::int32_t> compensatedPosition_;
    QString title_;
    QString metricLabel_;
};

} // namespace planetcapture::ui
