#pragma once

#include <chrono>
#include <mutex>
#include <string>

namespace planetcapture {

struct PrecisionTimestamp {
    std::chrono::system_clock::time_point utc;
    std::chrono::steady_clock::time_point monotonic;
    std::chrono::nanoseconds estimatedUncertainty{};
    std::string source;
    bool externallySynchronized{false};
};

class ITimeSource {
public:
    virtual ~ITimeSource() = default;
    [[nodiscard]] virtual PrecisionTimestamp now() const = 0;
};

class SystemTimeSource final : public ITimeSource {
public:
    [[nodiscard]] PrecisionTimestamp now() const override
    {
        return {
            std::chrono::system_clock::now(),
            std::chrono::steady_clock::now(),
            std::chrono::milliseconds(5),
            "System clock",
            false,
        };
    }
};

class DisciplinedTimeSource final : public ITimeSource {
public:
    explicit DisciplinedTimeSource(
        std::chrono::seconds staleAfter = std::chrono::seconds(30));

    void synchronize(std::chrono::system_clock::time_point referenceUtc,
                     std::chrono::steady_clock::time_point referenceMonotonic,
                     std::chrono::nanoseconds uncertainty,
                     std::string source);
    void clearSynchronization();
    [[nodiscard]] PrecisionTimestamp now() const override;

private:
    mutable std::mutex mutex_;
    bool synchronized_{};
    std::chrono::system_clock::time_point referenceUtc_{};
    std::chrono::steady_clock::time_point referenceMonotonic_{};
    std::chrono::nanoseconds uncertainty_{};
    std::chrono::seconds staleAfter_{};
    std::string source_;
};

} // namespace planetcapture
