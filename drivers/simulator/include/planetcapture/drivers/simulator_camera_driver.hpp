#pragma once

#include "planetcapture/core/camera_driver.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

namespace planetcapture {

struct SimulatorPlaybackInfo {
    std::filesystem::path path;
    std::string container;
    std::string observer;
    std::string instrument;
    std::string telescope;
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t frameCount{};
    double framesPerSecond{30.0};
    PixelFormat pixelFormat{PixelFormat::Mono8};
    BayerPattern bayerPattern{BayerPattern::None};
    std::chrono::system_clock::time_point startedAtUtc{};
};

struct SimulatorPlaybackClip;

class SimulatorCameraDriver final : public ICameraDriver {
public:
    SimulatorCameraDriver();
    ~SimulatorCameraDriver() override;

    SimulatorCameraDriver(const SimulatorCameraDriver&) = delete;
    SimulatorCameraDriver& operator=(const SimulatorCameraDriver&) = delete;

    [[nodiscard]] std::vector<CameraDescriptor> enumerate() const override;
    void connect(std::string_view cameraId) override;
    void disconnect() noexcept override;

    [[nodiscard]] bool isConnected() const noexcept override;
    [[nodiscard]] CameraCapabilities capabilities() const override;
    [[nodiscard]] CameraSettings settings() const override;
    CameraSettings applySettings(const CameraSettings& requested) override;
    [[nodiscard]] std::vector<CameraControlDescriptor> cameraControls() const override;
    [[nodiscard]] CameraControlValue cameraControl(std::int32_t id) const override;
    CameraControlValue setCameraControl(
        std::int32_t id, std::int64_t value, bool automatic) override;

    void startStreaming(FrameSink sink) override;
    void stopStreaming() noexcept override;
    [[nodiscard]] bool isStreaming() const noexcept override;
    [[nodiscard]] CameraDriverStatistics statistics() const override;
    void setFrameBufferBudgetBytes(std::size_t bytes) noexcept override;
    [[nodiscard]] std::size_t frameBufferBudgetBytes() const noexcept override;
    [[nodiscard]] std::uint64_t droppedFramesNoBuffer() const noexcept;

    // A disconnected simulator can be backed by a previously recorded SER or
    // uncompressed AVI clip.  Each simulator instance owns its own playback
    // source, so multi-camera workspaces can replay independent recordings.
    void loadPlaybackFile(const std::filesystem::path& path);
    void clearPlaybackFile();
    [[nodiscard]] std::optional<SimulatorPlaybackInfo> playbackInfo() const;
    [[nodiscard]] bool hasPlaybackFile() const noexcept;
    void setPlaybackLoop(bool enabled) noexcept;
    [[nodiscard]] bool playbackLoop() const noexcept;

private:
    [[nodiscard]] static CameraCapabilities makeCapabilities();
    [[nodiscard]] static CameraSettings validateSettings(
        const CameraSettings& requested,
        const CameraCapabilities& capabilities);
    static void fillTestPattern(Frame& frame);

    mutable std::mutex mutex_;
    CameraCapabilities capabilities_;
    CameraSettings settings_;
    std::vector<CameraControlDescriptor> controls_;
    std::unordered_map<std::int32_t, CameraControlValue> controlValues_;
    bool connected_{false};
    std::atomic_bool streaming_{false};
    std::atomic_uint64_t droppedFramesNoBuffer_{0};
    std::atomic_size_t frameBufferBudgetBytes_{256U * 1024U * 1024U};
    std::shared_ptr<const SimulatorPlaybackClip> playback_;
    std::atomic_bool playbackLoop_{true};
    std::jthread worker_;
};

} // namespace planetcapture
