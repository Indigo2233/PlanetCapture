#include "planetcapture/drivers/qhy_camera_driver.hpp"

#include "planetcapture/core/frame_buffer_pool.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>

using qhyccd_handle = void;
extern "C" {
__declspec(dllimport) std::uint32_t __stdcall InitQHYCCDResource(void);
__declspec(dllimport) std::uint32_t __stdcall ReleaseQHYCCDResource(void);
__declspec(dllimport) std::uint32_t __stdcall ScanQHYCCD(void);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDId(std::uint32_t, char*);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDModel(char*, char*);
__declspec(dllimport) qhyccd_handle* __stdcall OpenQHYCCD(char*);
__declspec(dllimport) std::uint32_t __stdcall CloseQHYCCD(qhyccd_handle*);
__declspec(dllimport) std::uint32_t __stdcall SetQHYCCDStreamMode(qhyccd_handle*, std::uint8_t);
__declspec(dllimport) std::uint32_t __stdcall InitQHYCCD(qhyccd_handle*);
__declspec(dllimport) std::uint32_t __stdcall IsQHYCCDControlAvailable(qhyccd_handle*, int);
__declspec(dllimport) std::uint32_t __stdcall SetQHYCCDParam(qhyccd_handle*, int, double);
__declspec(dllimport) double __stdcall GetQHYCCDParam(qhyccd_handle*, int);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDParamMinMaxStep(qhyccd_handle*, int, double*, double*, double*);
__declspec(dllimport) std::uint32_t __stdcall SetQHYCCDResolution(qhyccd_handle*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDMemLength(qhyccd_handle*);
__declspec(dllimport) std::uint32_t __stdcall BeginQHYCCDLive(qhyccd_handle*);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDLiveFrame(qhyccd_handle*, std::uint32_t*, std::uint32_t*, std::uint32_t*, std::uint32_t*, std::uint8_t*);
__declspec(dllimport) std::uint32_t __stdcall StopQHYCCDLive(qhyccd_handle*);
__declspec(dllimport) std::uint32_t __stdcall SetQHYCCDBinMode(qhyccd_handle*, std::uint32_t, std::uint32_t);
__declspec(dllimport) std::uint32_t __stdcall SetQHYCCDBitsMode(qhyccd_handle*, std::uint32_t);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDChipInfo(qhyccd_handle*, double*, double*, std::uint32_t*, std::uint32_t*, double*, double*, std::uint32_t*);
__declspec(dllimport) std::uint32_t __stdcall GetQHYCCDEffectiveArea(qhyccd_handle*, std::uint32_t*, std::uint32_t*, std::uint32_t*, std::uint32_t*);
}

namespace planetcapture {
namespace {

constexpr std::uint32_t QHYCCD_SUCCESS = 0;
constexpr int CONTROL_BRIGHTNESS = 0, CONTROL_CONTRAST = 1,
    CONTROL_WBR = 2, CONTROL_WBB = 3, CONTROL_WBG = 4, CONTROL_GAMMA = 5,
    CONTROL_GAIN = 6, CONTROL_OFFSET = 7, CONTROL_EXPOSURE = 8,
    CONTROL_SPEED = 9, CONTROL_USBTRAFFIC = 12, CONTROL_CURTEMP = 14,
    CONTROL_ROWNOISERE = 13, CONTROL_CURPWM = 15, CONTROL_MANULPWM = 16,
    CONTROL_COOLER = 18,
    CAM_COLOR = 20, CAM_BIN1X1MODE = 21, CAM_BIN2X2MODE = 22,
    CAM_BIN3X3MODE = 23, CAM_BIN4X4MODE = 24, CAM_8BITS = 34,
    CAM_16BITS = 35, CAM_IS_COLOR = 59, CAM_HUMIDITY = 62,
    CAM_PRESSURE = 63, CAM_SENSOR_STATUS = 67, CAM_BIN6X6MODE = 75,
    CAM_BIN8X8MODE = 76, CONTROL_REMOVE_RBI = 79,
    CONTROL_GLOBAL_RESET = 80, QHYCCD_3A_AUTOEXPOSURE = 39,
    CONTROL_AUTOEXPOSURE = 88,
    CONTROL_AUTOEXP_TARGET = 89, CONTROL_AUTOEXP_SAMPLE_AREA = 90,
    CONTROL_AUTOEXP_MAX_MS = 91, CONTROL_AUTOEXP_MAX_GAIN = 92,
    CONTROL_AUTOWHITEBALANCE = 1024, CONTROL_IMAGE_STABILIZATION = 1030,
    CONTROL_DPC = 1032, CONTROL_DPC_VALUE = 1033, CONTROL_HDR = 1034;
constexpr std::uint32_t BAYER_GB = 1, BAYER_GR = 2, BAYER_BG = 3, BAYER_RG = 4;
constexpr std::string_view kPrefix = "qhy:";
constexpr std::size_t kDefaultBudget = 256U * 1024U * 1024U;
// QHYCCD exposes process-global resources and a number of SDK builds are not
// re-entrant across discovery, control and live-frame calls.  Serializing the
// boundary prevents a second camera/control request from racing a live fetch.
std::recursive_mutex qhySdkMutex;

void check(std::uint32_t result, std::string_view operation)
{
    if (result != QHYCCD_SUCCESS) {
        throw std::runtime_error(std::string(operation) + " failed (QHY error " +
                                 std::to_string(result) + ")");
    }
}

struct QhyResource {
    QhyResource()
    {
        std::scoped_lock lock(qhySdkMutex);
        check(InitQHYCCDResource(), "InitQHYCCDResource");
    }
    ~QhyResource()
    {
        std::scoped_lock lock(qhySdkMutex);
        static_cast<void>(ReleaseQHYCCDResource());
    }
};

std::shared_ptr<QhyResource> acquireResource()
{
    static std::mutex mutex;
    static std::weak_ptr<QhyResource> weak;
    std::scoped_lock lock(mutex);
    auto resource = weak.lock();
    if (!resource) {
        resource = std::make_shared<QhyResource>();
        weak = resource;
    }
    return resource;
}

std::string stripPrefix(std::string_view id)
{
    if (!id.starts_with(kPrefix)) throw std::invalid_argument("Not a QHY camera id");
    id.remove_prefix(kPrefix.size());
    if (id.empty()) throw std::invalid_argument("Malformed QHY camera id");
    return std::string(id);
}

bool available(qhyccd_handle* handle, int id)
{
    return IsQHYCCDControlAvailable(handle, id) == QHYCCD_SUCCESS;
}

int autoExposureControl(qhyccd_handle* handle)
{
    if (available(handle, CONTROL_AUTOEXPOSURE)) return CONTROL_AUTOEXPOSURE;
    if (available(handle, QHYCCD_3A_AUTOEXPOSURE)) return QHYCCD_3A_AUTOEXPOSURE;
    return -1;
}

BayerPattern bayerPattern(qhyccd_handle* handle)
{
    const auto value = IsQHYCCDControlAvailable(handle, CAM_COLOR);
    switch (value) {
    case BAYER_RG: return BayerPattern::Rggb;
    case BAYER_GR: return BayerPattern::Grbg;
    case BAYER_GB: return BayerPattern::Gbrg;
    case BAYER_BG: return BayerPattern::Bggr;
    default: return BayerPattern::None;
    }
}

std::uint32_t alignDown(std::uint32_t value, std::uint32_t alignment)
{
    return alignment > 1 ? value - value % alignment : value;
}

bool contains(const std::vector<PixelFormat>& values, PixelFormat value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool contains(const std::vector<std::uint32_t>& values, std::uint32_t value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

struct ControlPresentation {
    int id;
    const char* key;
    const char* name;
    const char* unit;
    double scale;
    double rawScale;
    int decimals;
    bool writable;
    bool visible;
    double fallbackMinimum;
    double fallbackMaximum;
    double fallbackStep;
};

constexpr ControlPresentation kControls[] = {
    {CONTROL_EXPOSURE, "exposure", "曝光", "ms", 0.001, 1.0, 3, true, true, 1, 3.6e9, 1},
    {CONTROL_GAIN, "gain", "增益", "", 1.0, 1.0, 0, true, true, 0, 1000, 1},
    {CONTROL_OFFSET, "offset", "偏置", "", 1.0, 1.0, 0, true, true, 0, 255, 1},
    {CONTROL_SPEED, "readout_speed", "读取速度", "", 1.0, 1.0, 0, true, true, 0, 10, 1},
    {CONTROL_USBTRAFFIC, "usb_traffic", "USB 带宽", "", 1.0, 1.0, 0, true, true, 0, 100, 1},
    {CONTROL_COOLER, "cooler_target", "制冷目标", "°C", 0.01, 100.0, 2, true, true, -100, 50, 0.1},
    {CONTROL_CURTEMP, "temperature", "传感器温度", "°C", 0.01, 100.0, 2, false, true, -100, 100, 0.01},
    {CONTROL_CURPWM, "cooler_power", "制冷功率", "%", 100.0 / 255.0, 1.0, 1, false, true, 0, 255, 1},
    {CONTROL_MANULPWM, "cooler_power_set", "手动制冷功率", "%", 100.0 / 255.0, 1.0, 1, true, false, 0, 255, 1},
    {CONTROL_BRIGHTNESS, "brightness", "亮度", "", 1.0, 1.0, 0, true, false, -255, 255, 1},
    {CONTROL_CONTRAST, "contrast", "对比度", "", 1.0, 1.0, 0, true, false, -255, 255, 1},
    {CONTROL_GAMMA, "gamma", "伽马", "", 0.01, 100.0, 2, true, false, 0.1, 10, 0.01},
    {CONTROL_WBR, "white_balance_red", "白平衡·红", "", 1.0, 1.0, 0, true, false, 0, 255, 1},
    {CONTROL_WBG, "white_balance_green", "白平衡·绿", "", 1.0, 1.0, 0, true, false, 0, 255, 1},
    {CONTROL_WBB, "white_balance_blue", "白平衡·蓝", "", 1.0, 1.0, 0, true, false, 0, 255, 1},
    {CONTROL_ROWNOISERE, "row_noise_reduction", "行噪声抑制", "", 1.0, 1.0, 0, true, false, 0, 1, 1},
    {CAM_HUMIDITY, "humidity", "相机腔湿度", "%", 0.01, 100.0, 2, false, false, 0, 100, 0.01},
    {CAM_PRESSURE, "pressure", "相机腔气压", "mbar", 0.1, 10.0, 1, false, false, 0, 2000, 0.1},
    {CAM_SENSOR_STATUS, "sensor_status", "传感器状态", "", 1.0, 1.0, 0, false, false, 0, 9, 1},
    {CONTROL_REMOVE_RBI, "remove_rbi", "RBI 清除", "", 1.0, 1.0, 0, true, false, 0, 1, 1},
    {CONTROL_GLOBAL_RESET, "global_reset", "全局复位模式", "", 1.0, 1.0, 0, true, false, 0, 1, 1},
    {CONTROL_AUTOEXP_TARGET, "auto_exposure_target", "自动曝光目标", "", 1.0, 1.0, 0, true, false, 0, 255, 1},
    {CONTROL_AUTOEXP_SAMPLE_AREA, "auto_exposure_area", "自动曝光区域", "", 1.0, 1.0, 0, true, false, 0, 3, 1},
    {CONTROL_AUTOEXP_MAX_MS, "auto_exposure_max_ms", "自动曝光上限", "ms", 1.0, 1.0, 0, true, false, 1, 3.6e6, 1},
    {CONTROL_AUTOEXP_MAX_GAIN, "auto_gain_max", "自动增益上限", "", 1.0, 1.0, 0, true, false, 0, 1000, 1},
    {CONTROL_AUTOWHITEBALANCE, "auto_white_balance", "自动白平衡", "", 1.0, 1.0, 0, true, false, 0, 1, 1},
    {CONTROL_IMAGE_STABILIZATION, "image_stabilization", "图像稳定", "", 1.0, 1.0, 0, true, false, 0, 1, 1},
    {CONTROL_DPC, "defect_pixel", "坏点校正", "", 1.0, 1.0, 0, true, false, 0, 1, 1},
    {CONTROL_DPC_VALUE, "defect_pixel_level", "坏点校正强度", "", 1.0, 1.0, 0, true, false, 0, 100, 1},
    {CONTROL_HDR, "hdr", "HDR 合成", "", 1.0, 1.0, 0, true, false, 0, 2, 1},
};

const ControlPresentation* presentationFor(int id)
{
    const auto found = std::find_if(std::begin(kControls), std::end(kControls),
        [id](const auto& item) { return item.id == id; });
    return found == std::end(kControls) ? nullptr : &*found;
}

} // namespace

struct QhyCameraDriver::Impl {
    mutable std::mutex mutex;
    mutable std::mutex errorMutex;
    std::shared_ptr<QhyResource> resource;
    qhyccd_handle* handle{};
    std::string id;
    CameraCapabilities capabilities;
    CameraSettings settings;
    std::vector<CameraControlDescriptor> controls;
    std::atomic_bool streaming{false};
    std::jthread worker;
    std::atomic_uint64_t drops{0};
    std::atomic_size_t budget{kDefaultBudget};
    std::string lastError;

    void error(std::string value)
    {
        std::scoped_lock lock(errorMutex);
        lastError = std::move(value);
    }
};

QhyCameraDriver::QhyCameraDriver() : impl_(std::make_unique<Impl>()) {}
QhyCameraDriver::~QhyCameraDriver() { disconnect(); }

std::vector<CameraDescriptor> QhyCameraDriver::enumerate() const
{
    auto resource = acquireResource();
    std::scoped_lock sdkLock(qhySdkMutex);
    std::vector<CameraDescriptor> result;
    const auto count = ScanQHYCCD();
    if (count == std::numeric_limits<std::uint32_t>::max()) return result;
    for (std::uint32_t index = 0; index < count; ++index) {
        char id[128]{};
        if (GetQHYCCDId(index, id) != QHYCCD_SUCCESS) continue;
        char model[128]{};
        if (GetQHYCCDModel(id, model) != QHYCCD_SUCCESS || model[0] == '\0') {
            const auto idLength = std::min(std::strlen(id), sizeof(model) - 1);
            std::copy_n(id, idLength, model);
            model[idLength] = '\0';
        }
        result.push_back({std::string(kPrefix) + id, model, "QHYCCD SDK"});
    }
    return result;
}

void QhyCameraDriver::connect(std::string_view cameraId)
{
    disconnect();
    auto resource = acquireResource();
    auto id = stripPrefix(cameraId);
    std::scoped_lock sdkLock(qhySdkMutex);
    auto* handle = OpenQHYCCD(id.data());
    if (!handle) throw std::runtime_error("OpenQHYCCD failed");
    try {
        check(SetQHYCCDStreamMode(handle, 1), "SetQHYCCDStreamMode");
        check(InitQHYCCD(handle), "InitQHYCCD");
        CameraCapabilities caps;
        double chipW = 0, chipH = 0, pixelW = 0, pixelH = 0;
        std::uint32_t width = 0, height = 0, bits = 0;
        check(GetQHYCCDChipInfo(handle, &chipW, &chipH, &width, &height,
                                &pixelW, &pixelH, &bits), "GetQHYCCDChipInfo");
        std::uint32_t x = 0, y = 0, effectiveW = width, effectiveH = height;
        static_cast<void>(GetQHYCCDEffectiveArea(handle, &x, &y, &effectiveW, &effectiveH));
        caps.roi = {effectiveW, effectiveH, 2, 2, 2, 2};
        caps.pixelSizeMicrometers = (pixelW + pixelH) / 2.0;
        caps.bayerPattern = bayerPattern(handle);
        const bool color = caps.bayerPattern != BayerPattern::None || available(handle, CAM_IS_COLOR);
        if (available(handle, CAM_8BITS) || bits <= 8)
            caps.pixelFormats.push_back(color ? PixelFormat::Raw8 : PixelFormat::Mono8);
        if (available(handle, CAM_16BITS) || bits > 8)
            caps.pixelFormats.push_back(color ? PixelFormat::Raw16 : PixelFormat::Mono16);
        if (caps.pixelFormats.empty()) caps.pixelFormats.push_back(color ? PixelFormat::Raw16 : PixelFormat::Mono16);
        const std::pair<int, std::uint32_t> bins[] = {
            {CAM_BIN1X1MODE, 1}, {CAM_BIN2X2MODE, 2}, {CAM_BIN3X3MODE, 3},
            {CAM_BIN4X4MODE, 4}, {CAM_BIN6X6MODE, 6}, {CAM_BIN8X8MODE, 8}};
        for (const auto [control, bin] : bins) if (available(handle, control)) caps.binningModes.push_back(bin);
        if (caps.binningModes.empty()) caps.binningModes.push_back(1);

        std::vector<CameraControlDescriptor> controls;
        for (const auto& presentation : kControls) {
            if (!available(handle, presentation.id)) continue;
            double minimum = presentation.fallbackMinimum;
            double maximum = presentation.fallbackMaximum;
            double step = presentation.fallbackStep;
            const auto rangeResult = GetQHYCCDParamMinMaxStep(
                handle, presentation.id, &minimum, &maximum, &step);
            if (!std::isfinite(minimum) || !std::isfinite(maximum) ||
                !std::isfinite(step) || maximum < minimum ||
                rangeResult != QHYCCD_SUCCESS) {
                minimum = presentation.fallbackMinimum;
                maximum = presentation.fallbackMaximum;
                step = presentation.fallbackStep;
            }
            auto sdkValue = GetQHYCCDParam(handle, presentation.id);
            if (!std::isfinite(sdkValue)) {
                sdkValue = minimum;
            } else if (!presentation.writable) {
                minimum = std::min(minimum, sdkValue);
                maximum = std::max(maximum, sdkValue);
            } else if (sdkValue < minimum || sdkValue > maximum) {
                sdkValue = std::clamp(sdkValue, minimum, maximum);
            }
            CameraControlDescriptor descriptor;
            descriptor.id = static_cast<std::int32_t>(presentation.id);
            descriptor.key = presentation.key;
            descriptor.displayName = presentation.name;
            descriptor.description = std::string("QHYCCD SDK 动态提供：") + presentation.name;
            descriptor.unit = presentation.unit;
            descriptor.displayScale = presentation.scale;
            descriptor.displayDecimals = presentation.decimals;
            descriptor.writable = presentation.writable;
            descriptor.visibleByDefault = presentation.visible;
            descriptor.automaticSupported = presentation.id == CONTROL_EXPOSURE &&
                autoExposureControl(handle) >= 0;
            descriptor.range = {
                static_cast<std::int64_t>(std::llround(minimum * presentation.rawScale)),
                static_cast<std::int64_t>(std::llround(maximum * presentation.rawScale)),
                std::max<std::int64_t>(1, static_cast<std::int64_t>(
                    std::llround(step * presentation.rawScale))),
                static_cast<std::int64_t>(std::llround(sdkValue * presentation.rawScale))};
            controls.push_back(descriptor);
            if (presentation.id == CONTROL_EXPOSURE) caps.exposureMicroseconds = descriptor.range;
            if (presentation.id == CONTROL_GAIN) caps.gain = descriptor.range;
        }
        if (caps.exposureMicroseconds.maximum <= caps.exposureMicroseconds.minimum)
            caps.exposureMicroseconds = {1, 3'600'000'000LL, 1, 10'000};
        if (caps.gain.maximum <= caps.gain.minimum) caps.gain = {0, 100, 1, 0};
        caps.supportsCooling = available(handle, CONTROL_COOLER);
        caps.supportsUsbBandwidth = available(handle, CONTROL_USBTRAFFIC);

        CameraSettings settings;
        settings.roi = {0, 0, effectiveW, effectiveH};
        settings.binning = 1;
        settings.pixelFormat = caps.pixelFormats.front();
        settings.exposureMicroseconds = static_cast<std::int64_t>(std::llround(GetQHYCCDParam(handle, CONTROL_EXPOSURE)));
        settings.gain = static_cast<std::int64_t>(std::llround(GetQHYCCDParam(handle, CONTROL_GAIN)));
        settings.requestedFramesPerSecond = 30.0;
        std::scoped_lock lock(impl_->mutex);
        impl_->resource = std::move(resource);
        impl_->handle = handle;
        impl_->id = std::move(id);
        impl_->capabilities = std::move(caps);
        impl_->controls = std::move(controls);
        impl_->settings = settings;
        impl_->drops.store(0);
        impl_->error({});
    } catch (...) {
        static_cast<void>(CloseQHYCCD(handle));
        throw;
    }
}

void QhyCameraDriver::disconnect() noexcept
{
    stopStreaming();
    std::scoped_lock lock(impl_->mutex);
    std::scoped_lock sdkLock(qhySdkMutex);
    if (impl_->handle) static_cast<void>(CloseQHYCCD(impl_->handle));
    impl_->handle = nullptr;
    impl_->controls.clear();
    impl_->resource.reset();
}

bool QhyCameraDriver::isConnected() const noexcept
{
    std::scoped_lock lock(impl_->mutex);
    return impl_->handle != nullptr;
}

CameraCapabilities QhyCameraDriver::capabilities() const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->handle) throw std::logic_error("QHY camera is not connected");
    return impl_->capabilities;
}

CameraSettings QhyCameraDriver::settings() const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->handle) throw std::logic_error("QHY camera is not connected");
    return impl_->settings;
}

CameraSettings QhyCameraDriver::applySettings(const CameraSettings& requested)
{
    std::scoped_lock lock(impl_->mutex);
    std::scoped_lock sdkLock(qhySdkMutex);
    if (!impl_->handle) throw std::logic_error("QHY camera is not connected");
    if (impl_->streaming.load()) throw std::logic_error("Stop preview before changing QHY frame layout");
    auto accepted = requested;
    if (!contains(impl_->capabilities.binningModes, accepted.binning)) throw std::invalid_argument("Unsupported QHY binning mode");
    if (!contains(impl_->capabilities.pixelFormats, accepted.pixelFormat)) throw std::invalid_argument("Unsupported QHY pixel format");
    const auto bin = accepted.binning;
    const auto maxW = impl_->capabilities.roi.sensorWidth / bin;
    const auto maxH = impl_->capabilities.roi.sensorHeight / bin;
    accepted.roi.x = alignDown(accepted.roi.x, 2);
    accepted.roi.y = alignDown(accepted.roi.y, 2);
    accepted.roi.width = alignDown(accepted.roi.width, 2);
    accepted.roi.height = alignDown(accepted.roi.height, 2);
    if (!accepted.roi.width || !accepted.roi.height || accepted.roi.x + accepted.roi.width > maxW || accepted.roi.y + accepted.roi.height > maxH)
        throw std::invalid_argument("QHY ROI is outside the binned sensor");
    check(SetQHYCCDBinMode(impl_->handle, bin, bin), "SetQHYCCDBinMode");
    check(SetQHYCCDBitsMode(impl_->handle,
        accepted.pixelFormat == PixelFormat::Mono16 || accepted.pixelFormat == PixelFormat::Raw16 ? 16U : 8U), "SetQHYCCDBitsMode");
    check(SetQHYCCDResolution(impl_->handle, accepted.roi.x, accepted.roi.y,
                              accepted.roi.width, accepted.roi.height), "SetQHYCCDResolution");
    accepted.exposureMicroseconds = std::clamp(accepted.exposureMicroseconds,
        impl_->capabilities.exposureMicroseconds.minimum, impl_->capabilities.exposureMicroseconds.maximum);
    accepted.gain = std::clamp(accepted.gain, impl_->capabilities.gain.minimum, impl_->capabilities.gain.maximum);
    if (available(impl_->handle, CONTROL_EXPOSURE)) check(SetQHYCCDParam(impl_->handle, CONTROL_EXPOSURE, static_cast<double>(accepted.exposureMicroseconds)), "SetQHYCCDParam(exposure)");
    if (available(impl_->handle, CONTROL_GAIN)) check(SetQHYCCDParam(impl_->handle, CONTROL_GAIN, static_cast<double>(accepted.gain)), "SetQHYCCDParam(gain)");
    impl_->settings = accepted;
    return accepted;
}

std::vector<CameraControlDescriptor> QhyCameraDriver::cameraControls() const
{
    std::scoped_lock lock(impl_->mutex);
    return impl_->controls;
}

CameraControlValue QhyCameraDriver::cameraControl(std::int32_t id) const
{
    std::scoped_lock lock(impl_->mutex);
    std::scoped_lock sdkLock(qhySdkMutex);
    if (!impl_->handle) throw std::logic_error("QHY camera is not connected");
    const auto found = std::find_if(impl_->controls.begin(), impl_->controls.end(), [id](const auto& item) { return item.id == id; });
    if (found == impl_->controls.end()) throw std::invalid_argument("Unknown QHY camera control");
    const auto* presentation = presentationFor(id);
    const auto rawScale = presentation ? presentation->rawScale : 1.0;
    const auto autoControl = autoExposureControl(impl_->handle);
    const auto automatic = id == CONTROL_EXPOSURE && found->automaticSupported &&
        autoControl >= 0 && GetQHYCCDParam(impl_->handle, autoControl) != 0.0;
    return {id, static_cast<std::int64_t>(
                    std::llround(GetQHYCCDParam(impl_->handle, id) * rawScale)),
            automatic};
}

CameraControlValue QhyCameraDriver::setCameraControl(std::int32_t id, std::int64_t value, bool automatic)
{
    std::scoped_lock lock(impl_->mutex);
    std::scoped_lock sdkLock(qhySdkMutex);
    if (!impl_->handle) throw std::logic_error("QHY camera is not connected");
    const auto found = std::find_if(impl_->controls.begin(), impl_->controls.end(), [id](const auto& item) { return item.id == id; });
    if (found == impl_->controls.end() || !found->writable) throw std::invalid_argument("QHY camera control is not writable");
    const auto accepted = std::clamp(value, found->range.minimum, found->range.maximum);
    if (id == CONTROL_EXPOSURE && found->automaticSupported) {
        check(SetQHYCCDParam(impl_->handle, autoExposureControl(impl_->handle),
                             automatic ? 1.0 : 0.0),
              "SetQHYCCDParam(auto exposure)");
    }
    const auto* presentation = presentationFor(id);
    const auto rawScale = presentation ? presentation->rawScale : 1.0;
    if (!(id == CONTROL_EXPOSURE && automatic)) {
        check(SetQHYCCDParam(impl_->handle, id,
                             static_cast<double>(accepted) / rawScale),
              "SetQHYCCDParam");
    }
    const auto readBack = static_cast<std::int64_t>(std::llround(
        GetQHYCCDParam(impl_->handle, id) * rawScale));
    if (id == CONTROL_EXPOSURE) impl_->settings.exposureMicroseconds = readBack;
    if (id == CONTROL_GAIN) impl_->settings.gain = readBack;
    return {id, readBack, id == CONTROL_EXPOSURE && automatic};
}

void QhyCameraDriver::startStreaming(FrameSink sink)
{
    if (!sink) throw std::invalid_argument("Frame sink must be callable");
    qhyccd_handle* handle = nullptr;
    CameraSettings settings;
    CameraCapabilities caps;
    {
        std::scoped_lock lock(impl_->mutex);
        if (!impl_->handle) throw std::logic_error("QHY camera is not connected");
        if (impl_->streaming.exchange(true)) throw std::logic_error("QHY camera is already streaming");
        handle = impl_->handle;
        settings = impl_->settings;
        caps = impl_->capabilities;
    }
    try {
        std::size_t bufferBytes = 0;
        {
            std::scoped_lock sdkLock(qhySdkMutex);
            check(BeginQHYCCDLive(handle), "BeginQHYCCDLive");
            bufferBytes = std::max<std::size_t>(GetQHYCCDMemLength(handle),
                static_cast<std::size_t>(settings.roi.width) * settings.roi.height * bytesPerPixel(settings.pixelFormat));
        }
        const auto capacity = std::clamp<std::size_t>(impl_->budget.load() / std::max<std::size_t>(1, bufferBytes), 4, 4096);
        auto pool = std::make_shared<FrameBufferPool>(bufferBytes, capacity);
        impl_->worker = std::jthread([this, handle, settings, caps, bufferBytes, pool, sink = std::move(sink)](std::stop_token token) mutable {
            std::vector<std::byte> discard(bufferBytes);
            std::uint64_t sequence = 0;
            const double requestedFps = std::clamp(
                settings.requestedFramesPerSecond, 0.1, 1'000.0);
            const auto framePeriod = std::chrono::duration_cast<
                std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(1.0 / requestedFps));
            auto nextFrameAt = std::chrono::steady_clock::now();
            try {
                while (!token.stop_requested()) {
                    auto buffer = pool->tryAcquire();
                    auto* bytes = buffer ? buffer->data() : discard.data();
                    std::uint32_t width = 0, height = 0, bits = 0, channels = 0;
                    std::uint32_t result = 0;
                    {
                        std::scoped_lock sdkLock(qhySdkMutex);
                        result = GetQHYCCDLiveFrame(
                            handle, &width, &height, &bits, &channels,
                            reinterpret_cast<std::uint8_t*>(bytes));
                    }
                    if (result != QHYCCD_SUCCESS) {
                        if (!token.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        continue;
                    }
                    if (!buffer) { ++impl_->drops; continue; }
                    const auto color = caps.bayerPattern != BayerPattern::None;
                    const auto format = bits > 8 ? (color ? PixelFormat::Raw16 : PixelFormat::Mono16)
                                                 : (color ? PixelFormat::Raw8 : PixelFormat::Mono8);
                    const auto actualBytes = static_cast<std::size_t>(width) * height * std::max(1U, channels) * bytesPerPixel(format);
                    if (actualBytes > buffer->size()) { impl_->error("QHY SDK returned a frame larger than its advertised buffer"); break; }
                    buffer->resize(actualBytes);
                    Frame frame;
                    frame.descriptor = {sequence++, width, height,
                        width * std::max(1U, channels) * bytesPerPixel(format), format,
                        caps.bayerPattern, std::chrono::steady_clock::now(),
                        std::chrono::system_clock::now()};
                    frame.data = std::move(buffer);
                    sink(std::move(frame));
                    nextFrameAt += framePeriod;
                    const auto now = std::chrono::steady_clock::now();
                    if (nextFrameAt > now) {
                        std::this_thread::sleep_until(nextFrameAt);
                    } else {
                        // Do not build a catch-up burst after a long exposure
                        // or a temporarily blocked consumer.
                        nextFrameAt = now;
                    }
                }
            } catch (const std::exception& error) { impl_->error(error.what()); }
            catch (...) { impl_->error("Unknown error in QHY capture thread"); }
            impl_->streaming.store(false);
        });
    } catch (...) {
        {
            std::scoped_lock sdkLock(qhySdkMutex);
            static_cast<void>(StopQHYCCDLive(handle));
        }
        impl_->streaming.store(false);
        throw;
    }
}

void QhyCameraDriver::stopStreaming() noexcept
{
    qhyccd_handle* handle = nullptr;
    { std::scoped_lock lock(impl_->mutex); handle = impl_->handle; }
    if (impl_->worker.joinable()) {
        impl_->worker.request_stop();
        if (handle) {
            std::scoped_lock sdkLock(qhySdkMutex);
            static_cast<void>(StopQHYCCDLive(handle));
        }
        impl_->worker.join();
    } else if (impl_->streaming.load() && handle) {
        std::scoped_lock sdkLock(qhySdkMutex);
        static_cast<void>(StopQHYCCDLive(handle));
    }
    impl_->streaming.store(false);
}

bool QhyCameraDriver::isStreaming() const noexcept { return impl_->streaming.load(); }
CameraDriverStatistics QhyCameraDriver::statistics() const
{
    CameraDriverStatistics result{impl_->drops.load(), 0, {}};
    std::scoped_lock lock(impl_->errorMutex);
    result.lastError = impl_->lastError;
    return result;
}
void QhyCameraDriver::setFrameBufferBudgetBytes(std::size_t bytes) noexcept { impl_->budget.store(std::max<std::size_t>(bytes, 4U * 1024U * 1024U)); }
std::size_t QhyCameraDriver::frameBufferBudgetBytes() const noexcept { return impl_->budget.load(); }

} // namespace planetcapture
