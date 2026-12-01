#pragma once

#include "planetcapture/core/scientific_tools.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>
#include <vector>

namespace planetcapture::ui {

struct SpectrumReferenceLine {
    double wavelengthNanometers{};
    QString label;
};

class SpectrumWidget final : public QWidget {
public:
    explicit SpectrumWidget(QWidget* parent = nullptr);

    void setProfile(SpectrumProfile profile, std::uint64_t stackCount);
    void setReferenceLines(std::vector<SpectrumReferenceLine> lines);
    void clear();

    [[nodiscard]] const SpectrumProfile& profile() const noexcept { return profile_; }
    [[nodiscard]] std::uint64_t stackCount() const noexcept { return stackCount_; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    SpectrumProfile profile_;
    std::vector<SpectrumReferenceLine> referenceLines_;
    std::uint64_t stackCount_{};
};

} // namespace planetcapture::ui
