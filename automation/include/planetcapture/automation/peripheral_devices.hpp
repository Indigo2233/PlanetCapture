#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace planetcapture {

enum class GuideDirection {
    North,
    South,
    East,
    West,
};

class IMount {
public:
    virtual ~IMount() = default;
    virtual void connect() = 0;
    virtual void disconnect() noexcept = 0;
    [[nodiscard]] virtual bool isConnected() const noexcept = 0;
    virtual void pulseGuide(GuideDirection direction, std::uint32_t milliseconds) = 0;
};

class IFilterWheel {
public:
    virtual ~IFilterWheel() = default;
    virtual void connect() = 0;
    virtual void disconnect() noexcept = 0;
    [[nodiscard]] virtual bool isConnected() const noexcept = 0;
    [[nodiscard]] virtual std::vector<std::string> filters() const = 0;
    [[nodiscard]] virtual std::uint32_t currentSlot() const = 0;
    virtual void moveTo(std::uint32_t slot) = 0;
};

class IFocuser {
public:
    virtual ~IFocuser() = default;
    virtual void connect() = 0;
    virtual void disconnect() noexcept = 0;
    [[nodiscard]] virtual bool isConnected() const noexcept = 0;
    [[nodiscard]] virtual std::int32_t position() const = 0;
    virtual void moveTo(std::int32_t position) = 0;
};

class SimulatorMount final : public IMount {
public:
    void connect() override;
    void disconnect() noexcept override;
    [[nodiscard]] bool isConnected() const noexcept override;
    void pulseGuide(GuideDirection direction, std::uint32_t milliseconds) override;
    [[nodiscard]] double rightAscensionOffsetArcseconds() const noexcept;
    [[nodiscard]] double declinationOffsetArcseconds() const noexcept;

private:
    bool connected_{false};
    double raOffsetArcseconds_{};
    double decOffsetArcseconds_{};
};

class SimulatorFilterWheel final : public IFilterWheel {
public:
    explicit SimulatorFilterWheel(
        std::vector<std::string> filters = {"L", "R", "G", "B", "CH4"});
    void connect() override;
    void disconnect() noexcept override;
    [[nodiscard]] bool isConnected() const noexcept override;
    [[nodiscard]] std::vector<std::string> filters() const override;
    [[nodiscard]] std::uint32_t currentSlot() const override;
    void moveTo(std::uint32_t slot) override;

private:
    std::vector<std::string> filters_;
    std::uint32_t currentSlot_{};
    bool connected_{false};
};

class SimulatorFocuser final : public IFocuser {
public:
    void connect() override;
    void disconnect() noexcept override;
    [[nodiscard]] bool isConnected() const noexcept override;
    [[nodiscard]] std::int32_t position() const override;
    void moveTo(std::int32_t position) override;

private:
    std::int32_t position_{10'000};
    bool connected_{false};
};

} // namespace planetcapture
