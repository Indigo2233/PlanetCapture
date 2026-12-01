#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace planetcapture {

struct NetworkEndpoint {
    std::string scheme{"https"};
    std::string host;
    std::uint16_t port{};
    bool allowInsecureRemoteHttp{};
};

struct NetworkEndpointValidation {
    bool valid{};
    bool encrypted{};
    bool loopback{};
    std::string message;
};

struct ReconnectPolicy {
    std::chrono::milliseconds initialDelay{500};
    std::chrono::milliseconds maximumDelay{30'000};
    double multiplier{2.0};
    double jitterFraction{0.2};
    std::uint32_t maximumAttempts{10};
};

[[nodiscard]] NetworkEndpointValidation validateNetworkEndpoint(
    const NetworkEndpoint& endpoint);

// jitterUnit must be in [0, 1]. A value of 0.5 returns the unjittered delay.
[[nodiscard]] std::chrono::milliseconds reconnectDelay(
    const ReconnectPolicy& policy, std::uint32_t attempt, double jitterUnit = 0.5);

[[nodiscard]] bool shouldRetryNetworkFailure(
    const ReconnectPolicy& policy, std::uint32_t attempt,
    int httpStatusCode, bool transportFailure) noexcept;

} // namespace planetcapture
