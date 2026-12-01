#include "planetcapture/drivers/zwo_camera_driver.hpp"
#include "planetcapture/recording/ser_recovery.hpp"
#include "planetcapture/recording/ser_writer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

#include <Windows.h>

namespace {

constexpr std::uint32_t kFramesPerCase = 8;
constexpr std::uint64_t kDotNetEpochTicks = 621'355'968'000'000'000ULL;

struct CaseResult {
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t binning{};
    std::string pixelFormat;
    std::uint32_t frames{};
    std::uint64_t driverDrops{};
    std::uint64_t sdkDrops{};
    double framesPerSecond{};
    bool passed{false};
    std::filesystem::path serPath;
    std::string message;
};

struct CameraResult {
    std::string id;
    std::string name;
    std::uint32_t sensorWidth{};
    std::uint32_t sensorHeight{};
    bool color{false};
    bool cooling{false};
    std::vector<std::uint32_t> binningModes;
    std::vector<std::string> pixelFormats;
    std::vector<CaseResult> cases;
    std::uint32_t reconnects{};
    bool restored{false};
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

std::string pixelFormatName(planetcapture::PixelFormat format)
{
    switch (format) {
    case planetcapture::PixelFormat::Mono8: return "Mono8";
    case planetcapture::PixelFormat::Mono16: return "Mono16";
    case planetcapture::PixelFormat::Raw8: return "Raw8";
    case planetcapture::PixelFormat::Raw16: return "Raw16";
    case planetcapture::PixelFormat::Rgb24: return "Rgb24";
    case planetcapture::PixelFormat::Bgr24: return "Bgr24";
    }
    return "Unknown";
}

bool matrixFormat(planetcapture::PixelFormat format)
{
    return format == planetcapture::PixelFormat::Mono8 ||
           format == planetcapture::PixelFormat::Mono16 ||
           format == planetcapture::PixelFormat::Raw8 ||
           format == planetcapture::PixelFormat::Raw16;
}

planetcapture::SerColorId serColorId(
    planetcapture::PixelFormat format, planetcapture::BayerPattern bayer)
{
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

CaseResult runCase(planetcapture::ZwoCameraDriver& camera,
                   const planetcapture::CameraDescriptor& descriptor,
                   const planetcapture::CameraCapabilities& capabilities,
                   const planetcapture::CameraSettings& base,
                   std::uint32_t binning,
                   std::uint32_t width,
                   std::uint32_t height,
                   planetcapture::PixelFormat pixelFormat,
                   const std::filesystem::path& outputDirectory)
{
    CaseResult result;
    result.width = width;
    result.height = height;
    result.binning = binning;
    result.pixelFormat = pixelFormatName(pixelFormat);
    const auto bitDepth = planetcapture::bytesPerPixel(pixelFormat) == 2U ? 16U : 8U;
    const bool saveSer = bitDepth == 16U && binning == 1U &&
                         width == 640U && height == 480U;
    if (saveSer) {
        result.serPath = outputDirectory /
            (safeFilename(descriptor.displayName) + "_640x480_" +
             result.pixelFormat + "_8f.ser");
    }

    try {
        auto requested = base;
        requested.binning = binning;
        requested.roi.width = width;
        requested.roi.height = height;
        const auto maximumWidth = capabilities.roi.sensorWidth / binning;
        const auto maximumHeight = capabilities.roi.sensorHeight / binning;
        requested.roi.x = alignDown(
            (maximumWidth - width) / 2U, capabilities.roi.xAlignment);
        requested.roi.y = alignDown(
            (maximumHeight - height) / 2U, capabilities.roi.yAlignment);
        requested.pixelFormat = pixelFormat;
        requested.exposureMicroseconds = std::clamp<std::int64_t>(
            5'000, capabilities.exposureMicroseconds.minimum,
            capabilities.exposureMicroseconds.maximum);
        requested.gain = std::clamp(
            capabilities.gain.defaultValue,
            capabilities.gain.minimum, capabilities.gain.maximum);
        requested.requestedFramesPerSecond = 30.0;
        const auto accepted = camera.applySettings(requested);
        if (accepted.roi.width != width || accepted.roi.height != height ||
            accepted.binning != binning || accepted.pixelFormat != pixelFormat) {
            throw std::runtime_error("Camera read-back differs from requested frame layout");
        }

        std::unique_ptr<planetcapture::SerWriter> writer;
        if (saveSer) {
            writer = std::make_unique<planetcapture::SerWriter>();
            const auto startedAt = std::chrono::system_clock::now();
            writer->open(
                result.serPath,
                {width, height, bitDepth,
                 serColorId(pixelFormat, capabilities.bayerPattern), true},
                {"", descriptor.displayName, "ZWO hardware matrix",
                 toSerLocalTimestamp(startedAt), toSerTimestamp(startedAt)});
        }

        std::atomic_uint32_t received{0};
        const auto started = std::chrono::steady_clock::now();
        camera.startStreaming([&](planetcapture::Frame frame) {
            if (received.load() >= kFramesPerCase) {
                return;
            }
            const auto expectedBytes = static_cast<std::size_t>(width) * height *
                                       planetcapture::bytesPerPixel(pixelFormat);
            if (!frame.data || frame.data->size() != expectedBytes ||
                frame.descriptor.width != width || frame.descriptor.height != height ||
                frame.descriptor.pixelFormat != pixelFormat) {
                throw std::runtime_error("Received frame does not match accepted layout");
            }
            if (writer) {
                writer->appendFrame(
                    std::span<const std::byte>(frame.data->data(), frame.data->size()),
                    toSerTimestamp(frame.descriptor.utcReceivedAt));
            }
            ++received;
        });

        const auto deadline = started + std::chrono::seconds(20);
        while (received.load() < kFramesPerCase && camera.isStreaming() &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        camera.stopStreaming();
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - started).count();
        result.frames = received.load();
        result.framesPerSecond = elapsed > 0.0 ? result.frames / elapsed : 0.0;
        const auto statistics = camera.statistics();
        result.driverDrops = statistics.framesDroppedByDriver;
        result.sdkDrops = statistics.framesDroppedBySdk;
        if (writer) {
            writer->close();
        }
        if (!statistics.lastError.empty()) {
            throw std::runtime_error(statistics.lastError);
        }
        if (result.frames != kFramesPerCase) {
            throw std::runtime_error("Timed out before receiving eight frames");
        }
        if (saveSer) {
            const auto inspection = planetcapture::inspectSerFile(result.serPath);
            if (!inspection.validHeader || !inspection.finalized ||
                inspection.declaredFrames != kFramesPerCase ||
                inspection.format.width != width || inspection.format.height != height ||
                inspection.format.pixelDepthPerPlane != bitDepth) {
                throw std::runtime_error("Saved 16-bit SER failed internal validation");
            }
        }
        result.passed = true;
        result.message = "Applied, read back and streamed eight frames";
    } catch (const std::exception& error) {
        camera.stopStreaming();
        result.message = error.what();
    }
    return result;
}

CameraResult testCamera(const planetcapture::CameraDescriptor& descriptor,
                        const std::filesystem::path& outputDirectory)
{
    CameraResult result;
    result.id = descriptor.id;
    result.name = descriptor.displayName;
    planetcapture::ZwoCameraDriver camera;
    planetcapture::CameraSettings original;
    bool hasOriginal = false;
    try {
        camera.connect(descriptor.id);
        original = camera.settings();
        hasOriginal = true;
        const auto capabilities = camera.capabilities();
        result.sensorWidth = capabilities.roi.sensorWidth;
        result.sensorHeight = capabilities.roi.sensorHeight;
        result.color = capabilities.bayerPattern != planetcapture::BayerPattern::None;
        result.cooling = capabilities.supportsCooling;
        result.binningModes = capabilities.binningModes;

        std::vector<planetcapture::PixelFormat> formats;
        for (const auto format : capabilities.pixelFormats) {
            result.pixelFormats.push_back(pixelFormatName(format));
            if (matrixFormat(format)) {
                formats.push_back(format);
            }
        }
        if (formats.empty()) {
            throw std::runtime_error("No RAW/mono matrix formats are supported");
        }

        std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t,
                            planetcapture::PixelFormat>> uniqueCases;
        for (const auto binning : capabilities.binningModes) {
            const auto maximumWidth = alignDown(
                capabilities.roi.sensorWidth / binning,
                capabilities.roi.widthAlignment);
            const auto maximumHeight = alignDown(
                capabilities.roi.sensorHeight / binning,
                capabilities.roi.heightAlignment);
            for (const auto format : formats) {
                uniqueCases.emplace(binning, maximumWidth, maximumHeight, format);
                if (maximumWidth >= 640U && maximumHeight >= 480U) {
                    uniqueCases.emplace(binning, 640U, 480U, format);
                }
                if (maximumWidth >= 320U && maximumHeight >= 240U) {
                    uniqueCases.emplace(binning, 320U, 240U, format);
                }
            }
        }

        for (const auto& [binning, width, height, format] : uniqueCases) {
            auto test = runCase(camera, descriptor, capabilities, original,
                                binning, width, height, format, outputDirectory);
            std::cout << "  " << (test.passed ? "PASS " : "FAIL ")
                      << test.width << 'x' << test.height
                      << " bin=" << test.binning
                      << " format=" << test.pixelFormat
                      << " frames=" << test.frames
                      << " fps=" << test.framesPerSecond
                      << " drops=" << test.driverDrops << '/' << test.sdkDrops
                      << " message=" << test.message << '\n';
            result.cases.push_back(std::move(test));
        }

        camera.applySettings(original);
        result.restored = true;
        camera.disconnect();
        hasOriginal = false;
        for (std::uint32_t attempt = 0; attempt < 10; ++attempt) {
            camera.connect(descriptor.id);
            camera.disconnect();
            ++result.reconnects;
        }
        result.message = "Matrix complete; original settings restored";
    } catch (const std::exception& error) {
        camera.stopStreaming();
        if (camera.isConnected() && hasOriginal) {
            try {
                camera.applySettings(original);
                result.restored = true;
            } catch (...) {
            }
        }
        camera.disconnect();
        result.message = error.what();
    }
    return result;
}

void writeStringArray(std::ostream& output, const std::vector<std::string>& values)
{
    output << '[';
    for (std::size_t index = 0; index < values.size(); ++index) {
        output << '"' << jsonEscape(values[index]) << '"'
               << (index + 1 == values.size() ? "" : ", ");
    }
    output << ']';
}

void writeIntegerArray(std::ostream& output, const std::vector<std::uint32_t>& values)
{
    output << '[';
    for (std::size_t index = 0; index < values.size(); ++index) {
        output << values[index] << (index + 1 == values.size() ? "" : ", ");
    }
    output << ']';
}

void writeReport(const std::filesystem::path& path,
                 const std::vector<CameraResult>& cameras)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("Unable to create hardware matrix report");
    }
    output << "{\n  \"schemaVersion\": 1,\n  \"framesPerCase\": "
           << kFramesPerCase << ",\n  \"cameras\": [\n";
    for (std::size_t cameraIndex = 0; cameraIndex < cameras.size(); ++cameraIndex) {
        const auto& camera = cameras[cameraIndex];
        output << "    {\n      \"id\": \"" << jsonEscape(camera.id)
               << "\",\n      \"name\": \"" << jsonEscape(camera.name)
               << "\",\n      \"sensorWidth\": " << camera.sensorWidth
               << ",\n      \"sensorHeight\": " << camera.sensorHeight
               << ",\n      \"color\": " << (camera.color ? "true" : "false")
               << ",\n      \"cooling\": " << (camera.cooling ? "true" : "false")
               << ",\n      \"binningModes\": ";
        writeIntegerArray(output, camera.binningModes);
        output << ",\n      \"pixelFormats\": ";
        writeStringArray(output, camera.pixelFormats);
        output << ",\n      \"reconnects\": " << camera.reconnects
               << ",\n      \"restored\": " << (camera.restored ? "true" : "false")
               << ",\n      \"message\": \"" << jsonEscape(camera.message)
               << "\",\n      \"cases\": [\n";
        for (std::size_t caseIndex = 0; caseIndex < camera.cases.size(); ++caseIndex) {
            const auto& test = camera.cases[caseIndex];
            output << "        {\"width\": " << test.width
                   << ", \"height\": " << test.height
                   << ", \"binning\": " << test.binning
                   << ", \"pixelFormat\": \"" << test.pixelFormat
                   << "\", \"frames\": " << test.frames
                   << ", \"framesPerSecond\": " << test.framesPerSecond
                   << ", \"driverDrops\": " << test.driverDrops
                   << ", \"sdkDrops\": " << test.sdkDrops
                   << ", \"passed\": " << (test.passed ? "true" : "false")
                   << ", \"serPath\": \"" << jsonEscape(test.serPath.generic_string())
                   << "\", \"message\": \"" << jsonEscape(test.message) << "\"}"
                   << (caseIndex + 1 == camera.cases.size() ? "\n" : ",\n");
        }
        output << "      ]\n    }"
               << (cameraIndex + 1 == cameras.size() ? "\n" : ",\n");
    }
    output << "  ]\n}\n";
    if (!output) {
        throw std::runtime_error("Unable to finalize hardware matrix report");
    }
}

bool cameraPassed(const CameraResult& camera)
{
    return !camera.cases.empty() && camera.restored && camera.reconnects == 10U &&
           std::all_of(camera.cases.begin(), camera.cases.end(),
                       [](const auto& test) { return test.passed; });
}

} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc != 3 || std::string_view(argv[1]) != "--confirm-matrix") {
            std::cerr << "Usage: planetcapture_zwo_matrix --confirm-matrix OUTPUT_DIRECTORY\n";
            return 2;
        }
        const std::filesystem::path outputDirectory = argv[2];
        if (std::filesystem::exists(outputDirectory) &&
            !std::filesystem::is_empty(outputDirectory)) {
            throw std::runtime_error("Output directory must be new or empty");
        }
        std::filesystem::create_directories(outputDirectory);

        planetcapture::ZwoCameraDriver probe;
        const auto descriptors = probe.enumerate();
        if (descriptors.empty()) {
            throw std::runtime_error("No ZWO cameras were enumerated");
        }
        std::cout << "Enumerated " << descriptors.size() << " ZWO camera(s)\n";

        std::vector<CameraResult> results;
        results.reserve(descriptors.size());
        for (const auto& descriptor : descriptors) {
            std::cout << "Testing matrix for " << descriptor.id << ' '
                      << descriptor.displayName << "...\n";
            results.push_back(testCamera(descriptor, outputDirectory));
        }

        const auto reportPath = outputDirectory / "zwo-hardware-matrix.json";
        writeReport(reportPath, results);
        const auto passed = static_cast<std::size_t>(std::count_if(
            results.begin(), results.end(), cameraPassed));
        std::cout << "Summary: " << passed << '/' << results.size()
                  << " camera matrices passed; report=" << reportPath.string() << '\n';
        return passed == results.size() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "ZWO hardware matrix failed: " << error.what() << '\n';
        return 1;
    }
}
