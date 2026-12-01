#include "planetcapture/drivers/zwo_camera_driver.hpp"

#include "planetcapture/core/frame_buffer_pool.hpp"

#include <ASICamera2.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace planetcapture {
namespace {

constexpr std::string_view kCameraIdPrefix = "zwo:";
constexpr std::size_t kDefaultFramePoolBudgetBytes = 256U * 1024U * 1024U;
constexpr auto kMinimumNoFrameRecoveryDelay = std::chrono::seconds(8);
constexpr int kMaximumAutomaticStreamRestarts = 2;

std::string errorName(ASI_ERROR_CODE code)
{
    switch (code) {
    case ASI_SUCCESS: return "success";
    case ASI_ERROR_INVALID_INDEX: return "invalid camera index";
    case ASI_ERROR_INVALID_ID: return "invalid camera id";
    case ASI_ERROR_INVALID_CONTROL_TYPE: return "invalid control type";
    case ASI_ERROR_CAMERA_CLOSED: return "camera closed";
    case ASI_ERROR_CAMERA_REMOVED: return "camera removed";
    case ASI_ERROR_INVALID_PATH: return "invalid path";
    case ASI_ERROR_INVALID_FILEFORMAT: return "invalid file format";
    case ASI_ERROR_INVALID_SIZE: return "invalid image size";
    case ASI_ERROR_INVALID_IMGTYPE: return "invalid image type";
    case ASI_ERROR_OUTOF_BOUNDARY: return "ROI out of boundary";
    case ASI_ERROR_TIMEOUT: return "timeout";
    case ASI_ERROR_INVALID_SEQUENCE: return "invalid call sequence";
    case ASI_ERROR_BUFFER_TOO_SMALL: return "buffer too small";
    case ASI_ERROR_VIDEO_MODE_ACTIVE: return "video mode active";
    case ASI_ERROR_EXPOSURE_IN_PROGRESS: return "exposure in progress";
    case ASI_ERROR_GENERAL_ERROR: return "general SDK error";
    case ASI_ERROR_INVALID_MODE: return "invalid camera mode";
    case ASI_ERROR_GPS_NOT_SUPPORTED: return "GPS not supported";
    case ASI_ERROR_GPS_VER_ERR: return "GPS firmware version error";
    case ASI_ERROR_GPS_FPGA_ERR: return "GPS FPGA error";
    case ASI_ERROR_GPS_PARAM_OUT_OF_RANGE: return "GPS parameter out of range";
    case ASI_ERROR_GPS_DATA_INVALID: return "GPS data invalid";
    case ASI_ERROR_END: return "unknown SDK error";
    }
    return "unknown SDK error";
}

void check(ASI_ERROR_CODE code, std::string_view operation)
{
    if (code != ASI_SUCCESS) {
        throw std::runtime_error(
            std::string(operation) + " failed: " + errorName(code));
    }
}

int parseCameraId(std::string_view value)
{
    if (!value.starts_with(kCameraIdPrefix)) {
        throw std::invalid_argument("Not a ZWO camera id");
    }
    value.remove_prefix(kCameraIdPrefix.size());
    int id = -1;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), id);
    if (error != std::errc{} || end != value.data() + value.size() || id < 0) {
        throw std::invalid_argument("Malformed ZWO camera id");
    }
    return id;
}

std::string cameraId(int id)
{
    return std::string(kCameraIdPrefix) + std::to_string(id);
}

BayerPattern mapBayer(ASI_BAYER_PATTERN pattern)
{
    switch (pattern) {
    case ASI_BAYER_RG: return BayerPattern::Rggb;
    case ASI_BAYER_BG: return BayerPattern::Bggr;
    case ASI_BAYER_GR: return BayerPattern::Grbg;
    case ASI_BAYER_GB: return BayerPattern::Gbrg;
    }
    return BayerPattern::None;
}

PixelFormat fromAsiImageType(ASI_IMG_TYPE type, bool color)
{
    switch (type) {
    case ASI_IMG_RAW8: return color ? PixelFormat::Raw8 : PixelFormat::Mono8;
    case ASI_IMG_RGB24: return PixelFormat::Rgb24;
    case ASI_IMG_RAW16: return color ? PixelFormat::Raw16 : PixelFormat::Mono16;
    case ASI_IMG_Y8: return PixelFormat::Mono8;
    case ASI_IMG_END: break;
    }
    throw std::invalid_argument("Unsupported ASI image type");
}

ASI_IMG_TYPE toAsiImageType(PixelFormat format, bool color)
{
    switch (format) {
    case PixelFormat::Raw8: return ASI_IMG_RAW8;
    case PixelFormat::Raw16: return ASI_IMG_RAW16;
    case PixelFormat::Mono8: return color ? ASI_IMG_Y8 : ASI_IMG_RAW8;
    case PixelFormat::Mono16:
        if (!color) {
            return ASI_IMG_RAW16;
        }
        break;
    case PixelFormat::Rgb24: return ASI_IMG_RGB24;
    case PixelFormat::Bgr24: break;
    }
    throw std::invalid_argument("Pixel format is not supported by the ZWO SDK");
}

bool contains(const std::vector<PixelFormat>& values, PixelFormat value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool contains(const std::vector<std::uint32_t>& values, std::uint32_t value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

std::uint32_t alignDown(std::uint32_t value, std::uint32_t alignment)
{
    return alignment == 0 ? value : value - value % alignment;
}

std::string controlKey(ASI_CONTROL_TYPE type)
{
    switch (type) {
    case ASI_GAIN: return "gain";
    case ASI_EXPOSURE: return "exposure";
    case ASI_GAMMA: return "gamma";
    case ASI_WB_R: return "white_balance_red";
    case ASI_WB_B: return "white_balance_blue";
    case ASI_OFFSET: return "offset";
    case ASI_BANDWIDTHOVERLOAD: return "usb_bandwidth";
    case ASI_OVERCLOCK: return "overclock";
    case ASI_TEMPERATURE: return "temperature";
    case ASI_FLIP: return "flip";
    case ASI_AUTO_MAX_GAIN: return "auto_max_gain";
    case ASI_AUTO_MAX_EXP: return "auto_max_exposure";
    case ASI_AUTO_TARGET_BRIGHTNESS: return "auto_target_brightness";
    case ASI_HARDWARE_BIN: return "hardware_bin";
    case ASI_HIGH_SPEED_MODE: return "high_speed";
    case ASI_COOLER_POWER_PERC: return "cooler_power";
    case ASI_TARGET_TEMP: return "target_temperature";
    case ASI_COOLER_ON: return "cooler_enabled";
    case ASI_MONO_BIN: return "mono_bin";
    case ASI_FAN_ON: return "fan_enabled";
    case ASI_PATTERN_ADJUST: return "pattern_adjust";
    case ASI_ANTI_DEW_HEATER: return "anti_dew_heater";
    case ASI_FAN_ADJUST: return "fan_power";
    case ASI_PWRLED_BRIGNT: return "power_led";
    case ASI_USBHUB_RESET: return "usb_hub_reset";
    case ASI_GPS_SUPPORT: return "gps_support";
    case ASI_GPS_START_LINE: return "gps_start_line";
    case ASI_GPS_END_LINE: return "gps_end_line";
    case ASI_ROLLING_INTERVAL: return "rolling_interval";
    }
    return "control_" + std::to_string(static_cast<int>(type));
}

void setControlPresentation(CameraControlDescriptor& descriptor, ASI_CONTROL_TYPE type)
{
    switch (type) {
    case ASI_EXPOSURE:
    case ASI_AUTO_MAX_EXP:
    case ASI_ROLLING_INTERVAL:
        descriptor.unit = "ms";
        descriptor.displayScale = 0.001;
        descriptor.displayDecimals = 3;
        break;
    case ASI_TEMPERATURE:
        descriptor.unit = "°C";
        descriptor.displayScale = 0.1;
        descriptor.displayDecimals = 1;
        break;
    case ASI_TARGET_TEMP:
        descriptor.unit = "°C";
        break;
    case ASI_BANDWIDTHOVERLOAD:
    case ASI_COOLER_POWER_PERC:
    case ASI_FAN_ADJUST:
    case ASI_PWRLED_BRIGNT:
        descriptor.unit = "%";
        break;
    default:
        break;
    }
    descriptor.visibleByDefault =
        type == ASI_GAIN || type == ASI_EXPOSURE || type == ASI_GAMMA ||
        type == ASI_WB_R || type == ASI_WB_B || type == ASI_OFFSET ||
        type == ASI_BANDWIDTHOVERLOAD || type == ASI_TEMPERATURE ||
        type == ASI_TARGET_TEMP;
}

} // namespace

struct ZwoCameraDriver::Impl {
    mutable std::mutex mutex;
    mutable std::mutex errorMutex;
    ASI_CAMERA_INFO cameraInfo{};
    CameraCapabilities capabilities;
    CameraSettings settings;
    std::vector<CameraControlDescriptor> controls;
    int activeCameraId{-1};
    bool connected{false};
    bool hasExposureControl{false};
    bool hasGainControl{false};
    std::atomic_bool streaming{false};
    std::atomic_uint64_t driverDrops{0};
    std::atomic_uint64_t sdkDrops{0};
    std::atomic_size_t frameBufferBudgetBytes{kDefaultFramePoolBudgetBytes};
    std::string lastError;
    std::jthread worker;

    void setLastError(std::string value)
    {
        std::scoped_lock lock(errorMutex);
        lastError = std::move(value);
    }

    void loadCapabilities()
    {
        CameraCapabilities result;
        controls.clear();
        result.roi = {
            static_cast<std::uint32_t>(cameraInfo.MaxWidth),
            static_cast<std::uint32_t>(cameraInfo.MaxHeight),
            8,
            2,
            2,
            2,
        };
        result.pixelSizeMicrometers = cameraInfo.PixelSize;
        result.supportsCooling = cameraInfo.IsCoolerCam == ASI_TRUE;

        for (const int bin : cameraInfo.SupportedBins) {
            if (bin <= 0) {
                break;
            }
            result.binningModes.push_back(static_cast<std::uint32_t>(bin));
        }
        if (result.binningModes.empty()) {
            result.binningModes.push_back(1);
        }

        const bool color = cameraInfo.IsColorCam == ASI_TRUE;
        result.bayerPattern = color ? mapBayer(cameraInfo.BayerPattern) : BayerPattern::None;
        for (const ASI_IMG_TYPE type : cameraInfo.SupportedVideoFormat) {
            if (type == ASI_IMG_END) {
                break;
            }
            try {
                const auto mapped = fromAsiImageType(type, color);
                if (!contains(result.pixelFormats, mapped)) {
                    result.pixelFormats.push_back(mapped);
                }
            } catch (const std::invalid_argument&) {
            }
        }

        int controlCount = 0;
        check(ASIGetNumOfControls(activeCameraId, &controlCount), "ASIGetNumOfControls");
        for (int index = 0; index < controlCount; ++index) {
            ASI_CONTROL_CAPS control{};
            check(ASIGetControlCaps(activeCameraId, index, &control), "ASIGetControlCaps");
            const IntegerRange range{
                control.MinValue,
                control.MaxValue,
                1,
                control.DefaultValue,
            };
            CameraControlDescriptor descriptor;
            descriptor.id = static_cast<std::int32_t>(control.ControlType);
            descriptor.key = controlKey(control.ControlType);
            descriptor.displayName = control.Name;
            descriptor.description = control.Description;
            descriptor.range = range;
            descriptor.automaticSupported = control.IsAutoSupported == ASI_TRUE;
            descriptor.writable = control.IsWritable == ASI_TRUE;
            setControlPresentation(descriptor, control.ControlType);
            controls.push_back(std::move(descriptor));
            if (control.ControlType == ASI_EXPOSURE) {
                result.exposureMicroseconds = range;
                hasExposureControl = true;
            } else if (control.ControlType == ASI_GAIN) {
                result.gain = range;
                hasGainControl = true;
            } else if (control.ControlType == ASI_BANDWIDTHOVERLOAD) {
                result.supportsUsbBandwidth = true;
            }
        }
        if (!hasExposureControl) {
            result.exposureMicroseconds = {1, 60'000'000, 1, 10'000};
        }
        if (!hasGainControl) {
            result.gain = {0, 600, 1, 0};
        }
        capabilities = std::move(result);
    }

    CameraSettings readSettings(double requestedFramesPerSecond)
    {
        int width = 0;
        int height = 0;
        int bin = 1;
        int startX = 0;
        int startY = 0;
        ASI_IMG_TYPE imageType = ASI_IMG_END;
        check(ASIGetROIFormat(activeCameraId, &width, &height, &bin, &imageType),
              "ASIGetROIFormat");
        check(ASIGetStartPos(activeCameraId, &startX, &startY), "ASIGetStartPos");

        CameraSettings result;
        result.roi = {
            static_cast<std::uint32_t>(std::max(0, startX)),
            static_cast<std::uint32_t>(std::max(0, startY)),
            static_cast<std::uint32_t>(std::max(0, width)),
            static_cast<std::uint32_t>(std::max(0, height)),
        };
        result.binning = static_cast<std::uint32_t>(std::max(1, bin));
        result.pixelFormat = fromAsiImageType(
            imageType, cameraInfo.IsColorCam == ASI_TRUE);
        result.requestedFramesPerSecond = requestedFramesPerSecond;

        long value = 0;
        ASI_BOOL automatic = ASI_FALSE;
        if (hasExposureControl &&
            ASIGetControlValue(activeCameraId, ASI_EXPOSURE, &value, &automatic) == ASI_SUCCESS) {
            result.exposureMicroseconds = value;
        }
        if (hasGainControl &&
            ASIGetControlValue(activeCameraId, ASI_GAIN, &value, &automatic) == ASI_SUCCESS) {
            result.gain = value;
        }
        return result;
    }
};

ZwoCameraDriver::ZwoCameraDriver()
    : impl_(std::make_unique<Impl>())
{
}

ZwoCameraDriver::~ZwoCameraDriver()
{
    disconnect();
}

std::vector<CameraDescriptor> ZwoCameraDriver::enumerate() const
{
    std::vector<CameraDescriptor> result;
    const int count = std::max(0, ASIGetNumOfConnectedCameras());
    result.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        ASI_CAMERA_INFO info{};
        if (ASIGetCameraProperty(&info, index) != ASI_SUCCESS) {
            continue;
        }
        result.push_back({cameraId(info.CameraID), info.Name, "ZWO ASI SDK"});
    }
    return result;
}

void ZwoCameraDriver::connect(std::string_view value)
{
    disconnect();
    const int id = parseCameraId(value);

    ASI_CAMERA_INFO selected{};
    bool found = false;
    for (int index = 0; index < std::max(0, ASIGetNumOfConnectedCameras()); ++index) {
        ASI_CAMERA_INFO candidate{};
        if (ASIGetCameraProperty(&candidate, index) == ASI_SUCCESS && candidate.CameraID == id) {
            selected = candidate;
            found = true;
            break;
        }
    }
    if (!found) {
        throw std::invalid_argument("Selected ZWO camera is no longer connected");
    }

    check(ASIOpenCamera(id), "ASIOpenCamera");
    try {
        check(ASIInitCamera(id), "ASIInitCamera");
        // Trigger-capable ASI cameras retain their camera mode in the SDK/firmware.
        // If another application left a camera in an edge/level trigger mode,
        // ASIStartVideoCapture succeeds but ASIGetVideoData only times out.  This
        // driver currently exposes continuous preview, so make that contract
        // explicit whenever a trigger-capable camera is opened.
        if (selected.IsTriggerCam == ASI_TRUE) {
            ASI_CAMERA_MODE mode = ASI_MODE_END;
            check(ASIGetCameraMode(id, &mode), "ASIGetCameraMode");
            if (mode != ASI_MODE_NORMAL) {
                check(ASISetCameraMode(id, ASI_MODE_NORMAL),
                      "ASISetCameraMode(normal preview)");
            }
        }
        std::scoped_lock lock(impl_->mutex);
        impl_->activeCameraId = id;
        impl_->cameraInfo = selected;
        impl_->connected = true;
        impl_->hasExposureControl = false;
        impl_->hasGainControl = false;
        impl_->loadCapabilities();
        impl_->settings = impl_->readSettings(30.0);
        impl_->driverDrops.store(0);
        impl_->sdkDrops.store(0);
        impl_->setLastError({});
    } catch (...) {
        static_cast<void>(ASICloseCamera(id));
        std::scoped_lock lock(impl_->mutex);
        impl_->activeCameraId = -1;
        impl_->connected = false;
        throw;
    }
}

void ZwoCameraDriver::disconnect() noexcept
{
    stopStreaming();
    std::scoped_lock lock(impl_->mutex);
    if (impl_->activeCameraId >= 0) {
        static_cast<void>(ASICloseCamera(impl_->activeCameraId));
    }
    impl_->activeCameraId = -1;
    impl_->connected = false;
    impl_->controls.clear();
}

bool ZwoCameraDriver::isConnected() const noexcept
{
    std::scoped_lock lock(impl_->mutex);
    return impl_->connected;
}

CameraCapabilities ZwoCameraDriver::capabilities() const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->connected) {
        throw std::logic_error("ZWO camera is not connected");
    }
    return impl_->capabilities;
}

CameraSettings ZwoCameraDriver::settings() const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->connected) {
        throw std::logic_error("ZWO camera is not connected");
    }
    return impl_->settings;
}

CameraSettings ZwoCameraDriver::applySettings(const CameraSettings& requested)
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->connected) {
        throw std::logic_error("Cannot configure a disconnected ZWO camera");
    }
    if (impl_->streaming.load()) {
        throw std::logic_error("Stop the stream before changing ZWO frame layout");
    }

    CameraSettings accepted = requested;
    if (!contains(impl_->capabilities.binningModes, accepted.binning)) {
        throw std::invalid_argument("Unsupported ZWO binning mode");
    }
    if (!contains(impl_->capabilities.pixelFormats, accepted.pixelFormat)) {
        throw std::invalid_argument("Unsupported ZWO pixel format");
    }
    accepted.roi.width = alignDown(accepted.roi.width, 8);
    accepted.roi.height = alignDown(accepted.roi.height, 2);
    accepted.roi.x = alignDown(accepted.roi.x, 2);
    accepted.roi.y = alignDown(accepted.roi.y, 2);
    const auto maxWidth = impl_->capabilities.roi.sensorWidth / accepted.binning;
    const auto maxHeight = impl_->capabilities.roi.sensorHeight / accepted.binning;
    if (accepted.roi.width == 0 || accepted.roi.height == 0 ||
        accepted.roi.x + accepted.roi.width > maxWidth ||
        accepted.roi.y + accepted.roi.height > maxHeight) {
        throw std::invalid_argument("ZWO ROI is empty or outside the binned sensor");
    }

    const bool color = impl_->cameraInfo.IsColorCam == ASI_TRUE;
    check(ASISetROIFormat(
              impl_->activeCameraId,
              static_cast<int>(accepted.roi.width),
              static_cast<int>(accepted.roi.height),
              static_cast<int>(accepted.binning),
              toAsiImageType(accepted.pixelFormat, color)),
          "ASISetROIFormat");
    check(ASISetStartPos(
              impl_->activeCameraId,
              static_cast<int>(accepted.roi.x),
              static_cast<int>(accepted.roi.y)),
          "ASISetStartPos");

    accepted.exposureMicroseconds = std::clamp(
        accepted.exposureMicroseconds,
        impl_->capabilities.exposureMicroseconds.minimum,
        impl_->capabilities.exposureMicroseconds.maximum);
    accepted.gain = std::clamp(
        accepted.gain,
        impl_->capabilities.gain.minimum,
        impl_->capabilities.gain.maximum);
    if (impl_->hasExposureControl) {
        check(ASISetControlValue(
                  impl_->activeCameraId, ASI_EXPOSURE,
                  static_cast<long>(accepted.exposureMicroseconds), ASI_FALSE),
              "ASISetControlValue(exposure)");
    }
    if (impl_->hasGainControl) {
        check(ASISetControlValue(
                  impl_->activeCameraId, ASI_GAIN,
                  static_cast<long>(accepted.gain), ASI_FALSE),
              "ASISetControlValue(gain)");
    }

    impl_->settings = impl_->readSettings(accepted.requestedFramesPerSecond);
    return impl_->settings;
}

std::vector<CameraControlDescriptor> ZwoCameraDriver::cameraControls() const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->connected) {
        return {};
    }
    return impl_->controls;
}

CameraControlValue ZwoCameraDriver::cameraControl(std::int32_t id) const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->connected) {
        throw std::logic_error("Cannot read a disconnected ZWO camera");
    }
    const auto descriptor = std::find_if(
        impl_->controls.begin(), impl_->controls.end(),
        [id](const CameraControlDescriptor& item) { return item.id == id; });
    if (descriptor == impl_->controls.end()) {
        throw std::invalid_argument("Unknown ZWO camera control");
    }
    long value = 0;
    ASI_BOOL automatic = ASI_FALSE;
    check(ASIGetControlValue(
              impl_->activeCameraId, static_cast<ASI_CONTROL_TYPE>(id), &value, &automatic),
          "ASIGetControlValue");
    if (descriptor->key == "exposure") {
        impl_->settings.exposureMicroseconds = value;
    } else if (descriptor->key == "gain") {
        impl_->settings.gain = value;
    }
    return {id, value, automatic == ASI_TRUE};
}

CameraControlValue ZwoCameraDriver::setCameraControl(
    std::int32_t id, std::int64_t value, bool automatic)
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->connected) {
        throw std::logic_error("Cannot configure a disconnected ZWO camera");
    }
    const auto descriptor = std::find_if(
        impl_->controls.begin(), impl_->controls.end(),
        [id](const CameraControlDescriptor& item) { return item.id == id; });
    if (descriptor == impl_->controls.end()) {
        throw std::invalid_argument("Unknown ZWO camera control");
    }
    if (!descriptor->writable) {
        throw std::logic_error("ZWO camera control is read-only");
    }
    const auto accepted = std::clamp(value, descriptor->range.minimum,
                                     descriptor->range.maximum);
    check(ASISetControlValue(
              impl_->activeCameraId, static_cast<ASI_CONTROL_TYPE>(id),
              static_cast<long>(accepted),
              descriptor->automaticSupported && automatic ? ASI_TRUE : ASI_FALSE),
          "ASISetControlValue");
    long readBack = 0;
    ASI_BOOL readBackAutomatic = ASI_FALSE;
    check(ASIGetControlValue(
              impl_->activeCameraId, static_cast<ASI_CONTROL_TYPE>(id),
              &readBack, &readBackAutomatic),
          "ASIGetControlValue(read-back)");
    if (descriptor->key == "exposure") {
        impl_->settings.exposureMicroseconds = readBack;
    } else if (descriptor->key == "gain") {
        impl_->settings.gain = readBack;
    }
    return {id, readBack, readBackAutomatic == ASI_TRUE};
}

void ZwoCameraDriver::startStreaming(FrameSink sink)
{
    if (!sink) {
        throw std::invalid_argument("Frame sink must be callable");
    }

    CameraSettings streamSettings;
    ASI_CAMERA_INFO cameraInfo{};
    int id = -1;
    {
        std::scoped_lock lock(impl_->mutex);
        if (!impl_->connected) {
            throw std::logic_error("Cannot stream from a disconnected ZWO camera");
        }
        if (impl_->streaming.exchange(true)) {
            throw std::logic_error("ZWO camera is already streaming");
        }
        streamSettings = impl_->settings;
        cameraInfo = impl_->cameraInfo;
        id = impl_->activeCameraId;
    }

    try {
        check(ASIStartVideoCapture(id), "ASIStartVideoCapture");
        const auto frameBytes =
            static_cast<std::size_t>(streamSettings.roi.width) *
            streamSettings.roi.height * bytesPerPixel(streamSettings.pixelFormat);
        // Preview, analysis and recording retain frames independently. Keep a
        // small guaranteed reserve even for a full-frame image near the budget.
        const auto poolCapacity = std::clamp<std::size_t>(
            frameBytes == 0 ? 6 : impl_->frameBufferBudgetBytes.load() / frameBytes,
            6, 65'536);
        auto framePool = std::make_shared<FrameBufferPool>(frameBytes, poolCapacity);
        impl_->driverDrops.store(0);
        impl_->sdkDrops.store(0);

        impl_->worker = std::jthread(
            [this, id, streamSettings, cameraInfo, framePool, frameBytes,
             sink = std::move(sink)](std::stop_token stopToken) mutable {
                std::vector<std::byte> discardBuffer(frameBytes);
                std::uint64_t sequence = 0;
                int automaticRestarts = 0;
                auto lastFrameOrRestartAt = std::chrono::steady_clock::now();
                const int waitMilliseconds = static_cast<int>(std::clamp<std::int64_t>(
                    streamSettings.exposureMicroseconds / 500 + 500, 100, 3000));
                const auto exposureDuration = std::chrono::microseconds(
                    std::max<std::int64_t>(1, streamSettings.exposureMicroseconds));
                const auto noFrameRecoveryDelay = std::max(
                    kMinimumNoFrameRecoveryDelay,
                    std::chrono::duration_cast<std::chrono::seconds>(
                        exposureDuration * 3 + std::chrono::seconds(2)));

                try {
                    while (!stopToken.stop_requested()) {
                        auto buffer = framePool->tryAcquire();
                        auto* destination = buffer ? buffer->data() : discardBuffer.data();
                        const auto result = ASIGetVideoData(
                            id,
                            reinterpret_cast<unsigned char*>(destination),
                            static_cast<long>(frameBytes),
                            waitMilliseconds);
                        if (result == ASI_ERROR_TIMEOUT) {
                            if (stopToken.stop_requested()) break;
                            const auto now = std::chrono::steady_clock::now();
                            if (now - lastFrameOrRestartAt >= noFrameRecoveryDelay) {
                                if (automaticRestarts >= kMaximumAutomaticStreamRestarts) {
                                    impl_->setLastError(
                                        "ZWO preview received no frames after automatic stream "
                                        "recovery; reconnect the camera and check USB/trigger mode");
                                    break;
                                }

                                // Recover from a stream that the SDK reports as started but
                                // never delivers a first frame.  Stop is also required before
                                // changing a retained trigger mode back to continuous video.
                                static_cast<void>(ASIStopVideoCapture(id));
                                if (stopToken.stop_requested()) break;
                                if (cameraInfo.IsTriggerCam == ASI_TRUE) {
                                    check(ASISetCameraMode(id, ASI_MODE_NORMAL),
                                          "ASISetCameraMode(recover normal preview)");
                                }
                                check(ASIStartVideoCapture(id),
                                      "ASIStartVideoCapture(recovery)");
                                ++automaticRestarts;
                                lastFrameOrRestartAt = now;
                            }
                            continue;
                        }
                        if (result != ASI_SUCCESS) {
                            if (!stopToken.stop_requested()) {
                                impl_->setLastError(
                                    "ASIGetVideoData failed: " + errorName(result));
                            }
                            break;
                        }

                        const auto frameSequence = sequence++;
                        if (!buffer) {
                            ++impl_->driverDrops;
                            continue;
                        }

                        Frame frame;
                        frame.descriptor.sequence = frameSequence;
                        frame.descriptor.width = streamSettings.roi.width;
                        frame.descriptor.height = streamSettings.roi.height;
                        frame.descriptor.pixelFormat = streamSettings.pixelFormat;
                        frame.descriptor.bayerPattern =
                            cameraInfo.IsColorCam == ASI_TRUE
                                ? mapBayer(cameraInfo.BayerPattern)
                                : BayerPattern::None;
                        frame.descriptor.strideBytes =
                            streamSettings.roi.width * bytesPerPixel(streamSettings.pixelFormat);
                        frame.descriptor.receivedAt = std::chrono::steady_clock::now();
                        frame.descriptor.utcReceivedAt = std::chrono::system_clock::now();
                        frame.data = std::move(buffer);
                        sink(std::move(frame));
                        lastFrameOrRestartAt = std::chrono::steady_clock::now();

                        if ((frameSequence & 31U) == 0U) {
                            int sdkDropped = 0;
                            if (ASIGetDroppedFrames(id, &sdkDropped) == ASI_SUCCESS) {
                                impl_->sdkDrops.store(
                                    static_cast<std::uint64_t>(std::max(0, sdkDropped)));
                            }
                        }
                    }
                } catch (const std::exception& error) {
                    impl_->setLastError(error.what());
                } catch (...) {
                    impl_->setLastError("Unknown error in ZWO capture thread");
                }
                impl_->streaming.store(false);
            });
    } catch (...) {
        static_cast<void>(ASIStopVideoCapture(id));
        impl_->streaming.store(false);
        throw;
    }
}

void ZwoCameraDriver::stopStreaming() noexcept
{
    int id = -1;
    {
        std::scoped_lock lock(impl_->mutex);
        id = impl_->activeCameraId;
    }
    if (impl_->worker.joinable()) {
        impl_->worker.request_stop();
        if (id >= 0) {
            static_cast<void>(ASIStopVideoCapture(id));
        }
        impl_->worker.join();
    } else if (impl_->streaming.load() && id >= 0) {
        static_cast<void>(ASIStopVideoCapture(id));
    }
    impl_->streaming.store(false);
}

bool ZwoCameraDriver::isStreaming() const noexcept
{
    return impl_->streaming.load();
}

CameraDriverStatistics ZwoCameraDriver::statistics() const
{
    CameraDriverStatistics result;
    result.framesDroppedByDriver = impl_->driverDrops.load();
    result.framesDroppedBySdk = impl_->sdkDrops.load();
    std::scoped_lock lock(impl_->errorMutex);
    result.lastError = impl_->lastError;
    return result;
}

void ZwoCameraDriver::setFrameBufferBudgetBytes(std::size_t bytes) noexcept
{
    impl_->frameBufferBudgetBytes.store(
        std::max<std::size_t>(bytes, 4U * 1024U * 1024U));
}

std::size_t ZwoCameraDriver::frameBufferBudgetBytes() const noexcept
{
    return impl_->frameBufferBudgetBytes.load();
}

} // namespace planetcapture
