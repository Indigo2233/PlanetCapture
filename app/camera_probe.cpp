#include "planetcapture/core/camera_driver.hpp"
#include "planetcapture/recording/ser_recovery.hpp"
#include "planetcapture/recording/ser_writer.hpp"
#ifdef PLANETCAPTURE_WITH_QHY
#include "planetcapture/drivers/qhy_camera_driver.hpp"
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
#include "planetcapture/drivers/touptek_camera_driver.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
void printDevices(const char* name, const planetcapture::ICameraDriver& driver)
{
    const auto devices = driver.enumerate();
    std::cout << name << "\t" << devices.size() << '\n';
    for (const auto& device : devices)
        std::cout << device.id << '\t' << device.displayName << '\t' << device.driverName << '\n';
}

#ifdef PLANETCAPTURE_WITH_TOUPTEK
constexpr std::uint64_t kDotNetEpochTicks = 621'355'968'000'000'000ULL;

std::uint32_t alignDown(std::uint32_t value, std::uint32_t alignment)
{
    return alignment <= 1 ? value : value - value % alignment;
}

planetcapture::Roi centeredRoi(const planetcapture::RoiConstraints& constraints,
                               std::uint32_t requestedWidth,
                               std::uint32_t requestedHeight)
{
    if (requestedWidth == 0 || requestedHeight == 0) {
        return {0, 0, constraints.sensorWidth, constraints.sensorHeight};
    }
    const auto width = std::max<std::uint32_t>(
        constraints.widthAlignment,
        alignDown(std::min(requestedWidth, constraints.sensorWidth),
                  constraints.widthAlignment));
    const auto height = std::max<std::uint32_t>(
        constraints.heightAlignment,
        alignDown(std::min(requestedHeight, constraints.sensorHeight),
                  constraints.heightAlignment));
    return {
        alignDown((constraints.sensorWidth - width) / 2, constraints.xAlignment),
        alignDown((constraints.sensorHeight - height) / 2, constraints.yAlignment),
        width,
        height,
    };
}

std::uint64_t toSerTimestamp(std::chrono::system_clock::time_point time)
{
    const auto sinceUnixEpoch = std::chrono::duration_cast<std::chrono::nanoseconds>(
        time.time_since_epoch());
    return kDotNetEpochTicks + static_cast<std::uint64_t>(sinceUnixEpoch.count() / 100);
}

planetcapture::SerColorId serColorId(planetcapture::PixelFormat format,
                                     planetcapture::BayerPattern bayerPattern)
{
    if (format == planetcapture::PixelFormat::Rgb24)
        return planetcapture::SerColorId::Rgb;
    if (format == planetcapture::PixelFormat::Bgr24)
        return planetcapture::SerColorId::Bgr;
    if (format != planetcapture::PixelFormat::Raw8 &&
        format != planetcapture::PixelFormat::Raw16) {
        return planetcapture::SerColorId::Mono;
    }
    switch (bayerPattern) {
    case planetcapture::BayerPattern::Rggb: return planetcapture::SerColorId::BayerRggb;
    case planetcapture::BayerPattern::Grbg: return planetcapture::SerColorId::BayerGrbg;
    case planetcapture::BayerPattern::Gbrg: return planetcapture::SerColorId::BayerGbrg;
    case planetcapture::BayerPattern::Bggr: return planetcapture::SerColorId::BayerBggr;
    case planetcapture::BayerPattern::None: return planetcapture::SerColorId::Mono;
    }
    return planetcapture::SerColorId::Mono;
}

void setTouptekReadoutSpeed(planetcapture::TouptekCameraDriver& camera,
                            int readoutSpeed)
{
    if (readoutSpeed < 0) return;
    for (const auto& control : camera.cameraControls()) {
        if (control.key == "readout_speed") {
            camera.setCameraControl(control.id, readoutSpeed, false);
            return;
        }
    }
}

int streamTouptek(const std::string& formatName, double requestedFps,
                  int seconds, int readoutSpeed,
                  std::uint32_t roiWidth, std::uint32_t roiHeight)
{
    planetcapture::TouptekCameraDriver camera;
    const auto devices = camera.enumerate();
    if (devices.empty()) {
        std::cerr << "No ToupTek camera found\n";
        return 2;
    }
    camera.connect(devices.front().id);
    const auto capabilities = camera.capabilities();
    auto settings = camera.settings();
    settings.roi = centeredRoi(capabilities.roi, roiWidth, roiHeight);
    settings.exposureMicroseconds = std::min<std::int64_t>(
        1'000, capabilities.exposureMicroseconds.maximum);
    settings.requestedFramesPerSecond = requestedFps;
    const auto wanted = formatName == "raw8"
        ? planetcapture::PixelFormat::Raw8
        : formatName == "rgb24"
            ? planetcapture::PixelFormat::Rgb24
            : planetcapture::PixelFormat::Raw16;
    if (std::find(capabilities.pixelFormats.begin(),
                  capabilities.pixelFormats.end(), wanted) ==
        capabilities.pixelFormats.end()) {
        std::cerr << "Requested pixel format is unsupported\n";
        return 3;
    }
    settings.pixelFormat = wanted;
    settings = camera.applySettings(settings);
    setTouptekReadoutSpeed(camera, readoutSpeed);
    settings = camera.applySettings(settings);

    std::atomic_uint64_t frames{0};
    std::mutex timingMutex;
    std::chrono::steady_clock::time_point firstFrame{};
    std::chrono::steady_clock::time_point lastFrame{};
    camera.startStreaming([&](planetcapture::Frame frame) {
        const auto now = frame.descriptor.receivedAt;
        const auto count = frames.fetch_add(1);
        std::scoped_lock lock(timingMutex);
        if (count == 0) firstFrame = now;
        lastFrame = now;
    });
    std::this_thread::sleep_for(std::chrono::seconds(std::max(1, seconds)));
    planetcapture::CameraControlValue exposureState{};
    bool haveExposureState = false;
    for (const auto& control : camera.cameraControls()) {
        if (control.key == "exposure") {
            exposureState = camera.cameraControl(control.id);
            haveExposureState = true;
            break;
        }
    }
    camera.stopStreaming();

    const auto count = frames.load();
    double elapsed = 0.0;
    {
        std::scoped_lock lock(timingMutex);
        if (count > 1)
            elapsed = std::chrono::duration<double>(
                lastFrame - firstFrame).count();
    }
    const auto measured = elapsed > 0.0 ? (count - 1) / elapsed : 0.0;
    const auto statistics = camera.statistics();
    std::cout << std::fixed << std::setprecision(2)
              << "ToupTek stream\tmodel=" << devices.front().displayName
              << "\tformat=" << formatName
              << "\troi=" << settings.roi.width << 'x' << settings.roi.height
              << "\trequested_fps=" << settings.requestedFramesPerSecond
              << "\treadout_speed=" << readoutSpeed
              << "\tframes=" << count
              << "\tmeasured_fps=" << measured
              << "\tdrops=" << statistics.framesDroppedByDriver;
    if (haveExposureState) {
        std::cout << "\texposure_us=" << exposureState.value
                  << "\tauto_exposure="
                  << (exposureState.automatic ? "true" : "false");
    }
    std::cout << '\n';
    camera.disconnect();
    return count > 1 ? 0 : 4;
}

struct Raw16Statistics {
    std::uint64_t samples{};
    std::uint64_t highByteNonZero{};
    std::uint64_t lowNibbleNonZero{};
    std::uint16_t minimum{std::numeric_limits<std::uint16_t>::max()};
    std::uint16_t maximum{};
};

Raw16Statistics analyzeRaw16(std::span<const std::byte> bytes)
{
    Raw16Statistics result;
    for (std::size_t offset = 0; offset + 1 < bytes.size(); offset += 2) {
        const auto low = std::to_integer<std::uint8_t>(bytes[offset]);
        const auto high = std::to_integer<std::uint8_t>(bytes[offset + 1]);
        const auto value = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(low) |
            (static_cast<std::uint16_t>(high) << 8U));
        ++result.samples;
        if (high != 0) ++result.highByteNonZero;
        if ((value & 0x000fU) != 0) ++result.lowNibbleNonZero;
        result.minimum = std::min(result.minimum, value);
        result.maximum = std::max(result.maximum, value);
    }
    if (result.samples == 0) result.minimum = 0;
    return result;
}

int recordTouptekRaw16(const std::filesystem::path& output,
                       std::uint32_t targetFrames,
                       std::uint32_t roiWidth,
                       std::uint32_t roiHeight,
                       int readoutSpeed)
{
    planetcapture::TouptekCameraDriver camera;
    const auto devices = camera.enumerate();
    if (devices.empty()) {
        std::cerr << "No ToupTek camera found\n";
        return 2;
    }
    if (targetFrames == 0) throw std::invalid_argument("Frame count must be positive");

    camera.connect(devices.front().id);
    const auto capabilities = camera.capabilities();
    if (std::find(capabilities.pixelFormats.begin(), capabilities.pixelFormats.end(),
                  planetcapture::PixelFormat::Raw16) == capabilities.pixelFormats.end()) {
        camera.disconnect();
        std::cerr << "RAW16 is unsupported\n";
        return 3;
    }

    auto settings = camera.settings();
    settings.roi = centeredRoi(capabilities.roi, roiWidth, roiHeight);
    settings.pixelFormat = planetcapture::PixelFormat::Raw16;
    settings.exposureMicroseconds = std::min<std::int64_t>(
        5'000, capabilities.exposureMicroseconds.maximum);
    settings.requestedFramesPerSecond = 60.0;
    settings = camera.applySettings(settings);
    setTouptekReadoutSpeed(camera, readoutSpeed);
    settings = camera.applySettings(settings);

    const auto startedAt = std::chrono::system_clock::now();
    planetcapture::SerWriter writer;
    writer.open(output,
                {settings.roi.width, settings.roi.height, 16,
                 serColorId(settings.pixelFormat, capabilities.bayerPattern), true},
                {"", devices.front().displayName, "ToupTek RAW16 hardware probe",
                 toSerTimestamp(startedAt), toSerTimestamp(startedAt)});

    std::atomic_uint32_t received{0};
    std::mutex completedMutex;
    std::condition_variable completed;
    std::exception_ptr callbackError;
    Raw16Statistics pixelStatistics;
    camera.startStreaming([&](planetcapture::Frame frame) {
        if (received.load(std::memory_order_relaxed) >= targetFrames) return;
        try {
            if (!frame.data || frame.data->size() != writer.expectedFrameBytes())
                throw std::runtime_error("Received frame byte count does not match SER layout");
            if (received.load(std::memory_order_relaxed) == 0) {
                pixelStatistics = analyzeRaw16(
                    std::span<const std::byte>(frame.data->data(), frame.data->size()));
            }
            writer.appendFrame(
                std::span<const std::byte>(frame.data->data(), frame.data->size()),
                toSerTimestamp(frame.descriptor.utcReceivedAt));
            if (received.fetch_add(1, std::memory_order_relaxed) + 1 >= targetFrames)
                completed.notify_one();
        } catch (...) {
            {
                std::scoped_lock lock(completedMutex);
                if (!callbackError) callbackError = std::current_exception();
            }
            completed.notify_one();
        }
    });

    bool finished = false;
    {
        std::unique_lock lock(completedMutex);
        finished = completed.wait_for(lock, std::chrono::seconds(30), [&] {
            return received.load(std::memory_order_relaxed) >= targetFrames ||
                   callbackError != nullptr;
        });
    }
    camera.stopStreaming();
    writer.close();
    const auto driverStatistics = camera.statistics();
    camera.disconnect();

    if (callbackError) std::rethrow_exception(callbackError);
    if (!finished || received.load() != targetFrames)
        throw std::runtime_error("Timed out before receiving requested RAW16 frames");

    const auto inspection = planetcapture::inspectSerFile(output);
    if (!inspection.validHeader || !inspection.finalized ||
        inspection.format.pixelDepthPerPlane != 16 ||
        inspection.format.width != settings.roi.width ||
        inspection.format.height != settings.roi.height ||
        inspection.declaredFrames != targetFrames ||
        inspection.recoverableFrames != targetFrames) {
        throw std::runtime_error("Recorded SER failed internal validation: " +
                                 inspection.message);
    }

    const auto highBytePercent = pixelStatistics.samples == 0
        ? 0.0
        : 100.0 * static_cast<double>(pixelStatistics.highByteNonZero) /
              static_cast<double>(pixelStatistics.samples);
    const auto lowNibblePercent = pixelStatistics.samples == 0
        ? 0.0
        : 100.0 * static_cast<double>(pixelStatistics.lowNibbleNonZero) /
              static_cast<double>(pixelStatistics.samples);
    std::cout << std::fixed << std::setprecision(3)
              << "ToupTek RAW16 SER\tmodel=" << devices.front().displayName
              << "\tpath=" << output.string()
              << "\troi=" << settings.roi.width << 'x' << settings.roi.height
              << "\tframes=" << received.load()
              << "\tbit_depth=" << inspection.format.pixelDepthPerPlane
              << "\tfile_bytes=" << std::filesystem::file_size(output)
              << "\tsample_min=" << pixelStatistics.minimum
              << "\tsample_max=" << pixelStatistics.maximum
              << "\thigh_byte_nonzero=" << highBytePercent << '%'
              << "\tlow_nibble_nonzero=" << lowNibblePercent << '%'
              << "\tdrops=" << driverStatistics.framesDroppedByDriver
              << '\n';
    return 0;
}

int printTouptekControls()
{
    planetcapture::TouptekCameraDriver camera;
    const auto devices = camera.enumerate();
    if (devices.empty()) {
        std::cerr << "No ToupTek camera found\n";
        return 2;
    }
    camera.connect(devices.front().id);
    const auto capabilities = camera.capabilities();
    std::cout << "ToupTek controls\tmodel=" << devices.front().displayName
              << "\tformats=" << capabilities.pixelFormats.size() << '\n';
    for (const auto& control : camera.cameraControls()) {
        std::cout << control.id << '\t' << control.key << '\t'
                  << control.displayName << "\twritable=" << control.writable
                  << "\tmomentary=" << control.momentary << '\n';
    }
    camera.disconnect();
    return 0;
}

int testTouptekWhiteBalance()
{
    planetcapture::TouptekCameraDriver camera;
    const auto devices = camera.enumerate();
    if (devices.empty()) return 2;
    camera.connect(devices.front().id);
    const auto capabilities = camera.capabilities();
    if (std::find(capabilities.pixelFormats.begin(),
                  capabilities.pixelFormats.end(),
                  planetcapture::PixelFormat::Rgb24) ==
        capabilities.pixelFormats.end()) {
        std::cerr << "RGB24 is unsupported\n";
        return 3;
    }
    auto settings = camera.settings();
    settings.roi = {0, 0, capabilities.roi.sensorWidth,
                    capabilities.roi.sensorHeight};
    settings.pixelFormat = planetcapture::PixelFormat::Rgb24;
    settings.exposureMicroseconds = 1'000;
    settings = camera.applySettings(settings);
    std::atomic_uint64_t frames{0};
    camera.startStreaming([&](planetcapture::Frame) { ++frames; });
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const auto controls = camera.cameraControls();
    const auto automatic = std::find_if(
        controls.begin(), controls.end(), [](const auto& control) {
            return control.key == "auto_white_balance_once";
        });
    if (automatic == controls.end()) {
        camera.stopStreaming();
        std::cerr << "One-shot white balance is unsupported\n";
        return 4;
    }
    camera.setCameraControl(automatic->id, 1, false);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    camera.stopStreaming();
    std::cout << "ToupTek AWB\tmodel=" << devices.front().displayName
              << "\tframes=" << frames.load() << "\tresult=triggered\n";
    camera.disconnect();
    return frames.load() > 0 ? 0 : 5;
}
#endif
}

int main(int argc, char** argv)
{
    try {
#ifdef PLANETCAPTURE_WITH_TOUPTEK
        if (argc >= 2 && std::string_view(argv[1]) == "--touptek-awb") {
            return testTouptekWhiteBalance();
        }
        if (argc >= 2 && std::string_view(argv[1]) == "--touptek-controls") {
            return printTouptekControls();
        }
        if (argc >= 2 && std::string_view(argv[1]) == "--touptek-stream") {
            const auto format = argc >= 3 ? std::string(argv[2]) : "raw16";
            const auto fps = argc >= 4 ? std::stod(argv[3]) : 20.0;
            const auto seconds = argc >= 5 ? std::stoi(argv[4]) : 10;
            const auto speed = argc >= 6 ? std::stoi(argv[5]) : -1;
            const auto width = argc >= 7 ? static_cast<std::uint32_t>(std::stoul(argv[6])) : 0U;
            const auto height = argc >= 8 ? static_cast<std::uint32_t>(std::stoul(argv[7])) : 0U;
            return streamTouptek(format, fps, seconds, speed, width, height);
        }
        if (argc >= 2 && std::string_view(argv[1]) == "--touptek-record-raw16") {
            if (argc < 3) {
                std::cerr << "Usage: --touptek-record-raw16 OUTPUT [frames] [width] [height] [readoutSpeed]\n";
                return 64;
            }
            const auto frames = argc >= 4 ? static_cast<std::uint32_t>(std::stoul(argv[3])) : 64U;
            const auto width = argc >= 5 ? static_cast<std::uint32_t>(std::stoul(argv[4])) : 1024U;
            const auto height = argc >= 6 ? static_cast<std::uint32_t>(std::stoul(argv[5])) : 1024U;
            const auto speed = argc >= 7 ? std::stoi(argv[6]) : -1;
            return recordTouptekRaw16(argv[2], frames, width, height, speed);
        }
#endif
#ifdef PLANETCAPTURE_WITH_QHY
        planetcapture::QhyCameraDriver qhy;
        printDevices("QHYCCD", qhy);
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
        planetcapture::TouptekCameraDriver touptek;
        printDevices("ToupTek", touptek);
#endif
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
