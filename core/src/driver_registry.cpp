#include "planetcapture/core/driver_registry.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace planetcapture {

bool CameraDriverRegistry::registerFactory(std::string id, Factory factory)
{
    if (id.empty() || !factory) {
        throw std::invalid_argument("Driver id and factory must be valid");
    }
    std::scoped_lock lock(mutex_);
    return factories_.emplace(std::move(id), std::move(factory)).second;
}

bool CameraDriverRegistry::contains(std::string_view id) const
{
    std::scoped_lock lock(mutex_);
    return factories_.contains(std::string(id));
}

std::vector<std::string> CameraDriverRegistry::driverIds() const
{
    std::scoped_lock lock(mutex_);
    std::vector<std::string> result;
    result.reserve(factories_.size());
    for (const auto& [id, factory] : factories_) {
        static_cast<void>(factory);
        result.push_back(id);
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::unique_ptr<ICameraDriver> CameraDriverRegistry::create(std::string_view id) const
{
    std::scoped_lock lock(mutex_);
    const auto found = factories_.find(std::string(id));
    if (found == factories_.end()) {
        throw std::out_of_range("Unknown camera driver id");
    }
    auto driver = found->second();
    if (!driver) {
        throw std::runtime_error("Camera driver factory returned null");
    }
    return driver;
}

} // namespace planetcapture
