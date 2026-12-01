#include "planetcapture/core/frame_analyzer.hpp"
#include "planetcapture/core/frame_pipeline.hpp"
#include "planetcapture/drivers/simulator_camera_driver.hpp"

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>

int main(int argc, char* argv[])
{
    if (argc > 2) {
        std::cerr << "Too many arguments; use --help for usage\n";
        return 2;
    }
    int durationSeconds = 10;
    if (argc > 1) {
        const std::string_view argument(argv[1]);
        if (argument == "--help" || argument == "-h") {
            std::cout << "Usage: planetcapture_stress [duration-seconds]\n"
                         "Runs the simulator frame pipeline for 1..86400 seconds.\n";
            return 0;
        }
        const auto [end, error] = std::from_chars(
            argument.data(), argument.data() + argument.size(), durationSeconds);
        if (error != std::errc{} || end != argument.data() + argument.size() ||
            durationSeconds < 1 || durationSeconds > 86'400) {
            std::cerr << "Invalid duration; expected an integer from 1 to 86400 seconds\n";
            return 2;
        }
    }
    planetcapture::FrameFanOut fanOut;
    auto recorder = fanOut.subscribe("stress-recorder", 64,
                                     planetcapture::OverflowPolicy::DropNewest);
    auto analysis = fanOut.subscribe("stress-analysis", 2,
                                     planetcapture::OverflowPolicy::DropOldest);
    std::atomic_uint64_t received{0};
    std::atomic_uint64_t consumed{0};
    std::atomic_uint64_t analyzed{0};

    std::jthread recorderThread([&](std::stop_token token) {
        while (true) {
            auto frame = recorder->waitPopFor(std::chrono::milliseconds(100));
            if (frame) {
                ++consumed;
            } else {
                if (recorder->statistics().closed || token.stop_requested()) break;
            }
        }
    });
    std::jthread analysisThread([&](std::stop_token token) {
        while (true) {
            auto frame = analysis->waitPopFor(std::chrono::milliseconds(100));
            if (frame) {
                static_cast<void>(planetcapture::analyzeFrame(*frame));
                ++analyzed;
            } else {
                if (analysis->statistics().closed || token.stop_requested()) break;
            }
        }
    });

    planetcapture::SimulatorCameraDriver camera;
    camera.connect("simulator-0");
    auto settings = camera.settings();
    settings.roi = {0, 0, 160, 120};
    settings.pixelFormat = planetcapture::PixelFormat::Raw8;
    settings.requestedFramesPerSecond = 120.0;
    camera.applySettings(settings);
    camera.startStreaming([&](planetcapture::Frame frame) {
        ++received;
        static_cast<void>(fanOut.publish(std::move(frame)));
    });

    const auto started = std::chrono::steady_clock::now();
    auto nextReport = started + std::chrono::minutes(1);
    const auto ends = started + std::chrono::seconds(durationSeconds);
    while (std::chrono::steady_clock::now() < ends) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (std::chrono::steady_clock::now() >= nextReport) {
            std::cout << "progress_seconds="
                      << std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::steady_clock::now() - started).count()
                      << " received=" << received.load()
                      << " recorder_drops=" << recorder->statistics().droppedFrames
                      << " analysis_drops=" << analysis->statistics().droppedFrames
                      << std::endl;
            nextReport += std::chrono::minutes(1);
        }
    }

    camera.stopStreaming();
    fanOut.closeAll();
    // Closing the channels wakes both consumers.  Let them drain every queued
    // frame before joining; requesting stop here made the harness occasionally
    // under-count frames during a busy shutdown and could hide a real backlog.
    recorderThread.join();
    analysisThread.join();
    camera.disconnect();

    const auto recorderStats = recorder->statistics();
    const auto analysisStats = analysis->statistics();
    const auto driverStats = camera.statistics();
    std::cout << "duration_seconds=" << durationSeconds
              << " received=" << received.load()
              << " consumed=" << consumed.load()
              << " analyzed=" << analyzed.load()
              << " recorder_drops=" << recorderStats.droppedFrames
              << " analysis_drops=" << analysisStats.droppedFrames
              << " driver_drops=" << driverStats.framesDroppedByDriver
              << std::endl;
    const auto minimumExpected = static_cast<std::uint64_t>(durationSeconds) * 90U;
    const auto receivedFrames = received.load();
    const bool recorderAccounted =
        consumed.load() + recorderStats.droppedFrames == receivedFrames;
    const bool analysisAccounted =
        analyzed.load() + analysisStats.droppedFrames == receivedFrames;
    return receivedFrames >= minimumExpected && recorderAccounted &&
                   analysisAccounted && recorderStats.droppedFrames == 0 &&
                   driverStats.framesDroppedByDriver == 0
               ? 0 : 1;
}
