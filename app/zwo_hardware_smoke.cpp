#include "planetcapture/drivers/zwo_camera_driver.hpp"
#include "planetcapture/recording/ser_recovery.hpp"
#include "planetcapture/recording/ser_writer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <Windows.h>

namespace {

constexpr std::uint32_t kTargetFrames = 64;
constexpr std::uint64_t kDotNetEpochTicks = 621'355'968'000'000'000ULL;

struct CameraResult {
    std::string id;
    std::string name;
    bool passed{false};
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t bitDepth{};
    std::uint32_t frames{};
    std::uint64_t driverDrops{};
    std::uint64_t sdkDrops{};
    std::filesystem::path serPath;
    std::string message;
};

std::uint32_t alignDown(std::uint32_t value, std::uint32_t alignment)
{
    return alignment == 0 ? value : value - value % alignment;
}

std::uint64_t toSerTimestamp(std::chrono::system_clock::time_point time)
{
    const auto sinceUnixEpoch = std::chrono::duration_cast<std::chrono::nanoseconds>(
        time.time_since_epoch());
    return kDotNetEpochTicks + static_cast<std::uint64_t>(sinceUnixEpoch.count() / 100);
}

std::uint64_t toSerLocalTimestamp(std::chrono::system_clock::time_point time)
{
    SYSTEMTIME utc{};
    SYSTEMTIME local{};
    FILETIME utcFileTime{};
    FILETIME localFileTime{};
    GetSystemTime(&utc);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) ||
        !SystemTimeToFileTime(&utc, &utcFileTime) ||
        !SystemTimeToFileTime(&local, &localFileTime)) {
        return toSerTimestamp(time);
    }
    const auto fileTimeValue = [](const FILETIME& value) {
        ULARGE_INTEGER combined{};
        combined.LowPart = value.dwLowDateTime;
        combined.HighPart = value.dwHighDateTime;
        return combined.QuadPart;
    };
    const auto utcTicks = fileTimeValue(utcFileTime);
    const auto localTicks = fileTimeValue(localFileTime);
    const auto timestamp = toSerTimestamp(time);
    return localTicks >= utcTicks
               ? timestamp + (localTicks - utcTicks)
               : timestamp - (utcTicks - localTicks);
}

std::string safeFilename(std::string_view value)
{
    std::string result;
    result.reserve(value.size());
    for (const unsigned char character : value) {
        result.push_back((character >= 'a' && character <= 'z') ||
                                 (character >= 'A' && character <= 'Z') ||
                                 (character >= '0' && character <= '9')
                             ? static_cast<char>(character)
                             : '_');
    }
    return result.empty() ? "zwo_camera" : result;
}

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

bool contains(const std::vector<planetcapture::PixelFormat>& values,
              planetcapture::PixelFormat value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool contains(const std::vector<std::uint32_t>& values, std::uint32_t value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

planetcapture::PixelFormat chooseEightBitFormat(
    const planetcapture::CameraCapabilities& capabilities)
{
    const auto preferred = capabilities.bayerPattern == planetcapture::BayerPattern::None
                               ? planetcapture::PixelFormat::Mono8
                               : planetcapture::PixelFormat::Raw8;
    if (contains(capabilities.pixelFormats, preferred)) {
        return preferred;
    }
    if (contains(capabilities.pixelFormats, planetcapture::PixelFormat::Mono8)) {
        return planetcapture::PixelFormat::Mono8;
    }
    if (contains(capabilities.pixelFormats, planetcapture::PixelFormat::Raw8)) {
        return planetcapture::PixelFormat::Raw8;
    }
    throw std::runtime_error("Camera has no supported 8-bit raw/mono format");
}

planetcapture::SerColorId serColorId(
    planetcapture::PixelFormat format, planetcapture::BayerPattern bayer)
{
    if (format == planetcapture::PixelFormat::Rgb24) {
        return planetcapture::SerColorId::Rgb;
    }
    if (format == planetcapture::PixelFormat::Bgr24) {
        return planetcapture::SerColorId::Bgr;
    }
    if (format == planetcapture::PixelFormat::Raw8 ||
        format == planetcapture::PixelFormat::Raw16) {
        switch (bayer) {
        case planetcapture::BayerPattern::Rggb: return planetcapture::SerColorId::BayerRggb;
        case planetcapture::BayerPattern::Grbg: return planetcapture::SerColorId::BayerGrbg;
        case planetcapture::BayerPattern::Gbrg: return planetcapture::SerColorId::BayerGbrg;
        case planetcapture::BayerPattern::Bggr: return planetcapture::SerColorId::BayerBggr;
        case planetcapture::BayerPattern::None: break;
        }
    }
    return planetcapture::SerColorId::Mono;
}

void writeReport(const std::filesystem::path& path,
                 const std::vector<CameraResult>& results)
{
    std::ofstream report(path, std::ios::binary | std::ios::trunc);
    if (!report) {
        throw std::runtime_error("Unable to create hardware smoke report");
    }
    report << "{\n  \"schemaVersion\": 1,\n  \"targetFramesPerCamera\": "
           << kTargetFrames << ",\n  \"cameras\": [\n";
    for (std::size_t index = 0; index < results.size(); ++index) {
        const auto& item = results[index];
        report << "    {\"id\": \"" << jsonEscape(item.id)
               << "\", \"name\": \"" << jsonEscape(item.name)
               << "\", \"passed\": " << (item.passed ? "true" : "false")
               << ", \"width\": " << item.width
               << ", \"height\": " << item.height
               << ", \"bitDepth\": " << item.bitDepth
               << ", \"frames\": " << item.frames
               << ", \"driverDrops\": " << item.driverDrops
               << ", \"sdkDrops\": " << item.sdkDrops
               << ", \"serPath\": \"" << jsonEscape(item.serPath.generic_string())
               << "\", \"message\": \"" << jsonEscape(item.message) << "\"}"
               << (index + 1 == results.size() ? "\n" : ",\n");
    }
    report << "  ]\n}\n";
    if (!report) {
        throw std::runtime_error("Unable to finalize hardware smoke report");
    }
}

CameraResult testCamera(const planetcapture::CameraDescriptor& descriptor,
                        const std::filesystem::path& outputDirectory)
{
    CameraResult result;
    result.id = descriptor.id;
    result.name = descriptor.displayName;
    result.serPath = outputDirectory / (safeFilename(descriptor.displayName) + "_64f.ser");

    planetcapture::ZwoCameraDriver camera;
    planetcapture::CameraSettings original;
    bool hasOriginal = false;
    try {
        camera.connect(descriptor.id);
        original = camera.settings();
        hasOriginal = true;
        const auto capabilities = camera.capabilities();

        auto requested = original;
        requested.binning = contains(capabilities.binningModes, 1U)
                                ? 1U : capabilities.binningModes.front();
        const auto maximumWidth = capabilities.roi.sensorWidth / requested.binning;
        const auto maximumHeight = capabilities.roi.sensorHeight / requested.binning;
        requested.roi.width = alignDown(
            std::min<std::uint32_t>(640U, maximumWidth), capabilities.roi.widthAlignment);
        requested.roi.height = alignDown(
            std::min<std::uint32_t>(480U, maximumHeight), capabilities.roi.heightAlignment);
        requested.roi.x = alignDown(
            (maximumWidth - requested.roi.width) / 2U, capabilities.roi.xAlignment);
        requested.roi.y = alignDown(
            (maximumHeight - requested.roi.height) / 2U, capabilities.roi.yAlignment);
        requested.pixelFormat = chooseEightBitFormat(capabilities);
        requested.exposureMicroseconds = std::clamp<std::int64_t>(
            5'000, capabilities.exposureMicroseconds.minimum,
            capabilities.exposureMicroseconds.maximum);
        requested.gain = std::clamp(
            capabilities.gain.defaultValue,
            capabilities.gain.minimum, capabilities.gain.maximum);
        requested.requestedFramesPerSecond = 30.0;
        const auto accepted = camera.applySettings(requested);

        result.width = accepted.roi.width;
        result.height = accepted.roi.height;
        result.bitDepth = planetcapture::bytesPerPixel(accepted.pixelFormat) == 1 ? 8U : 16U;

        const auto startedAt = std::chrono::system_clock::now();
        planetcapture::SerWriter writer;
        writer.open(
            result.serPath,
            {accepted.roi.width, accepted.roi.height, result.bitDepth,
             serColorId(accepted.pixelFormat, capabilities.bayerPattern), true},
            {"", descriptor.displayName, "ZWO hardware smoke",
             toSerLocalTimestamp(startedAt), toSerTimestamp(startedAt)});

        std::atomic_uint32_t received{0};
        std::mutex completedMutex;
        std::condition_variable completed;
        camera.startStreaming([&](planetcapture::Frame frame) {
            if (received.load() >= kTargetFrames) {
                return;
            }
            if (!frame.data || frame.data->size() != writer.expectedFrameBytes()) {
                throw std::runtime_error("Received frame byte count does not match SER layout");
            }
            writer.appendFrame(
                std::span<const std::byte>(frame.data->data(), frame.data->size()),
                toSerTimestamp(frame.descriptor.utcReceivedAt));
            if (received.fetch_add(1) + 1 >= kTargetFrames) {
                completed.notify_one();
            }
        });

        {
            std::unique_lock lock(completedMutex);
            completed.wait_for(lock, std::chrono::seconds(15), [&] {
                return received.load() >= kTargetFrames;
            });
        }
        camera.stopStreaming();
        writer.close();
        result.frames = received.load();
        const auto statistics = camera.statistics();
        result.driverDrops = statistics.framesDroppedByDriver;
        result.sdkDrops = statistics.framesDroppedBySdk;
        if (!statistics.lastError.empty()) {
            throw std::runtime_error(statistics.lastError);
        }
        if (result.frames != kTargetFrames) {
            throw std::runtime_error("Timed out before receiving 64 frames");
        }

        const auto inspection = planetcapture::inspectSerFile(result.serPath);
        if (!inspection.validHeader || !inspection.finalized ||
            inspection.declaredFrames != kTargetFrames ||
            inspection.format.width != result.width ||
            inspection.format.height != result.height) {
            throw std::runtime_error("Recorded SER failed internal validation");
        }

        camera.applySettings(original);
        camera.disconnect();
        hasOriginal = false;
        camera.connect(descriptor.id);
        camera.disconnect();
        result.passed = true;
        result.message = "Connected, captured, finalized SER, restored settings, reconnected";
    } catch (const std::exception& error) {
        camera.stopStreaming();
        if (camera.isConnected() && hasOriginal) {
            try {
                camera.applySettings(original);
            } catch (...) {
            }
        }
        camera.disconnect();
        result.message = error.what();
    }
    return result;
}

} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc != 3 || std::string_view(argv[1]) != "--confirm-hardware") {
            std::cerr << "Usage: planetcapture_zwo_smoke --confirm-hardware OUTPUT_DIRECTORY\n";
            return 2;
        }
        const std::filesystem::path outputDirectory = argv[2];
        std::filesystem::create_directories(outputDirectory);

        planetcapture::ZwoCameraDriver probe;
        const auto cameras = probe.enumerate();
        if (cameras.empty()) {
            throw std::runtime_error("No ZWO cameras were enumerated");
        }
        std::cout << "Enumerated " << cameras.size() << " ZWO camera(s)\n";

        std::vector<CameraResult> results;
        results.reserve(cameras.size());
        for (const auto& descriptor : cameras) {
            std::cout << "Testing " << descriptor.id << " " << descriptor.displayName << "...\n";
            auto result = testCamera(descriptor, outputDirectory);
            std::cout << (result.passed ? "PASS " : "FAIL ") << result.name
                      << " frames=" << result.frames
                      << " drops(driver/sdk)=" << result.driverDrops << "/" << result.sdkDrops
                      << " message=" << result.message << '\n';
            results.push_back(std::move(result));
        }

        const auto reportPath = outputDirectory / "zwo-hardware-smoke.json";
        writeReport(reportPath, results);
        const auto passed = static_cast<std::size_t>(std::count_if(
            results.begin(), results.end(),
            [](const auto& item) { return item.passed; }));
        std::cout << "Summary: " << passed << "/" << results.size()
                  << " passed; report=" << reportPath.string() << '\n';
        return passed == results.size() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "ZWO hardware smoke failed: " << error.what() << '\n';
        return 1;
    }
}
