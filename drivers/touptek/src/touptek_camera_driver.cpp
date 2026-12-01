#include "planetcapture/drivers/touptek_camera_driver.hpp"

#include "planetcapture/core/frame_buffer_pool.hpp"
#include "planetcapture/core/logging.hpp"
#include "planetcapture/core/raw_bayer_balance.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

namespace planetcapture {
namespace {

using Handle = void*;
struct Resolution { unsigned width; unsigned height; };
struct ModelV2 {
    const wchar_t* name;
    std::uint64_t flag;
    unsigned maxspeed, preview, still, maxfanspeed, ioctrol;
    float xpixsz, ypixsz;
    Resolution res[16];
};
struct DeviceV2 { wchar_t displayname[64]; wchar_t id[64]; const ModelV2* model; };
struct FrameInfoV3 {
    unsigned width, height, flag, seq;
    std::uint64_t timestamp;
    unsigned shutterseq, expotime;
    unsigned short expogain, blacklevel;
};

using EventCallback = void(__stdcall*)(unsigned, void*);
constexpr unsigned kEventImage = 0x0004;
constexpr unsigned kEventFrontOverflow = 0x0010;
constexpr unsigned kEventBackOverflow = 0x0011;
constexpr unsigned kOptionRaw = 0x04;
constexpr unsigned kOptionBitDepth = 0x06;
constexpr unsigned kOptionRgb = 0x0c;
constexpr unsigned kOptionFan = 0x07;
constexpr unsigned kOptionTec = 0x08;
constexpr unsigned kOptionTecTarget = 0x0f;
constexpr unsigned kOptionBlackLevel = 0x15;
constexpr unsigned kOptionConversionGain = 0x19;
constexpr unsigned kOptionAutoExposureThreshold = 0x29;
constexpr unsigned kOptionMaxPreciseFrameRate = 0x2c;
constexpr unsigned kOptionPreciseFrameRate = 0x2d;
constexpr unsigned kOptionBandwidth = 0x2e;
constexpr unsigned kOptionMinPreciseFrameRate = 0x32;
constexpr unsigned kOptionDenoise = 0x35;
constexpr unsigned kOptionHeatMax = 0x36;
constexpr unsigned kOptionHeat = 0x37;
constexpr unsigned kOptionLowNoise = 0x38;
constexpr unsigned kOptionPower = 0x39;
constexpr unsigned kOptionDefectPixel = 0x40;
constexpr std::uint64_t kFlagBitDepth10 = 0x00001000ULL;
constexpr std::uint64_t kFlagBitDepth12 = 0x00002000ULL;
constexpr std::uint64_t kFlagBitDepth14 = 0x00004000ULL;
constexpr std::uint64_t kFlagBitDepth16 = 0x00008000ULL;
constexpr std::uint64_t kFlagUsb30 = 0x00000040ULL;
constexpr std::uint64_t kFlagUsb30OverUsb20 = 0x00000100ULL;
constexpr std::uint64_t kFlagTec = 0x00000080ULL;
constexpr std::uint64_t kFlagGetTemperature = 0x00000400ULL;
constexpr std::uint64_t kFlagFan = 0x00010000ULL;
constexpr std::uint64_t kFlagTecOnOff = 0x00020000ULL;
constexpr std::uint64_t kFlagIsp = 0x00040000ULL;
constexpr std::uint64_t kFlagBlackLevel = 0x00400000ULL;
constexpr std::uint64_t kFlagConversionGain = 0x04000000ULL;
constexpr std::uint64_t kFlagConversionGainHdr = 0x0000000800000000ULL;
constexpr std::uint64_t kFlagPreciseFrameRate = 0x0000004000000000ULL;
constexpr std::uint64_t kFlagHeat = 0x0000008000000000ULL;
constexpr std::uint64_t kFlagLowNoise = 0x0000010000000000ULL;
constexpr std::string_view kPrefix = "touptek:";
constexpr std::size_t kDefaultBudget = 256U * 1024U * 1024U;
constexpr int kControlExposure = 1;
constexpr int kControlGain = 2;
constexpr int kControlSpeed = 3;
constexpr int kControlBrightness = 10;
constexpr int kControlContrast = 11;
constexpr int kControlGamma = 12;
constexpr int kControlHue = 13;
constexpr int kControlSaturation = 14;
constexpr int kControlTemperature = 15;
constexpr int kControlTint = 16;
constexpr int kControlHorizontalFlip = 17;
constexpr int kControlVerticalFlip = 18;
constexpr int kControlMonochrome = 19;
constexpr int kControlAutoExposureTarget = 20;
constexpr int kControlSensorTemperature = 21;
constexpr int kControlBlackLevel = 22;
constexpr int kControlBandwidth = 23;
constexpr int kControlPreciseFrameRate = 24;
constexpr int kControlFan = 25;
constexpr int kControlTec = 26;
constexpr int kControlTecTarget = 27;
constexpr int kControlHeat = 28;
constexpr int kControlLowNoise = 29;
constexpr int kControlDefectPixel = 30;
constexpr int kControlDenoise = 31;
constexpr int kControlConversionGain = 32;
constexpr int kControlAutoExposureThreshold = 33;
constexpr int kControlPower = 34;
constexpr int kControlWhiteBalanceRed = 35;
constexpr int kControlWhiteBalanceGreen = 36;
constexpr int kControlWhiteBalanceBlue = 37;
constexpr int kControlBlackBalanceRed = 38;
constexpr int kControlBlackBalanceGreen = 39;
constexpr int kControlBlackBalanceBlue = 40;
constexpr int kControlAutoWhiteBalanceOnce = 41;
constexpr int kControlAutoBlackBalanceOnce = 42;
constexpr int kControlRawWhiteRed = 43;
constexpr int kControlRawWhiteGreen = 44;
constexpr int kControlRawWhiteBlue = 45;
constexpr int kControlRawBlackRed = 46;
constexpr int kControlRawBlackGreen = 47;
constexpr int kControlRawBlackBlue = 48;
constexpr int kControlRawAutoWhiteOnce = 49;
constexpr int kControlRawAutoBlackOnce = 50;

std::string utf8(const wchar_t* value)
{
    if (!value) return {};
    const auto length = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, result.data(), length, nullptr, nullptr);
    result.pop_back();
    return result;
}

std::wstring wide(std::string_view value)
{
    const auto length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(std::max(0, length)), L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), length);
    return result;
}

void check(long hr, std::string_view operation)
{
    if (hr < 0) throw std::runtime_error(std::string(operation) + " failed (HRESULT " + std::to_string(hr) + ")");
}

template<typename T>
T function(HMODULE module, const char* name)
{
    auto* address = GetProcAddress(module, name);
    if (!address) throw std::runtime_error(std::string("ToupCam runtime is missing ") + name);
    return reinterpret_cast<T>(address);
}

template<typename T>
T optionalFunction(HMODULE module, const char* name) noexcept
{
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

std::optional<unsigned> optionForControl(int id)
{
    switch (id) {
    case kControlBlackLevel: return kOptionBlackLevel;
    case kControlBandwidth: return kOptionBandwidth;
    case kControlPreciseFrameRate: return kOptionPreciseFrameRate;
    case kControlFan: return kOptionFan;
    case kControlTec: return kOptionTec;
    case kControlTecTarget: return kOptionTecTarget;
    case kControlHeat: return kOptionHeat;
    case kControlLowNoise: return kOptionLowNoise;
    case kControlDefectPixel: return kOptionDefectPixel;
    case kControlDenoise: return kOptionDenoise;
    case kControlConversionGain: return kOptionConversionGain;
    case kControlAutoExposureThreshold: return kOptionAutoExposureThreshold;
    case kControlPower: return kOptionPower;
    default: return std::nullopt;
    }
}

std::string stripPrefix(std::string_view id)
{
    if (!id.starts_with(kPrefix)) throw std::invalid_argument("Not a ToupTek camera id");
    id.remove_prefix(kPrefix.size());
    if (id.empty()) throw std::invalid_argument("Malformed ToupTek camera id");
    return std::string(id);
}

std::uint32_t fourcc(char a, char b, char c, char d)
{
    return static_cast<std::uint32_t>(a) | (static_cast<std::uint32_t>(b) << 8U) |
           (static_cast<std::uint32_t>(c) << 16U) | (static_cast<std::uint32_t>(d) << 24U);
}

bool isRgbOutput(PixelFormat format) noexcept
{
    return format == PixelFormat::Rgb24 || format == PixelFormat::Bgr24;
}

BayerPattern mapBayer(std::uint32_t value)
{
    if (value == fourcc('R','G','G','B')) return BayerPattern::Rggb;
    if (value == fourcc('G','R','B','G')) return BayerPattern::Grbg;
    if (value == fourcc('G','B','R','G')) return BayerPattern::Gbrg;
    if (value == fourcc('B','G','G','R')) return BayerPattern::Bggr;
    return BayerPattern::None;
}

unsigned maximumRawBitDepth(const ModelV2* model, unsigned reportedDepth) noexcept
{
    // Toupcam_get_RawFormat reports the format of the camera's *current*
    // output mode.  A newly opened camera normally starts in 8-bit mode, so
    // using that value as a capabilities query hides RAW16 on cameras such as
    // the AE676C.  The model flags describe every bit-depth mode the hardware
    // can switch to and are therefore the authoritative capability source.
    unsigned result = std::max(8U, reportedDepth);
    if (!model) return result;
    if (model->flag & kFlagBitDepth10) result = std::max(result, 10U);
    if (model->flag & kFlagBitDepth12) result = std::max(result, 12U);
    if (model->flag & kFlagBitDepth14) result = std::max(result, 14U);
    if (model->flag & kFlagBitDepth16) result = std::max(result, 16U);
    return result;
}

} // namespace

struct TouptekCameraDriver::Impl {
    HMODULE module{};
    using EnumV2 = unsigned(__stdcall*)(DeviceV2*);
    using EnumLegacy = unsigned(__stdcall*)(DeviceV2*);
    using Open = Handle(__stdcall*)(const wchar_t*);
    using Close = void(__stdcall*)(Handle);
    using Start = long(__stdcall*)(Handle, EventCallback, void*);
    using Stop = long(__stdcall*)(Handle);
    using PullV3 = long(__stdcall*)(Handle, void*, int, int, int, FrameInfoV3*);
    using PutOption = long(__stdcall*)(Handle, unsigned, int);
    using GetRaw = long(__stdcall*)(Handle, unsigned*, unsigned*);
    using PutRoi = long(__stdcall*)(Handle, unsigned, unsigned, unsigned, unsigned);
    using GetRoi = long(__stdcall*)(Handle, unsigned*, unsigned*, unsigned*, unsigned*);
    using PutSize = long(__stdcall*)(Handle, int, int);
    using GetSize = long(__stdcall*)(Handle, int*, int*);
    using PutExpo = long(__stdcall*)(Handle, unsigned);
    using GetExpo = long(__stdcall*)(Handle, unsigned*);
    using ExpoRange = long(__stdcall*)(Handle, unsigned*, unsigned*, unsigned*);
    using PutGain = long(__stdcall*)(Handle, unsigned short);
    using GetGain = long(__stdcall*)(Handle, unsigned short*);
    using GainRange = long(__stdcall*)(Handle, unsigned short*, unsigned short*, unsigned short*);
    using PutSpeed = long(__stdcall*)(Handle, unsigned short);
    using GetSpeed = long(__stdcall*)(Handle, unsigned short*);
    using PutRealTime = long(__stdcall*)(Handle, int);
    using GetRealTime = long(__stdcall*)(Handle, int*);
    using Flush = long(__stdcall*)(Handle);
    using PutInt = long(__stdcall*)(Handle, int);
    using GetInt = long(__stdcall*)(Handle, int*);
    using PutAutoExposure = long(__stdcall*)(Handle, int);
    using GetAutoExposure = long(__stdcall*)(Handle, int*);
    using PutAutoExposureTarget = long(__stdcall*)(Handle, unsigned short);
    using GetAutoExposureTarget = long(__stdcall*)(Handle, unsigned short*);
    using PutTempTint = long(__stdcall*)(Handle, int, int);
    using GetTempTint = long(__stdcall*)(Handle, int*, int*);
    using GetTemperature = long(__stdcall*)(Handle, short*);
    using GetOption = long(__stdcall*)(Handle, unsigned, int*);
    using TempTintCallback = void(__stdcall*)(int, int, void*);
    using BlackBalanceCallback = void(__stdcall*)(const unsigned short*, void*);
    using AutoWhiteBalanceOnce = long(__stdcall*)(Handle, TempTintCallback, void*);
    using AutoBlackBalanceOnce = long(__stdcall*)(Handle, BlackBalanceCallback, void*);
    using PutWhiteBalance = long(__stdcall*)(Handle, int*);
    using GetWhiteBalance = long(__stdcall*)(Handle, int*);
    using PutBlackBalance = long(__stdcall*)(Handle, unsigned short*);
    using GetBlackBalance = long(__stdcall*)(Handle, unsigned short*);

    EnumV2 enumV2{}; EnumLegacy enumLegacy{}; Open open{}; Close close{}; Start start{}; Stop stop{}; PullV3 pull{};
    PutOption putOption{}; GetRaw getRaw{}; PutRoi putRoi{}; GetRoi getRoi{};
    PutSize putSize{}; GetSize getSize{}; PutExpo putExpo{}; GetExpo getExpo{};
    ExpoRange expoRange{}; PutGain putGain{}; GetGain getGain{}; GainRange gainRange{};
    PutSpeed putSpeed{}; GetSpeed getSpeed{};
    PutRealTime putRealTime{}; GetRealTime getRealTime{}; Flush flush{};
    PutAutoExposure putAutoExposure{}; GetAutoExposure getAutoExposure{};
    PutAutoExposureTarget putAutoExposureTarget{};
    GetAutoExposureTarget getAutoExposureTarget{};
    PutInt putBrightness{}; GetInt getBrightness{};
    PutInt putContrast{}; GetInt getContrast{};
    PutInt putGamma{}; GetInt getGamma{};
    PutInt putHue{}; GetInt getHue{};
    PutInt putSaturation{}; GetInt getSaturation{};
    PutTempTint putTempTint{}; GetTempTint getTempTint{};
    PutInt putHorizontalFlip{}; GetInt getHorizontalFlip{};
    PutInt putVerticalFlip{}; GetInt getVerticalFlip{};
    PutInt putMonochrome{}; GetInt getMonochrome{};
    GetTemperature getTemperature{};
    GetOption getOption{};
    AutoWhiteBalanceOnce autoWhiteBalanceOnce{};
    AutoBlackBalanceOnce autoBlackBalanceOnce{};
    PutWhiteBalance putWhiteBalance{};
    GetWhiteBalance getWhiteBalance{};
    PutBlackBalance putBlackBalance{};
    GetBlackBalance getBlackBalance{};
    mutable std::mutex mutex;
    mutable std::mutex errorMutex;
    std::mutex eventMutex;
    std::condition_variable eventCv;
    unsigned pendingImages{};
    Handle handle{};
    CameraCapabilities capabilities;
    CameraSettings settings;
    std::vector<CameraControlDescriptor> controls;
    BayerPattern bayer{BayerPattern::None};
    std::uint64_t modelFlags{};
    unsigned maximumSpeed{};
    unsigned requestedSpeed{};
    bool bandwidthSupported{};
    int requestedBandwidth{100};
    int requestedPreciseFrameRate{};
    bool manualExposurePending{};
    RawBayerBalance rawBalance;
    std::optional<RawBayerStatistics> rawStatistics;
    std::atomic_bool streaming{false};
    std::jthread worker;
    std::atomic_uint64_t drops{0};
    std::atomic_size_t budget{kDefaultBudget};
    std::string lastError;

    Impl()
    {
        module = LoadLibraryW(PLANETCAPTURE_TOUPTEK_DLL);
        if (!module) module = LoadLibraryW(L"toupcam.dll");
        if (!module) throw std::runtime_error("Unable to load toupcam.dll");
        try {
            enumV2 = function<EnumV2>(module, "Toupcam_EnumV2"); enumLegacy = function<EnumLegacy>(module, "Toupcam_Enum"); open = function<Open>(module, "Toupcam_Open"); close = function<Close>(module, "Toupcam_Close");
            start = function<Start>(module, "Toupcam_StartPullModeWithCallback"); stop = function<Stop>(module, "Toupcam_Stop"); pull = function<PullV3>(module, "Toupcam_PullImageV3");
            putOption = function<PutOption>(module, "Toupcam_put_Option"); getRaw = function<GetRaw>(module, "Toupcam_get_RawFormat");
            putRoi = function<PutRoi>(module, "Toupcam_put_Roi"); getRoi = function<GetRoi>(module, "Toupcam_get_Roi");
            putSize = function<PutSize>(module, "Toupcam_put_Size"); getSize = function<GetSize>(module, "Toupcam_get_Size");
            putExpo = function<PutExpo>(module, "Toupcam_put_ExpoTime"); getExpo = function<GetExpo>(module, "Toupcam_get_ExpoTime"); expoRange = function<ExpoRange>(module, "Toupcam_get_ExpTimeRange");
            putGain = function<PutGain>(module, "Toupcam_put_ExpoAGain"); getGain = function<GetGain>(module, "Toupcam_get_ExpoAGain"); gainRange = function<GainRange>(module, "Toupcam_get_ExpoAGainRange");
            putSpeed = function<PutSpeed>(module, "Toupcam_put_Speed"); getSpeed = function<GetSpeed>(module, "Toupcam_get_Speed");
            putRealTime = optionalFunction<PutRealTime>(module, "Toupcam_put_RealTime");
            getRealTime = optionalFunction<GetRealTime>(module, "Toupcam_get_RealTime");
            flush = optionalFunction<Flush>(module, "Toupcam_Flush");
            putAutoExposure = optionalFunction<PutAutoExposure>(module, "Toupcam_put_AutoExpoEnable");
            getAutoExposure = optionalFunction<GetAutoExposure>(module, "Toupcam_get_AutoExpoEnable");
            putAutoExposureTarget = optionalFunction<PutAutoExposureTarget>(module, "Toupcam_put_AutoExpoTarget");
            getAutoExposureTarget = optionalFunction<GetAutoExposureTarget>(module, "Toupcam_get_AutoExpoTarget");
            putBrightness = optionalFunction<PutInt>(module, "Toupcam_put_Brightness");
            getBrightness = optionalFunction<GetInt>(module, "Toupcam_get_Brightness");
            putContrast = optionalFunction<PutInt>(module, "Toupcam_put_Contrast");
            getContrast = optionalFunction<GetInt>(module, "Toupcam_get_Contrast");
            putGamma = optionalFunction<PutInt>(module, "Toupcam_put_Gamma");
            getGamma = optionalFunction<GetInt>(module, "Toupcam_get_Gamma");
            putHue = optionalFunction<PutInt>(module, "Toupcam_put_Hue");
            getHue = optionalFunction<GetInt>(module, "Toupcam_get_Hue");
            putSaturation = optionalFunction<PutInt>(module, "Toupcam_put_Saturation");
            getSaturation = optionalFunction<GetInt>(module, "Toupcam_get_Saturation");
            putTempTint = optionalFunction<PutTempTint>(module, "Toupcam_put_TempTint");
            getTempTint = optionalFunction<GetTempTint>(module, "Toupcam_get_TempTint");
            putHorizontalFlip = optionalFunction<PutInt>(module, "Toupcam_put_HFlip");
            getHorizontalFlip = optionalFunction<GetInt>(module, "Toupcam_get_HFlip");
            putVerticalFlip = optionalFunction<PutInt>(module, "Toupcam_put_VFlip");
            getVerticalFlip = optionalFunction<GetInt>(module, "Toupcam_get_VFlip");
            putMonochrome = optionalFunction<PutInt>(module, "Toupcam_put_Chrome");
            getMonochrome = optionalFunction<GetInt>(module, "Toupcam_get_Chrome");
            getTemperature = optionalFunction<GetTemperature>(module, "Toupcam_get_Temperature");
            getOption = optionalFunction<GetOption>(module, "Toupcam_get_Option");
            autoWhiteBalanceOnce = optionalFunction<AutoWhiteBalanceOnce>(
                module, "Toupcam_AwbOnce");
            autoBlackBalanceOnce = optionalFunction<AutoBlackBalanceOnce>(
                module, "Toupcam_AbbOnce");
            putWhiteBalance = optionalFunction<PutWhiteBalance>(
                module, "Toupcam_put_WhiteBalanceGain");
            getWhiteBalance = optionalFunction<GetWhiteBalance>(
                module, "Toupcam_get_WhiteBalanceGain");
            putBlackBalance = optionalFunction<PutBlackBalance>(
                module, "Toupcam_put_BlackBalance");
            getBlackBalance = optionalFunction<GetBlackBalance>(
                module, "Toupcam_get_BlackBalance");
        } catch (...) { FreeLibrary(module); module = nullptr; throw; }
    }
    ~Impl() { if (module) FreeLibrary(module); }
    void error(std::string value) { std::scoped_lock lock(errorMutex); lastError = std::move(value); }
    static void __stdcall callback(unsigned event, void* context)
    {
        if (!context) return;
        auto* self = static_cast<Impl*>(context);
        if (event == kEventFrontOverflow || event == kEventBackOverflow) {
            ++self->drops;
            return;
        }
        if (event == kEventImage) {
            // In real-time preview mode there is no value in queueing one
            // callback per stale SDK frame.  A single pending notification is
            // enough: PullImageV3 then returns the newest retained frame.
            { std::scoped_lock lock(self->eventMutex); self->pendingImages = 1; }
            self->eventCv.notify_one();
        }
    }
    static void __stdcall whiteBalanceCallback(
        int temperature, int tint, void* context)
    {
        if (!context) return;
        Logger::instance().write(
            LogLevel::Info, "touptek.balance",
            std::format("one-shot white balance complete temperature={} tint={}",
                        temperature, tint));
    }
    static void __stdcall blackBalanceCallback(
        const unsigned short* offsets, void* context)
    {
        if (!context || !offsets) return;
        Logger::instance().write(
            LogLevel::Info, "touptek.balance",
            std::format("one-shot black balance complete offsets={}/{}/{}",
                        offsets[0], offsets[1], offsets[2]));
    }
};

TouptekCameraDriver::TouptekCameraDriver() : impl_(std::make_unique<Impl>()) {}
TouptekCameraDriver::~TouptekCameraDriver() { disconnect(); }

std::vector<CameraDescriptor> TouptekCameraDriver::enumerate() const
{
    DeviceV2 devices[16]{};
    auto count = std::min(impl_->enumV2(devices), 16U);
    if (count == 0) count = std::min(impl_->enumLegacy(devices), 16U);
    std::vector<CameraDescriptor> result;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = utf8(devices[i].id);
        result.push_back({std::string(kPrefix) + id, utf8(devices[i].displayname), "ToupTek ToupCam SDK"});
    }
    return result;
}

void TouptekCameraDriver::connect(std::string_view cameraId)
{
    disconnect();
    const auto id = stripPrefix(cameraId);
    DeviceV2 devices[16]{};
    auto count = std::min(impl_->enumV2(devices), 16U);
    const bool legacy = count == 0;
    if (legacy) count = std::min(impl_->enumLegacy(devices), 16U);
    const DeviceV2* selected = nullptr;
    for (unsigned i = 0; i < count; ++i) if (utf8(devices[i].id) == id) selected = &devices[i];
    if (!selected) throw std::invalid_argument("Selected ToupTek camera is no longer connected");
    auto handle = impl_->open(selected->id);
    if (!handle) throw std::runtime_error("Toupcam_Open failed");
    try {
        CameraCapabilities caps;
        unsigned maxW = 0, maxH = 0;
        const auto* model = legacy ? nullptr : selected->model;
        const auto previewCount = model ? std::min(model->preview, 16U) : 0U;
        for (unsigned i = 0; i < previewCount; ++i) {
            maxW = std::max(maxW, model->res[i].width);
            maxH = std::max(maxH, model->res[i].height);
        }
        if (!maxW || !maxH) { int w = 0, h = 0; check(impl_->getSize(handle, &w, &h), "Toupcam_get_Size"); maxW = std::max(1, w); maxH = std::max(1, h); }
        check(impl_->putSize(handle, static_cast<int>(maxW), static_cast<int>(maxH)), "Toupcam_put_Size");
        unsigned raw = 0, bitDepth = 8;
        check(impl_->getRaw(handle, &raw, &bitDepth), "Toupcam_get_RawFormat");
        const auto maximumBitDepth = maximumRawBitDepth(model, bitDepth);
        const auto bayer = mapBayer(raw);
        caps.bayerPattern = bayer;
        caps.pixelSizeMicrometers = model ? (model->xpixsz + model->ypixsz) / 2.0 : 0.0;
        caps.roi = {maxW, maxH, 2, 2, 2, 2};
        caps.binningModes = {1};
        caps.pixelFormats.push_back(bayer == BayerPattern::None ? PixelFormat::Mono8 : PixelFormat::Raw8);
        if (maximumBitDepth > 8)
            caps.pixelFormats.push_back(
                bayer == BayerPattern::None ? PixelFormat::Mono16 : PixelFormat::Raw16);
        // Toupcam's host SDK can demosaic a Bayer stream to RGB24 even when
        // the camera does not advertise an on-device ISP flag (AE676C is one
        // such model).  Exposing RGB24 is what makes the SDK white/black
        // balance controls observable; RAW8/RAW16 remain untouched for
        // scientific capture.
        if (bayer != BayerPattern::None)
            caps.pixelFormats.push_back(PixelFormat::Rgb24);
        unsigned expMin = 1, expMax = 60'000'000, expDef = 10'000;
        static_cast<void>(impl_->expoRange(handle, &expMin, &expMax, &expDef));
        unsigned short gainMin = 0, gainMax = 500, gainDef = 100;
        static_cast<void>(impl_->gainRange(handle, &gainMin, &gainMax, &gainDef));
        caps.exposureMicroseconds = {expMin, expMax, 1, expDef};
        caps.gain = {gainMin, gainMax, 1, gainDef};
        int autoExposure = 0;
        const bool autoExposureSupported = impl_->getAutoExposure &&
            impl_->putAutoExposure && impl_->getAutoExposure(handle, &autoExposure) >= 0;
        std::vector<CameraControlDescriptor> controls{
            {kControlExposure, "exposure", "曝光", "相机曝光时间",
             caps.exposureMicroseconds, "ms", 0.001, 3,
             autoExposureSupported, true, true},
            {kControlGain, "gain", "增益", "模拟增益",
             caps.gain, "", 1.0, 0, false, true, true}};
        // ToupTek specifies two mutually exclusive frame-rate mechanisms:
        // precise-frame-rate cameras use OPTION_PRECISE_FRAMERATE, while old
        // cameras use put_Speed.  Showing both on AE676C made its speed slider
        // appear functional although the SDK intentionally ignored it.
        if (model && model->maxspeed > 0 &&
            !(model->flag & kFlagPreciseFrameRate))
            controls.push_back({kControlSpeed, "readout_speed", "读取速度", "设备提供的离散读取档位", {0, model->maxspeed, 1, 0}, "", 1.0, 0, false, true, true});

        const auto addIntControl = [&controls, handle](
            int id, const char* key, const char* name, const char* description,
            int minimum, int maximum, int defaultValue, bool visible,
            Impl::GetInt getter, Impl::PutInt setter) {
            if (!getter) return;
            int value = defaultValue;
            if (getter(handle, &value) < 0) return;
            controls.push_back({id, key, name, description,
                {minimum, maximum, 1, value}, "", 1.0, 0,
                false, setter != nullptr, visible});
        };
        const auto addOptionControl = [&controls, handle, this](
            int id, const char* key, const char* name, const char* description,
            int minimum, int maximum, int defaultValue, const char* unit,
            double displayScale, int decimals, bool writable, bool visible) {
            if (!impl_->getOption) return;
            const auto option = optionForControl(id);
            if (!option) return;
            int value = defaultValue;
            if (impl_->getOption(handle, *option, &value) < 0) return;
            controls.push_back({id, key, name, description,
                {minimum, maximum, 1, value}, unit, displayScale, decimals,
                false, writable, visible});
        };

        unsigned short autoTarget = 120;
        if (impl_->getAutoExposureTarget && impl_->putAutoExposureTarget &&
            impl_->getAutoExposureTarget(handle, &autoTarget) >= 0) {
            controls.push_back({kControlAutoExposureTarget, "auto_exposure_target",
                "自动曝光目标", "自动曝光的目标亮度", {16, 220, 1, autoTarget},
                "", 1.0, 0, false, true, false});
        }
        if (model && (model->flag & kFlagBlackLevel)) {
            const auto shift = maximumBitDepth > 8
                ? std::min(8U, maximumBitDepth - 8U) : 0U;
            addOptionControl(kControlBlackLevel, "black_level", "黑电平",
                "传感器暗场基线偏置", 0, 31 << shift, 0, "", 1.0, 0,
                true, true);
        }
        if (model && (model->flag & kFlagPreciseFrameRate)) {
            int minimumFps = 1, maximumFps = 1000;
            if (impl_->getOption) {
                static_cast<void>(impl_->getOption(
                    handle, kOptionMinPreciseFrameRate, &minimumFps));
                static_cast<void>(impl_->getOption(
                    handle, kOptionMaxPreciseFrameRate, &maximumFps));
            }
            addOptionControl(kControlPreciseFrameRate, "precise_frame_rate",
                "精确帧率", "硬件帧率目标；与图像区的目标帧率联动，应用后自动重启预览", minimumFps,
                std::max(minimumFps, maximumFps), maximumFps, "FPS", 0.1, 1,
                true, true);
        }
        int detectedBandwidth = 100;
        const bool bandwidthSupported = impl_->getOption &&
            impl_->getOption(handle, kOptionBandwidth, &detectedBandwidth) >= 0;
        if (bandwidthSupported) {
            addOptionControl(kControlBandwidth, "usb_bandwidth", "USB 带宽",
                "USB 传输带宽占用；降低会按比例限制满分辨率帧率", 1, 100, 100, "%", 1.0, 0, true, true);
            caps.supportsUsbBandwidth = true;
        }
        if (model && (model->flag & kFlagConversionGain)) {
            addOptionControl(kControlConversionGain, "conversion_gain", "转换增益",
                "0=LCG，1=HCG，2=HDR", 0,
                (model->flag & kFlagConversionGainHdr) ? 2 : 1, 0, "", 1.0,
                0, true, false);
        }
        if (model && (model->flag & kFlagLowNoise)) {
            addOptionControl(kControlLowNoise, "low_noise", "低噪声模式",
                "降低读出噪声，但可能降低帧率", 0, 1, 0, "", 1.0, 0,
                true, false);
        }
        if (model && (model->flag & kFlagGetTemperature) && impl_->getTemperature) {
            short temperature = 0;
            if (impl_->getTemperature(handle, &temperature) >= 0) {
                controls.push_back({kControlSensorTemperature, "temperature",
                    "传感器温度", "相机传感器当前温度", {-2730, 1000, 1, temperature},
                    "°C", 0.1, 1, false, false, true});
            }
        }
        if (model && (model->flag & kFlagFan) && model->maxfanspeed > 0) {
            addOptionControl(kControlFan, "fan", "风扇档位",
                "0=关闭，其他数值为风扇速度档位", 0,
                static_cast<int>(model->maxfanspeed), 0, "", 1.0, 0, true, false);
        }
        if (model && (model->flag & (kFlagTec | kFlagTecOnOff))) {
            addOptionControl(kControlTec, "tec", "制冷开关",
                "热电制冷器开关", 0, 1, 0, "", 1.0, 0, true, false);
            addOptionControl(kControlTecTarget, "tec_target", "目标温度",
                "热电制冷器目标温度", -2730, 1000, 0, "°C", 0.1, 1,
                true, false);
            caps.supportsCooling = true;
        }
        if (model && (model->flag & kFlagHeat) && impl_->getOption) {
            int maximumHeat = 0;
            if (impl_->getOption(handle, kOptionHeatMax, &maximumHeat) >= 0 &&
                maximumHeat > 0) {
                addOptionControl(kControlHeat, "anti_dew_heat", "防露加热",
                    "传感器窗口防露加热档位", 0, maximumHeat, 0, "", 1.0,
                    0, true, false);
            }
        }
        addOptionControl(kControlDefectPixel, "defect_pixel", "坏点校正",
            "相机 SDK 坏点校正开关", 0, 1, 1, "", 1.0, 0, true, false);
        addOptionControl(kControlDenoise, "sdk_denoise", "SDK 降噪",
            "相机 SDK 降噪强度；RAW 模式可能不应用", 0, 100, 0, "%", 1.0,
            0, true, false);
        addOptionControl(kControlAutoExposureThreshold, "auto_exposure_threshold",
            "自动曝光阈值", "自动曝光调整阈值", 2, 15, 5, "", 1.0, 0,
            true, false);
        addOptionControl(kControlPower, "power", "相机功耗", "相机当前功耗",
            0, 100000, 0, "mW", 1.0, 0, false, false);

        if (model && (model->flag & kFlagIsp)) {
            addIntControl(kControlBrightness, "brightness", "亮度",
                "SDK 图像亮度；RAW 模式不改变原始记录", -255, 255, 0,
                false, impl_->getBrightness, impl_->putBrightness);
            addIntControl(kControlContrast, "contrast", "对比度",
                "SDK 图像对比度；RAW 模式不改变原始记录", -255, 255, 0,
                false, impl_->getContrast, impl_->putContrast);
            addIntControl(kControlGamma, "gamma", "伽马",
                "SDK 图像伽马；RAW 模式不改变原始记录", 20, 180, 100,
                false, impl_->getGamma, impl_->putGamma);
            addIntControl(kControlHorizontalFlip, "horizontal_flip", "水平翻转",
                "相机输出水平翻转", 0, 1, 0, false,
                impl_->getHorizontalFlip, impl_->putHorizontalFlip);
            addIntControl(kControlVerticalFlip, "vertical_flip", "垂直翻转",
                "相机输出垂直翻转", 0, 1, 0, false,
                impl_->getVerticalFlip, impl_->putVerticalFlip);
            if (bayer != BayerPattern::None) {
                addIntControl(kControlHue, "hue", "色调",
                    "SDK 色调；RAW 模式不改变原始记录", -180, 180, 0,
                    false, impl_->getHue, impl_->putHue);
                addIntControl(kControlSaturation, "saturation", "饱和度",
                    "SDK 饱和度；RAW 模式不改变原始记录", 0, 255, 128,
                    false, impl_->getSaturation, impl_->putSaturation);
                addIntControl(kControlMonochrome, "monochrome", "彩色转灰度",
                    "SDK 单色输出开关；RAW 模式不改变原始记录", 0, 1, 0,
                    false, impl_->getMonochrome, impl_->putMonochrome);
                if (impl_->getTempTint && impl_->putTempTint) {
                    int temperature = 6503, tint = 1000;
                    if (impl_->getTempTint(handle, &temperature, &tint) >= 0) {
                        controls.push_back({kControlTemperature,
                            "white_balance_temperature", "白平衡色温",
                            "SDK 白平衡色温；RAW 模式不改变原始记录",
                            {2000, 15000, 1, temperature}, "K", 1.0, 0,
                            false, true, false});
                        controls.push_back({kControlTint, "white_balance_tint",
                            "白平衡色调", "SDK 白平衡色调；RAW 模式不改变原始记录",
                            {200, 2500, 1, tint}, "", 1.0, 0,
                            false, true, false});
                    }
                }
            }
        }
        if (bayer != BayerPattern::None) {
            if (impl_->getWhiteBalance && impl_->putWhiteBalance) {
                int gains[3]{0, 0, 0};
                if (impl_->getWhiteBalance(handle, gains) >= 0) {
                    controls.push_back({kControlWhiteBalanceRed,
                        "white_balance_red", "RGB24 白平衡·红",
                        "SDK RGB 白平衡增益；RAW 模式不改变原始记录",
                        {-127, 127, 1, gains[0]}, "", 1.0, 0,
                        false, true, false});
                    controls.push_back({kControlWhiteBalanceGreen,
                        "white_balance_green", "RGB24 白平衡·绿",
                        "SDK RGB 白平衡增益；RAW 模式不改变原始记录",
                        {-127, 127, 1, gains[1]}, "", 1.0, 0,
                        false, true, false});
                    controls.push_back({kControlWhiteBalanceBlue,
                        "white_balance_blue", "RGB24 白平衡·蓝",
                        "SDK RGB 白平衡增益；RAW 模式不改变原始记录",
                        {-127, 127, 1, gains[2]}, "", 1.0, 0,
                        false, true, false});
                }
            }
            if (impl_->getBlackBalance && impl_->putBlackBalance) {
                unsigned short offsets[3]{0, 0, 0};
                if (impl_->getBlackBalance(handle, offsets) >= 0) {
                    controls.push_back({kControlBlackBalanceRed,
                        "black_balance_red", "RGB24 黑平衡·红",
                        "暗场 RGB 通道扣除量；RAW 模式不改变原始记录",
                        {0, 65'535, 1, offsets[0]}, "", 1.0, 0,
                        false, true, false});
                    controls.push_back({kControlBlackBalanceGreen,
                        "black_balance_green", "RGB24 黑平衡·绿",
                        "暗场 RGB 通道扣除量；RAW 模式不改变原始记录",
                        {0, 65'535, 1, offsets[1]}, "", 1.0, 0,
                        false, true, false});
                    controls.push_back({kControlBlackBalanceBlue,
                        "black_balance_blue", "RGB24 黑平衡·蓝",
                        "暗场 RGB 通道扣除量；RAW 模式不改变原始记录",
                        {0, 65'535, 1, offsets[2]}, "", 1.0, 0,
                        false, true, false});
                }
            }
            if (impl_->autoWhiteBalanceOnce) {
                controls.push_back({kControlAutoWhiteBalanceOnce,
                    "auto_white_balance_once", "RGB24 单次白平衡",
                    "预览运行时由相机 SDK 对当前画面执行一次白平衡",
                    {0, 1, 1, 0}, "", 1.0, 0,
                    false, true, false, true});
            }
            if (impl_->autoBlackBalanceOnce) {
                controls.push_back({kControlAutoBlackBalanceOnce,
                    "auto_black_balance_once", "RGB24 单次黑平衡",
                    "遮光并运行预览后，由相机 SDK 对当前暗场执行一次黑平衡",
                    {0, 1, 1, 0}, "", 1.0, 0,
                    false, true, false, true});
            }
            // The SDK's RGB balance does not affect the sensor's Bayer output.
            // Explicit software RAW controls operate on the R/G/B sample sites
            // before fan-out, so preview and recorded RAW stay consistent.
            controls.push_back({kControlRawWhiteRed,
                "raw_white_red", "RAW 白平衡·红",
                "Bayer 红像素软件增益；会改变保存的 RAW 样本",
                {25, 400, 1, 100}, "%", 1.0, 0,
                false, true, false});
            controls.push_back({kControlRawWhiteGreen,
                "raw_white_green", "RAW 白平衡·绿",
                "Bayer 绿像素软件增益；会改变保存的 RAW 样本",
                {25, 400, 1, 100}, "%", 1.0, 0,
                false, true, false});
            controls.push_back({kControlRawWhiteBlue,
                "raw_white_blue", "RAW 白平衡·蓝",
                "Bayer 蓝像素软件增益；会改变保存的 RAW 样本",
                {25, 400, 1, 100}, "%", 1.0, 0,
                false, true, false});
            controls.push_back({kControlRawBlackRed,
                "raw_black_red", "RAW 黑平衡·红",
                "Bayer 红像素软件扣除量，16 位等效 DN；RAW8 实际扣除量为此值÷257",
                {0, 65'535, 1, 0}, " DN16", 1.0, 0,
                false, true, false});
            controls.push_back({kControlRawBlackGreen,
                "raw_black_green", "RAW 黑平衡·绿",
                "Bayer 绿像素软件扣除量，16 位等效 DN；RAW8 实际扣除量为此值÷257",
                {0, 65'535, 1, 0}, " DN16", 1.0, 0,
                false, true, false});
            controls.push_back({kControlRawBlackBlue,
                "raw_black_blue", "RAW 黑平衡·蓝",
                "Bayer 蓝像素软件扣除量，16 位等效 DN；RAW8 实际扣除量为此值÷257",
                {0, 65'535, 1, 0}, " DN16", 1.0, 0,
                false, true, false});
            controls.push_back({kControlRawAutoWhiteOnce,
                "raw_auto_white_once", "RAW 单次白平衡",
                "按当前 RAW 画面中间调估计 RGB 像素增益；会改变后续保存的 RAW 样本",
                {0, 1, 1, 0}, "", 1.0, 0,
                false, true, true, true});
            controls.push_back({kControlRawAutoBlackOnce,
                "raw_auto_black_once", "RAW 单次黑平衡",
                "遮光后按当前 RAW 暗场估计 RGB 像素扣除量；会改变后续保存的 RAW 样本",
                {0, 1, 1, 0}, "", 1.0, 0,
                false, true, true, true});
        }
        unsigned exposure = expDef; unsigned short gain = gainDef;
        static_cast<void>(impl_->getExpo(handle, &exposure)); static_cast<void>(impl_->getGain(handle, &gain));
        std::scoped_lock lock(impl_->mutex);
        impl_->handle = handle; impl_->capabilities = caps; impl_->controls = std::move(controls); impl_->bayer = bayer;
        impl_->modelFlags = model ? model->flag : 0;
        impl_->maximumSpeed = model ? model->maxspeed : 0;
        impl_->requestedSpeed = impl_->maximumSpeed;
        impl_->bandwidthSupported = bandwidthSupported;
        impl_->requestedBandwidth = 100;
        impl_->requestedPreciseFrameRate = 0;
        impl_->manualExposurePending = false;
        impl_->rawBalance = {};
        impl_->rawStatistics.reset();
        impl_->settings = {exposure, gain, {0, 0, maxW, maxH}, 1, caps.pixelFormats.front(), 30.0};
        impl_->drops.store(0); impl_->error({});
        Logger::instance().write(
            LogLevel::Info, "touptek.transport",
            std::format(
                "connected model={} sensor={}x{} native_bits={} flags=0x{:016x} "
                "usb3={} usb3_over_usb2={} max_speed={} precise_fps={} bandwidth={}",
                utf8(selected->displayname), maxW, maxH, maximumBitDepth,
                impl_->modelFlags, (impl_->modelFlags & kFlagUsb30) != 0,
                (impl_->modelFlags & kFlagUsb30OverUsb20) != 0,
                impl_->maximumSpeed,
                (impl_->modelFlags & kFlagPreciseFrameRate) != 0,
                bandwidthSupported));
    } catch (...) { impl_->close(handle); throw; }
}

void TouptekCameraDriver::disconnect() noexcept
{
    stopStreaming();
    std::scoped_lock lock(impl_->mutex);
    if (impl_->handle) impl_->close(impl_->handle);
    impl_->handle = nullptr; impl_->controls.clear();
    impl_->rawStatistics.reset();
}
bool TouptekCameraDriver::isConnected() const noexcept { std::scoped_lock lock(impl_->mutex); return impl_->handle != nullptr; }
CameraCapabilities TouptekCameraDriver::capabilities() const { std::scoped_lock lock(impl_->mutex); if (!impl_->handle) throw std::logic_error("ToupTek camera is not connected"); return impl_->capabilities; }
CameraSettings TouptekCameraDriver::settings() const { std::scoped_lock lock(impl_->mutex); if (!impl_->handle) throw std::logic_error("ToupTek camera is not connected"); return impl_->settings; }

CameraSettings TouptekCameraDriver::applySettings(const CameraSettings& requested)
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->handle) throw std::logic_error("ToupTek camera is not connected");
    if (impl_->streaming.load()) throw std::logic_error("Stop preview before changing ToupTek frame layout");
    auto accepted = requested;
    if (accepted.binning != 1) throw std::invalid_argument("This ToupTek mode currently supports 1×1 binning");
    if (std::find(impl_->capabilities.pixelFormats.begin(), impl_->capabilities.pixelFormats.end(), accepted.pixelFormat) == impl_->capabilities.pixelFormats.end()) throw std::invalid_argument("Unsupported ToupTek pixel format");
    accepted.roi.x -= accepted.roi.x % 2; accepted.roi.y -= accepted.roi.y % 2;
    accepted.roi.width -= accepted.roi.width % 2; accepted.roi.height -= accepted.roi.height % 2;
    if (!accepted.roi.width || !accepted.roi.height || accepted.roi.x + accepted.roi.width > impl_->capabilities.roi.sensorWidth || accepted.roi.y + accepted.roi.height > impl_->capabilities.roi.sensorHeight) throw std::invalid_argument("ToupTek ROI is outside the sensor");
    accepted.exposureMicroseconds = std::clamp(accepted.exposureMicroseconds, impl_->capabilities.exposureMicroseconds.minimum, impl_->capabilities.exposureMicroseconds.maximum);
    accepted.gain = std::clamp(accepted.gain, impl_->capabilities.gain.minimum, impl_->capabilities.gain.maximum);
    // Toupcam cameras can retain automatic exposure in camera/driver state
    // across processes.  Merely writing an exposure time does not turn it off:
    // the next AE update overwrites the requested value and silently limits the
    // frame rate.  Do this before switching RAW/RGB mode: AE676C temporarily
    // rejects exposure calls after that mode switch until streaming begins.
    impl_->manualExposurePending = false;
    const auto manualResult = impl_->putAutoExposure
        ? impl_->putAutoExposure(impl_->handle, 0) : 0L;
    const auto exposureResult = manualResult >= 0
        ? impl_->putExpo(impl_->handle,
                         static_cast<unsigned>(accepted.exposureMicroseconds))
        : manualResult;
    const auto gainResult = exposureResult >= 0
        ? impl_->putGain(impl_->handle,
                         static_cast<unsigned short>(accepted.gain))
        : exposureResult;
    if (manualResult < 0 || exposureResult < 0 || gainResult < 0) {
        // After RAW/RGB mode was changed in a previous session AE676C can
        // temporarily reject exposure writes while stopped.  The SDK accepts
        // the exact same writes immediately after StartPullMode.
        impl_->manualExposurePending = true;
        Logger::instance().write(
            LogLevel::Info, "touptek.transport",
            "manual exposure will be applied immediately after stream start");
    }
    const bool rgb = isRgbOutput(accepted.pixelFormat);
    const bool sixteen = accepted.pixelFormat == PixelFormat::Mono16 || accepted.pixelFormat == PixelFormat::Raw16;
    check(impl_->putOption(impl_->handle, kOptionRaw, rgb ? 0 : 1), "Toupcam_put_Option(RAW)");
    check(impl_->putOption(impl_->handle, kOptionBitDepth, sixteen ? 1 : 0), "Toupcam_put_Option(BITDEPTH)");
    if (rgb) {
        check(impl_->putOption(impl_->handle, kOptionRgb, 0),
              "Toupcam_put_Option(RGB24)");
    }
    check(impl_->putRoi(impl_->handle, accepted.roi.x, accepted.roi.y, accepted.roi.width, accepted.roi.height), "Toupcam_put_Roi");

    // Configure transport only while the stream is stopped.  Cameras that
    // advertise precise-frame-rate support use OPTION_PRECISE_FRAMERATE;
    // legacy/discrete-speed models such as this AE676C firmware use put_Speed.
    int appliedBandwidth = impl_->requestedBandwidth;
    int appliedPreciseFrameRate = 0;
    if (impl_->bandwidthSupported) {
        check(impl_->putOption(impl_->handle, kOptionBandwidth,
                               impl_->requestedBandwidth),
              "Toupcam_put_Option(BANDWIDTH)");
        if (impl_->getOption) {
            static_cast<void>(impl_->getOption(
                impl_->handle, kOptionBandwidth, &appliedBandwidth));
        }
        impl_->requestedBandwidth = std::clamp(appliedBandwidth, 1, 100);
    }

    if (impl_->modelFlags & kFlagPreciseFrameRate) {
        int minimumFps = 1;
        int maximumFps = 10;
        if (impl_->getOption) {
            static_cast<void>(impl_->getOption(
                impl_->handle, kOptionMinPreciseFrameRate, &minimumFps));
            static_cast<void>(impl_->getOption(
                impl_->handle, kOptionMaxPreciseFrameRate, &maximumFps));
        }
        maximumFps = std::max(minimumFps, maximumFps);
        const auto requestedTenthFps = static_cast<int>(std::llround(
            std::max(0.1, accepted.requestedFramesPerSecond) * 10.0));
        appliedPreciseFrameRate = std::clamp(
            requestedTenthFps, minimumFps, maximumFps);
        // ToupTek requires OPTION_PRECISE_FRAMERATE to be written *after*
        // StartPullModeWithCallback.  Writing it here appears to succeed and
        // reads back correctly on some firmwares but leaves the stream at its
        // previous rate.  Store the request and apply it in startStreaming.
        impl_->requestedPreciseFrameRate = appliedPreciseFrameRate;
        accepted.requestedFramesPerSecond =
            std::max(1, appliedPreciseFrameRate) / 10.0;
    } else if (impl_->maximumSpeed > 0) {
        check(impl_->putSpeed(
                  impl_->handle,
                  static_cast<unsigned short>(std::min(
                      impl_->requestedSpeed, impl_->maximumSpeed))),
              "Toupcam_put_Speed");
        unsigned short appliedSpeed = 0;
        if (impl_->getSpeed(impl_->handle, &appliedSpeed) >= 0)
            impl_->requestedSpeed = appliedSpeed;
    }

    // Latest-frame mode is specifically intended by ToupTek for responsive
    // live preview.  It collapses both software and on-camera DDR queues so a
    // temporarily busy renderer does not display increasingly old frames.
    int realTimeMode = 0;
    if (impl_->putRealTime) {
        const auto result = impl_->putRealTime(impl_->handle, 1);
        if (result >= 0) {
            if (impl_->getRealTime)
                static_cast<void>(impl_->getRealTime(impl_->handle, &realTimeMode));
            else
                realTimeMode = 1;
        } else {
            Logger::instance().write(
                LogLevel::Warning, "touptek.transport",
                std::format("latest-frame mode unavailable (HRESULT {})", result));
        }
    }
    Logger::instance().write(
        LogLevel::Info, "touptek.transport",
        std::format(
            "applied format={} roi={}x{}+{},{} requested_fps={:.1f} "
            "precise_fps_request={:.1f} bandwidth={} speed={}/{} realtime={}",
            rgb ? "RGB24" : (sixteen ? "RAW16" : "RAW8"),
            accepted.roi.width, accepted.roi.height, accepted.roi.x,
            accepted.roi.y, requested.requestedFramesPerSecond,
            appliedPreciseFrameRate > 0
                ? appliedPreciseFrameRate / 10.0 : 0.0,
            appliedBandwidth, impl_->requestedSpeed, impl_->maximumSpeed,
            realTimeMode));
    impl_->settings = accepted;
    impl_->rawStatistics.reset();
    return accepted;
}

std::vector<CameraControlDescriptor> TouptekCameraDriver::cameraControls() const { std::scoped_lock lock(impl_->mutex); return impl_->controls; }
CameraControlValue TouptekCameraDriver::cameraControl(std::int32_t id) const
{
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->handle) throw std::logic_error("ToupTek camera is not connected");
    const auto found = std::find_if(impl_->controls.begin(), impl_->controls.end(),
        [id](const auto& item) { return item.id == id; });
    if (found == impl_->controls.end()) throw std::invalid_argument("Unknown ToupTek control");

    if (id >= kControlRawWhiteRed && id <= kControlRawWhiteBlue)
        return {id, impl_->rawBalance.whitePercent[id - kControlRawWhiteRed], false};
    if (id >= kControlRawBlackRed && id <= kControlRawBlackBlue)
        return {id, impl_->rawBalance.blackDigitalNumbers[id - kControlRawBlackRed], false};
    if (id == kControlRawAutoWhiteOnce || id == kControlRawAutoBlackOnce)
        return {id, 0, false};

    if (id == kControlExposure) {
        unsigned value = 0;
        check(impl_->getExpo(impl_->handle, &value), "Toupcam_get_ExpoTime");
        int automatic = 0;
        if (found->automaticSupported && impl_->getAutoExposure) {
            check(impl_->getAutoExposure(impl_->handle, &automatic),
                  "Toupcam_get_AutoExpoEnable");
        }
        return {id, value, automatic != 0};
    }
    if (id == kControlGain) {
        unsigned short value = 0;
        check(impl_->getGain(impl_->handle, &value), "Toupcam_get_ExpoAGain");
        return {id, value, false};
    }
    if (id == kControlSpeed) {
        unsigned short value = 0;
        check(impl_->getSpeed(impl_->handle, &value), "Toupcam_get_Speed");
        return {id, value, false};
    }
    if (id == kControlAutoExposureTarget) {
        unsigned short value = 0;
        check(impl_->getAutoExposureTarget(
            impl_->handle, &value), "Toupcam_get_AutoExpoTarget");
        return {id, value, false};
    }
    if (id == kControlSensorTemperature) {
        short value = 0;
        check(impl_->getTemperature(
            impl_->handle, &value), "Toupcam_get_Temperature");
        return {id, value, false};
    }
    if (id == kControlTemperature || id == kControlTint) {
        int temperature = 0, tint = 0;
        check(impl_->getTempTint(
            impl_->handle, &temperature, &tint), "Toupcam_get_TempTint");
        return {id, id == kControlTemperature ? temperature : tint, false};
    }
    if (id >= kControlWhiteBalanceRed && id <= kControlWhiteBalanceBlue) {
        int gains[3]{0, 0, 0};
        check(impl_->getWhiteBalance(
            impl_->handle, gains), "Toupcam_get_WhiteBalanceGain");
        return {id, gains[id - kControlWhiteBalanceRed], false};
    }
    if (id >= kControlBlackBalanceRed && id <= kControlBlackBalanceBlue) {
        unsigned short offsets[3]{0, 0, 0};
        check(impl_->getBlackBalance(
            impl_->handle, offsets), "Toupcam_get_BlackBalance");
        return {id, offsets[id - kControlBlackBalanceRed], false};
    }
    if (id == kControlAutoWhiteBalanceOnce || id == kControlAutoBlackBalanceOnce)
        return {id, 0, false};
    const auto readInt = [this, id](Impl::GetInt getter, const char* operation) {
        if (!getter) throw std::invalid_argument("Unsupported ToupTek control");
        int value = 0;
        check(getter(impl_->handle, &value), operation);
        return CameraControlValue{id, value, false};
    };
    switch (id) {
    case kControlBrightness: return readInt(impl_->getBrightness, "Toupcam_get_Brightness");
    case kControlContrast: return readInt(impl_->getContrast, "Toupcam_get_Contrast");
    case kControlGamma: return readInt(impl_->getGamma, "Toupcam_get_Gamma");
    case kControlHue: return readInt(impl_->getHue, "Toupcam_get_Hue");
    case kControlSaturation: return readInt(impl_->getSaturation, "Toupcam_get_Saturation");
    case kControlHorizontalFlip: return readInt(impl_->getHorizontalFlip, "Toupcam_get_HFlip");
    case kControlVerticalFlip: return readInt(impl_->getVerticalFlip, "Toupcam_get_VFlip");
    case kControlMonochrome: return readInt(impl_->getMonochrome, "Toupcam_get_Chrome");
    default: break;
    }
    const auto option = optionForControl(id);
    if (option && impl_->getOption) {
        int value = 0;
        check(impl_->getOption(impl_->handle, *option, &value),
              "Toupcam_get_Option");
        return {id, value, false};
    }
    throw std::invalid_argument("Unsupported ToupTek control");
}
CameraControlValue TouptekCameraDriver::setCameraControl(std::int32_t id, std::int64_t value, bool automatic)
{
    std::scoped_lock lock(impl_->mutex); if (!impl_->handle) throw std::logic_error("ToupTek camera is not connected");
    const auto found = std::find_if(impl_->controls.begin(), impl_->controls.end(), [id](const auto& item) { return item.id == id; });
    if (found == impl_->controls.end() || !found->writable)
        throw std::invalid_argument("ToupTek control is not writable");
    const auto accepted = std::clamp(value, found->range.minimum, found->range.maximum);
    if (id >= kControlRawWhiteRed && id <= kControlRawWhiteBlue) {
        impl_->rawBalance.whitePercent[id - kControlRawWhiteRed] =
            static_cast<int>(accepted);
        return {id, accepted, false};
    }
    if (id >= kControlRawBlackRed && id <= kControlRawBlackBlue) {
        impl_->rawBalance.blackDigitalNumbers[id - kControlRawBlackRed] =
            static_cast<int>(accepted);
        return {id, accepted, false};
    }
    if (id == kControlRawAutoWhiteOnce || id == kControlRawAutoBlackOnce) {
        if (!impl_->streaming.load() || !impl_->rawStatistics)
            throw std::logic_error("Start RAW preview and wait for a camera frame before RAW balance");
        if (impl_->settings.pixelFormat != PixelFormat::Raw8 &&
            impl_->settings.pixelFormat != PixelFormat::Raw16)
            throw std::logic_error("RAW balance is available only in RAW8/RAW16 mode");
        const auto recommended = id == kControlRawAutoWhiteOnce
            ? recommendRawWhiteBalance(*impl_->rawStatistics, impl_->rawBalance)
            : recommendRawBlackBalance(*impl_->rawStatistics, impl_->rawBalance);
        if (!recommended)
            throw std::logic_error(id == kControlRawAutoWhiteOnce
                ? "RAW white balance needs an illuminated, unsaturated midtone field"
                : "Cover the sensor before RAW black balance; the current field is too bright");
        impl_->rawBalance = *recommended;
        Logger::instance().write(LogLevel::Info, "touptek.raw_balance",
            std::format("{} RAW balance white={}/{}/{}% black={}/{}/{} DN",
                id == kControlRawAutoWhiteOnce ? "white" : "black",
                impl_->rawBalance.whitePercent[0],
                impl_->rawBalance.whitePercent[1],
                impl_->rawBalance.whitePercent[2],
                impl_->rawBalance.blackDigitalNumbers[0],
                impl_->rawBalance.blackDigitalNumbers[1],
                impl_->rawBalance.blackDigitalNumbers[2]));
        return {id, 0, false};
    }
    if (id == kControlExposure) {
        if (found->automaticSupported && impl_->putAutoExposure) {
            check(impl_->putAutoExposure(impl_->handle, automatic ? 1 : 0),
                  "Toupcam_put_AutoExpoEnable");
        }
        if (!automatic) {
            check(impl_->putExpo(impl_->handle, static_cast<unsigned>(accepted)),
                  "Toupcam_put_ExpoTime");
            impl_->settings.exposureMicroseconds = accepted;
        }
        return {id, automatic ? impl_->settings.exposureMicroseconds : accepted,
                automatic};
    }
    if (id == kControlGain) {
        check(impl_->putGain(impl_->handle, static_cast<unsigned short>(accepted)),
              "Toupcam_put_ExpoAGain");
        impl_->settings.gain = accepted;
        return {id, accepted, false};
    }
    if (id == kControlSpeed) {
        impl_->requestedSpeed = static_cast<unsigned>(accepted);
        if (impl_->streaming.load())
            return {id, accepted, false};
        check(impl_->putSpeed(impl_->handle, static_cast<unsigned short>(accepted)),
              "Toupcam_put_Speed");
        unsigned short readBack = static_cast<unsigned short>(accepted);
        static_cast<void>(impl_->getSpeed(impl_->handle, &readBack));
        impl_->requestedSpeed = readBack;
        return {id, readBack, false};
    }
    if (id == kControlAutoExposureTarget) {
        check(impl_->putAutoExposureTarget(
            impl_->handle, static_cast<unsigned short>(accepted)),
            "Toupcam_put_AutoExpoTarget");
        return {id, accepted, false};
    }
    if (id == kControlTemperature || id == kControlTint) {
        int temperature = 6503, tint = 1000;
        check(impl_->getTempTint(
            impl_->handle, &temperature, &tint), "Toupcam_get_TempTint");
        if (id == kControlTemperature) temperature = static_cast<int>(accepted);
        else tint = static_cast<int>(accepted);
        check(impl_->putTempTint(
            impl_->handle, temperature, tint), "Toupcam_put_TempTint");
        return {id, accepted, false};
    }
    if (id >= kControlWhiteBalanceRed && id <= kControlWhiteBalanceBlue) {
        int gains[3]{0, 0, 0};
        check(impl_->getWhiteBalance(
            impl_->handle, gains), "Toupcam_get_WhiteBalanceGain");
        gains[id - kControlWhiteBalanceRed] = static_cast<int>(accepted);
        check(impl_->putWhiteBalance(
            impl_->handle, gains), "Toupcam_put_WhiteBalanceGain");
        return {id, accepted, false};
    }
    if (id >= kControlBlackBalanceRed && id <= kControlBlackBalanceBlue) {
        unsigned short offsets[3]{0, 0, 0};
        check(impl_->getBlackBalance(
            impl_->handle, offsets), "Toupcam_get_BlackBalance");
        offsets[id - kControlBlackBalanceRed] =
            static_cast<unsigned short>(accepted);
        check(impl_->putBlackBalance(
            impl_->handle, offsets), "Toupcam_put_BlackBalance");
        return {id, accepted, false};
    }
    if (id == kControlAutoWhiteBalanceOnce) {
        if (!impl_->streaming.load())
            throw std::logic_error("Start preview before one-shot white balance");
        if (!isRgbOutput(impl_->settings.pixelFormat))
            throw std::logic_error(
                "RAW8/RAW16 是未处理的传感器数据，白平衡不会改变原始值；"
                "请先把图像格式切换为 RGB24，再执行单次白平衡");
        check(impl_->autoWhiteBalanceOnce(
            impl_->handle, &Impl::whiteBalanceCallback, impl_.get()),
            "Toupcam_AwbOnce");
        return {id, 0, false};
    }
    if (id == kControlAutoBlackBalanceOnce) {
        if (!impl_->streaming.load())
            throw std::logic_error("Start preview and cover the sensor before black balance");
        if (!isRgbOutput(impl_->settings.pixelFormat))
            throw std::logic_error(
                "RAW8/RAW16 是未处理的传感器数据，黑平衡不会改变原始值；"
                "请先把图像格式切换为 RGB24，遮光后再执行单次黑平衡");
        check(impl_->autoBlackBalanceOnce(
            impl_->handle, &Impl::blackBalanceCallback, impl_.get()),
            "Toupcam_AbbOnce");
        return {id, 0, false};
    }
    const auto writeInt = [this, id, accepted](Impl::PutInt setter,
                                                const char* operation) {
        if (!setter) throw std::invalid_argument("Unsupported ToupTek control");
        check(setter(impl_->handle, static_cast<int>(accepted)), operation);
        return CameraControlValue{id, accepted, false};
    };
    switch (id) {
    case kControlBrightness: return writeInt(impl_->putBrightness, "Toupcam_put_Brightness");
    case kControlContrast: return writeInt(impl_->putContrast, "Toupcam_put_Contrast");
    case kControlGamma: return writeInt(impl_->putGamma, "Toupcam_put_Gamma");
    case kControlHue: return writeInt(impl_->putHue, "Toupcam_put_Hue");
    case kControlSaturation: return writeInt(impl_->putSaturation, "Toupcam_put_Saturation");
    case kControlHorizontalFlip: return writeInt(impl_->putHorizontalFlip, "Toupcam_put_HFlip");
    case kControlVerticalFlip: return writeInt(impl_->putVerticalFlip, "Toupcam_put_VFlip");
    case kControlMonochrome: return writeInt(impl_->putMonochrome, "Toupcam_put_Chrome");
    default: break;
    }
    const auto option = optionForControl(id);
    if (option) {
        // Transport options are applied by applySettings after the UI stops
        // the stream.  Several ToupTek firmwares reject or silently ignore
        // these writes while PullMode is active, which was why moving the
        // slider appeared to do nothing on AE676C.
        if (id == kControlBandwidth) {
            impl_->requestedBandwidth = std::clamp(
                static_cast<int>(accepted), 1, 100);
            if (impl_->streaming.load())
                return {id, impl_->requestedBandwidth, false};
        } else if (id == kControlPreciseFrameRate) {
            impl_->requestedPreciseFrameRate = static_cast<int>(accepted);
            impl_->settings.requestedFramesPerSecond =
                std::max<std::int64_t>(1, accepted) / 10.0;
            // This option is intentionally deferred even while stopped: the
            // SDK only applies it after StartPullModeWithCallback.
            return {id, accepted, false};
        }
        check(impl_->putOption(impl_->handle, *option, static_cast<int>(accepted)),
              "Toupcam_put_Option");
        int readBack = static_cast<int>(accepted);
        if (impl_->getOption) {
            static_cast<void>(impl_->getOption(impl_->handle, *option, &readBack));
        }
        if (id == kControlBandwidth)
            impl_->requestedBandwidth = std::clamp(readBack, 1, 100);
        else if (id == kControlPreciseFrameRate)
            impl_->settings.requestedFramesPerSecond = std::max(1, readBack) / 10.0;
        return {id, readBack, false};
    }
    throw std::invalid_argument("Unsupported ToupTek control");
}

void TouptekCameraDriver::startStreaming(FrameSink sink)
{
    if (!sink) throw std::invalid_argument("Frame sink must be callable");
    Handle handle{}; CameraSettings settings; BayerPattern bayer;
    int requestedPreciseFrameRate = 0;
    bool applyManualExposureAfterStart = false;
    { std::scoped_lock lock(impl_->mutex); if (!impl_->handle) throw std::logic_error("ToupTek camera is not connected"); if (impl_->streaming.exchange(true)) throw std::logic_error("ToupTek camera is already streaming"); handle = impl_->handle; settings = impl_->settings; bayer = isRgbOutput(impl_->settings.pixelFormat) ? BayerPattern::None : impl_->bayer; requestedPreciseFrameRate = impl_->requestedPreciseFrameRate; applyManualExposureAfterStart = impl_->manualExposurePending; }
    { std::scoped_lock lock(impl_->eventMutex); impl_->pendingImages = 0; }
    try {
        if (impl_->putRealTime)
            static_cast<void>(impl_->putRealTime(handle, 1));
        if (impl_->flush) static_cast<void>(impl_->flush(handle));
        check(impl_->start(handle, &Impl::callback, impl_.get()), "Toupcam_StartPullModeWithCallback");
        if (applyManualExposureAfterStart) {
            if (impl_->putAutoExposure) {
                check(impl_->putAutoExposure(handle, 0),
                      "Toupcam_put_AutoExpoEnable(after start)");
            }
            check(impl_->putExpo(
                      handle, static_cast<unsigned>(settings.exposureMicroseconds)),
                  "Toupcam_put_ExpoTime(after start)");
            check(impl_->putGain(
                      handle, static_cast<unsigned short>(settings.gain)),
                  "Toupcam_put_ExpoAGain(after start)");
            std::scoped_lock lock(impl_->mutex);
            impl_->manualExposurePending = false;
        }
        if ((impl_->modelFlags & kFlagPreciseFrameRate) &&
            requestedPreciseFrameRate > 0) {
            check(impl_->putOption(handle, kOptionPreciseFrameRate,
                                   requestedPreciseFrameRate),
                  "Toupcam_put_Option(PRECISE_FRAMERATE after start)");
            int applied = requestedPreciseFrameRate;
            if (impl_->getOption)
                static_cast<void>(impl_->getOption(
                    handle, kOptionPreciseFrameRate, &applied));
            {
                std::scoped_lock lock(impl_->mutex);
                impl_->requestedPreciseFrameRate = applied;
                impl_->settings.requestedFramesPerSecond =
                    std::max(1, applied) / 10.0;
            }
            settings.requestedFramesPerSecond = std::max(1, applied) / 10.0;
            Logger::instance().write(
                LogLevel::Info, "touptek.transport",
                std::format(
                    "precise frame rate applied after start request={:.1f} readback={:.1f}",
                    requestedPreciseFrameRate / 10.0, applied / 10.0));
        }
        const auto frameBytes = static_cast<std::size_t>(settings.roi.width) * settings.roi.height * bytesPerPixel(settings.pixelFormat);
        auto pool = std::make_shared<FrameBufferPool>(frameBytes, std::clamp<std::size_t>(impl_->budget.load() / std::max<std::size_t>(1, frameBytes), 4, 4096));
        impl_->worker = std::jthread([this, handle, settings, bayer, frameBytes, pool, sink = std::move(sink)](std::stop_token token) mutable {
            std::vector<std::byte> discard(frameBytes); std::uint64_t sequence = 0;
            auto lastRawStatisticsAt = std::chrono::steady_clock::time_point{};
            try {
                while (!token.stop_requested()) {
                    { std::unique_lock lock(impl_->eventMutex); impl_->eventCv.wait_for(lock, std::chrono::milliseconds(250), [this, &token] { return impl_->pendingImages > 0 || token.stop_requested(); }); if (token.stop_requested()) break; if (!impl_->pendingImages) continue; --impl_->pendingImages; }
                    auto buffer = pool->tryAcquire(); auto* destination = buffer ? buffer->data() : discard.data(); FrameInfoV3 info{};
                    const auto result = impl_->pull(handle, destination, 0, 0, -1, &info);
                    if (result < 0) continue;
                    if (!buffer) { ++impl_->drops; continue; }
                    const auto actual = static_cast<std::size_t>(info.width) * info.height * bytesPerPixel(settings.pixelFormat);
                    if (actual > buffer->size()) { impl_->error("ToupCam returned a frame larger than expected"); break; }
                    buffer->resize(actual);
                    Frame frame; frame.descriptor = {sequence++, info.width, info.height,
                        info.width * bytesPerPixel(settings.pixelFormat), settings.pixelFormat, bayer,
                        std::chrono::steady_clock::now(), std::chrono::system_clock::now()};
                    frame.data = std::move(buffer);
                    if (settings.pixelFormat == PixelFormat::Raw8 ||
                        settings.pixelFormat == PixelFormat::Raw16) {
                        const auto now = std::chrono::steady_clock::now();
                        if (now - lastRawStatisticsAt >= std::chrono::milliseconds(700)) {
                            const auto statistics = measureRawBayerChannels(frame);
                            {
                                std::scoped_lock lock(impl_->mutex);
                                impl_->rawStatistics = statistics;
                            }
                            lastRawStatisticsAt = now;
                        }
                        RawBayerBalance balance;
                        {
                            std::scoped_lock lock(impl_->mutex);
                            balance = impl_->rawBalance;
                        }
                        if (!isNeutralRawBayerBalance(balance))
                            applyRawBayerBalance(frame, balance);
                    }
                    sink(std::move(frame));
                }
            } catch (const std::exception& error) { impl_->error(error.what()); }
            catch (...) { impl_->error("Unknown error in ToupTek capture thread"); }
            impl_->streaming.store(false);
        });
    } catch (...) { static_cast<void>(impl_->stop(handle)); impl_->streaming.store(false); throw; }
}

void TouptekCameraDriver::stopStreaming() noexcept
{
    Handle handle{}; { std::scoped_lock lock(impl_->mutex); handle = impl_->handle; }
    if (impl_->worker.joinable()) { impl_->worker.request_stop(); impl_->eventCv.notify_all(); if (handle) static_cast<void>(impl_->stop(handle)); impl_->worker.join(); }
    else if (impl_->streaming.load() && handle) static_cast<void>(impl_->stop(handle));
    if (handle && impl_->flush) static_cast<void>(impl_->flush(handle));
    { std::scoped_lock lock(impl_->eventMutex); impl_->pendingImages = 0; }
    impl_->streaming.store(false);
}
bool TouptekCameraDriver::isStreaming() const noexcept { return impl_->streaming.load(); }
CameraDriverStatistics TouptekCameraDriver::statistics() const { CameraDriverStatistics result{impl_->drops.load(), 0, {}}; std::scoped_lock lock(impl_->errorMutex); result.lastError = impl_->lastError; return result; }
void TouptekCameraDriver::setFrameBufferBudgetBytes(std::size_t bytes) noexcept { impl_->budget.store(std::max<std::size_t>(bytes, 4U * 1024U * 1024U)); }
std::size_t TouptekCameraDriver::frameBufferBudgetBytes() const noexcept { return impl_->budget.load(); }

} // namespace planetcapture
