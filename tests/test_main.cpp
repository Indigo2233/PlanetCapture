#include "planetcapture/core/device_state_machine.hpp"
#include "planetcapture/core/auto_exposure.hpp"
#include "planetcapture/core/frame_analyzer.hpp"
#include "planetcapture/core/frame_buffer_pool.hpp"
#include "planetcapture/core/driver_registry.hpp"
#include "planetcapture/core/error.hpp"
#include "planetcapture/core/frame_pipeline.hpp"
#include "planetcapture/core/logging.hpp"
#include "planetcapture/core/storage_preflight.hpp"
#include "planetcapture/core/storage_benchmark.hpp"
#include "planetcapture/core/time_source.hpp"
#include "planetcapture/core/capture_profile.hpp"
#include "planetcapture/core/multi_camera_sync.hpp"
#include "planetcapture/core/network_device_policy.hpp"
#include "planetcapture/core/observing_assistant.hpp"
#include "planetcapture/core/raw_bayer_balance.hpp"
#include "planetcapture/core/scientific_tools.hpp"
#include "planetcapture/automation/peripheral_devices.hpp"
#include "planetcapture/automation/device_action_state.hpp"
#include "planetcapture/automation/autofocus.hpp"
#include "planetcapture/automation/guiding_controller.hpp"
#include "planetcapture/automation/observation_scheduler.hpp"
#include "planetcapture/automation/power_telemetry.hpp"
#include "planetcapture/automation/safety_interlock.hpp"
#include "planetcapture/automation/sequence_engine.hpp"
#include "planetcapture/automation/sequence_script.hpp"
#include "planetcapture/drivers/simulator_camera_driver.hpp"
#include "planetcapture/recording/ser_recovery.hpp"
#include "planetcapture/recording/ser_writer.hpp"
#include "planetcapture/recording/avi_writer.hpp"
#include "planetcapture/recording/fits_sequence_writer.hpp"
#include "planetcapture/processing/calibration.hpp"
#include "planetcapture/processing/live_stack.hpp"
#include "planetcapture/processing/mosaic_planner.hpp"
#include "planetcapture/processing/plate_solver.hpp"
#ifdef PLANETCAPTURE_WITH_ZWO
#include "planetcapture/drivers/zwo_camera_driver.hpp"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template <typename Function>
void requireThrows(Function&& function, const std::string& message)
{
    bool threw = false;
    try {
        std::forward<Function>(function)();
    } catch (...) {
        threw = true;
    }
    require(threw, message);
}

std::uint32_t readU32LittleEndian(std::istream& stream)
{
    std::array<unsigned char, 4> bytes{};
    stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

void testStateMachine()
{
    planetcapture::DeviceStateMachine machine;
    require(machine.state() == planetcapture::DeviceState::Disconnected, "initial state");
    machine.transitionTo(planetcapture::DeviceState::Connecting);
    machine.transitionTo(planetcapture::DeviceState::Idle);
    machine.transitionTo(planetcapture::DeviceState::Streaming);
    machine.transitionTo(planetcapture::DeviceState::Recording);
    machine.transitionTo(planetcapture::DeviceState::Streaming);
    machine.transitionTo(planetcapture::DeviceState::Idle);
    machine.transitionTo(planetcapture::DeviceState::Disconnected);
    requireThrows(
        [&] { machine.transitionTo(planetcapture::DeviceState::Recording); },
        "invalid transition should throw");
}

void testSimulator()
{
    planetcapture::SimulatorCameraDriver camera;
    camera.connect("simulator-0");
    const auto controls = camera.cameraControls();
    require(controls.size() >= 10, "simulator should expose dynamic SDK-style controls");
    const auto gainControl = std::find_if(
        controls.begin(), controls.end(),
        [](const planetcapture::CameraControlDescriptor& item) {
            return item.key == "gain";
        });
    require(gainControl != controls.end() && gainControl->automaticSupported,
            "dynamic gain control capability");
    const auto acceptedGain = camera.setCameraControl(gainControl->id, 321, true);
    require(acceptedGain.value == 321 && acceptedGain.automatic,
            "dynamic gain control write and auto mode");
    require(camera.settings().gain == 321,
            "dynamic gain should synchronize common camera settings");
    const auto temperatureControl = std::find_if(
        controls.begin(), controls.end(),
        [](const planetcapture::CameraControlDescriptor& item) {
            return item.key == "temperature";
        });
    require(temperatureControl != controls.end() && !temperatureControl->writable,
            "read-only dynamic temperature capability");
    requireThrows(
        [&] { camera.setCameraControl(temperatureControl->id, 100, false); },
        "read-only camera control should reject writes");
    auto settings = camera.settings();
    settings.roi = {3, 5, 323, 241};
    settings.requestedFramesPerSecond = 120.0;
    settings = camera.applySettings(settings);
    require(settings.roi.x == 2 && settings.roi.y == 4, "ROI origin alignment");
    require(settings.roi.width == 320 && settings.roi.height == 240, "ROI size alignment");

    std::mutex mutex;
    std::condition_variable condition;
    std::vector<planetcapture::Frame> frames;
    camera.startStreaming([&](planetcapture::Frame frame) {
        {
            std::scoped_lock lock(mutex);
            frames.push_back(std::move(frame));
        }
        condition.notify_one();
    });
    {
        std::unique_lock lock(mutex);
        const bool received = condition.wait_for(
            lock, std::chrono::seconds(2), [&] { return frames.size() >= 3; });
        require(received, "simulator should deliver frames");
    }
    camera.stopStreaming();

    require(frames[0].descriptor.sequence == 0, "first sequence number");
    require(frames[1].descriptor.sequence == 1, "second sequence number");
    require(frames[0].sizeBytes() == 320U * 240U, "simulator frame byte count");
    camera.disconnect();
}

void testSimulatorRepeatedStartStop()
{
    planetcapture::SimulatorCameraDriver camera;
    for (int cycle = 0; cycle < 20; ++cycle) {
        camera.connect("simulator-0");
        auto settings = camera.settings();
        settings.roi = {0, 0, 160, 120};
        settings.requestedFramesPerSecond = 240.0;
        camera.applySettings(settings);

        std::mutex mutex;
        std::condition_variable condition;
        std::size_t received = 0;
        camera.startStreaming([&](planetcapture::Frame) {
            {
                std::scoped_lock lock(mutex);
                ++received;
            }
            condition.notify_one();
        });
        {
            std::unique_lock lock(mutex);
            require(condition.wait_for(lock, std::chrono::seconds(1), [&] {
                        return received >= 2;
                    }),
                    "repeated simulator cycle should deliver frames");
        }
        camera.stopStreaming();
        require(camera.statistics().lastError.empty(),
                "repeated simulator cycle should have no driver error");
        camera.disconnect();
    }
}

void testSimulatorRecordingPlayback()
{
    const auto unique = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto directory = std::filesystem::temp_directory_path() /
        ("planetcapture-playback-" + unique);
    std::filesystem::create_directories(directory);
    const auto serPath = directory / "solar-source.ser";
    const auto aviPath = directory / "lunar-source.avi";
    constexpr std::uint64_t unixEpochTicks = 621'355'968'000'000'000ULL;
    constexpr std::uint64_t recordedStartSeconds = 1'234ULL;

    {
        planetcapture::SerWriter writer;
        writer.open(serPath, {4, 3, 8, planetcapture::SerColorId::Mono, true},
                    {"Observer A", "Solar Camera", "H-alpha Scope", 0,
                     unixEpochTicks + recordedStartSeconds * 10'000'000ULL});
        std::array<std::byte, 12> first{};
        std::array<std::byte, 12> second{};
        for (std::size_t index = 0; index < first.size(); ++index) {
            first[index] = static_cast<std::byte>(index);
            second[index] = static_cast<std::byte>(100U + index);
        }
        writer.appendFrame(first, 10'000'000ULL);
        writer.appendFrame(second, 20'000'000ULL);
        writer.close();
    }

    planetcapture::SimulatorCameraDriver camera;
    camera.loadPlaybackFile(serPath);
    const auto info = camera.playbackInfo();
    require(info.has_value() && info->container == "SER", "SER playback metadata");
    require(info->width == 4 && info->height == 3 && info->frameCount == 2,
            "SER dimensions become simulator sensor dimensions");
    require(info->observer == "Observer A" && info->instrument == "Solar Camera" &&
                info->telescope == "H-alpha Scope",
            "SER device metadata is preserved");
    const auto capabilities = camera.capabilities();
    require(capabilities.roi.sensorWidth == 4 && capabilities.roi.sensorHeight == 3,
            "playback clip sets maximum simulator resolution");
    require(capabilities.pixelFormats.size() == 1 &&
                capabilities.pixelFormats.front() == planetcapture::PixelFormat::Mono8,
            "playback clip sets simulator pixel format");

    camera.connect("simulator-0");
    auto settings = camera.settings();
    settings.roi = {1, 1, 2, 2};
    settings.requestedFramesPerSecond = 100.0;
    camera.applySettings(settings);
    camera.setPlaybackLoop(false);
    std::mutex mutex;
    std::condition_variable condition;
    std::vector<planetcapture::Frame> frames;
    camera.startStreaming([&](planetcapture::Frame frame) {
        {
            std::scoped_lock lock(mutex);
            frames.push_back(std::move(frame));
        }
        condition.notify_one();
    });
    {
        std::unique_lock lock(mutex);
        require(condition.wait_for(lock, std::chrono::seconds(2), [&] {
                    return frames.size() == 2;
                }), "SER playback should deliver all frames");
    }
    camera.stopStreaming();
    require(frames.front().descriptor.width == 2 &&
                frames.front().descriptor.height == 2,
            "SER playback supports camera ROI cropping");
    require(static_cast<unsigned char>((*frames.front().data)[0]) == 5U &&
                static_cast<unsigned char>((*frames.front().data)[3]) == 10U,
            "SER playback preserves cropped frame pixels");
    require(static_cast<unsigned char>((*frames.back().data)[0]) == 105U,
            "SER playback advances through recorded frames");
    require(std::chrono::duration_cast<std::chrono::seconds>(
                frames.front().descriptor.utcReceivedAt.time_since_epoch()).count() ==
                static_cast<std::int64_t>(recordedStartSeconds) &&
            std::chrono::duration_cast<std::chrono::seconds>(
                frames.back().descriptor.utcReceivedAt -
                frames.front().descriptor.utcReceivedAt).count() == 1,
            "SER playback preserves recording UTC and advances frame time");
    camera.disconnect();
    camera.clearPlaybackFile();
    require(!camera.hasPlaybackFile() && camera.capabilities().roi.sensorWidth == 1920,
            "clearing playback restores generated simulator capabilities");

    {
        planetcapture::AviWriter writer;
        writer.open(aviPath, 3, 2, planetcapture::PixelFormat::Mono8, 25.0);
        const std::array<std::byte, 6> frame{
            std::byte{1}, std::byte{2}, std::byte{3},
            std::byte{11}, std::byte{12}, std::byte{13}};
        writer.appendFrame(frame);
        writer.close();
    }
    {
        // Exercise the optional AVI INFO metadata read by the playback camera.
        // Existing AVI files may place INFO chunks after the movie data.
        std::ofstream output(aviPath, std::ios::binary | std::ios::app);
        const auto appendInfo = [&](std::string_view id, std::string_view value) {
            output.write(id.data(), 4);
            const auto size = static_cast<std::uint32_t>(value.size() + 1U);
            const std::array<char, 4> sizeBytes{
                static_cast<char>(size & 0xffU),
                static_cast<char>((size >> 8U) & 0xffU),
                static_cast<char>((size >> 16U) & 0xffU),
                static_cast<char>((size >> 24U) & 0xffU)};
            output.write(sizeBytes.data(), sizeBytes.size());
            output.write(value.data(), static_cast<std::streamsize>(value.size()));
            output.put('\0');
            if ((size & 1U) != 0U) output.put('\0');
        };
        appendInfo("IART", "Observer B");
        appendInfo("INAM", "Lunar Camera");
        appendInfo("ICMT", "Guiding Scope");
    }
    camera.loadPlaybackFile(aviPath);
    const auto aviInfo = camera.playbackInfo();
    require(aviInfo.has_value() && aviInfo->container == "AVI" &&
                aviInfo->width == 3 && aviInfo->height == 2 &&
                std::abs(aviInfo->framesPerSecond - 25.0) < 0.1,
            "AVI header sets playback geometry and cadence");
    require(aviInfo->observer == "Observer B" &&
                aviInfo->instrument == "Lunar Camera" &&
                aviInfo->telescope == "Guiding Scope",
            "AVI INFO metadata is preserved");
    camera.connect("simulator-0");
    camera.setPlaybackLoop(false);
    std::vector<planetcapture::Frame> aviFrames;
    camera.startStreaming([&](planetcapture::Frame frame) {
        {
            std::scoped_lock lock(mutex);
            aviFrames.push_back(std::move(frame));
        }
        condition.notify_one();
    });
    {
        std::unique_lock lock(mutex);
        require(condition.wait_for(lock, std::chrono::seconds(2), [&] {
                    return !aviFrames.empty();
                }), "AVI playback should deliver a frame");
    }
    camera.stopStreaming();
    require(static_cast<unsigned char>((*aviFrames.front().data)[0]) == 1U &&
                static_cast<unsigned char>((*aviFrames.front().data)[5]) == 13U,
            "AVI bottom-up storage is decoded into camera row order");
    camera.disconnect();

    std::error_code cleanupError;
    std::filesystem::remove_all(directory, cleanupError);
}

planetcapture::Frame makeFrame(std::uint64_t sequence)
{
    planetcapture::Frame frame;
    frame.descriptor.sequence = sequence;
    frame.data = std::make_shared<std::vector<std::byte>>(1);
    return frame;
}

void testFrameBufferPool()
{
    planetcapture::FrameBufferPool pool(1024, 2);
    auto first = pool.tryAcquire();
    auto second = pool.tryAcquire();
    require(first && second, "pool should return its lazily allocated buffers");
    require(first->size() == 1024 && second->size() == 1024, "pool buffer byte count");
    require(!pool.tryAcquire(), "pool should report exhaustion");
    auto stats = pool.statistics();
    require(stats.inUse == 2 && stats.available == 0, "pool in-use statistics");
    require(stats.exhaustionCount == 1, "pool exhaustion statistics");

    first.reset();
    auto recycled = pool.tryAcquire();
    require(static_cast<bool>(recycled), "released buffer should be recycled");
    stats = pool.statistics();
    require(stats.inUse == 2, "recycled buffer should return to in-use state");
}

void testFramePipeline()
{
    planetcapture::FrameFanOut fanOut;
    auto recorder = fanOut.subscribe(
        "recorder", 2, planetcapture::OverflowPolicy::DropNewest);
    auto preview = fanOut.subscribe(
        "preview", 1, planetcapture::OverflowPolicy::DropOldest);

    const auto firstResult = fanOut.publish(makeFrame(0));
    const auto secondResult = fanOut.publish(makeFrame(1));
    require(firstResult.accepted == 2, "first frame accepted by all channels");
    require(secondResult.accepted == 2, "second frame accepted by all channels");
    const auto thirdResult = fanOut.publish(makeFrame(2));
    require(thirdResult.subscribers == 2, "fan-out subscriber count");
    require(thirdResult.accepted == 1 && thirdResult.dropped == 1, "fan-out overflow result");

    auto recorderFirst = recorder->tryPop();
    auto recorderSecond = recorder->tryPop();
    require(recorderFirst && recorderFirst->descriptor.sequence == 0, "recorder first frame");
    require(recorderSecond && recorderSecond->descriptor.sequence == 1, "recorder second frame");
    require(!recorder->tryPop(), "recorder should have rejected newest overflow frame");

    auto latestPreview = preview->tryPop();
    require(latestPreview && latestPreview->descriptor.sequence == 2, "preview keeps latest frame");
    const auto recorderStats = recorder->statistics();
    const auto previewStats = preview->statistics();
    require(recorderStats.droppedFrames == 1, "recorder drop statistics");
    require(previewStats.droppedFrames == 2, "preview replacement statistics");
    fanOut.closeAll();
    require(recorder->statistics().closed, "close all should close recorder channel");

    planetcapture::FrameChannel drainingChannel(
        "draining", 2, planetcapture::OverflowPolicy::DropNewest);
    require(drainingChannel.publish(makeFrame(10)), "draining channel accepts frame");
    drainingChannel.close();
    auto queuedAfterClose = drainingChannel.waitPopFor(std::chrono::milliseconds(1));
    require(queuedAfterClose && queuedAfterClose->descriptor.sequence == 10,
            "closing a channel preserves queued frames for recorder drain");
    require(!drainingChannel.waitPopFor(std::chrono::milliseconds(1)),
            "closed drained channel reaches end of stream");
}

void testFrameAnalysis()
{
    planetcapture::Frame mono;
    mono.descriptor.width = 100;
    mono.descriptor.height = 80;
    mono.descriptor.strideBytes = 100;
    mono.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    mono.data = std::make_shared<std::vector<std::byte>>(8'000, std::byte{10});
    for (int y = 0; y < 80; ++y) {
        for (int x = 0; x < 100; ++x) {
            const int dx = x - 60;
            const int dy = y - 30;
            if (dx * dx + dy * dy <= 100) {
                (*mono.data)[static_cast<std::size_t>(y) * 100 + x] = std::byte{200};
            }
        }
    }
    const auto analysis = planetcapture::analyzeFrame(mono);
    require(analysis.frameWidth == 100 && analysis.frameHeight == 80,
            "analysis retains source geometry for safe ROI-sensitive consumers");
    require(analysis.objectDetected, "bright disc should be detected");
    require(!analysis.objectClipped, "centred bright disc should not touch the ROI edge");
    require(std::abs(analysis.centroidX - 60.0) < 0.5, "disc centroid x");
    require(std::abs(analysis.centroidY - 30.0) < 0.5, "disc centroid y");
    require(analysis.equivalentDiameter > 19.0 && analysis.equivalentDiameter < 22.0,
            "disc equivalent diameter");
    require(analysis.sharpness > 0.0, "disc edge produces focus signal");
    require(analysis.minimumLuma == 10.0, "analysis minimum luma");
    require(analysis.maximumLuma == 200.0, "analysis maximum luma");
    require(analysis.meanLuma > 10.0 && analysis.meanLuma < 20.0, "analysis mean luma");
    require(analysis.percentile50 == 10.0 && analysis.percentile95 == 10.0 &&
                analysis.percentile99 == 200.0,
            "analysis histogram percentiles");
    require(analysis.contrast > 0.0, "disc contrast produces second focus signal");
    require(analysis.saturatedFraction == 0.0, "disc is not saturated");
    require(analysis.featureDetected, "disc edge should provide a guide feature");
    require(analysis.featureX >= 0.0 && analysis.featureX < 100.0 &&
                analysis.featureY >= 0.0 && analysis.featureY < 80.0,
            "guide feature remains within the frame");

    const auto clippedAnalysis = planetcapture::analyzeFrame(mono, {60, 18, 30, 28});
    require(clippedAnalysis.objectDetected && clippedAnalysis.objectClipped,
            "an object cut by the analysis ROI is explicitly marked clipped");

    planetcapture::Frame layeredDisc;
    layeredDisc.descriptor.width = 64;
    layeredDisc.descriptor.height = 64;
    layeredDisc.descriptor.strideBytes = 64;
    layeredDisc.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    layeredDisc.data =
        std::make_shared<std::vector<std::byte>>(64U * 64U, std::byte{10});
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            const int dx = x - 32;
            const int dy = y - 32;
            const int radiusSquared = dx * dx + dy * dy;
            if (radiusSquared <= 14 * 14) {
                (*layeredDisc.data)[static_cast<std::size_t>(y) * 64 + x] =
                    std::byte{80};
            }
            if (radiusSquared <= 5 * 5) {
                (*layeredDisc.data)[static_cast<std::size_t>(y) * 64 + x] =
                    std::byte{220};
            }
        }
    }
    const auto permissive = planetcapture::analyzeFrame(layeredDisc, {}, 0.10);
    const auto strict = planetcapture::analyzeFrame(layeredDisc, {}, 0.70);
    require(permissive.objectDetected && strict.objectDetected &&
                permissive.equivalentDiameter > strict.equivalentDiameter * 2.0,
            "adjustable outline threshold separates a faint limb from a bright core");

    planetcapture::Frame compactPlanet;
    compactPlanet.descriptor.width = 320;
    compactPlanet.descriptor.height = 240;
    compactPlanet.descriptor.strideBytes = 320;
    compactPlanet.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    compactPlanet.data = std::make_shared<std::vector<std::byte>>(320U * 240U);
    for (int y = 0; y < 240; ++y) {
        for (int x = 0; x < 320; ++x) {
            const int dx = x - 170;
            const int dy = y - 110;
            const auto level = dx * dx + dy * dy <= 6 * 6
                ? 220
                : 10 + (x + y) % 40;
            (*compactPlanet.data)[static_cast<std::size_t>(y) * 320 + x] =
                static_cast<std::byte>(level);
        }
    }
    const auto compactAnalysis = planetcapture::analyzeFrame(compactPlanet, {}, 0.60);
    require(compactAnalysis.objectDetected && !compactAnalysis.objectClipped,
            "compact planet on a textured background should not be mistaken for a clipped ROI");
    require(compactAnalysis.equivalentDiameter > 11.0 &&
                compactAnalysis.equivalentDiameter < 14.0,
            "compact planet outline should preserve its physical diameter");

    planetcapture::Frame texturedSolar;
    texturedSolar.descriptor.width = 240;
    texturedSolar.descriptor.height = 220;
    texturedSolar.descriptor.strideBytes = 240;
    texturedSolar.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    texturedSolar.data = std::make_shared<std::vector<std::byte>>(
        240U * 220U, std::byte{8});
    constexpr double solarCenterX = 126.5;
    constexpr double solarCenterY = 104.0;
    constexpr double solarRadius = 80.0;
    for (int y = 0; y < 220; ++y) {
        for (int x = 0; x < 240; ++x) {
            const double dx = x - solarCenterX;
            const double dy = y - solarCenterY;
            const double normalized = std::hypot(dx, dy) / solarRadius;
            if (normalized <= 1.0) {
                double level = 58.0 + 120.0 * std::sqrt(std::max(
                    0.0, 1.0 - normalized * normalized));
                if (std::hypot(x - 83.0, y - 101.0) < 15.0) level += 70.0;
                if (std::abs(y - 118.0) < 3.0 && x > 148 && x < 190) level -= 48.0;
                (*texturedSolar.data)[static_cast<std::size_t>(y) * 240U + x] =
                    static_cast<std::byte>(std::clamp(
                        static_cast<int>(std::lround(level)), 0, 250));
            }
        }
    }
    // Add a bright prominence which must not drag the fitted disc toward it.
    for (int y = 14; y <= 25; ++y) {
        for (int x = 122; x <= 131; ++x) {
            const double dx = x - solarCenterX;
            const double dy = y - solarCenterY;
            if (std::hypot(dx, dy) <= 90.0) {
                (*texturedSolar.data)[static_cast<std::size_t>(y) * 240U + x] =
                    std::byte{150};
            }
        }
    }
    const auto texturedAnalysis = planetcapture::analyzeFrame(texturedSolar, {}, 0.18);
    require(texturedAnalysis.objectDetected && !texturedAnalysis.objectClipped,
            "textured solar disc should produce a complete outline");
    require(std::abs(texturedAnalysis.centroidX - solarCenterX) < 1.5 &&
                std::abs(texturedAnalysis.centroidY - solarCenterY) < 1.5,
            "surface plage and prominence must not bias solar outline centre");
    require(std::abs(texturedAnalysis.equivalentDiameter - 2.0 * solarRadius) < 3.0,
            "full-resolution limb refinement should align the solar outline");
    require(texturedAnalysis.outlineFitReliable &&
                texturedAnalysis.outlineAngularCoverage > 0.80,
            "complete solar limb reports a reliable high-coverage circle fit");
    const auto texturedRoiAnalysis = planetcapture::analyzeFrame(
        texturedSolar, {20, 10, 200, 190}, 0.18);
    require(texturedRoiAnalysis.objectDetected && !texturedRoiAnalysis.objectClipped &&
                std::abs(texturedRoiAnalysis.centroidX - solarCenterX) < 1.5 &&
                std::abs(texturedRoiAnalysis.centroidY - solarCenterY) < 1.5,
            "outline coordinates remain in frame space when an analysis ROI is used");

    planetcapture::Frame crescentMoon;
    crescentMoon.descriptor.width = 240;
    crescentMoon.descriptor.height = 220;
    crescentMoon.descriptor.strideBytes = 240;
    crescentMoon.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    crescentMoon.data = std::make_shared<std::vector<std::byte>>(
        240U * 220U, std::byte{8});
    for (int y = 0; y < 220; ++y) {
        for (int x = 0; x < 240; ++x) {
            const bool insideOuter = (x - 120) * (x - 120) +
                                     (y - 110) * (y - 110) <= 82 * 82;
            const bool insideDark = (x - 153) * (x - 153) +
                                    (y - 110) * (y - 110) <= 76 * 76;
            if (insideOuter && !insideDark) {
                (*crescentMoon.data)[static_cast<std::size_t>(y) * 240U + x] =
                    static_cast<std::byte>(150 + (x * 7 + y * 11) % 45);
            }
        }
    }
    const auto crescentAnalysis = planetcapture::analyzeFrame(crescentMoon, {}, 0.18);
    require(crescentAnalysis.objectDetected && crescentAnalysis.outlineFitReliable,
            "a lunar crescent retains a reliable outer-limb fit");
    require(std::abs(crescentAnalysis.centroidX - 120.0) < 3.0 &&
                std::abs(crescentAnalysis.centroidY - 110.0) < 3.0 &&
                std::abs(crescentAnalysis.equivalentDiameter - 164.0) < 6.0,
            "lunar phase terminator must not replace the parent limb circle");

    planetcapture::Frame clippedLimb;
    clippedLimb.descriptor.width = 240;
    clippedLimb.descriptor.height = 220;
    clippedLimb.descriptor.strideBytes = 240;
    clippedLimb.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    clippedLimb.data = std::make_shared<std::vector<std::byte>>(
        240U * 220U, std::byte{8});
    for (int y = 0; y < 220; ++y) {
        for (int x = 0; x < 240; ++x) {
            if ((x + 20) * (x + 20) + (y - 110) * (y - 110) <= 110 * 110) {
                (*clippedLimb.data)[static_cast<std::size_t>(y) * 240U + x] =
                    std::byte{170};
            }
        }
    }
    const auto clippedLimbAnalysis = planetcapture::analyzeFrame(clippedLimb, {}, 0.18);
    require(clippedLimbAnalysis.objectDetected && clippedLimbAnalysis.objectClipped &&
                clippedLimbAnalysis.outlineFitReliable,
            "a partial solar/lunar limb reports a reliable clipped-circle fit");
    require(std::abs(clippedLimbAnalysis.centroidX + 20.0) < 4.0 &&
                std::abs(clippedLimbAnalysis.centroidY - 110.0) < 4.0 &&
                std::abs(clippedLimbAnalysis.equivalentDiameter - 220.0) < 8.0,
            "partial limb fit recovers the off-frame parent disc geometry");

    // A high-magnification lunar view may show only a short arc while most of
    // the visible frame is lunar terrain.  This is still enough to place a
    // time-matched full-disc reference; rejecting it made the overlay appear
    // to be missing even though the reference download had succeeded.
    planetcapture::Frame closeLunarLimb;
    closeLunarLimb.descriptor.width = 300;
    closeLunarLimb.descriptor.height = 260;
    closeLunarLimb.descriptor.strideBytes = 300;
    closeLunarLimb.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    closeLunarLimb.data = std::make_shared<std::vector<std::byte>>(
        300U * 260U, std::byte{7});
    constexpr double closeCenterX = 350.0;
    constexpr double closeCenterY = 330.0;
    constexpr double closeRadius = 390.0;
    for (int y = 0; y < 260; ++y) {
        for (int x = 0; x < 300; ++x) {
            if (std::hypot(x - closeCenterX, y - closeCenterY) <= closeRadius) {
                const int texture = ((x * 13 + y * 7) % 19) - 9;
                (*closeLunarLimb.data)[static_cast<std::size_t>(y) * 300U + x] =
                    static_cast<std::byte>(145 + texture);
            }
        }
    }
    const auto closeLimbAnalysis = planetcapture::analyzeFrame(
        closeLunarLimb, {}, 0.18);
    require(closeLimbAnalysis.objectDetected && closeLimbAnalysis.objectClipped &&
                closeLimbAnalysis.outlineFitReliable,
            "a short close-up lunar limb remains usable for reference overlay");
    require(std::abs(closeLimbAnalysis.centroidX - closeCenterX) < 15.0 &&
                std::abs(closeLimbAnalysis.centroidY - closeCenterY) < 15.0 &&
                std::abs(closeLimbAnalysis.equivalentDiameter - 2.0 * closeRadius) < 30.0,
            "short lunar limb recovers an off-frame center and scale");

    planetcapture::Frame rgb;
    rgb.descriptor.width = 64;
    rgb.descriptor.height = 32;
    rgb.descriptor.strideBytes = 64 * 3;
    rgb.descriptor.pixelFormat = planetcapture::PixelFormat::Rgb24;
    rgb.data = std::make_shared<std::vector<std::byte>>(64U * 32U * 3U, std::byte{0});
    for (int y = 14; y <= 18; ++y) {
        for (int x = 18; x <= 22; ++x) {
            (*rgb.data)[(static_cast<std::size_t>(y) * 64 + x) * 3U] = std::byte{220};
        }
        for (int x = 20; x <= 24; ++x) {
            (*rgb.data)[(static_cast<std::size_t>(y) * 64 + x) * 3U + 1U] = std::byte{220};
        }
        for (int x = 23; x <= 27; ++x) {
            (*rgb.data)[(static_cast<std::size_t>(y) * 64 + x) * 3U + 2U] = std::byte{220};
        }
    }
    (*rgb.data)[(static_cast<std::size_t>(16) * 64 + 20) * 3U] = std::byte{255};
    const auto colorAnalysis = planetcapture::analyzeFrame(rgb, {8, 8, 40, 20});
    require(colorAnalysis.redMinusGreen.valid, "RGB offset should be available");
    require(std::abs(colorAnalysis.redMinusGreen.x + 2.0) < 0.1, "red-green x offset");
    require(std::abs(colorAnalysis.blueMinusGreen.x - 3.0) < 0.1, "blue-green x offset");
    require(colorAnalysis.saturatedFraction > 0.0,
            "single clipped RGB channel should count as saturation");
}

void testAutoExposure()
{
    planetcapture::CameraSettings current;
    current.exposureMicroseconds = 10'000;
    current.gain = 100;
    planetcapture::CameraCapabilities capabilities;
    capabilities.exposureMicroseconds = {100, 100'000, 1, 10'000};
    capabilities.gain = {0, 500, 1, 100};
    const auto darker = planetcapture::calculateAutoExposure(
        current, capabilities, 70.0, 0.0, {140.0, 0.05, 0.01, 2.0});
    require(darker.changed && darker.requested.exposureMicroseconds == 20'000,
            "auto exposure brightens a dark frame with bounded change");
    const auto clipped = planetcapture::calculateAutoExposure(
        current, capabilities, 150.0, 0.1, {140.0, 0.05, 0.01, 2.0});
    require(clipped.changed && clipped.saturationProtection &&
                clipped.requested.exposureMicroseconds == 5'000,
            "auto exposure protects clipped highlights");
    const auto stable = planetcapture::calculateAutoExposure(
        current, capabilities, 138.0, 0.0, {140.0, 0.05, 0.01, 2.0});
    require(!stable.changed, "auto exposure respects tolerance band");
}

void testSerWriter()
{
    const auto path = std::filesystem::temp_directory_path() /
                      "planetcapture_ser_writer_test.ser";
    std::error_code removeError;
    std::filesystem::remove(path, removeError);

    planetcapture::SerWriter writer;
    writer.open(
        path,
        {4, 3, 8, planetcapture::SerColorId::Mono, true},
        {"Observer", "Simulator", "Test Scope", 100, 200});

    std::array<std::byte, 12> first{};
    std::array<std::byte, 12> second{};
    first[0] = std::byte{0x12};
    second[0] = std::byte{0x34};
    writer.appendFrame(std::span<const std::byte>(first), 300);
    writer.appendFrame(std::span<const std::byte>(second), 400);
    writer.close();

    require(std::filesystem::file_size(path) == 178U + 24U + 16U, "SER file size");
    std::ifstream input(path, std::ios::binary);
    std::array<char, 14> magic{};
    input.read(magic.data(), magic.size());
    require(std::string(magic.data(), magic.size()) == "LUCAM-RECORDER", "SER magic");
    input.seekg(18, std::ios::beg);
    require(readU32LittleEndian(input) == 0, "SER mono color id");
    require(readU32LittleEndian(input) == 0,
            "SER little-endian flag follows PIPP/AutoStakkert convention");
    require(readU32LittleEndian(input) == 4, "SER width");
    require(readU32LittleEndian(input) == 3, "SER height");
    require(readU32LittleEndian(input) == 8, "SER pixel depth");
    require(readU32LittleEndian(input) == 2, "SER frame count");
    input.seekg(178, std::ios::beg);
    char firstPixel{};
    input.read(&firstPixel, 1);
    require(static_cast<unsigned char>(firstPixel) == 0x12, "first frame data");
    input.close();

    const auto finalized = planetcapture::inspectSerFile(path);
    require(finalized.validHeader && finalized.finalized &&
                finalized.format.littleEndianPixels,
            "SER inspection decodes the interoperable little-endian marker");

    {
        std::fstream legacy(path, std::ios::binary | std::ios::in | std::ios::out);
        legacy.seekp(22, std::ios::beg);
        const std::array<char, 4> legacyLittleEndianMarker{1, 0, 0, 0};
        legacy.write(legacyLittleEndianMarker.data(), legacyLittleEndianMarker.size());
    }
    const auto legacy = planetcapture::inspectSerFile(path);
    require(legacy.validHeader && !legacy.format.littleEndianPixels,
            "legacy PlanetCapture marker is detected as incompatible");
    const auto byteOrderRepair = planetcapture::markSerPixelsLittleEndian(path);
    require(byteOrderRepair.changed,
            "legacy PlanetCapture byte-order marker is repaired in place");
    const auto normalized = planetcapture::inspectSerFile(path);
    require(normalized.validHeader && normalized.format.littleEndianPixels &&
                normalized.declaredFrames == 2,
            "byte-order repair preserves the recording structure");

    const auto sixteenBitPath = std::filesystem::temp_directory_path() /
                                "planetcapture_ser_writer_16bit_test.ser";
    std::filesystem::remove(sixteenBitPath, removeError);
    {
        planetcapture::SerWriter sixteenBitWriter;
        sixteenBitWriter.open(
            sixteenBitPath,
            {2, 1, 16, planetcapture::SerColorId::BayerRggb, true}, {});
        const std::array<std::byte, 4> pixels{
            std::byte{0x20}, std::byte{0x01},
            std::byte{0x30}, std::byte{0x02},
        };
        sixteenBitWriter.appendFrame(pixels, 500);
        sixteenBitWriter.close();
    }
    {
        std::ifstream sixteenBitInput(sixteenBitPath, std::ios::binary);
        sixteenBitInput.seekg(22, std::ios::beg);
        require(readU32LittleEndian(sixteenBitInput) == 0,
                "16-bit SER uses the interoperable little-endian marker");
        sixteenBitInput.seekg(178, std::ios::beg);
        std::array<unsigned char, 4> storedPixels{};
        sixteenBitInput.read(reinterpret_cast<char*>(storedPixels.data()),
                             storedPixels.size());
        require(storedPixels == std::array<unsigned char, 4>{0x20, 0x01, 0x30, 0x02},
                "16-bit SER preserves little-endian pixel byte order");
    }
    const auto sixteenBitInspection = planetcapture::inspectSerFile(sixteenBitPath);
    require(sixteenBitInspection.finalized &&
                sixteenBitInspection.format.pixelDepthPerPlane == 16 &&
                sixteenBitInspection.format.littleEndianPixels,
            "16-bit SER inspection agrees with external-reader byte order");
    std::filesystem::remove(sixteenBitPath, removeError);

    bool overwriteRefused = false;
    try {
        planetcapture::SerWriter secondWriter;
        secondWriter.open(
            path,
            {4, 3, 8, planetcapture::SerColorId::Mono, true},
            {});
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        overwriteRefused = message.find(path.filename().string()) != std::string::npos &&
                           message.find(path.parent_path().string()) == std::string::npos;
    }
    require(overwriteRefused, "existing SER is not overwritten and error omits directory");

    std::filesystem::resize_file(path, 178U + 24U + 5U);
    {
        std::fstream damaged(path, std::ios::binary | std::ios::in | std::ios::out);
        damaged.seekp(38, std::ios::beg);
        const std::array<char, 4> zeroFrameCount{};
        damaged.write(zeroFrameCount.data(), zeroFrameCount.size());
    }
    const auto incomplete = planetcapture::inspectSerFile(path);
    require(incomplete.validHeader && !incomplete.finalized, "incomplete SER detection");
    require(incomplete.recoverableFrames == 2, "recoverable SER frame count");
    require(incomplete.trailingPartialBytes == 5, "partial SER tail detection");
    const auto repair = planetcapture::repairIncompleteSerFile(path);
    require(repair.repaired && repair.recoveredFrames == 2, "incomplete SER repair");
    require(std::filesystem::file_size(path) == 178U + 24U, "repaired SER file size");
    const auto repaired = planetcapture::inspectSerFile(path);
    require(repaired.finalized && !repaired.hasTimestampTrailer,
            "repaired SER is valid without timestamp trailer");
    std::filesystem::remove(path, removeError);
}

void testStoragePreflight()
{
    const auto target = std::filesystem::temp_directory_path() /
                        "planetcapture-storage-check.ser";
    const auto available = planetcapture::inspectCaptureTarget(target, 1, 0, 1.0);
    require(available.ready, "temporary capture target should have one free byte");
    require(available.availableBytes > 0, "capture target free-space query");

    const auto impossible = planetcapture::inspectCaptureTarget(
        target, std::numeric_limits<std::uint64_t>::max(),
        std::numeric_limits<std::uint64_t>::max(), 60.0);
    require(!impossible.ready, "overflow-safe insufficient-space result");
    require(planetcapture::estimateBufferSeconds(4, 1024, 20.0) == 0.2,
            "buffer headroom estimate");
}

void testLogging()
{
    const auto path = std::filesystem::temp_directory_path() /
                      "planetcapture_logging_test.log";
    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    for (int index = 1; index <= 2; ++index) {
        auto rotated = path;
        rotated += "." + std::to_string(index);
        std::filesystem::remove(rotated, removeError);
    }
    planetcapture::Logger::instance().setFile(path, 160, 2);
    planetcapture::Logger::instance().write(
        planetcapture::LogLevel::Info, "test", "bounded diagnostic message");

    for (int index = 0; index < 5; ++index) {
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Info, "rotation",
            "rotating log record " + std::to_string(index) +
                " with enough content to cross the configured size threshold");
    }
    planetcapture::Logger::instance().flush();

    std::ifstream input(path);
    const std::string content{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    require(content.find(" INFO [rotation] [tid=") != std::string::npos,
            "structured logger output includes component and thread id");
    require(content.find("rotating log record 4") != std::string::npos,
            "latest log record remains in active file");
    auto rotated = path;
    rotated += ".1";
    require(std::filesystem::exists(rotated), "logger rotates bounded files");
    const auto snapshot = planetcapture::Logger::instance().snapshot(4'096);
    require(snapshot.find("rotating log record 4") != std::string::npos,
            "logger snapshot contains recent records");
    require(planetcapture::Logger::instance().filePath() == path,
            "logger reports its active path");
    std::filesystem::remove(path, removeError);
    for (int index = 1; index <= 2; ++index) {
        auto rotatedFile = path;
        rotatedFile += "." + std::to_string(index);
        std::filesystem::remove(rotatedFile, removeError);
    }
}

void testPeripheralSimulators()
{
    planetcapture::SimulatorFilterWheel wheel;
    wheel.connect();
    wheel.moveTo(3);
    require(wheel.currentSlot() == 3, "simulator filter slot");
    require(wheel.filters().at(3) == "B", "simulator filter name");
    wheel.disconnect();

    planetcapture::SimulatorFocuser focuser;
    focuser.connect();
    focuser.moveTo(12'345);
    require(focuser.position() == 12'345, "simulator focuser position");
    focuser.disconnect();

    planetcapture::SimulatorMount mount;
    mount.connect();
    mount.pulseGuide(planetcapture::GuideDirection::East, 100);
    mount.pulseGuide(planetcapture::GuideDirection::North, 200);
    require(std::abs(mount.rightAscensionOffsetArcseconds() - 1.5) < 0.001,
            "simulator mount RA guide pulse");
    require(std::abs(mount.declinationOffsetArcseconds() - 3.0) < 0.001,
            "simulator mount Dec guide pulse");
    mount.disconnect();
}

void testGuidingController()
{
    using namespace std::chrono;
    using planetcapture::GuideDriftPath;
    using planetcapture::GuideDriftPattern;
    const GuideDriftPath::Clock::time_point start{};
    for (const auto pattern : {GuideDriftPattern::Horizontal, GuideDriftPattern::Vertical,
                               GuideDriftPattern::Diamond, GuideDriftPattern::Circle}) {
        GuideDriftPath path;
        path.start(pattern, 4., 2., 10., 10.);
        path.advance(start, 5.);
        require(path.offset() == std::pair{0.,0.}, "drift starts exactly at the lock");
        path.advance(start + seconds(1), 5.);
        require(path.offset() == (pattern == GuideDriftPattern::Vertical ? std::pair{0.,2.} : std::pair{2.,0.}),
                "drift distance and speed are measured in guide pixels");
        path.advance(start + seconds(2), 5.);
        const auto rim = path.offset();
        auto t = start + seconds(2);
        const auto lap = duration_cast<nanoseconds>(duration<double>(path.periodSeconds()));
        auto prev = rim;
        for (int i=1; i<=240; ++i) {
            path.advance(t + lap*i/240, 5.);
            const auto [x,y] = path.offset();
            require(std::hypot(x,y) <= 4.000001 && std::hypot(x-prev.first,y-prev.second) <=
                2. * path.periodSeconds()/240 + 1e-6, "drift is bounded and speed limited");
            prev = {x,y};
        }
        require(std::hypot(prev.first-rim.first, prev.second-rim.second) < 1e-6, "drift closes after one period");
        path.pause();
        path.advance(t + hours(2), 5.);
        path.advance(t + hours(3), 5.);
        require(path.offset() == prev, "lost stars and missing frames cannot advance drift");
    }
    GuideDriftPath edge;
    edge.start(GuideDriftPattern::Horizontal, 12., 1., 3., 0.);
    require(edge.radius() == 3., "horizontal drift uses horizontal clearance only");
    edge.start(GuideDriftPattern::Circle, 12., 1., 3., 0.);
    require(edge.radius() == 0., "circular drift respects vertical edge");
    // Follow a complete circle with a pulse-driven model mount and the real deadband.
    GuideDriftPath circle;
    circle.start(GuideDriftPattern::Circle, 3., 0.2, 10., 10.);
    planetcapture::GuidingController tracking({0.8, 0.8, 0.3, 100., 300});
    double x{}, y{}, minX{}, maxX{}, minY{}, maxY{};
    for (int i=0; i<1200; ++i) {
        circle.advance(start + milliseconds(i*100), 2.);
        const auto [tx, ty] = circle.offset();
        const auto pulse = tracking.compute({x, y, tx, ty, true});
        x += (pulse.rightAscension.direction == planetcapture::GuideDirection::East ? 1. : -1.) *
             pulse.rightAscension.pulseMilliseconds / 100.;
        y += (pulse.declination.direction == planetcapture::GuideDirection::North ? 1. : -1.) *
             pulse.declination.pulseMilliseconds / 100.;
        require(std::hypot(tx-x, ty-y) < 0.55, "guide pulses follow the drifting lock");
        minX = std::min(x,minX); maxX = std::max(x,maxX);
        minY = std::min(y,minY); maxY = std::max(y,maxY);
    }
    require(maxX-minX > 5. && maxY-minY > 5., "measured image position covers both axes");
    planetcapture::GuidingController controller({0.5, 1.0, 0.5, 100.0, 300});
    const auto confirmation = controller.compute({12.0, 7.0, 10.0, 10.0, true});
    require(confirmation.valid, "valid guide measurement");
    require(confirmation.rightAscension.direction == planetcapture::GuideDirection::West,
            "positive X error corrects west");
    require(confirmation.declination.direction == planetcapture::GuideDirection::North,
            "negative Y error corrects north");
    require(confirmation.rightAscension.pulseMilliseconds == 0 &&
                confirmation.declination.pulseMilliseconds == 0 &&
                confirmation.rightAscension.waitingForConfirmation &&
                confirmation.declination.waitingForConfirmation,
            "first threshold excursion is confirmed before a pulse");
    const auto correction = controller.compute({12.0, 7.0, 10.0, 10.0, true});
    require(correction.rightAscension.pulseMilliseconds == 84,
            "RA pulse corrects toward the hysteresis stop threshold");
    require(correction.declination.pulseMilliseconds == 268,
            "declination pulse uses the same bounded hysteresis rule");
    const auto hysteresis = controller.compute({10.4, 9.6, 10.0, 10.0, true});
    require(hysteresis.rightAscension.pulseMilliseconds > 0 &&
                hysteresis.declination.pulseMilliseconds > 0,
            "an active correction continues below its start threshold");
    const auto deadband = controller.compute({10.2, 9.8, 10.0, 10.0, true});
    require(deadband.rightAscension.pulseMilliseconds == 0 &&
                deadband.declination.pulseMilliseconds == 0,
            "controller stops inside the smaller hysteresis threshold");
    const auto exactThreshold = controller.compute({10.5, 9.5, 10.0, 10.0, true});
    require(exactThreshold.rightAscension.pulseMilliseconds == 0 &&
                exactThreshold.declination.pulseMilliseconds == 0,
            "exact minimum error remains inside the start deadband");
    const auto singleSpike = controller.compute({10.7, 9.3, 10.0, 10.0, true});
    require(singleSpike.rightAscension.pulseMilliseconds == 0 &&
                singleSpike.declination.pulseMilliseconds == 0,
            "single-frame seeing excursion is suppressed");
    controller.reset();
    require(!controller.compute({0, 0, 0, 0, false}).valid,
            "invalid guide measurement is ignored");
}

void testSequenceEngine()
{
    planetcapture::SequencePlan plan;
    plan.cycles = 2;
    plan.steps = {
        {planetcapture::SequenceAction::SelectFilter, "R", 1, {}, 2},
        {planetcapture::SequenceAction::Capture, "capture", 0,
         std::chrono::milliseconds(5), 1},
        {planetcapture::SequenceAction::CenterTarget, "center", 0, {}, 1},
    };
    int filterAttempts = 0;
    int captures = 0;
    int centered = 0;
    planetcapture::SequenceCallbacks callbacks;
    callbacks.selectFilter = [&](std::uint32_t slot) {
        require(slot == 1, "sequence filter slot");
        if (++filterAttempts == 1) {
            throw std::runtime_error("transient filter failure");
        }
    };
    callbacks.capture = [&](std::chrono::milliseconds duration) {
        require(duration == std::chrono::milliseconds(5), "sequence capture duration");
        ++captures;
    };
    callbacks.centerTarget = [&] { ++centered; };
    const auto result = planetcapture::SequenceEngine{}.run(plan, callbacks);
    require(result.completed && !result.cancelled, "sequence should complete after retry");
    require(result.completedSteps == 6, "sequence completed step count");
    require(captures == 2 && centered == 2, "sequence cycle callbacks");

    planetcapture::SequencePlan advancedPlan;
    advancedPlan.steps = {
        {planetcapture::SequenceAction::CaptureFrames, "frames", 120},
        {planetcapture::SequenceAction::CaptureMegabytes, "size", 256},
        {planetcapture::SequenceAction::SetExposure, "exposure", 5000},
        {planetcapture::SequenceAction::Dither, "dither", 1750},
    };
    std::uint64_t requestedFrames{};
    std::uint64_t requestedMegabytes{};
    std::int64_t requestedExposure{};
    double requestedDither{};
    callbacks.captureFrames = [&](std::uint64_t value) { requestedFrames = value; };
    callbacks.captureMegabytes = [&](std::uint64_t value) { requestedMegabytes = value; };
    callbacks.configureCamera = [&](const planetcapture::SequenceStep& step) {
        requestedExposure = step.value;
    };
    callbacks.dither = [&](double value) { requestedDither = value; };
    const auto advancedResult = planetcapture::SequenceEngine{}.run(
        advancedPlan, callbacks);
    require(advancedResult.completed && advancedResult.completedSteps == 4,
            "advanced sequence callbacks complete");
    require(requestedFrames == 120 && requestedMegabytes == 256 &&
                requestedExposure == 5000 &&
                std::abs(requestedDither - 1.75) < 0.001,
            "advanced sequence callback values");

    std::stop_source cancelled;
    cancelled.request_stop();
    const auto cancelledResult = planetcapture::SequenceEngine{}.run(
        plan, callbacks, cancelled.get_token());
    require(cancelledResult.cancelled && !cancelledResult.completed,
            "pre-cancelled sequence should not run");
}

void testStructuredSequence()
{
    using namespace planetcapture;
    const auto plan = parseSequenceScript(
        "CYCLES 2\nGROUP LRGB\nON_CAPTURE 2\nGAIN 99\nEND\n"
        "ON_FILTER 1\nFOCUS 77\nEND\nREPEAT 2\nFILTER 1\nCAPTURE_FRAMES 3\nEND\nEND\n"
        "UNTIL_UTC 2000-01-01T00:00:00Z\nGAIN 0\nEND\n"
        "PARALLEL Startup\nROTATE 10\nDOME_OPEN\nWAIT 10\nEND");
    std::vector<std::string> actions;
    SequenceCallbacks callbacks;
    callbacks.selectFilter = [&](auto) { actions.emplace_back("filter"); };
    callbacks.moveFocuser = [&](auto) { actions.emplace_back("focus"); };
    callbacks.captureFrames = [&](auto) { actions.emplace_back("capture"); };
    callbacks.configureCamera = [&](const auto& step) { actions.emplace_back(std::to_string(step.value)); };
    std::atomic<int> accessoryCalls{};
    callbacks.controlAccessory = [&](const auto&) { ++accessoryCalls; };
    const auto result = SequenceEngine{}.run(plan,callbacks);
    std::vector<std::string> expected{"filter","focus","capture","filter","focus","capture","99"};
    auto both=expected;
    both.insert(both.end(),expected.begin(),expected.end());
    require(result.completed && actions==both && accessoryCalls==4, "nested scopes, trigger cadence and parallel completion");

    std::stop_source stop;
    int count=0;
    callbacks.wait=[&](auto) { if (++count==3) stop.request_stop(); };
    const auto timed=parseSequenceScript("UNTIL_UTC 2099-01-01T00:00:00Z\nWAIT 1\nEND");
    require(SequenceEngine{}.run(timed,callbacks,stop.get_token()).cancelled && count==3,"cancel active time loop");
    for (const auto* bad : {"REPEAT 0\nWAIT 1\nEND","GROUP A\nWAIT 1","END","ROTATE 360",
             "UNTIL_UTC 2025-02-31T00:00:00Z\nWAIT 1\nEND","PARALLEL\nCOVER_OPEN\nFLAT_ON 1\nEND",
             "PARALLEL\nCAPTURE_FRAMES 10\nEND","GROUP A\nEND"})
        requireThrows([&] { static_cast<void>(parseSequenceScript(bad)); }, "invalid structure or device arguments");
}

void testSequenceScript()
{
    const auto plan = planetcapture::parseSequenceScript(R"(
        # RGB example
        CYCLES 2
        FILTER 1
        CAPTURE 5000
        CENTER
        WAIT 250
        FOCUS 12000
    )");
    require(plan.cycles == 2 && plan.steps.size() == 5, "sequence script shape");
    require(plan.steps[0].action == planetcapture::SequenceAction::SelectFilter &&
            plan.steps[0].value == 1, "sequence script filter command");
    require(plan.steps[1].duration == std::chrono::milliseconds(5000),
            "sequence script capture duration");
    requireThrows([] { static_cast<void>(planetcapture::parseSequenceScript("BOGUS 1")); },
                  "unknown script command should fail");
    requireThrows([] { static_cast<void>(planetcapture::parseSequenceScript("CENTER extra")); },
                  "center command should reject trailing text");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("FILTER 4294967296"));
    }, "filter slot overflow should fail");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("CAPTURE 86400001"));
    }, "excessive capture duration should fail");

    const auto advanced = planetcapture::parseSequenceScript(R"(
        CYCLES 3
        RETRIES 3
        EXPOSURE_US 7500
        GAIN 220
        FPS 123.5
        BINNING 2
        ROI 16 24 640 480
        CAPTURE_FRAMES 2500
        MAX_ROI
        CAPTURE_MB 512
        DITHER 1.5
        WAIT_GUIDING 45000
        WAIT_ALTITUDE 30.5 60000
        WAIT_TIME 2026-09-05T21:30:00Z
        WAIT_DEVICE Focuser IsMoving false 30000
        IF_SAFE 10000
        CAPTURE_SECONDS 8
    )");
    require(advanced.cycles == 3 && advanced.steps.size() == 15,
            "advanced script shape");
    require(advanced.steps[0].action == planetcapture::SequenceAction::SetExposure &&
            advanced.steps[0].value == 7500 && advanced.steps[0].maximumAttempts == 3,
            "script exposure and retry policy");
    require(advanced.steps[2].action == planetcapture::SequenceAction::SetFrameRate &&
            advanced.steps[2].value == 123500,
            "script decimal frame rate");
    require(advanced.steps[4].action == planetcapture::SequenceAction::SetRoi &&
            advanced.steps[4].arguments[0] == 16 &&
            advanced.steps[4].arguments[3] == 480,
            "script ROI arguments");
    require(advanced.steps[5].action == planetcapture::SequenceAction::CaptureFrames &&
            advanced.steps[5].value == 2500,
            "script frame-limited capture");
    require(advanced.steps[7].action == planetcapture::SequenceAction::CaptureMegabytes &&
            advanced.steps[7].value == 512,
            "script size-limited capture");
    require(advanced.steps[8].action == planetcapture::SequenceAction::Dither &&
            advanced.steps[8].value == 1500,
            "script subpixel dither amount");
    require(advanced.steps[9].action == planetcapture::SequenceAction::WaitGuiding &&
            advanced.steps[9].duration == std::chrono::seconds(45),
            "script guiding wait");
    require(advanced.steps[10].action == planetcapture::SequenceAction::WaitAltitude &&
            advanced.steps[10].value == 30500,
            "script altitude wait");
    require(advanced.steps[11].textArguments[0] == "2026-09-05T21:30:00Z",
            "script UTC wait");
    require(advanced.steps[12].textArguments[0] == "Focuser" &&
            advanced.steps[12].textArguments[2] == "false",
            "script device wait");
    require(advanced.steps[13].action == planetcapture::SequenceAction::RequireSafe,
            "script safety gate");
    require(advanced.steps[14].duration == std::chrono::seconds(8),
            "script seconds capture");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("ROI 0 0 640"));
    }, "incomplete ROI should fail");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("RETRIES 11\nCAPTURE 1"));
    }, "excessive retry count should fail");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("DITHER nan"));
    }, "non-finite dither should fail");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript(
            "WAIT_DEVICE Focuser IsMoving false"));
    }, "incomplete device wait should fail");
    const auto mountPlan = planetcapture::parseSequenceScript(R"(
        UNPARK
        TARGET M42
        SLEW 5.588139 -5.391111
        TRACK_RATE SIDEREAL
        TRACKING ON
        WAIT_SECONDS 2
        ABORT_SLEW
        PARK
    )");
    require(mountPlan.steps.size() == 8,
            "mount sequence command count");
    require(mountPlan.steps[0].action == planetcapture::SequenceAction::UnparkMount &&
                mountPlan.steps[1].action == planetcapture::SequenceAction::SlewTarget &&
                mountPlan.steps[1].textArguments[0] == "M42",
            "mount catalog sequence parsing");
    require(mountPlan.steps[2].action == planetcapture::SequenceAction::SlewCoordinates &&
                mountPlan.steps[2].arguments[0] == 5'588'139 &&
                mountPlan.steps[2].arguments[1] == -5'391'111,
            "mount coordinate sequence parsing");
    require(mountPlan.steps[5].duration == std::chrono::seconds(2) &&
                mountPlan.steps[7].action == planetcapture::SequenceAction::ParkMount,
            "mount wait and park sequence parsing");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("SLEW 24 0"));
    }, "out of range slew should fail");
    requireThrows([] {
        static_cast<void>(planetcapture::parseSequenceScript("TRACK_RATE FAST"));
    }, "unknown tracking rate should fail");
    const auto resume = planetcapture::normalizeSequenceResumePoint(advanced, 17, 2);
    require(resume.cycle == 1 && resume.step == 2 && resume.capturePart == 2,
            "sequence resume normalization");
    requireThrows([&] {
        static_cast<void>(planetcapture::normalizeSequenceResumePoint(advanced, 46));
    }, "resume beyond plan should fail");
}

planetcapture::Frame makeMonoFrame(
    std::uint32_t width,
    std::uint32_t height,
    std::uint8_t value)
{
    planetcapture::Frame frame;
    frame.descriptor.width = width;
    frame.descriptor.height = height;
    frame.descriptor.strideBytes = width;
    frame.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    frame.data = std::make_shared<std::vector<std::byte>>(
        static_cast<std::size_t>(width) * height, static_cast<std::byte>(value));
    return frame;
}

void testCalibrationPipeline()
{
    auto dark = makeMonoFrame(3, 3, 10);
    auto flat = makeMonoFrame(3, 3, 110);
    auto source = makeMonoFrame(3, 3, 60);
    (*source.data)[4] = std::byte{200};

    planetcapture::CalibrationPipeline calibration;
    calibration.setDarkReference(dark);
    calibration.setFlatReference(flat);
    calibration.setBadPixels({{1, 1}});
    require(calibration.compatible(source), "calibration geometry compatibility");
    const auto corrected = calibration.apply(source);
    require(static_cast<std::uint8_t>((*corrected.data)[0]) == 50,
            "dark and flat correction");
    require(static_cast<std::uint8_t>((*corrected.data)[4]) == 50,
            "bad pixel interpolation");
    auto hotDark = makeMonoFrame(5, 5, 10);
    (*hotDark.data)[12] = std::byte{220};
    const auto hotPixels = planetcapture::detectHotPixels(hotDark, 8.0, 100);
    require(hotPixels.size() == 1 && hotPixels.front().first == 2 &&
                hotPixels.front().second == 2,
            "robust hot-pixel detection from dark frame");
    requireThrows([&] {
        static_cast<void>(planetcapture::detectHotPixels(hotDark, 1.0, 100));
    }, "hot-pixel detector rejects unsafe sigma threshold");
}

void testLiveStack()
{
    auto first = makeMonoFrame(2, 2, 10);
    auto second = makeMonoFrame(2, 2, 30);
    planetcapture::LiveStackAccumulator stack;
    stack.add(first);
    stack.add(second);
    require(stack.frameCount() == 2, "live stack frame count");
    const auto average = stack.averageFrame();
    for (const auto value : *average.data) {
        require(static_cast<std::uint8_t>(value) == 20, "live stack average value");
    }
    stack.reset();
    require(stack.empty(), "live stack reset");

    planetcapture::LiveStackSettings rejection;
    rejection.mode = planetcapture::LiveStackMode::SigmaClipped;
    rejection.rejectionSigma = 4.0;
    rejection.warmupFrames = 5;
    stack.setSettings(rejection);
    for (int index = 0; index < 5; ++index) stack.add(makeMonoFrame(2, 2, 10));
    auto hotPixel = makeMonoFrame(2, 2, 10);
    (*hotPixel.data)[0] = std::byte{255};
    stack.add(hotPixel);
    require(static_cast<std::uint8_t>((*stack.averageFrame().data)[0]) == 10,
            "sigma-clipped stack rejects a hot pixel");
    require(stack.statistics().rejectedSamples == 1,
            "sigma-clipped stack reports rejected samples");
    requireThrows([&] {
        auto invalid = rejection;
        invalid.warmupFrames = 1;
        stack.setSettings(invalid);
    }, "live stack rejects invalid clipping settings");
    stack.reset();

    rejection.mode = planetcapture::LiveStackMode::Mean;
    rejection.normalizeFrameBrightness = true;
    rejection.maximumNormalizationFactor = 3.0;
    stack.setSettings(rejection);
    stack.add(makeMonoFrame(2, 2, 10));
    stack.add(makeMonoFrame(2, 2, 20));
    require(static_cast<std::uint8_t>((*stack.averageFrame().data)[0]) == 10 &&
                std::abs(stack.statistics().latestNormalizationFactor - 0.5) < 0.001,
            "brightness-normalized stack follows its first frame");
    stack.reset();

    auto truncated = makeMonoFrame(2, 2, 10);
    truncated.descriptor.strideBytes = 1;
    requireThrows([&] { stack.add(truncated); },
                  "live stack should reject a short row stride");
}

void testMosaicPlanner()
{
    const auto tiles = planetcapture::planMosaic(2.0, 1.8, 1.0, 1.0, 0.2);
    require(tiles.size() == 6, "mosaic tile count");
    require(tiles[0].row == 0 && tiles[0].column == 0, "mosaic starts left to right");
    require(tiles[3].row == 1 && tiles[3].column == 2, "mosaic snakes on odd rows");
    require(std::abs(tiles[1].centerX - tiles[0].centerX - 0.8) < 0.001,
            "mosaic overlap spacing");

    const auto disc = planetcapture::planEllipticalMosaic(
        0.55, 0.55, 0.0711, 0.0533, 0.25);
    const auto boundingRectangle = planetcapture::planMosaic(
        0.55, 0.55, 0.0711, 0.0533, 0.25);
    require(!disc.empty() && disc.size() < boundingRectangle.size(),
            "elliptical mosaic removes empty bounding-box corners");
    for (const auto& tile : disc) {
        const double nearestX = std::max(
            0.0, std::abs(tile.centerX - 0.275) - 0.0711 * 0.5);
        const double nearestY = std::max(
            0.0, std::abs(tile.centerY - 0.275) - 0.0533 * 0.5);
        require(nearestX * nearestX / (0.275 * 0.275) +
                    nearestY * nearestY / (0.275 * 0.275) <= 1.0 + 1.0e-12,
                "elliptical mosaic keeps every footprint that reaches the disc");
        require(tile.centerX >= 0.0711 * 0.42 - 1.0e-9 &&
                    tile.centerX <= 0.55 - 0.0711 * 0.42 + 1.0e-9 &&
                    tile.centerY >= 0.0533 * 0.42 - 1.0e-9 &&
                    tile.centerY <= 0.55 - 0.0533 * 0.42 + 1.0e-9,
                "elliptical mosaic pulls sparse frontier centres inward");
    }
}

void testExtensionFoundation()
{
    planetcapture::CameraDriverRegistry registry;
    require(registry.registerFactory("simulator", [] {
                return std::make_unique<planetcapture::SimulatorCameraDriver>();
            }),
            "first driver registration");
    require(!registry.registerFactory("simulator", [] {
                return std::make_unique<planetcapture::SimulatorCameraDriver>();
            }),
            "duplicate driver registration rejected");
    require(registry.contains("simulator"), "registered driver lookup");
    require(registry.driverIds() == std::vector<std::string>{"simulator"},
            "driver registry stable ordering");
    require(registry.create("simulator")->enumerate().size() == 1,
            "driver registry factory creation");

    const auto timestamp = planetcapture::SystemTimeSource{}.now();
    require(timestamp.source == "System clock", "time source identity");
    require(timestamp.estimatedUncertainty > std::chrono::nanoseconds::zero(),
            "time source uncertainty is explicit");

    const planetcapture::PlanetCaptureError error(
        planetcapture::ErrorCode::StreamTimeout, "timeout", true);
    require(error.code() == planetcapture::ErrorCode::StreamTimeout && error.recoverable(),
            "structured recoverable error");
}

void testDeviceActionStateMachine()
{
    using namespace std::chrono_literals;
    using Machine = planetcapture::DeviceActionStateMachine;
    Machine machine;
    const auto start = Machine::Clock::time_point{10s};
    const auto id = machine.begin("focuser.move", 5s, start);
    require(machine.active(), "queued device action should be active");
    require(machine.markRunning(id), "device action should enter running");
    require(machine.markWaiting(id, "IsMoving=false && Position=12000"),
            "device action should enter waiting");
    const auto waiting = machine.snapshot(start + 2s);
    require(waiting.id == id &&
                waiting.phase == planetcapture::DeviceActionPhase::Waiting &&
                waiting.elapsed == 2s,
            "device action waiting snapshot");
    require(machine.complete(id, "target reached"),
            "device action should complete");
    require(!machine.active() &&
                machine.snapshot().phase ==
                    planetcapture::DeviceActionPhase::Completed,
            "completed device action should be terminal");
    require(!machine.fail(id, "late failure"),
            "late completion must not overwrite a terminal action");

    const auto timeoutId = machine.begin("dome.open", 3s, start);
    require(machine.markRunning(timeoutId), "timeout action should enter running");
    require(!machine.checkTimeout(start + 2999ms),
            "device action must not time out early");
    require(machine.checkTimeout(start + 3s) &&
                machine.snapshot(start + 3s).phase ==
                    planetcapture::DeviceActionPhase::TimedOut,
            "device action timeout transition");

    const auto cancelId = machine.begin("cover.close", 30s, start);
    require(machine.cancel(cancelId) && !machine.active(),
            "device action cancellation");
    requireThrows([&] { static_cast<void>(machine.begin("", 1s, start)); },
                  "empty device action name should fail");
    const auto activeId = machine.begin("mount.park", 30s, start);
    requireThrows([&] { static_cast<void>(machine.begin("mount.unpark", 30s, start)); },
                  "parallel action on one device should fail");
    require(machine.fail(activeId, "driver failure"),
            "active device action should fail");
}

void testSafetyInterlock()
{
    using planetcapture::MeridianFlipMismatch;
    require(planetcapture::evaluateMeridianFlipMismatch(12.5, 12.0, 1) ==
                MeridianFlipMismatch::None &&
            planetcapture::evaluateMeridianFlipMismatch(11.5, 12.0, 0) ==
                MeridianFlipMismatch::None,
            "meridian pointing state matches the expected side of transit");
    require(planetcapture::evaluateMeridianFlipMismatch(11.5, 12.0, 1) ==
                MeridianFlipMismatch::PastMeridianUnflipped &&
            planetcapture::evaluateMeridianFlipMismatch(12.5, 12.0, 0) ==
                MeridianFlipMismatch::BeforeMeridianAlreadyFlipped,
            "meridian mismatch detects late and premature flips");
    require(planetcapture::evaluateMeridianFlipMismatch(23.9, 0.2, 1) ==
                MeridianFlipMismatch::PastMeridianUnflipped &&
            planetcapture::evaluateMeridianFlipMismatch(12.0, 12.02, 0) ==
                MeridianFlipMismatch::None &&
            planetcapture::evaluateMeridianFlipMismatch(12.0, 12.0, -1) ==
                MeridianFlipMismatch::Unavailable,
            "meridian mismatch handles sidereal wrap, transit dead band and unavailable state");

    planetcapture::SafetyInterlock interlock;
    interlock.observe({"weather", planetcapture::SafetyLevel::Safe, "dry"});
    require(interlock.snapshot().level == planetcapture::SafetyLevel::Safe,
            "safe observation");
    interlock.observe({"rain", planetcapture::SafetyLevel::Emergency, "rain detected"});
    const auto emergency = interlock.snapshot();
    require(emergency.latched &&
                emergency.level == planetcapture::SafetyLevel::Emergency &&
                emergency.requiredActions.size() == 5,
            "unsafe state should latch full shutdown plan");
    interlock.observe({"rain", planetcapture::SafetyLevel::Safe, "dry again"});
    require(interlock.snapshot().latched,
            "safe sample must not silently clear a safety latch");
    require(interlock.acknowledgeAndReset() && !interlock.snapshot().latched,
            "operator acknowledgement clears latch only when every source is safe");
}

void testObservationScheduler()
{
    using namespace std::chrono_literals;
    const auto now = std::chrono::system_clock::time_point{1000s};
    planetcapture::ObservationConstraints constraints;
    constraints.earliestUtc = now;
    constraints.latestUtc = now + 2h;
    constraints.minimumTargetAltitude = 30.0;
    constraints.maximumSunAltitude = -6.0;
    constraints.maximumMoonAltitude = 20.0;
    constraints.minimumMinutesToMeridianFlip = 20.0;
    constraints.requireManualConfirmation = true;
    planetcapture::ObservationSample sample{
        now + 1h, 45.0, -12.0, 10.0, 60.0, false};
    require(planetcapture::evaluateObservationWindow(constraints, sample).decision ==
                planetcapture::ScheduleDecision::NeedsConfirmation,
            "scheduler manual confirmation gate");
    sample.manuallyConfirmed = true;
    require(planetcapture::evaluateObservationWindow(constraints, sample).decision ==
                planetcapture::ScheduleDecision::Ready,
            "scheduler ready window");
    sample.sunAltitude = 1.0;
    require(planetcapture::evaluateObservationWindow(constraints, sample).decision ==
                planetcapture::ScheduleDecision::Waiting,
            "scheduler sun altitude gate");
}

void testAutofocusAndPowerTelemetry()
{
    std::vector<planetcapture::FocusSample> samples;
    for (int position = 800; position <= 1200; position += 100) {
        const double delta = static_cast<double>(position - 1000);
        samples.push_back({position, 100.0 - delta * delta / 1000.0});
    }
    const auto focus = planetcapture::solveAutofocus(samples);
    require(focus.valid && focus.bestPosition == 1000 && focus.confidence > 0.99,
            "autofocus quadratic optimum");
    require(std::abs(focus.curveA + 0.001) < 1.0e-9 &&
                std::abs(focus.curveA * 1'000.0 * 1'000.0 +
                         focus.curveB * 1'000.0 + focus.curveC - 100.0) < 1.0e-6,
            "autofocus exposes the fitted curve used by the UI");
    std::vector<planetcapture::FocusSample> hyperbolic;
    for (int position = 700; position <= 1300; position += 100) {
        hyperbolic.push_back({position,
            20.0 + 0.025 * std::hypot(
                static_cast<double>(position - 1'000), 80.0)});
    }
    const auto hyperbolicFocus = planetcapture::solveAutofocus(
        hyperbolic, planetcapture::FocusMetricGoal::Minimize);
    require(hyperbolicFocus.valid &&
                hyperbolicFocus.model == planetcapture::FocusCurveModel::Hyperbola &&
                std::abs(hyperbolicFocus.bestPosition - 1'000) <= 2,
            "star-width measurements select a bracketed hyperbolic fit");
    require(planetcapture::compensatedFocusPosition(1000, 10.0, 15.0, -4.0, 7) == 987,
            "temperature and filter focus compensation");

    const auto exerciseAdaptiveScan = [](int start, int optimum,
                                          planetcapture::FocusMetricGoal goal) {
        std::vector<planetcapture::FocusSample> readings;
        planetcapture::AdaptiveFocusDecision decision;
        for (int count = 0; count < 25; ++count) {
            decision = planetcapture::planAdaptiveFocus(
                readings, start, 40, goal, 2'000);
            if (decision.finished) break;
            const double distance = static_cast<double>(decision.nextPosition - optimum);
            const double value = 100.0 - distance * distance / 1'000.0;
            readings.push_back({decision.nextPosition,
                goal == planetcapture::FocusMetricGoal::Maximize ? value : -value});
        }
        require(decision.finished && decision.success &&
                    std::abs(decision.fit.bestPosition - optimum) <= 1 &&
                    readings.size() >= 5 && readings.size() < 25,
                "adaptive scan brackets the optimum from either direction");
    };
    exerciseAdaptiveScan(800, 1'000, planetcapture::FocusMetricGoal::Maximize);
    exerciseAdaptiveScan(1'200, 1'000, planetcapture::FocusMetricGoal::Maximize);
    exerciseAdaptiveScan(1'100, 1'000, planetcapture::FocusMetricGoal::Minimize);
    std::vector<planetcapture::FocusSample> monotonic;
    planetcapture::AdaptiveFocusDecision noPeak;
    for (int count = 0; count < 25; ++count) {
        noPeak = planetcapture::planAdaptiveFocus(
            monotonic, 1'000, 20, planetcapture::FocusMetricGoal::Maximize,
            1'500);
        if (noPeak.finished) break;
        monotonic.push_back({noPeak.nextPosition,
                             static_cast<double>(noPeak.nextPosition)});
    }
    require(noPeak.finished && !noPeak.success,
            "adaptive scan refuses an unbracketed monotonic trend");

    // Real R6.7.17 capture reports accepted five noisy points or subdivided
    // the 100-step scan down to individual motor steps. Neither is safe.
    const std::vector<planetcapture::FocusSample> premature{
        {10981, 0.0001811102}, {11081, 0.0001707378},
        {10881, 0.0001789925}, {10781, 0.0001660268},
        {11181, 0.0001629509}};
    const auto afterFive = planetcapture::planAdaptiveFocus(
        premature, 10981, 100, planetcapture::FocusMetricGoal::Maximize);
    require(!afterFive.finished && !afterFive.success &&
                (afterFive.nextPosition - 10981) % 100 == 0,
            "five-point noisy report cannot trigger autofocus success");
    const std::vector<planetcapture::FocusSample> priorMicrosteps{
        {10981, 0.00018}, {11081, 0.00017}, {10881, 0.00017},
        {11031, 0.00018}};
    const auto microstepDecision = planetcapture::planAdaptiveFocus(
        priorMicrosteps, 10981, 100,
        planetcapture::FocusMetricGoal::Maximize);
    require(microstepDecision.finished && !microstepDecision.success,
            "planner refuses sub-step motor oscillations");
    std::vector<planetcapture::FocusSample> noisyFlat;
    planetcapture::AdaptiveFocusDecision flatDecision;
    for (int count = 0; count < 25; ++count) {
        flatDecision = planetcapture::planAdaptiveFocus(
            noisyFlat, 10981, 100,
            planetcapture::FocusMetricGoal::Maximize);
        if (flatDecision.finished) break;
        require((flatDecision.nextPosition - 10981) % 100 == 0,
                "adaptive scan keeps every measurement on the full-step grid");
        noisyFlat.push_back({flatDecision.nextPosition,
                             0.00018 + (count % 3 - 1) * 0.000002,
                             0.000003});
    }
    require(flatDecision.finished && !flatDecision.success,
            "flat, noisy focus data cannot yield a confident extremum");
    require(!planetcapture::focusVerificationAcceptable(
                {10981, 0.0001811102, 0.000001}, 0.0001637649,
                planetcapture::FocusMetricGoal::Maximize) &&
            !planetcapture::focusVerificationAcceptable(
                {44269, 91.3671, 0.5}, 80.3847,
                planetcapture::FocusMetricGoal::Maximize) &&
            planetcapture::focusVerificationAcceptable(
                {1000, 2.5, 0.1}, 2.55,
                planetcapture::FocusMetricGoal::Minimize),
            "final-position validation rejects degraded real focus and tuning reports");

    planetcapture::PowerTelemetryHistory history(2);
    history.append({{}, {{"camera", 12.0, 1.5, true}, {"heater", 12.0, 0.5, true}},
                    8.0, 6.5});
    const auto power = history.latestSummary();
    require(std::abs(power.totalWatts - 24.0) < 0.001 && power.dewRisk &&
                std::abs(power.dewMargin - 1.5) < 0.001,
            "power and dew-risk summary");
}

void testCelestialAndLunarOrientation()
{
    require(std::abs(planetcapture::celestialPolePositionAngleDegrees(
                0.0, 0.0, 90.0, 0.0) - 90.0) < 1.0e-9,
            "celestial pole position angle");

    constexpr std::uint32_t size = 400;
    constexpr double center = 200.0;
    constexpr double radius = 160.0;
    constexpr double expectedAngle = 34.0;
    constexpr bool expectedMirror = true;
    auto frame = makeMonoFrame(size, size, 5);
    auto* pixels = reinterpret_cast<std::uint8_t*>(frame.data->data());
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            if (std::hypot(static_cast<double>(x) - center,
                           static_cast<double>(y) - center) <= radius) {
                pixels[static_cast<std::size_t>(y) * size + x] =
                    static_cast<std::uint8_t>(174 + ((x * 7U + y * 11U) % 9U));
            }
        }
    }
    struct Landmark { double longitude; double latitude; bool bright; };
    const std::array<Landmark, 12> landmarks{{
        {-15.0, 32.8, false}, {17.5, 28.0, false},
        {31.4, 8.5, false}, {59.1, 17.0, false},
        {50.0, -7.8, false}, {35.0, -15.0, false},
        {-15.0, -21.0, false}, {-39.0, -24.0, false},
        {-45.0, 18.0, false}, {-68.0, -5.0, false},
        {-11.22, -43.31, true}, {-47.4, 23.7, true},
    }};
    const double radians = expectedAngle * std::numbers::pi / 180.0;
    for (const auto& landmark : landmarks) {
        const double longitude = landmark.longitude * std::numbers::pi / 180.0;
        const double latitude = landmark.latitude * std::numbers::pi / 180.0;
        double px = std::cos(latitude) * std::sin(longitude);
        const double py = -std::sin(latitude);
        if (expectedMirror) px = -px;
        const double rotatedX = px * std::cos(radians) - py * std::sin(radians);
        const double rotatedY = px * std::sin(radians) + py * std::cos(radians);
        const int featureX = static_cast<int>(std::lround(center + rotatedX * radius));
        const int featureY = static_cast<int>(std::lround(center + rotatedY * radius));
        for (int dy = -7; dy <= 7; ++dy) {
            for (int dx = -7; dx <= 7; ++dx) {
                if (dx * dx + dy * dy > 49) continue;
                const int x = featureX + dx;
                const int y = featureY + dy;
                if (x >= 0 && y >= 0 && x < static_cast<int>(size) &&
                    y < static_cast<int>(size)) {
                    pixels[static_cast<std::size_t>(y) * size +
                           static_cast<std::size_t>(x)] =
                        landmark.bright ? 245U : 65U;
                }
            }
        }
    }
    const auto orientation = planetcapture::estimateLunarOrientation(
        frame, center, center, radius, expectedMirror);
    require(orientation.valid && orientation.mirrored == expectedMirror &&
                std::abs(std::remainder(
                    orientation.northClockwiseDegrees - expectedAngle, 360.0)) < 2.0,
            "lunar landmark orientation and mirror estimate");

    constexpr std::uint32_t partialSize = 260;
    constexpr int cropLeft = 80;
    constexpr int cropTop = 70;
    auto partial = makeMonoFrame(partialSize, partialSize, 5);
    auto* partialPixels = reinterpret_cast<std::uint8_t*>(partial.data->data());
    for (std::uint32_t y = 0; y < partialSize; ++y) {
        for (std::uint32_t x = 0; x < partialSize; ++x) {
            partialPixels[static_cast<std::size_t>(y) * partialSize + x] =
                pixels[static_cast<std::size_t>(y + cropTop) * size +
                       static_cast<std::size_t>(x + cropLeft)];
        }
    }
    const auto partialOrientation = planetcapture::estimateLunarOrientation(
        partial, center - cropLeft, center - cropTop, radius, expectedMirror);
    require(partialOrientation.partialFrame && partialOrientation.valid &&
                partialOrientation.mirrored == expectedMirror &&
                std::abs(std::remainder(
                    partialOrientation.northClockwiseDegrees - expectedAngle,
                    360.0)) < 2.5,
            "partially clipped lunar landmark orientation");
}

void testStorageBenchmarkAndCaptureProfile()
{
    const auto benchmark = planetcapture::benchmarkCaptureStorage(
        std::filesystem::temp_directory_path(), 1024U * 1024U, 640U * 480U);
    require(benchmark.completed && benchmark.bytesWritten == 1024U * 1024U &&
                benchmark.megabytesPerSecond > 0.0 &&
                benchmark.sustainableFramesPerSecond > 0.0,
            "short storage benchmark");
    planetcapture::CaptureProfile profile;
    profile.name = "Jupiter L";
    profile.target = "Jupiter";
    profile.filter = "L";
    profile.outputDirectory = std::filesystem::temp_directory_path();
    profile.limitKind = planetcapture::CaptureLimitKind::Frames;
    profile.limitValue = 3000;
    require(planetcapture::validateCaptureProfile(profile).valid,
            "capture profile schema v3 with subfolder template validation");
    profile.schemaVersion = 2;
    require(planetcapture::validateCaptureProfile(profile).valid,
            "capture profile schema v2 remains import-compatible");
    profile.schemaVersion = 1;
    require(!planetcapture::validateCaptureProfile(profile).valid,
            "capture profile rejects unsupported schema");
    profile.schemaVersion = 3;
    profile.camera.roi.width = 0;
    require(!planetcapture::validateCaptureProfile(profile).valid,
            "capture profile rejects empty ROI");
}

void testMultiCameraTimingAndDisciplinedClock()
{
    using namespace std::chrono_literals;
    const auto base = std::chrono::system_clock::time_point{100s};
    std::map<std::string, planetcapture::CameraTimingSeries> cameras{
        {"main", {base, {base + 10ms, base + 20ms, base + 30ms}}},
        {"guide", {base + 1ms, {base + 11ms, base + 21ms, base + 31ms}}},
        {"aux", {base + 2ms, {base + 12ms, base + 22ms, base + 32ms}}},
    };
    const auto timing = planetcapture::analyzeMultiCameraTiming(cameras, 3ms);
    require(timing.cameraCount == 3 && timing.comparedFrames == 3 &&
                timing.maximumStartSkew == 2ms && timing.maximumFrameSkew == 2ms &&
                timing.withinTolerance,
            "multi-camera timestamp alignment summary");

    planetcapture::DisciplinedTimeSource clock(30s);
    const auto monotonic = std::chrono::steady_clock::now();
    const auto utc = std::chrono::system_clock::now();
    clock.synchronize(utc, monotonic, 250us, "GPS PPS");
    const auto timestamp = clock.now();
    require(timestamp.externallySynchronized && timestamp.source == "GPS PPS" &&
                timestamp.estimatedUncertainty == 250us,
            "disciplined time source metadata");
    clock.clearSynchronization();
    require(!clock.now().externallySynchronized,
            "disciplined time source system-clock fallback");
}

void testNetworkDevicePolicy()
{
    using namespace std::chrono_literals;
    const auto secure = planetcapture::validateNetworkEndpoint(
        {"https", "observatory.local", 443, false});
    require(secure.valid && secure.encrypted && !secure.loopback,
            "HTTPS device endpoint validation");
    const auto local = planetcapture::validateNetworkEndpoint(
        {"http", "127.0.0.1", 11111, false});
    require(local.valid && local.loopback && !local.encrypted,
            "loopback HTTP device endpoint validation");
    require(!planetcapture::validateNetworkEndpoint(
                 {"http", "192.168.1.20", 11111, false}).valid,
            "remote HTTP requires explicit approval");
    require(planetcapture::validateNetworkEndpoint(
                {"http", "192.168.1.20", 11111, true}).valid,
            "explicitly approved LAN HTTP endpoint");
    require(!planetcapture::validateNetworkEndpoint(
                 {"https", "user@example.test/path", 443, false}).valid,
            "credentials and paths are rejected in host field");

    planetcapture::ReconnectPolicy retry;
    require(planetcapture::reconnectDelay(retry, 0) == 500ms &&
                planetcapture::reconnectDelay(retry, 3) == 4s &&
                planetcapture::reconnectDelay(retry, 20) == 30s,
            "bounded exponential reconnect backoff");
    require(planetcapture::reconnectDelay(retry, 1, 0.0) == 800ms &&
                planetcapture::reconnectDelay(retry, 1, 1.0) == 1200ms,
            "bounded reconnect jitter");
    require(planetcapture::shouldRetryNetworkFailure(retry, 0, 503, false) &&
                !planetcapture::shouldRetryNetworkFailure(retry, 0, 401, false) &&
                !planetcapture::shouldRetryNetworkFailure(
                    retry, retry.maximumAttempts, 503, true),
            "retryable network failure classification");
}

void testObservingAssistant()
{
    using namespace std::chrono_literals;
    using Clock = planetcapture::SeeingTriggerController::Clock;
    const auto start = Clock::time_point{10s};

    planetcapture::SeeingTriggerController trigger;
    trigger.configure({60.0, 3, 2, 1s});
    trigger.arm(start);
    require(trigger.sample(70.0, true, start) ==
                planetcapture::SeeingTriggerDecision::None &&
            trigger.sample(59.0, true, start + 10ms) ==
                planetcapture::SeeingTriggerDecision::None,
            "seeing trigger resets below threshold");
    require(trigger.sample(61.0, true, start + 20ms) ==
                planetcapture::SeeingTriggerDecision::None &&
            trigger.sample(62.0, true, start + 30ms) ==
                planetcapture::SeeingTriggerDecision::None &&
            trigger.sample(63.0, true, start + 40ms) ==
                planetcapture::SeeingTriggerDecision::StartCapture,
            "seeing trigger requires consecutive samples");
    require(trigger.sample(99.0, true, start + 50ms) ==
                planetcapture::SeeingTriggerDecision::None,
            "seeing trigger does not overlap capture");
    require(!trigger.captureFinished(start + 100ms),
            "first seeing capture keeps plan armed");
    require(trigger.snapshot(start + 200ms).cooldownRemaining >= 899ms &&
            trigger.sample(99.0, true, start + 500ms) ==
                planetcapture::SeeingTriggerDecision::None,
            "seeing trigger enforces cooldown");
    require(trigger.sample(70.0, true, start + 1'101ms) ==
                planetcapture::SeeingTriggerDecision::None &&
            trigger.sample(70.0, true, start + 1'102ms) ==
                planetcapture::SeeingTriggerDecision::None &&
            trigger.sample(70.0, true, start + 1'103ms) ==
                planetcapture::SeeingTriggerDecision::StartCapture,
            "seeing trigger starts next capture after cooldown");
    require(trigger.captureFinished(start + 1'200ms) &&
                !trigger.snapshot(start + 1'200ms).armed,
            "seeing trigger stops at maximum capture count");
    requireThrows(
        [&] { trigger.configure({101.0, 1, 1, 0ms}); },
        "seeing trigger rejects invalid threshold");

    const auto sampling = planetcapture::calculateSampling(3.75, 2'000.0, 200.0, 550.0);
    require(std::abs(sampling.imageScaleArcsecondsPerPixel - 0.3867) < 0.001 &&
                std::abs(sampling.rayleighResolutionArcseconds - 0.692) < 0.002 &&
                std::abs(sampling.currentFocalRatio - 10.0) < 0.001 &&
                sampling.nyquistFocalRatio > 11.0 &&
                sampling.nyquistFocalRatio < 11.3,
            "planetary sampling calculation");
    requireThrows(
        [] { static_cast<void>(planetcapture::calculateSampling(0.0, 1'000.0, 100.0, 550.0)); },
        "sampling calculation rejects invalid inputs");

    planetcapture::PreviewStabilizer stabilizer;
    stabilizer.configure({0.5, 10.0, 2});
    require(stabilizer.update(100.0, 80.0, true).locked,
            "preview stabilizer locks first valid feature");
    const auto correction = stabilizer.update(106.0, 72.0, true);
    require(std::abs(correction.correctionX + 3.0) < 0.001 &&
                std::abs(correction.correctionY - 4.0) < 0.001,
            "preview stabilizer smooths inverse image motion");
    const auto limited = stabilizer.update(1'000.0, 80.0, true);
    require(std::hypot(limited.correctionX, limited.correctionY) <= 10.001,
            "preview stabilizer limits correction magnitude");
    static_cast<void>(stabilizer.update(0.0, 0.0, false));
    static_cast<void>(stabilizer.update(0.0, 0.0, false));
    require(stabilizer.snapshot().locked,
            "preview stabilizer briefly holds lock on missing samples");
    require(!stabilizer.update(0.0, 0.0, false).locked,
            "preview stabilizer releases stale lock");
    requireThrows([&] { stabilizer.configure({0.0, 10.0, 2}); },
                  "preview stabilizer rejects invalid settings");

    const std::array qualities{10.0, 20.0, 30.0, 40.0, 50.0};
    const std::array saturation{0.0, 0.01, 0.02, 0.03, 0.04};
    const auto qualitySummary = planetcapture::summarizeCaptureQuality(
        qualities, saturation);
    require(qualitySummary.sampleCount == 5 &&
                std::abs(qualitySummary.minimum - 10.0) < 0.001 &&
                std::abs(qualitySummary.mean - 30.0) < 0.001 &&
                std::abs(qualitySummary.median - 30.0) < 0.001 &&
                std::abs(qualitySummary.percentile90 - 46.0) < 0.001 &&
                std::abs(qualitySummary.maximum - 50.0) < 0.001 &&
                std::abs(qualitySummary.trendPer100Samples - 1'000.0) < 0.001 &&
                std::abs(qualitySummary.averageSaturatedFraction - 0.02) < 0.0001,
            "capture quality summary statistics");

    const auto capturePlan = planetcapture::planPlanetaryCapture(
        planetcapture::SolarSystemTarget::Jupiter, 100.0, 640U * 480U);
    require(capturePlan.conservativeDurationSeconds == 120.0 &&
                capturePlan.recommendedFrames == 12'000 &&
                std::abs(capturePlan.estimatedWriteMegabytesPerSecond - 30.72) < 0.001 &&
                capturePlan.estimatedSizeGigabytes > 3.68 &&
                capturePlan.estimatedSizeGigabytes < 3.69,
            "planetary rotation, frame count and storage planning");
    require(planetcapture::solarSystemTargetName(
                planetcapture::SolarSystemTarget::Saturn) == "Saturn",
            "planet target name mapping");
    const auto derotation = planetcapture::planPlanetaryDerotation(
        planetcapture::SolarSystemTarget::Jupiter, 600.0, 1.0);
    require(derotation.estimatedRotationDegreesPerMinute > 0.60 &&
                derotation.estimatedRotationDegreesPerMinute < 0.61 &&
                derotation.recommendedSegments >= 6 &&
                derotation.plannedRotationDegrees > 6.0,
            "Jupiter derotation planning");
    requireThrows(
        [] { static_cast<void>(planetcapture::planPlanetaryCapture(
                 planetcapture::SolarSystemTarget::Mars, 0.0, 100)); },
        "capture planner rejects zero frame rate");

    const auto healthyLink = planetcapture::assessCaptureLink(
        100.0, 640U * 480U, 8'000.0, 100.0);
    require(healthyLink.safe && healthyLink.storageMeasured &&
                std::abs(healthyLink.requestedMegabytesPerSecond - 30.72) < 0.001 &&
                std::abs(healthyLink.exposureDutyPercent - 80.0) < 0.001 &&
                healthyLink.storageHeadroomPercent > 69.0,
            "capture link reports healthy exposure and storage headroom");
    const auto exposureLimited = planetcapture::assessCaptureLink(
        200.0, 640U * 480U, 8'000.0, 100.0);
    require(!exposureLimited.safe &&
                exposureLimited.limitingFactor ==
                    planetcapture::CaptureLinkLimit::ExposureCadence &&
                std::abs(exposureLimited.sustainableFramesPerSecond - 125.0) < 0.001,
            "capture link identifies exposure cadence bottleneck");
    const auto storageLimited = planetcapture::assessCaptureLink(
        100.0, 1920U * 1080U, 2'000.0, 80.0);
    require(!storageLimited.safe &&
                storageLimited.limitingFactor ==
                    planetcapture::CaptureLinkLimit::StorageThroughput &&
                storageLimited.storageHeadroomPercent < 0.0,
            "capture link identifies storage bottleneck");

    const auto roi = planetcapture::recommendTrackingRoi(
        1920, 1080, 970.0, 530.0, 180.0, 2.0, 8, 64);
    require(roi.valid && roi.width == 360 && roi.height == 360 &&
                roi.x % 8 == 0 && roi.y % 8 == 0 && roi.marginPixels == 90.0,
            "tracking ROI is centred, aligned and padded");
    const auto edgeRoi = planetcapture::recommendTrackingRoi(
        640, 480, 20.0, 25.0, 100.0, 1.5, 8, 64);
    require(edgeRoi.valid && edgeRoi.x == 0 && edgeRoi.y == 0,
            "tracking ROI stays inside sensor near edge");

    planetcapture::TargetDriftTracker drift;
    planetcapture::TargetDriftSnapshot driftResult;
    for (int index = 0; index < 8; ++index) {
        driftResult = drift.add(index * 0.25, 100.0 + index * 0.5,
                                80.0 - index * 0.25, 200, 160, 10.0, 5.0);
    }
    require(driftResult.valid &&
                std::abs(driftResult.velocityXPixelPerSecond - 2.0) < 0.001 &&
                std::abs(driftResult.velocityYPixelPerSecond + 1.0) < 0.001 &&
                driftResult.secondsUntilEdge > 40.0 &&
                driftResult.secondsUntilEdge < 42.0,
            "target drift estimates velocity and time to frame edge");
    drift.reset();
    require(!drift.snapshot().valid && drift.snapshot().sampleCount == 0,
            "target drift reset clears history");

    const auto darkFlat = planetcapture::adviseFlatExposure(
        51.0, 0.0, 10'000.0, 50.0, 5.0, 100.0, 1'000'000.0);
    require(darkFlat.state == planetcapture::FlatExposureState::TooDark &&
                std::abs(darkFlat.measuredLevelPercent - 20.0) < 0.001 &&
                std::abs(darkFlat.recommendedExposureMicroseconds - 25'000.0) < 1.0,
            "flat wizard scales exposure toward target ADU");
    const auto readyFlat = planetcapture::adviseFlatExposure(
        127.5, 0.0, 20'000.0);
    require(readyFlat.state == planetcapture::FlatExposureState::Ready &&
                std::abs(readyFlat.recommendedExposureMicroseconds - 20'000.0) < 1.0,
            "flat wizard identifies target level");
    const auto clippedFlat = planetcapture::adviseFlatExposure(
        250.0, 0.02, 20'000.0);
    require(clippedFlat.state == planetcapture::FlatExposureState::Saturated &&
                clippedFlat.recommendedExposureMicroseconds < 11'000.0,
            "flat wizard detects saturation and reduces exposure");
}

void testFitsAndAviWriters()
{
    const auto unique = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto base = std::filesystem::temp_directory_path() /
                      ("planetcapture-formats-" + unique);
    std::vector<std::byte> mono(8U * 6U);
    for (std::size_t index = 0; index < mono.size(); ++index) {
        mono[index] = static_cast<std::byte>(index);
    }

    planetcapture::FitsSequenceWriter fits;
    fits.open(base.string() + ".fits", 8, 6, planetcapture::PixelFormat::Mono8,
              {"tester", "simulator", "test scope"});
    fits.appendFrame(mono, std::chrono::system_clock::now());
    fits.close();
    const auto fitsPath = std::filesystem::path(base.string() + "_000001.fits");
    require(std::filesystem::file_size(fitsPath) == 5760,
            "FITS file uses 2880-byte header and data blocks");
    std::ifstream fitsInput(fitsPath, std::ios::binary);
    std::array<char, 2880> fitsHeader{};
    fitsInput.read(fitsHeader.data(), static_cast<std::streamsize>(fitsHeader.size()));
    const std::string header(fitsHeader.data(), fitsHeader.size());
    require(header.starts_with("SIMPLE  =                    T") &&
                header.substr(80, 30) == "BITPIX  =                    8" &&
                header.find("EXTEND  =                    T") != std::string::npos,
            "FITS header uses standard 20-column scalar fields accepted by external solvers");

    const auto aviPath = std::filesystem::path(base.string() + ".avi");
    planetcapture::AviWriter avi;
    avi.open(aviPath, 8, 6, planetcapture::PixelFormat::Mono8, 30.0);
    avi.appendFrame(mono);
    avi.appendFrame(mono);
    avi.close();
    std::ifstream aviInput(aviPath, std::ios::binary);
    std::array<char, 12> riff{};
    aviInput.read(riff.data(), static_cast<std::streamsize>(riff.size()));
    require(std::string(riff.data(), 4) == "RIFF" &&
                std::string(riff.data() + 8, 4) == "AVI " &&
                std::filesystem::file_size(aviPath) > 1200,
            "uncompressed AVI structure");
    std::error_code ignored;
    std::filesystem::remove(fitsPath, ignored);
    std::filesystem::remove(aviPath, ignored);
}

void testScientificTools()
{
    planetcapture::Frame spectrumFrame;
    spectrumFrame.descriptor.sequence = 42;
    spectrumFrame.descriptor.width = 64;
    spectrumFrame.descriptor.height = 32;
    spectrumFrame.descriptor.strideBytes = 64;
    spectrumFrame.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    spectrumFrame.data = std::make_shared<std::vector<std::byte>>(
        64U * 32U, std::byte{10});
    for (std::uint32_t y = 13; y <= 17; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            (*spectrumFrame.data)[static_cast<std::size_t>(y) * 64U + x] =
                std::byte{20};
        }
        (*spectrumFrame.data)[static_cast<std::size_t>(y) * 64U + 20U] =
            std::byte{220};
        (*spectrumFrame.data)[static_cast<std::size_t>(y) * 64U + 45U] =
            std::byte{180};
    }
    planetcapture::SpectrumExtractionSettings spectrumSettings;
    spectrumSettings.traceCenter = 15;
    spectrumSettings.apertureWidth = 5;
    spectrumSettings.backgroundGap = 2;
    spectrumSettings.backgroundWidth = 4;
    spectrumSettings.smoothingRadius = 0;
    spectrumSettings.calibrationPixel0 = 0.0;
    spectrumSettings.calibrationWavelength0Nanometers = 400.0;
    spectrumSettings.calibrationPixel1 = 63.0;
    spectrumSettings.calibrationWavelength1Nanometers = 700.0;
    spectrumSettings.peakSigma = 2.0;
    const auto spectrum = planetcapture::extractSpectrum(
        spectrumFrame, spectrumSettings);
    require(spectrum.sequence == 42 && spectrum.intensity.size() == 64 &&
                std::abs(spectrum.intensity[0] - 10.0) < 0.001 &&
                std::abs(spectrum.intensity[20] - 210.0) < 0.001 &&
                spectrum.peaks.size() == 2 &&
                std::abs(spectrum.peaks.front().wavelengthNanometers - 495.238) < 0.01,
            "spectrum extraction, background subtraction, calibration and peaks");
    planetcapture::SpectrumAccumulator accumulator;
    const auto firstAverage = accumulator.add(spectrum);
    const auto secondAverage = accumulator.add(spectrum);
    require(accumulator.count() == 2 &&
                std::abs(firstAverage.intensity[20] - secondAverage.intensity[20]) < 0.001,
            "spectrum running average");
    requireThrows(
        [&] {
            auto invalid = spectrumSettings;
            invalid.apertureWidth = 0;
            static_cast<void>(planetcapture::extractSpectrum(spectrumFrame, invalid));
        },
        "spectrum rejects zero aperture");

    planetcapture::Frame starFrame;
    starFrame.descriptor.width = 64;
    starFrame.descriptor.height = 48;
    starFrame.descriptor.strideBytes = 64;
    starFrame.descriptor.pixelFormat = planetcapture::PixelFormat::Mono8;
    starFrame.data = std::make_shared<std::vector<std::byte>>(
        64U * 48U, std::byte{8});
    const auto addStar = [&starFrame](int centerX, int centerY, std::uint8_t peak) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const auto value = dx == 0 && dy == 0 ? peak :
                    static_cast<std::uint8_t>(80);
                (*starFrame.data)[static_cast<std::size_t>(centerY + dy) * 64U +
                                  static_cast<std::size_t>(centerX + dx)] =
                    static_cast<std::byte>(value);
            }
        }
    };
    addStar(12, 14, 250);
    addStar(48, 32, 230);
    const auto stars = planetcapture::detectPointSources(
        starFrame, {3.0, 10, 8.0});
    require(stars.size() == 2 && stars.front().integratedBrightness > 0.0 &&
                stars.front().fwhmPixels > 0.0,
            "point source detection, photometry and FWHM");

    const auto geometry = planetcapture::calculateObjectGeometry(
        100.0, 40.0, 3.75, 200.0, 640, 480);
    require(std::abs(geometry.imageScaleArcsecondsPerPixel - 0.4) < 0.001 &&
                std::abs(geometry.focalLengthMillimeters - 1'933.73) < 0.1 &&
                std::abs(geometry.focalRatio - 9.6686) < 0.01 &&
                std::abs(geometry.fieldWidthArcminutes - 4.2667) < 0.01,
            "disk outline derives image scale, focal length, focal ratio and field");

    const auto dispersion = planetcapture::calculateAtmosphericDispersion(
        30.0, 1'013.25, 15.0, 40.0, 450.0, 650.0, 0.4);
    require(dispersion.differentialRefractionArcseconds > 1.0 &&
                dispersion.differentialRefractionArcseconds < 3.0 &&
                dispersion.differentialRefractionPixels > 2.5,
            "atmospheric dispersion estimate scales to image pixels");
    requireThrows(
        [] {
            static_cast<void>(planetcapture::calculateAtmosphericDispersion(
                0.0, 1'013.25, 15.0, 40.0, 450.0, 650.0, 0.4));
        },
        "atmospheric dispersion rejects the horizon singularity");

    planetcapture::IntensityProfileSettings profileSettings;
    profileSettings.axis = planetcapture::SpectrumAxis::Horizontal;
    profileSettings.center = 15;
    profileSettings.stripWidth = 5;
    profileSettings.smoothingRadius = 0;
    const auto intensityProfile = planetcapture::extractIntensityProfile(
        spectrumFrame, profileSettings);
    require(intensityProfile.sequence == 42 &&
                intensityProfile.intensity.size() == 64 &&
                std::abs(intensityProfile.intensity[0] - 20.0) < 0.001 &&
                std::abs(intensityProfile.intensity[20] - 220.0) < 0.001 &&
                std::abs(intensityProfile.peakPositionPixels - 20.0) < 0.001,
            "image intensity cross-section extraction");
    requireThrows(
        [&] {
            auto invalid = profileSettings;
            invalid.stripWidth = 0;
            static_cast<void>(planetcapture::extractIntensityProfile(
                spectrumFrame, invalid));
        },
        "intensity profile rejects zero strip width");

    auto diskFrame = makeMonoFrame(100, 100, 10);
    diskFrame.descriptor.sequence = 77;
    for (int y = 0; y < 100; ++y) {
        for (int x = 0; x < 100; ++x) {
            const int dx = x - 50;
            const int dy = y - 50;
            if (dx * dx + dy * dy <= 30 * 30) {
                (*diskFrame.data)[static_cast<std::size_t>(y) * 100U + x] =
                    std::byte{100};
            }
        }
    }
    const auto radial = planetcapture::analyzeDiskRadialProfile(
        diskFrame, 50.0, 50.0, 30.0, 64);
    require(radial.valid && radial.sequence == 77 &&
                radial.normalizedRadius.size() == 64 &&
                std::abs(radial.centerMean - 100.0) < 0.001 &&
                radial.limbContrast > 0.85 && radial.limbContrast < 0.95 &&
                radial.strongestEdgeRadius > 0.95 &&
                radial.strongestEdgeRadius < 1.05 &&
                radial.limbAzimuthalNonUniformityPercent < 1.0,
            "solar or lunar disk radial limb profile");
    const auto symmetricRing = planetcapture::analyzeAnnularSymmetry(
        diskFrame, 50.0, 50.0, 30.0);
    require(symmetricRing.valid && symmetricRing.sequence == 77 &&
                symmetricRing.offsetPixels < 0.2 &&
                symmetricRing.offsetPercentRadius < 1.0 &&
                symmetricRing.annularNonUniformityPercent < 1.0,
            "centred disk or defocused ring symmetry");
    const auto displacedRing = planetcapture::analyzeAnnularSymmetry(
        diskFrame, 47.0, 50.0, 36.0);
    require(displacedRing.valid && displacedRing.offsetX > 2.5 &&
                displacedRing.offsetPercentRadius > 8.0,
            "annular symmetry detects optical centre displacement");
    requireThrows([&] {
        static_cast<void>(planetcapture::analyzeAnnularSymmetry(
            diskFrame, 50.0, 50.0, 30.0, 0.95, 0.45));
    }, "annular symmetry rejects inverted radial bounds");

    const auto sensor = planetcapture::calculateSensorCharacterization(
        100.0, 8.0, 10'100.0, 2'008.0, 65'535.0, 16);
    require(std::abs(sensor.systemGainElectronsPerAdu - 10.0) < 0.001 &&
                std::abs(sensor.readNoiseElectrons - 20.0) < 0.001 &&
                sensor.estimatedFullWellElectrons > 654'000.0 &&
                sensor.dynamicRangeStops > 14.9 &&
                sensor.dynamicRangeStops < 15.1,
            "photon-transfer sensor characterization");
    requireThrows(
        [] {
            static_cast<void>(planetcapture::calculateSensorCharacterization(
                100.0, 10.0, 100.0, 9.0, 255.0, 8));
        },
        "sensor characterization rejects non-positive signal variance");

    planetcapture::SpectralScanSettings scanSettings;
    scanSettings.startWavelengthNanometers = 650.0;
    scanSettings.endWavelengthNanometers = 660.0;
    scanSettings.stepNanometers = 2.0;
    scanSettings.exposureMilliseconds = 20.0;
    scanSettings.intervalMilliseconds = 30.0;
    scanSettings.integrationsPerPoint = 4;
    scanSettings.bidirectional = true;
    const auto scanPlan = planetcapture::planSpectralScan(scanSettings);
    require(scanPlan.points.size() == 11 &&
                scanPlan.totalIntegrations == 44 &&
                std::abs(scanPlan.estimatedDurationSeconds - 2.2) < 0.001 &&
                !scanPlan.points.front().reversePass &&
                scanPlan.points.back().reversePass &&
                std::abs(scanPlan.points.back().wavelengthNanometers - 650.0) < 0.001,
            "bidirectional spectral scan planning");
    requireThrows([&] {
        auto invalid = scanSettings;
        invalid.stepNanometers = 0.0;
        static_cast<void>(planetcapture::planSpectralScan(invalid));
    }, "spectral scan rejects zero step");

    const auto spectralLine = planetcapture::analyzeSpectralLine(
        656.281, 656.500, 0.120);
    require(spectralLine.wavelengthShiftNanometers > 0.218 &&
                spectralLine.wavelengthShiftNanometers < 0.220 &&
                spectralLine.resolvingPower > 5'470.0 &&
                spectralLine.resolvingPower < 5'472.0 &&
                spectralLine.velocityResolutionKilometersPerSecond > 54.7 &&
                spectralLine.velocityResolutionKilometersPerSecond < 54.9 &&
                spectralLine.radialVelocityKilometersPerSecond > 99.9 &&
                spectralLine.radialVelocityKilometersPerSecond < 100.2,
            "spectral line resolving power and relativistic Doppler velocity");
    const auto blueLine = planetcapture::analyzeSpectralLine(
        656.281, 656.062, 0.120);
    require(blueLine.radialVelocityKilometersPerSecond < -99.9,
            "spectral line blueshift has negative radial velocity");
    requireThrows([] {
        static_cast<void>(planetcapture::analyzeSpectralLine(
            656.281, 656.500, 0.0));
    }, "spectral line rejects zero FWHM");

    planetcapture::BrightTransientSettings transientSettings;
    transientSettings.baselineFrames = 5;
    transientSettings.thresholdSigma = 6.0;
    transientSettings.minimumDeltaAdu = 25.0;
    transientSettings.minimumNoiseAdu = 2.0;
    transientSettings.minimumClusterSamples = 2;
    transientSettings.cooldownFrames = 3;
    planetcapture::BrightTransientDetector transientDetector;
    for (std::uint64_t sequence = 0; sequence < 5; ++sequence) {
        auto baseline = makeMonoFrame(32, 24, 40);
        baseline.descriptor.sequence = sequence;
        const auto result = transientDetector.update(baseline, transientSettings);
        require(!result.detected, "transient baseline must not self-trigger");
    }
    auto flash = makeMonoFrame(32, 24, 40);
    flash.descriptor.sequence = 5;
    for (int y = 10; y <= 12; ++y) {
        for (int x = 14; x <= 16; ++x) {
            (*flash.data)[static_cast<std::size_t>(y) * 32U + x] = std::byte{190};
        }
    }
    const auto flashResult = transientDetector.update(flash, transientSettings);
    require(flashResult.detected && flashResult.eventCount == 1 &&
                flashResult.x >= 14.0 && flashResult.x <= 16.5 &&
                flashResult.y >= 10.0 && flashResult.y <= 12.5 &&
                flashResult.deltaAdu > 100.0 &&
                flashResult.significanceSigma > 20.0,
            "spatially-localised bright transient detection");

    transientDetector.reset();
    for (std::uint64_t sequence = 0; sequence < 5; ++sequence) {
        auto baseline = makeMonoFrame(32, 24, 40);
        baseline.descriptor.sequence = sequence;
        static_cast<void>(transientDetector.update(baseline, transientSettings));
    }
    auto globalChange = makeMonoFrame(32, 24, 90);
    globalChange.descriptor.sequence = 6;
    const auto globalResult = transientDetector.update(globalChange, transientSettings);
    require(!globalResult.detected &&
                std::abs(globalResult.commonBrightnessShiftAdu - 50.0) < 0.001,
            "transient detector rejects global exposure or transparency shift");

    transientDetector.reset();
    const auto makeDisk = [](int left) {
        auto frame = makeMonoFrame(64, 48, 20);
        for (int y = 14; y < 34; ++y) {
            for (int x = left; x < left + 20; ++x) {
                (*frame.data)[static_cast<std::size_t>(y) * 64U + x] =
                    std::byte{120};
            }
        }
        return frame;
    };
    for (std::uint64_t sequence = 0; sequence < 5; ++sequence) {
        auto disk = makeDisk(20);
        disk.descriptor.sequence = sequence;
        static_cast<void>(transientDetector.update(disk, transientSettings));
    }
    auto shiftedDisk = makeDisk(22);
    shiftedDisk.descriptor.sequence = 6;
    const auto motionResult = transientDetector.update(
        shiftedDisk, transientSettings);
    require(!motionResult.detected && motionResult.rejectedAsMotionOrBroadChange &&
                motionResult.positiveActiveSamples > 0 &&
                motionResult.negativeActiveSamples > 0,
            "transient detector rejects paired bright and dark motion edges");
    requireThrows(
        [&] {
            auto invalid = transientSettings;
            invalid.baselineFrames = 1;
            static_cast<void>(transientDetector.update(globalChange, invalid));
        },
        "transient detector rejects invalid settings");
}

void testPlateSolvers()
{
    using namespace planetcapture;
    PlateSolveRequest request;
    request.imagePath = "C:/solve/input.fits";
    request.hintRightAscensionHours = 6.25;
    request.hintDeclinationDegrees = 24.0;
    request.fieldWidthDegrees = 2.0;
    request.fieldHeightDegrees = 1.5;
    request.searchRadiusDegrees = 12.0;
    request.downsample = 2;
    {
        auto sparseRequest = request;
        sparseRequest.pixelScaleArcseconds = 0.18;
        sparseRequest.searchRadiusDegrees = 3;
        sparseRequest.catalogDirectory = "C:/astap";
        const auto sparse = buildPlateSolverProcess(PlateSolverKind::Sparse, "sparse.exe", sparseRequest);
        require(sparse.resultPath.filename() == "input.sparse.ini" &&
                std::find(sparse.arguments.begin(), sparse.arguments.end(), "--ra-hours") != sparse.arguments.end() &&
                std::find(sparse.arguments.begin(), sparse.arguments.end(), "--catalog") != sparse.arguments.end(),
                "Sparse solve uses a pointing hint and a separate result file");
    }
    const auto astap = buildPlateSolverProcess(
        PlateSolverKind::Astap, "C:/astap/astap_cli.exe", request);
    {
        auto narrow = request;
        narrow.downsample = 0;
        narrow.catalogDirectory = std::filesystem::path(u8"C:/星库/D80");
        narrow.imagePath = std::filesystem::path(u8"C:/拍摄/ROI 1.fits");
        const auto args = buildPlateSolverProcess(PlateSolverKind::Astap, "astap_cli", narrow).arguments;
        const auto valueOf = [&](std::string_view option) {
            const auto it = std::find(args.begin(), args.end(), option);
            return it != args.end() && std::next(it) != args.end() ? *std::next(it) : std::string{};
        };
        require(valueOf("-d") == "C:/星库/D80" && valueOf("-z") == "0" &&
                valueOf("-f") == "C:/拍摄/ROI 1.fits", "ASTAP receives exact UTF-8 paths and native auto sampling");
    }
    require(astap.resultPath.extension() == ".ini" &&
                std::find(astap.arguments.begin(), astap.arguments.end(), "-spd") != astap.arguments.end(),
            "ASTAP command and result path");
    require(recommendAstapRetryDownsample(
                4, "Warning, remaining image dimensions too low! "
                   "Try to REDUCE OR REMOVE DOWNSAMPLING.") == 3 &&
                recommendAstapRetryDownsample(
                    3, "Not enough stars were detected") == 4 &&
                recommendAstapRetryDownsample(
                    1, "Not enough stars. Warning, increase downsampling!!") == 2,
            "ASTAP retry distinguishes undersized images from weak-star fields");
    require(recommendAstapRetryDownsample(
                3, "Too many stars; out of memory") == 4 &&
                recommendAstapRetryDownsample(
                    3, "No solution found") == 3,
            "ASTAP retry changes downsampling only for actionable diagnostics");
    require(recommendAstapRetryDownsample(
                3, "23:29:19 Only 5 stars found in image. Abort") == 4,
            "ASTAP's actual sparse-field log is used to change retry sampling");
    const auto astapResult = parseAstapResult(
        "PLTSOLVD=T\nCRVAL1=93.75\nCRVAL2=24.125\nCDELT1=-0.0005\n"
        "CROTA2=179.4091508458\nCD1_1=-0.0000512528966994\n"
        "CD1_2=0.0000005794067614\nCD2_1=-0.0000005285520926\n"
        "CD2_2=-0.0000512666750998\nPLTSOLVDN=83\n");
    require(astapResult.success && std::abs(astapResult.rightAscensionHours - 6.25) < 1e-9 &&
                std::abs(astapResult.pixelScaleArcseconds - 1.8) < 1e-9 &&
                std::abs(astapResult.rotationDegrees - (-0.5908491542)) < 0.002 &&
                !astapResult.mirrored &&
                astapResult.matchedStars == 83,
            "ASTAP result parser");
    const auto flippedAstapResult = parseAstapResult(
        "PLTSOLVD=T\nCRVAL1=93.75\nCRVAL2=24.125\nCDELT1=-0.0005\n"
        "CROTA2=359.4091508458\nCD1_1=0.0000512528966994\n"
        "CD1_2=-0.0000005794067614\nCD2_1=0.0000005285520926\n"
        "CD2_2=0.0000512666750998\nPLTSOLVDN=83\n");
    require(flippedAstapResult.success &&
                !flippedAstapResult.mirrored &&
                std::abs(std::abs(std::remainder(
                    flippedAstapResult.rotationDegrees -
                    astapResult.rotationDegrees, 360.0)) - 180.0) < 1.0e-6,
            "ASTAP CD matrix preserves the 180 degree meridian-flip orientation");
    const auto mirroredAstapResult = parseAstapResult(
        "PLTSOLVD=T\nCRVAL1=93.75\nCRVAL2=24.125\nCDELT1=0.0005\n"
        "CD1_1=0.000433012702\nCD1_2=-0.00025\n"
        "CD2_1=-0.00025\nCD2_2=-0.000433012702\n");
    require(mirroredAstapResult.success && mirroredAstapResult.mirrored &&
                std::abs(mirroredAstapResult.rotationDegrees - 30.0) < 1.0e-6,
            "ASTAP CD matrix preserves a genuine optical reflection");

    const auto ps3 = buildPlateSolverProcess(
        PlateSolverKind::PlateSolve3, "D:/pl/pl/PlateSolve3.80.exe", request);
    require(ps3.arguments.size() == 5 && ps3.resultPath.filename() == "input_PS3.txt",
            "PlateSolve3 command and result path");
    const auto ps3Result = parsePlateSolve3Result(
        "PlateSolve_was_successful=True\nRA,Dec=1.6362461737,0.421497\n"
        "Imscale,Rot=114591.559,31.5\nMatch_Method=GaiaDR2\n"
        "MagOffset,WRMS,AveBG,NumPlate,NumMatched=0,0,0,100,61\n");
    require(ps3Result.success && std::abs(ps3Result.rightAscensionHours - 6.25) < 0.001 &&
                std::abs(ps3Result.pixelScaleArcseconds - 1.8) < 0.001 &&
                ps3Result.matchedStars == 61,
            "PlateSolve3 result parser and unit conversion");
    const auto nativePs3Result = parsePlateSolve3Result(
        "True\n"
        "0.229580319638734,0.0436074444186327\n"
        "1116696.51815028,359.380265546762\n"
        "UC4 All Sky\n"
        "0.00223891028266679,-2.42179086381758E-05,2.33568230392262E-05,"
        "0.00223874994892156,8.95498448993481E-07,0.999924236306074,"
        "0.0108164066970495,-0.000383809870511038\n"
        "4.17842545752877E-10,4.46555422387661E-11\n"
        "31.5349732310681,8.01190276271341,28395.2870373414,24,13\n");
    require(nativePs3Result.success && nativePs3Result.matchedStars == 13 &&
                !nativePs3Result.mirrored &&
                nativePs3Result.method == "PlateSolve3 · UC4 All Sky" &&
                std::abs(nativePs3Result.pixelScaleArcseconds - 0.184709814) < 0.000001,
            "native PlateSolve3 output parser");
    const auto mirroredPs3Result = parsePlateSolve3Result(
        "True\n"
        "6.283185307179586,0.10\n"
        "206264.80624709636,42.0\n"
        "Gaia DR3\n"
        "1,0,0,-1,0,0,0,0\n"
        "0,0\n"
        "0,1,100,8,7\n");
    require(mirroredPs3Result.success && mirroredPs3Result.mirrored &&
                std::abs(mirroredPs3Result.rightAscensionHours) < 1.0e-9 &&
                mirroredPs3Result.matchedStars == 7,
            "PlateSolve3 handles reflected fields and wraps two-pi RA");
    const auto incompleteAstapResult = parseAstapResult(
        "PLTSOLVD=T\nCRVAL1=93.75\nCRVAL2=24.125\n");
    require(!incompleteAstapResult.success &&
                incompleteAstapResult.error.find("incomplete") != std::string::npos,
            "ASTAP success flag cannot promote an incomplete WCS");
    const auto invalidAstapResult = parseAstapResult(
        "PLTSOLVD=T\nCRVAL1=nan\nCRVAL2=24.125\nCDELT2=0.0005\n");
    require(!invalidAstapResult.success,
            "ASTAP non-finite coordinates are rejected");
    const auto malformedAstapResult = parseAstapResult(
        "PLTSOLVD=T\nCRVAL1=93.75oops\nCRVAL2=24.125\nCDELT2=0.0005\n");
    require(!malformedAstapResult.success,
            "ASTAP numeric fields reject trailing non-comment garbage");
    const auto incompletePs3Result = parsePlateSolve3Result("True\n");
    require(!incompletePs3Result.success &&
                incompletePs3Result.error.find("incomplete") != std::string::npos,
            "PlateSolve3 success flag cannot promote an incomplete WCS");

    PlateSolveResult mountAnchor;
    mountAnchor.success = true;
    mountAnchor.rightAscensionHours = 23.9;
    mountAnchor.declinationDegrees = 24.0;
    mountAnchor.pixelScaleArcseconds = 0.72;
    mountAnchor.rotationDegrees = 37.5;
    mountAnchor.mirrored = true;
    mountAnchor.method = "ASTAP";
    const auto propagated = propagatePlateSolutionByMountDelta(
        mountAnchor, 23.8, 24.1, 0.1, 24.6);
    require(std::abs(propagated.rightAscensionHours - 0.2) < 1e-9 &&
                std::abs(propagated.declinationDegrees - 24.5) < 1e-9 &&
                std::abs(propagated.pixelScaleArcseconds - 0.72) < 1e-9 &&
                std::abs(propagated.rotationDegrees - 37.5) < 1e-9 &&
                propagated.mirrored &&
                propagated.method == "ASTAP + mount delta",
            "mount delta propagates WCS across zero hours without changing geometry");
    require(!shouldPropagateMountWcsDelta(true, true, false, false) &&
                !shouldPropagateMountWcsDelta(false, false, false, false),
            "tracking readout drift and unknown tracking state do not move WCS");
    require(shouldPropagateMountWcsDelta(true, true, false, true) &&
                shouldPropagateMountWcsDelta(true, true, true, false) &&
                shouldPropagateMountWcsDelta(true, false, false, false),
            "manual movement, slew and untracked motion can update WCS");
    require(!allowEncoderOnlyWcsUpdate(true, false, false) &&
                !allowEncoderOnlyWcsUpdate(true, false, true) &&
                !allowEncoderOnlyWcsUpdate(false, false, true) &&
                allowEncoderOnlyWcsUpdate(false, false, false) &&
                allowEncoderOnlyWcsUpdate(true, true, false),
            "tracking encoder jitter and stationary stars cannot move WCS without optical confirmation");
    require(!detectExternalMountMotion(0.58465, 3.021, 0.58480, 3.021,
                                       1.0) &&
                detectExternalMountMotion(0.58465, 3.021, 0.59265, 3.021,
                                          1.0) &&
                detectExternalMountMotion(23.995, 3.021, 0.005, 3.021,
                                          1.0),
            "external controller jog is distinct from tracking drift and wraps RA");

    PlateSolveResult liveWcs = mountAnchor;
    liveWcs.rightAscensionHours = 0.66278;
    liveWcs.declinationDegrees = 2.9728;
    PlateSolveResult oldAnchor = mountAnchor;
    oldAnchor.rightAscensionHours = 0.58465;
    oldAnchor.declinationDegrees = 3.0210;
    PlateSolveResult expectedJog = liveWcs;
    expectedJog.rightAscensionHours += 0.005;
    const PlateImageTranslation strongTranslation{32.0, -18.0, 7, 0.8};
    require(!plausibleOpticalWcsUpdate(
                oldAnchor, liveWcs, expectedJog, strongTranslation,
                8, 8, 0.255, true) &&
                plausibleOpticalWcsUpdate(
                    expectedJog, liveWcs, expectedJog, strongTranslation,
                    8, 8, 0.255, true) &&
                !plausibleOpticalWcsUpdate(
                    oldAnchor, liveWcs, std::nullopt, strongTranslation,
                    8, 8, 0.255, false) &&
                !plausibleOpticalWcsUpdate(
                    expectedJog, liveWcs, expectedJog,
                    {32.0, -18.0, 3, 0.8}, 8, 8, 0.255, true),
            "a false optical match cannot restore old WCS during an external jog");

    const std::vector<PlateImagePoint> referenceStars{
        {102.0, 211.0}, {448.0, 333.0}, {711.0, 145.0},
        {249.0, 678.0}, {825.0, 756.0}, {583.0, 521.0}};
    auto shiftedStars = referenceStars;
    for (auto& star : shiftedStars) {
        star.xPixels += 26.5;
        star.yPixels -= 14.25;
    }
    shiftedStars.push_back({15.0, 15.0});
    shiftedStars.push_back({887.0, 53.0});
    const auto measuredShift = estimatePlateImageTranslation(
        referenceStars, shiftedStars, 300.0);
    require(measuredShift && measuredShift->matchedPoints == 6 &&
                std::abs(measuredShift->xPixels - 26.5) < 1.0e-6 &&
                std::abs(measuredShift->yPixels + 14.25) < 1.0e-6,
            "optical star translation ignores unmatched detections");
    const auto stationaryStars = estimatePlateImageTranslation(
        referenceStars, referenceStars, 300.0);
    require(stationaryStars &&
                std::hypot(stationaryStars->xPixels,
                           stationaryStars->yPixels) < 1.0e-9,
            "fixed stars keep WCS stationary even if the mount coordinates change");
    require(!estimatePlateImageTranslation(
                referenceStars,
                {{12.0, 25.0}, {48.0, 33.0}, {71.0, 14.0}}, 300.0),
            "an unrelated field must not silently move the WCS");

    PlateSolveResult fieldProjection;
    fieldProjection.success = true;
    fieldProjection.rightAscensionHours = 0.0;
    fieldProjection.declinationDegrees = 0.0;
    fieldProjection.pixelScaleArcseconds = 1.0;
    const auto fieldPoint = projectEquatorialToImage(
        fieldProjection, 1'000.0, 1'000.0, 1.0 / 15.0, 0.0);
    require(fieldPoint && fieldPoint->xPixels < 0.0,
            "target navigator projects an off-field target from the real WCS centre");
    auto targetCentredProjection = fieldProjection;
    targetCentredProjection.rightAscensionHours = 1.0 / 15.0;
    const auto targetCentredPoint = projectEquatorialToImage(
        targetCentredProjection, 1'000.0, 1'000.0, 1.0 / 15.0, 0.0);
    require(targetCentredPoint &&
                std::abs(targetCentredPoint->xPixels - 500.0) < 1.0e-9 &&
                std::abs(targetCentredPoint->yPixels - 500.0) < 1.0e-9,
            "body-centred projection is distinct from the real WCS projection");
    PlateSolveResult rotatedGeometry;
    rotatedGeometry.success = true;
    rotatedGeometry.rightAscensionHours = 12.3;
    rotatedGeometry.declinationDegrees = 25.0;
    rotatedGeometry.pixelScaleArcseconds = 0.72;
    rotatedGeometry.rotationDegrees = 37.0;
    rotatedGeometry.mirrored = true;
    rotatedGeometry.method = "test geometry";
    const auto knownTargetPoint = projectEquatorialToImage(
        rotatedGeometry, 2400.0, 1600.0, 12.3007, 24.9985);
    require(knownTargetPoint.has_value(),
            "rotated mirrored geometry projects a known target");
    const auto recoveredTarget = unprojectImageToEquatorial(
        rotatedGeometry, 2400.0, 1600.0,
        knownTargetPoint->xPixels, knownTargetPoint->yPixels);
    require(recoveredTarget &&
                std::abs(std::remainder(
                    recoveredTarget->rightAscensionHours - 12.3007, 24.0)) < 1.0e-8 &&
                std::abs(recoveredTarget->declinationDegrees - 24.9985) < 1.0e-8,
            "image and sky projection round-trip with rotation and mirror");
    const auto recoveredCenter = derivePlateCenterFromKnownImagePoint(
        rotatedGeometry, 2400.0, 1600.0, 12.3007, 24.9985,
        knownTargetPoint->xPixels, knownTargetPoint->yPixels);
    require(recoveredCenter &&
                std::abs(std::remainder(
                    recoveredCenter->rightAscensionHours - 12.3, 24.0)) < 1.0e-8 &&
                std::abs(recoveredCenter->declinationDegrees - 25.0) < 1.0e-8,
            "detected target position recovers the telescope optical-axis coordinates");
    auto invalidGeometry = rotatedGeometry;
    invalidGeometry.rotationDegrees = std::numeric_limits<double>::quiet_NaN();
    require(!projectEquatorialToImage(
                invalidGeometry, 2400.0, 1600.0, 12.3007, 24.9985) &&
                !unprojectImageToEquatorial(
                    invalidGeometry, 2400.0, 1600.0, 1200.0, 800.0) &&
                !derivePlateCenterFromKnownImagePoint(
                    invalidGeometry, 2400.0, 1600.0,
                    12.3007, 24.9985, 1200.0, 800.0),
            "non-finite WCS geometry is rejected before overlay or mount sync");
    auto flippedGeometry = rotatedGeometry;
    flippedGeometry.rotationDegrees += 180.0;
    const auto beforeFlip = projectEquatorialToImage(
        rotatedGeometry, 2400.0, 1600.0, 12.3007, 24.9985);
    const auto afterFlip = projectEquatorialToImage(
        flippedGeometry, 2400.0, 1600.0, 12.3007, 24.9985);
    require(beforeFlip && afterFlip &&
                std::abs((beforeFlip->xPixels - 1200.0) +
                         (afterFlip->xPixels - 1200.0)) < 1.0e-6 &&
                std::abs((beforeFlip->yPixels - 800.0) +
                         (afterFlip->yPixels - 800.0)) < 1.0e-6,
            "a 180 degree meridian flip rotates both celestial image axes");
    request.blind = true;
    request.hintRightAscensionHours.reset();
    requireThrows([&] { static_cast<void>(buildPlateSolverProcess(
        PlateSolverKind::PlateSolve3, "ps3.exe", request)); },
        "PlateSolve3 requires field hints");
}

void testRawBayerBalance()
{
    using namespace planetcapture;
    Frame raw8;
    raw8.descriptor.width = 128;
    raw8.descriptor.height = 128;
    raw8.descriptor.strideBytes = 128;
    raw8.descriptor.pixelFormat = PixelFormat::Raw8;
    raw8.descriptor.bayerPattern = BayerPattern::Rggb;
    raw8.data = std::make_shared<std::vector<std::byte>>(128 * 128);
    for (std::uint32_t y = 0; y < 128; ++y) {
        for (std::uint32_t x = 0; x < 128; ++x) {
            const int value = (y % 2 == 0 && x % 2 == 0) ? 80
                : (y % 2 == 1 && x % 2 == 1) ? 50 : 100;
            (*raw8.data)[y * 128 + x] = static_cast<std::byte>(value);
        }
    }
    const auto stats = measureRawBayerChannels(raw8);
    require(stats && stats->midtoneMean[0] == 80.0 &&
                stats->midtoneMean[1] == 100.0 &&
                stats->midtoneMean[2] == 50.0,
            "RAW8 statistics distinguish Bayer R/G/B sites");
    const auto white = recommendRawWhiteBalance(*stats, {});
    require(white && white->whitePercent == std::array<int, 3>{125, 100, 200},
            "RAW8 one-shot white balance derives independent channel gains");
    require(!recommendRawBlackBalance(*stats, {}),
            "black balance rejects an uncovered bright sensor");
    applyRawBayerBalance(raw8, *white);
    require(std::to_integer<int>((*raw8.data)[0]) == 100 &&
                std::to_integer<int>((*raw8.data)[1]) == 100 &&
                std::to_integer<int>((*raw8.data)[129]) == 100,
            "RAW8 balance changes R/G/B sensor samples before recording");

    Frame raw16;
    raw16.descriptor.width = 2;
    raw16.descriptor.height = 2;
    raw16.descriptor.strideBytes = 4;
    raw16.descriptor.pixelFormat = PixelFormat::Raw16;
    raw16.descriptor.bayerPattern = BayerPattern::Rggb;
    raw16.data = std::make_shared<std::vector<std::byte>>(8);
    const std::array<int, 4> levels{1'000, 2'000, 2'000, 4'000};
    for (std::size_t i = 0; i < levels.size(); ++i) {
        (*raw16.data)[i * 2] = static_cast<std::byte>(levels[i] & 0xff);
        (*raw16.data)[i * 2 + 1] = static_cast<std::byte>(levels[i] >> 8);
    }
    RawBayerBalance balance;
    balance.whitePercent = {200, 100, 50};
    applyRawBayerBalance(raw16, balance);
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const int corrected = std::to_integer<int>((*raw16.data)[i * 2]) +
            (std::to_integer<int>((*raw16.data)[i * 2 + 1]) << 8);
        require(corrected == 2'000,
                "RAW16 balance preserves little-endian depth and Bayer order");
    }
    Frame dark = raw8;
    dark.data = std::make_shared<std::vector<std::byte>>(128 * 128);
    for (std::uint32_t y = 0; y < 128; ++y) {
        for (std::uint32_t x = 0; x < 128; ++x) {
            const int value = (y % 2 == 0 && x % 2 == 0) ? 5
                : (y % 2 == 1 && x % 2 == 1) ? 7 : 6;
            (*dark.data)[y * 128 + x] = static_cast<std::byte>(value);
        }
    }
    const auto darkStats = measureRawBayerChannels(dark);
    const auto black = darkStats
        ? recommendRawBlackBalance(*darkStats, {}) : std::nullopt;
    require(black &&
                black->blackDigitalNumbers ==
                    std::array<int, 3>{5 * 257, 6 * 257, 7 * 257},
            "covered RAW8 dark frame estimates independent black offsets");
    applyRawBayerBalance(dark, *black);
    require(std::all_of(dark.data->begin(), dark.data->end(),
                        [](std::byte value) { return value == std::byte{0}; }),
            "RAW8 black balance subtracts each Bayer channel before saving");

    Frame dark16 = raw16;
    dark16.descriptor.width = 128;
    dark16.descriptor.height = 128;
    dark16.descriptor.strideBytes = 256;
    dark16.data = std::make_shared<std::vector<std::byte>>(128 * 128 * 2);
    for (std::uint32_t y = 0; y < 128; ++y) {
        for (std::uint32_t x = 0; x < 128; ++x) {
            const int value = (y % 2 == 0 && x % 2 == 0) ? 301
                : (y % 2 == 1 && x % 2 == 1) ? 507 : 403;
            const auto offset = (y * 128 + x) * 2;
            (*dark16.data)[offset] = static_cast<std::byte>(value & 0xff);
            (*dark16.data)[offset + 1] = static_cast<std::byte>(value >> 8);
        }
    }
    const auto dark16Stats = measureRawBayerChannels(dark16);
    const auto black16 = dark16Stats
        ? recommendRawBlackBalance(*dark16Stats, {}) : std::nullopt;
    require(black16 && black16->blackDigitalNumbers ==
                           std::array<int, 3>{301, 403, 507},
            "RAW16 automatic black balance retains individual DN precision");
    applyRawBayerBalance(dark16, *black16);
    require(std::all_of(dark16.data->begin(), dark16.data->end(),
                        [](std::byte value) { return value == std::byte{0}; }),
            "RAW16 black balance subtracts each Bayer channel before saving");
}

#ifdef PLANETCAPTURE_WITH_ZWO
void testZwoSdkProbe()
{
    planetcapture::ZwoCameraDriver camera;
    const auto devices = camera.enumerate();
    for (const auto& device : devices) {
        require(device.id.starts_with("zwo:"), "ZWO device id namespace");
        require(!device.displayName.empty(), "ZWO device display name");
    }
    require(!camera.isConnected(), "ZWO probe must not open a camera");
}
#endif

} // namespace

int main()
{
    const std::vector<std::pair<std::string, std::function<void()>>> tests = {
        {"device state machine", testStateMachine},
        {"frame buffer pool", testFrameBufferPool},
        {"frame pipeline", testFramePipeline},
        {"frame analysis", testFrameAnalysis},
        {"automatic exposure", testAutoExposure},
        {"simulator camera", testSimulator},
        {"simulator repeated start/stop", testSimulatorRepeatedStartStop},
        {"simulator SER and AVI playback", testSimulatorRecordingPlayback},
        {"SER writer", testSerWriter},
        {"storage preflight", testStoragePreflight},
        {"logging", testLogging},
        {"peripheral simulators", testPeripheralSimulators},
        {"guiding controller", testGuidingController},
        {"sequence engine", testSequenceEngine},
        {"sequence script", testSequenceScript},
        {"structured sequence", testStructuredSequence},
        {"calibration pipeline", testCalibrationPipeline},
        {"live stack", testLiveStack},
        {"mosaic planner", testMosaicPlanner},
        {"extension foundation", testExtensionFoundation},
        {"device action state machine", testDeviceActionStateMachine},
        {"safety interlock", testSafetyInterlock},
        {"observation scheduler", testObservationScheduler},
        {"autofocus and power telemetry", testAutofocusAndPowerTelemetry},
        {"celestial and lunar orientation", testCelestialAndLunarOrientation},
        {"storage benchmark and capture profile", testStorageBenchmarkAndCaptureProfile},
        {"multi-camera timing and disciplined clock", testMultiCameraTimingAndDisciplinedClock},
        {"network device endpoint and retry policy", testNetworkDevicePolicy},
        {"seeing trigger and sampling assistant", testObservingAssistant},
        {"spectroscopy, object geometry and scientific overlays", testScientificTools},
        {"FITS and AVI writers", testFitsAndAviWriters},
        {"ASTAP and PlateSolve3 integration", testPlateSolvers},
        {"RAW Bayer white and black balance", testRawBayerBalance},
#ifdef PLANETCAPTURE_WITH_ZWO
        {"ZWO SDK probe", testZwoSdkProbe},
#endif
    };

    std::size_t failures = 0;
    for (const auto& [name, test] : tests) {
        try {
            std::cout << "[RUN ] " << name << std::endl;
            test();
            std::cout << "[PASS] " << name << std::endl;
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "[FAIL] " << name << ": " << error.what() << std::endl;
        }
    }
    return failures == 0 ? 0 : 1;
}
