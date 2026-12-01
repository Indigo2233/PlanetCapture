#include "planetcapture/drivers/simulator_camera_driver.hpp"
#include "planetcapture/core/frame_pipeline.hpp"
#include "planetcapture/recording/ser_writer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <exception>
#include <iostream>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>

namespace {

constexpr std::uint64_t kDotNetEpochTicks = 621'355'968'000'000'000ULL;

std::uint64_t toSerTimestamp(std::chrono::system_clock::time_point time)
{
    const auto sinceUnixEpoch = std::chrono::duration_cast<std::chrono::nanoseconds>(
        time.time_since_epoch());
    return kDotNetEpochTicks + static_cast<std::uint64_t>(sinceUnixEpoch.count() / 100);
}

} // namespace

int main(int argc, char** argv)
{
    try {
        const std::filesystem::path outputPath =
            argc > 1 ? std::filesystem::path(argv[1]) : "planetcapture_demo.ser";

        planetcapture::SimulatorCameraDriver camera;
        const auto cameras = camera.enumerate();
        camera.connect(cameras.front().id);

        auto settings = camera.settings();
        settings.roi = {0, 0, 320, 240};
        settings.pixelFormat = planetcapture::PixelFormat::Mono8;
        settings.requestedFramesPerSecond = 60.0;
        settings = camera.applySettings(settings);

        planetcapture::SerWriter writer;
        const auto startedAt = std::chrono::system_clock::now();
        writer.open(
            outputPath,
            {settings.roi.width, settings.roi.height, 8, planetcapture::SerColorId::Mono, true},
            {"", cameras.front().displayName, "Simulator", toSerTimestamp(startedAt),
             toSerTimestamp(startedAt)});

        planetcapture::FrameFanOut fanOut;
        auto recorderChannel = fanOut.subscribe(
            "recorder", 64, planetcapture::OverflowPolicy::DropNewest);
        auto previewChannel = fanOut.subscribe(
            "preview", 1, planetcapture::OverflowPolicy::DropOldest);

        std::mutex mutex;
        std::condition_variable completed;
        std::uint32_t recorded = 0;
        bool recorderFinished = false;
        std::exception_ptr recorderError;
        constexpr std::uint32_t targetFrames = 32;

        std::jthread recorderThread([&](std::stop_token stopToken) {
            try {
                while (!stopToken.stop_requested() && recorded < targetFrames) {
                    auto frame = recorderChannel->waitPopFor(std::chrono::milliseconds(100));
                    if (!frame) {
                        continue;
                    }
                    const auto timestamp = toSerTimestamp(frame->descriptor.utcReceivedAt);
                    writer.appendFrame(
                        std::span<const std::byte>(frame->data->data(), frame->data->size()),
                        timestamp);
                    ++recorded;
                }
            } catch (...) {
                recorderError = std::current_exception();
            }
            {
                std::scoped_lock lock(mutex);
                recorderFinished = true;
            }
            completed.notify_one();
        });

        camera.startStreaming([&](planetcapture::Frame frame) {
            static_cast<void>(fanOut.publish(std::move(frame)));
        });

        {
            std::unique_lock lock(mutex);
            completed.wait(lock, [&] { return recorderFinished; });
        }
        camera.stopStreaming();
        fanOut.closeAll();
        recorderThread.request_stop();
        recorderThread.join();
        if (recorderError) {
            std::rethrow_exception(recorderError);
        }
        writer.close();
        camera.disconnect();

        const auto recorderStats = recorderChannel->statistics();
        const auto previewStats = previewChannel->statistics();
        std::cout << "Wrote " << recorded << " frames to " << outputPath.string() << '\n'
                  << "Recorder queue peak: " << recorderStats.peakDepth
                  << ", dropped: " << recorderStats.droppedFrames << '\n'
                  << "Preview replacements: " << previewStats.droppedFrames
                  << ", camera buffer drops: " << camera.droppedFramesNoBuffer() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PlanetCapture demo failed: " << error.what() << '\n';
        return 1;
    }
}
