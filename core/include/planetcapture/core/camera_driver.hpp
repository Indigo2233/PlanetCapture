#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <functional>
#include <cstddef>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace planetcapture {

using FrameSink = std::function<void(Frame)>;

struct CameraDriverStatistics {
    std::uint64_t framesDroppedByDriver{};
    std::uint64_t framesDroppedBySdk{};
    std::string lastError;
};

class ICameraDriver {
public:
    virtual ~ICameraDriver() = default;

    [[nodiscard]] virtual std::vector<CameraDescriptor> enumerate() const = 0;
    virtual void connect(std::string_view cameraId) = 0;
    virtual void disconnect() noexcept = 0;

    [[nodiscard]] virtual bool isConnected() const noexcept = 0;
    [[nodiscard]] virtual CameraCapabilities capabilities() const = 0;
    [[nodiscard]] virtual CameraSettings settings() const = 0;
    virtual CameraSettings applySettings(const CameraSettings& requested) = 0;

    // Optional driver-defined controls.  The defaults preserve compatibility
    // with simple and third-party drivers that only implement CameraSettings.
    [[nodiscard]] virtual std::vector<CameraControlDescriptor> cameraControls() const
    {
        return {};
    }
    [[nodiscard]] virtual CameraControlValue cameraControl(std::int32_t id) const
    {
        static_cast<void>(id);
        throw std::logic_error("This camera driver does not expose dynamic controls");
    }
    virtual CameraControlValue setCameraControl(
        std::int32_t id, std::int64_t value, bool automatic)
    {
        static_cast<void>(id);
        static_cast<void>(value);
        static_cast<void>(automatic);
        throw std::logic_error("This camera driver does not expose dynamic controls");
    }

    virtual void startStreaming(FrameSink sink) = 0;
    virtual void stopStreaming() noexcept = 0;
    [[nodiscard]] virtual bool isStreaming() const noexcept = 0;
    [[nodiscard]] virtual CameraDriverStatistics statistics() const = 0;

    // The budget controls frame ownership retained between the SDK callback and
    // downstream consumers. Drivers may allocate lazily but must enforce the cap.
    virtual void setFrameBufferBudgetBytes(std::size_t bytes) noexcept
    {
        static_cast<void>(bytes);
    }
    [[nodiscard]] virtual std::size_t frameBufferBudgetBytes() const noexcept
    {
        return 0;
    }
};

} // namespace planetcapture
