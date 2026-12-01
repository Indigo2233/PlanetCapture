#pragma once

#include "planetcapture/core/camera_driver.hpp"

#include <memory>

namespace planetcapture {

class TouptekCameraDriver final : public ICameraDriver {
public:
    TouptekCameraDriver();
    ~TouptekCameraDriver() override;
    TouptekCameraDriver(const TouptekCameraDriver&) = delete;
    TouptekCameraDriver& operator=(const TouptekCameraDriver&) = delete;

    [[nodiscard]] std::vector<CameraDescriptor> enumerate() const override;
    void connect(std::string_view cameraId) override;
    void disconnect() noexcept override;
    [[nodiscard]] bool isConnected() const noexcept override;
    [[nodiscard]] CameraCapabilities capabilities() const override;
    [[nodiscard]] CameraSettings settings() const override;
    CameraSettings applySettings(const CameraSettings& requested) override;
    [[nodiscard]] std::vector<CameraControlDescriptor> cameraControls() const override;
    [[nodiscard]] CameraControlValue cameraControl(std::int32_t id) const override;
    CameraControlValue setCameraControl(std::int32_t id, std::int64_t value,
                                        bool automatic) override;
    void startStreaming(FrameSink sink) override;
    void stopStreaming() noexcept override;
    [[nodiscard]] bool isStreaming() const noexcept override;
    [[nodiscard]] CameraDriverStatistics statistics() const override;
    void setFrameBufferBudgetBytes(std::size_t bytes) noexcept override;
    [[nodiscard]] std::size_t frameBufferBudgetBytes() const noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace planetcapture
