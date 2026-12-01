#include "planetcapture/core/network_device_policy.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace planetcapture {
namespace {

std::string lower(std::string value)
{
    std::ranges::transform(value, value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

bool isLoopbackHost(const std::string& host)
{
    const auto folded = lower(host);
    if (folded == "localhost" || folded == "::1" || folded == "[::1]") return true;
    if (!folded.starts_with("127.")) return false;
    return std::ranges::all_of(folded, [](unsigned char character) {
        return std::isdigit(character) != 0 || character == '.';
    });
}

} // namespace

NetworkEndpointValidation validateNetworkEndpoint(const NetworkEndpoint& endpoint)
{
    NetworkEndpointValidation result;
    const auto scheme = lower(endpoint.scheme);
    result.encrypted = scheme == "https";
    result.loopback = isLoopbackHost(endpoint.host);
    if (scheme != "http" && scheme != "https") {
        result.message = "Only HTTP or HTTPS device endpoints are supported";
        return result;
    }
    if (endpoint.host.empty() ||
        std::ranges::any_of(endpoint.host, [](unsigned char character) {
            return std::isspace(character) != 0 || character == '/' ||
                   character == '@' || character == '?' || character == '#';
        })) {
        result.message = "Device host must be a host name or IP address without credentials or a path";
        return result;
    }
    if (endpoint.port == 0) {
        result.message = "Device endpoint port must be between 1 and 65535";
        return result;
    }
    if (scheme == "http" && !result.loopback && !endpoint.allowInsecureRemoteHttp) {
        result.message = "Remote unencrypted HTTP requires explicit operator approval";
        return result;
    }
    result.valid = true;
    result.message = result.encrypted ? "Encrypted network endpoint"
                                      : result.loopback
                                            ? "Unencrypted loopback endpoint"
                                            : "Unencrypted remote endpoint explicitly approved";
    return result;
}

std::chrono::milliseconds reconnectDelay(
    const ReconnectPolicy& policy, std::uint32_t attempt, double jitterUnit)
{
    if (policy.initialDelay <= std::chrono::milliseconds::zero() ||
        policy.maximumDelay < policy.initialDelay || policy.multiplier < 1.0 ||
        policy.jitterFraction < 0.0 || policy.jitterFraction > 1.0 ||
        !std::isfinite(policy.multiplier) || !std::isfinite(policy.jitterFraction)) {
        throw std::invalid_argument("Invalid reconnect policy");
    }
    const auto cappedAttempt = std::min<std::uint32_t>(attempt, 63);
    const long double scaled = static_cast<long double>(policy.initialDelay.count()) *
                               std::pow(static_cast<long double>(policy.multiplier),
                                        static_cast<long double>(cappedAttempt));
    const long double capped = std::min<long double>(
        scaled, static_cast<long double>(policy.maximumDelay.count()));
    const double unit = std::clamp(jitterUnit, 0.0, 1.0);
    const long double jitter = 1.0L +
        static_cast<long double>((unit - 0.5) * 2.0 * policy.jitterFraction);
    const auto milliseconds = std::clamp<long double>(
        std::round(capped * jitter), 1.0L,
        static_cast<long double>(policy.maximumDelay.count()));
    return std::chrono::milliseconds(static_cast<std::int64_t>(milliseconds));
}

bool shouldRetryNetworkFailure(
    const ReconnectPolicy& policy, std::uint32_t attempt,
    int httpStatusCode, bool transportFailure) noexcept
{
    if (attempt >= policy.maximumAttempts) return false;
    if (transportFailure) return true;
    return httpStatusCode == 408 || httpStatusCode == 425 ||
           httpStatusCode == 429 || httpStatusCode >= 500;
}

} // namespace planetcapture
