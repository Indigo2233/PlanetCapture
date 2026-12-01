#pragma once

#include "planetcapture/core/camera_driver.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace planetcapture {

class CameraDriverRegistry {
public:
    using Factory = std::function<std::unique_ptr<ICameraDriver>()>;

    [[nodiscard]] bool registerFactory(std::string id, Factory factory);
    [[nodiscard]] bool contains(std::string_view id) const;
    [[nodiscard]] std::vector<std::string> driverIds() const;
    [[nodiscard]] std::unique_ptr<ICameraDriver> create(std::string_view id) const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, Factory> factories_;
};

} // namespace planetcapture
