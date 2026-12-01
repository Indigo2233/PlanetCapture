#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <string>
#include <thread>

namespace planetcapture::ui {
struct BoundedAxisMotionResult {
    bool started{}, stopped{}, cancelled{};
    int elapsedMilliseconds{};
    std::string exception;
    bool success() const { return started && stopped && !cancelled && exception.empty(); }
};

// Run on the mount's serial worker, NOT a GUI QTimer. Even if image rendering
// stalls the UI, zero rate is issued on time, on every exit path. Start-call
// latency is part of the budget, not extra motor-on time after a slow RPC.
template<class Command, class Cancelled>
BoundedAxisMotionResult runBoundedAxisMotion(
    double rate, int milliseconds, Command command, Cancelled cancelled)
{
    BoundedAxisMotionResult result;
    if (!std::isfinite(rate) || std::abs(rate) < 1e-10 ||
        std::abs(rate) > .04 || milliseconds < 50 || milliseconds > 1000) return result;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(milliseconds);
    try {
        result.cancelled = cancelled();
        if (!result.cancelled) result.started = command(rate);
        while (result.started && !result.cancelled && std::chrono::steady_clock::now() < deadline) {
            result.cancelled = cancelled();
            if (!result.cancelled) std::this_thread::sleep_for(std::min(
                std::chrono::milliseconds(10),
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())));
        }
        result.cancelled |= cancelled();
    } catch (const std::exception& error) { result.exception = error.what(); }
      catch (...) { result.exception = "unknown axis motion exception"; }
    try { result.stopped = command(0.0); }
    catch (const std::exception& error) { result.exception = error.what(); }
    catch (...) { result.exception = "axis stop exception"; }
    result.elapsedMilliseconds = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count());
    return result;
}
} // namespace planetcapture::ui
