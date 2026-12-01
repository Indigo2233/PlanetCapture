#include "planetcapture/drivers/zwo_camera_driver.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct Sample {
    double elapsedSeconds{};
    std::uint64_t frames{};
    std::uint64_t driverDrops{};
    std::uint64_t sdkDrops{};
    std::optional<double> temperatureC;
    std::optional<double> coolerPowerPercent;
};

struct Result {
    std::string id;
    std::string name;
    bool passed{};
    bool restored{};
    std::uint64_t frames{};
    std::uint64_t driverDrops{};
    std::uint64_t sdkDrops{};
    std::string message;
    std::vector<Sample> samples;
};

std::string jsonEscape(std::string_view value)
{
    std::ostringstream output;
    for (const unsigned char character : value) {
        switch (character) {
        case '\\': output << "\\\\"; break;
        case '"': output << "\\\""; break;
        case '\n': output << "\\n"; break;
        case '\r': output << "\\r"; break;
        case '\t': output << "\\t"; break;
        default:
            if (character < 0x20U) {
                constexpr char hex[] = "0123456789abcdef";
                output << "\\u00" << hex[character >> 4U] << hex[character & 0x0FU];
            } else {
                output << static_cast<char>(character);
            }
        }
    }
    return output.str();
}

bool contains(const std::vector<planetcapture::PixelFormat>& formats,
              planetcapture::PixelFormat value)
{
    return std::find(formats.begin(), formats.end(), value) != formats.end();
}

std::uint32_t alignDown(std::uint32_t value, std::uint32_t alignment)
{
    return alignment <= 1 ? value : value - value % alignment;
}

planetcapture::PixelFormat chooseEightBit(
    const planetcapture::CameraCapabilities& capabilities)
{
    const auto native = capabilities.bayerPattern == planetcapture::BayerPattern::None
                            ? planetcapture::PixelFormat::Mono8
                            : planetcapture::PixelFormat::Raw8;
    if (contains(capabilities.pixelFormats, native)) return native;
    if (contains(capabilities.pixelFormats, planetcapture::PixelFormat::Mono8))
        return planetcapture::PixelFormat::Mono8;
    if (contains(capabilities.pixelFormats, planetcapture::PixelFormat::Raw8))
        return planetcapture::PixelFormat::Raw8;
    throw std::runtime_error("Camera has no supported 8-bit RAW/mono mode");
}

planetcapture::CameraSettings compactSettings(
    const planetcapture::CameraSettings& original,
    const planetcapture::CameraCapabilities& capabilities)
{
    auto settings = original;
    settings.binning = std::find(capabilities.binningModes.begin(),
                                 capabilities.binningModes.end(), 1U) !=
                               capabilities.binningModes.end()
                           ? 1U
                           : capabilities.binningModes.front();
    const auto maximumWidth = capabilities.roi.sensorWidth / settings.binning;
    const auto maximumHeight = capabilities.roi.sensorHeight / settings.binning;
    settings.roi.width = alignDown(std::min<std::uint32_t>(640, maximumWidth),
                                   capabilities.roi.widthAlignment);
    settings.roi.height = alignDown(std::min<std::uint32_t>(480, maximumHeight),
                                    capabilities.roi.heightAlignment);
    settings.roi.x = alignDown((maximumWidth - settings.roi.width) / 2,
                               capabilities.roi.xAlignment);
    settings.roi.y = alignDown((maximumHeight - settings.roi.height) / 2,
                               capabilities.roi.yAlignment);
    settings.pixelFormat = chooseEightBit(capabilities);
    settings.gain = std::clamp(capabilities.gain.defaultValue,
                               capabilities.gain.minimum,
                               capabilities.gain.maximum);
    return settings;
}

const planetcapture::CameraControlDescriptor* findControl(
    const std::vector<planetcapture::CameraControlDescriptor>& controls,
    std::string_view key)
{
    const auto found = std::find_if(controls.begin(), controls.end(),
        [key](const auto& control) { return control.key == key; });
    return found == controls.end() ? nullptr : &*found;
}

void restoreCamera(planetcapture::ZwoCameraDriver& camera,
                   const planetcapture::CameraSettings& settings,
                   bool* restored)
{
    camera.stopStreaming();
    if (camera.isConnected()) camera.applySettings(settings);
    if (restored) *restored = true;
}

Result runEndurance(const planetcapture::CameraDescriptor& descriptor,
                    std::chrono::seconds duration)
{
    Result result{descriptor.id, descriptor.displayName};
    planetcapture::ZwoCameraDriver camera;
    planetcapture::CameraSettings original;
    bool hasOriginal = false;
    try {
        camera.connect(descriptor.id);
        original = camera.settings();
        hasOriginal = true;
        auto requested = compactSettings(original, camera.capabilities());
        requested.exposureMicroseconds = std::clamp<std::int64_t>(
            10'000, camera.capabilities().exposureMicroseconds.minimum,
            camera.capabilities().exposureMicroseconds.maximum);
        requested.requestedFramesPerSecond = 30.0;
        camera.applySettings(requested);

        std::atomic_uint64_t frames{};
        camera.startStreaming([&frames](planetcapture::Frame frame) {
            if (frame.data && !frame.data->empty()) ++frames;
        });
        const auto started = std::chrono::steady_clock::now();
        auto nextSample = started;
        while (camera.isStreaming() && std::chrono::steady_clock::now() - started < duration) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (std::chrono::steady_clock::now() >= nextSample) {
                const auto statistics = camera.statistics();
                result.samples.push_back({
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(),
                    frames.load(), statistics.framesDroppedByDriver,
                    statistics.framesDroppedBySdk});
                nextSample += std::chrono::seconds(10);
            }
        }
        camera.stopStreaming();
        const auto statistics = camera.statistics();
        result.frames = frames.load();
        result.driverDrops = statistics.framesDroppedByDriver;
        result.sdkDrops = statistics.framesDroppedBySdk;
        if (!statistics.lastError.empty()) throw std::runtime_error(statistics.lastError);
        if (result.frames == 0) throw std::runtime_error("No frames arrived during endurance run");
        restoreCamera(camera, original, &result.restored);
        camera.disconnect();
        hasOriginal = false;
        camera.connect(descriptor.id);
        camera.disconnect();
        result.passed = true;
        result.message = "Continuous stream completed, settings restored, reconnect passed";
    } catch (const std::exception& error) {
        camera.stopStreaming();
        if (camera.isConnected() && hasOriginal) {
            try { restoreCamera(camera, original, &result.restored); } catch (...) {}
        }
        camera.disconnect();
        result.message = error.what();
    }
    return result;
}

Result runLongExposure(const planetcapture::CameraDescriptor& descriptor,
                       std::chrono::seconds exposure)
{
    Result result{descriptor.id, descriptor.displayName};
    planetcapture::ZwoCameraDriver camera;
    planetcapture::CameraSettings original;
    bool hasOriginal = false;
    try {
        camera.connect(descriptor.id);
        original = camera.settings();
        hasOriginal = true;
        const auto capabilities = camera.capabilities();
        auto requested = compactSettings(original, capabilities);
        requested.exposureMicroseconds = std::clamp<std::int64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(exposure).count(),
            capabilities.exposureMicroseconds.minimum,
            capabilities.exposureMicroseconds.maximum);
        requested.requestedFramesPerSecond = 1.0 / std::max(1.0, exposure.count() * 1.0);
        const auto accepted = camera.applySettings(requested);
        std::atomic_uint64_t frames{};
        camera.startStreaming([&frames](planetcapture::Frame frame) {
            if (frame.data && !frame.data->empty()) ++frames;
        });
        const auto timeout = std::chrono::steady_clock::now() + exposure * 4 +
                             std::chrono::seconds(15);
        while (camera.isStreaming() && frames.load() < 3 &&
               std::chrono::steady_clock::now() < timeout) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        camera.stopStreaming();
        const auto statistics = camera.statistics();
        result.frames = frames.load();
        result.driverDrops = statistics.framesDroppedByDriver;
        result.sdkDrops = statistics.framesDroppedBySdk;
        if (!statistics.lastError.empty()) throw std::runtime_error(statistics.lastError);
        if (result.frames < 3) throw std::runtime_error("Fewer than three long-exposure frames arrived");
        restoreCamera(camera, original, &result.restored);
        camera.disconnect();
        hasOriginal = false;
        result.passed = true;
        result.message = "Three long-exposure frames completed at " +
                         std::to_string(accepted.exposureMicroseconds) + " us";
    } catch (const std::exception& error) {
        camera.stopStreaming();
        if (camera.isConnected() && hasOriginal) {
            try { restoreCamera(camera, original, &result.restored); } catch (...) {}
        }
        camera.disconnect();
        result.message = error.what();
    }
    return result;
}

Result runCooling(const planetcapture::CameraDescriptor& descriptor,
                  int targetTemperatureC, std::chrono::seconds duration)
{
    Result result{descriptor.id, descriptor.displayName};
    planetcapture::ZwoCameraDriver camera;
    try {
        camera.connect(descriptor.id);
        const auto controls = camera.cameraControls();
        const auto* temperature = findControl(controls, "temperature");
        const auto* target = findControl(controls, "target_temperature");
        const auto* enabled = findControl(controls, "cooler_enabled");
        const auto* power = findControl(controls, "cooler_power");
        if (!temperature || !target || !enabled || !target->writable || !enabled->writable)
            throw std::runtime_error("Required cooler controls are not available or writable");

        const auto originalTarget = camera.cameraControl(target->id);
        const auto originalEnabled = camera.cameraControl(enabled->id);
        const auto restore = [&] {
            camera.setCameraControl(target->id, originalTarget.value, originalTarget.automatic);
            camera.setCameraControl(enabled->id, originalEnabled.value, originalEnabled.automatic);
            result.restored = true;
        };
        try {
            camera.setCameraControl(target->id, targetTemperatureC, false);
            camera.setCameraControl(enabled->id, 1, false);
            const auto started = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - started < duration) {
                Sample sample;
                sample.elapsedSeconds = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - started).count();
                sample.temperatureC = camera.cameraControl(temperature->id).value *
                                      temperature->displayScale;
                if (power) {
                    sample.coolerPowerPercent = camera.cameraControl(power->id).value *
                                                power->displayScale;
                }
                result.samples.push_back(sample);
                std::this_thread::sleep_for(std::chrono::seconds(10));
            }
            restore();
        } catch (...) {
            try { restore(); } catch (...) {}
            throw;
        }
        camera.disconnect();
        result.passed = !result.samples.empty();
        result.message = "Cooling telemetry sampled and original cooler state restored";
    } catch (const std::exception& error) {
        camera.disconnect();
        result.message = error.what();
    }
    return result;
}

void writeReport(const std::filesystem::path& path, std::string_view mode,
                 const std::vector<Result>& results)
{
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("Unable to create endurance report");
    output << "{\n  \"schemaVersion\": 1,\n  \"mode\": \"" << mode
           << "\",\n  \"cameras\": [\n";
    for (std::size_t index = 0; index < results.size(); ++index) {
        const auto& result = results[index];
        output << "    {\"id\": \"" << jsonEscape(result.id)
               << "\", \"name\": \"" << jsonEscape(result.name)
               << "\", \"passed\": " << (result.passed ? "true" : "false")
               << ", \"restored\": " << (result.restored ? "true" : "false")
               << ", \"frames\": " << result.frames
               << ", \"driverDrops\": " << result.driverDrops
               << ", \"sdkDrops\": " << result.sdkDrops
               << ", \"message\": \"" << jsonEscape(result.message)
               << "\", \"samples\": [";
        for (std::size_t sampleIndex = 0; sampleIndex < result.samples.size(); ++sampleIndex) {
            const auto& sample = result.samples[sampleIndex];
            output << "{\"elapsedSeconds\":" << sample.elapsedSeconds
                   << ",\"frames\":" << sample.frames
                   << ",\"driverDrops\":" << sample.driverDrops
                   << ",\"sdkDrops\":" << sample.sdkDrops;
            if (sample.temperatureC) output << ",\"temperatureC\":" << *sample.temperatureC;
            if (sample.coolerPowerPercent)
                output << ",\"coolerPowerPercent\":" << *sample.coolerPowerPercent;
            output << '}' << (sampleIndex + 1 == result.samples.size() ? "" : ",");
        }
        output << "]}" << (index + 1 == results.size() ? "\n" : ",\n");
    }
    output << "  ]\n}\n";
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 4) {
        std::cerr << "Usage:\n"
                  << "  planetcapture_zwo_endurance --confirm-endurance report.json minutes\n"
                  << "  planetcapture_zwo_endurance --confirm-long-exposure report.json seconds\n"
                  << "  planetcapture_zwo_endurance --confirm-cooling report.json targetC minutes CONFIRM-COOLING-CHANGE\n";
        return 2;
    }
    const std::string mode = argv[1];
    const std::filesystem::path reportPath = argv[2];
    try {
        planetcapture::ZwoCameraDriver probe;
        const auto cameras = probe.enumerate();
        if (cameras.empty()) throw std::runtime_error("No ZWO cameras were detected");
        std::vector<Result> results;
        if (mode == "--confirm-endurance") {
            const int minutes = std::clamp(std::stoi(argv[3]), 1, 480);
            for (const auto& camera : cameras)
                results.push_back(runEndurance(camera, std::chrono::minutes(minutes)));
        } else if (mode == "--confirm-long-exposure") {
            const int seconds = std::clamp(std::stoi(argv[3]), 1, 600);
            for (const auto& camera : cameras)
                results.push_back(runLongExposure(camera, std::chrono::seconds(seconds)));
        } else if (mode == "--confirm-cooling" && argc == 6 &&
                   std::string_view(argv[5]) == "CONFIRM-COOLING-CHANGE") {
            const int targetC = std::clamp(std::stoi(argv[3]), -50, 30);
            const int minutes = std::clamp(std::stoi(argv[4]), 1, 120);
            for (const auto& camera : cameras)
                results.push_back(runCooling(camera, targetC, std::chrono::minutes(minutes)));
        } else {
            throw std::runtime_error("Confirmation token or arguments are invalid");
        }
        writeReport(reportPath, mode, results);
        const bool passed = std::all_of(results.begin(), results.end(),
                                        [](const auto& result) { return result.passed; });
        for (const auto& result : results)
            std::cout << (result.passed ? "PASS " : "FAIL ") << result.name
                      << " frames=" << result.frames << " message=" << result.message << '\n';
        return passed ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 3;
    }
}
