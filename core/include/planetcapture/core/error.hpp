#pragma once

#include <stdexcept>
#include <string>
#include <utility>

namespace planetcapture {

enum class ErrorCode {
    DeviceUnavailable,
    InvalidSetting,
    StreamTimeout,
    BufferExhausted,
    StorageUnavailable,
    WriteFailure,
    ProtocolError,
    Cancelled,
    Internal,
};

class PlanetCaptureError : public std::runtime_error {
public:
    PlanetCaptureError(ErrorCode code, std::string message, bool recoverable)
        : std::runtime_error(std::move(message)), code_(code), recoverable_(recoverable) {}

    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] bool recoverable() const noexcept { return recoverable_; }

private:
    ErrorCode code_{ErrorCode::Internal};
    bool recoverable_{false};
};

} // namespace planetcapture
