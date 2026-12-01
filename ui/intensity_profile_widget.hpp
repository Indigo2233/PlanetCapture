#pragma once

#include "planetcapture/core/scientific_tools.hpp"

#include <QWidget>

namespace planetcapture::ui {

class IntensityProfileWidget final : public QWidget {
public:
    explicit IntensityProfileWidget(QWidget* parent = nullptr);

    void setProfile(IntensityProfile profile);
    void clear();
    [[nodiscard]] const IntensityProfile& profile() const noexcept {
        return profile_;
    }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    IntensityProfile profile_;
};

} // namespace planetcapture::ui
