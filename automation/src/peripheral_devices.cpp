#include "planetcapture/automation/peripheral_devices.hpp"

#include <stdexcept>
#include <utility>

namespace planetcapture {

void SimulatorMount::connect() { connected_ = true; }
void SimulatorMount::disconnect() noexcept { connected_ = false; }
bool SimulatorMount::isConnected() const noexcept { return connected_; }

void SimulatorMount::pulseGuide(GuideDirection direction, std::uint32_t milliseconds)
{
    if (!connected_) {
        throw std::logic_error("Mount is not connected");
    }
    const double delta = static_cast<double>(milliseconds) * 0.015;
    switch (direction) {
    case GuideDirection::North: decOffsetArcseconds_ += delta; break;
    case GuideDirection::South: decOffsetArcseconds_ -= delta; break;
    case GuideDirection::East: raOffsetArcseconds_ += delta; break;
    case GuideDirection::West: raOffsetArcseconds_ -= delta; break;
    }
}

double SimulatorMount::rightAscensionOffsetArcseconds() const noexcept
{
    return raOffsetArcseconds_;
}

double SimulatorMount::declinationOffsetArcseconds() const noexcept
{
    return decOffsetArcseconds_;
}

SimulatorFilterWheel::SimulatorFilterWheel(std::vector<std::string> filters)
    : filters_(std::move(filters))
{
    if (filters_.empty()) {
        throw std::invalid_argument("Filter wheel requires at least one slot");
    }
}

void SimulatorFilterWheel::connect() { connected_ = true; }
void SimulatorFilterWheel::disconnect() noexcept { connected_ = false; }
bool SimulatorFilterWheel::isConnected() const noexcept { return connected_; }
std::vector<std::string> SimulatorFilterWheel::filters() const { return filters_; }

std::uint32_t SimulatorFilterWheel::currentSlot() const
{
    if (!connected_) {
        throw std::logic_error("Filter wheel is not connected");
    }
    return currentSlot_;
}

void SimulatorFilterWheel::moveTo(std::uint32_t slot)
{
    if (!connected_) {
        throw std::logic_error("Filter wheel is not connected");
    }
    if (slot >= filters_.size()) {
        throw std::out_of_range("Filter wheel slot is outside the configured range");
    }
    currentSlot_ = slot;
}

void SimulatorFocuser::connect() { connected_ = true; }
void SimulatorFocuser::disconnect() noexcept { connected_ = false; }
bool SimulatorFocuser::isConnected() const noexcept { return connected_; }

std::int32_t SimulatorFocuser::position() const
{
    if (!connected_) {
        throw std::logic_error("Focuser is not connected");
    }
    return position_;
}

void SimulatorFocuser::moveTo(std::int32_t position)
{
    if (!connected_) {
        throw std::logic_error("Focuser is not connected");
    }
    if (position < 0 || position > 100'000) {
        throw std::out_of_range("Focuser target position is outside [0, 100000]");
    }
    position_ = position;
}

} // namespace planetcapture
