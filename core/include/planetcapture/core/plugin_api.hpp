#pragma once

#include "planetcapture/core/camera_driver.hpp"

#include <cstdint>

namespace planetcapture {

inline constexpr std::uint32_t kCameraPluginAbiVersion = 1;

struct CameraDriverPluginApiV1 {
    std::uint32_t structureSize{};
    std::uint32_t abiVersion{};
    const char* pluginId{};
    const char* displayName{};
    ICameraDriver* (*createDriver)(){};
    void (*destroyDriver)(ICameraDriver*){};
};

using QueryCameraPluginApi = const CameraDriverPluginApiV1* (*)(std::uint32_t requestedVersion);
inline constexpr const char* kQueryCameraPluginSymbol = "planetcapture_query_camera_plugin";

} // namespace planetcapture
