#include "ascom_device_client.hpp"

#include "planetcapture/core/logging.hpp"

#include <QHash>
#include <QMetaType>
#include <QObject>

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <Windows.h>
#include <OleAuto.h>
#endif

namespace planetcapture::ui {

namespace {

#ifdef Q_OS_WIN

QString windowsErrorMessage(HRESULT result)
{
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(result), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    QString message = length && buffer
                          ? QString::fromWCharArray(buffer, static_cast<qsizetype>(length)).trimmed()
                          : QStringLiteral("HRESULT 0x%1")
                                .arg(static_cast<qulonglong>(static_cast<unsigned long>(result)),
                                     8, 16, QLatin1Char('0'));
    if (buffer) {
        LocalFree(buffer);
    }
    return message;
}

QString exceptionMessage(const EXCEPINFO& exception)
{
    if (exception.bstrDescription) {
        return QString::fromWCharArray(exception.bstrDescription).trimmed();
    }
    if (exception.bstrSource) {
        return QString::fromWCharArray(exception.bstrSource).trimmed();
    }
    return {};
}

void clearException(EXCEPINFO& exception)
{
    SysFreeString(exception.bstrSource);
    SysFreeString(exception.bstrDescription);
    SysFreeString(exception.bstrHelpFile);
    exception = {};
}

HRESULT memberId(IDispatch* dispatch, const wchar_t* name, DISPID* id)
{
    auto* mutableName = const_cast<wchar_t*>(name);
    return dispatch->GetIDsOfNames(IID_NULL, &mutableName, 1, LOCALE_USER_DEFAULT, id);
}

HRESULT invokeMember(IDispatch* dispatch, const wchar_t* name, WORD flags,
                     VARIANT* arguments, UINT argumentCount, VARIANT* result,
                     QString* error, bool propertyPut = false)
{
    DISPID id{};
    HRESULT callResult = memberId(dispatch, name, &id);
    if (FAILED(callResult)) {
        if (error) {
            *error = QObject::tr("ASCOM 驱动不支持 %1：%2")
                         .arg(QString::fromWCharArray(name), windowsErrorMessage(callResult));
        }
        return callResult;
    }

    DISPID propertyPutId = DISPID_PROPERTYPUT;
    DISPPARAMS parameters{};
    parameters.rgvarg = arguments;
    parameters.cArgs = argumentCount;
    if (propertyPut) {
        parameters.rgdispidNamedArgs = &propertyPutId;
        parameters.cNamedArgs = 1;
    }
    EXCEPINFO exception{};
    UINT argumentError{};
    callResult = dispatch->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &parameters,
                                  result, &exception, &argumentError);
    if (FAILED(callResult) && error) {
        const auto detail = exceptionMessage(exception);
        *error = detail.isEmpty()
                     ? QObject::tr("调用 ASCOM %1 失败：%2")
                           .arg(QString::fromWCharArray(name), windowsErrorMessage(callResult))
                     : QObject::tr("调用 ASCOM %1 失败：%2")
                           .arg(QString::fromWCharArray(name), detail);
    }
    clearException(exception);
    return callResult;
}

QString registryString(HKEY key, const wchar_t* valueName)
{
    DWORD type{};
    DWORD bytes{};
    if (RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || bytes == 0) {
        return {};
    }
    std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 1, L'\0');
    if (RegQueryValueExW(key, valueName, nullptr, &type,
                        reinterpret_cast<LPBYTE>(buffer.data()), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    return QString::fromWCharArray(buffer.data()).trimmed();
}

void appendRegistryDrivers(QVector<AscomDriverInfo>& drivers, HKEY hive, REGSAM view,
                           const QString& deviceType)
{
    const auto registryPath =
        QStringLiteral("SOFTWARE\\ASCOM\\%1 Drivers").arg(deviceType).toStdWString();
    HKEY root{};
    if (RegOpenKeyExW(hive, registryPath.c_str(), 0, KEY_READ | view, &root) !=
        ERROR_SUCCESS) {
        return;
    }

    DWORD index = 0;
    for (;;) {
        std::vector<wchar_t> nameBuffer(512, L'\0');
        DWORD nameLength = static_cast<DWORD>(nameBuffer.size());
        const LONG enumerationResult = RegEnumKeyExW(
            root, index++, nameBuffer.data(), &nameLength, nullptr, nullptr, nullptr, nullptr);
        if (enumerationResult == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (enumerationResult != ERROR_SUCCESS) {
            continue;
        }
        const QString progId =
            QString::fromWCharArray(nameBuffer.data(), static_cast<qsizetype>(nameLength));
        HKEY driverKey{};
        QString friendlyName;
        if (RegOpenKeyExW(root, nameBuffer.data(), 0, KEY_READ, &driverKey) ==
            ERROR_SUCCESS) {
            friendlyName = registryString(driverKey, nullptr);
            if (friendlyName.isEmpty()) {
                friendlyName = registryString(driverKey, L"Description");
            }
            RegCloseKey(driverKey);
        }
        drivers.push_back({progId, friendlyName.isEmpty() ? progId : friendlyName});
    }
    RegCloseKey(root);
}

bool toComVariant(const QVariant& source, VARIANT* destination, QString* error)
{
    VariantInit(destination);
    switch (source.metaType().id()) {
    case QMetaType::Bool:
        destination->vt = VT_BOOL;
        destination->boolVal = source.toBool() ? VARIANT_TRUE : VARIANT_FALSE;
        return true;
    case QMetaType::Short:
        destination->vt = VT_I2;
        destination->iVal = source.value<short>();
        return true;
    case QMetaType::UShort:
        destination->vt = VT_UI2;
        destination->uiVal = source.value<unsigned short>();
        return true;
    case QMetaType::Int:
        destination->vt = VT_I4;
        destination->lVal = source.toInt();
        return true;
    case QMetaType::UInt:
        destination->vt = VT_UI4;
        destination->ulVal = source.toUInt();
        return true;
    case QMetaType::LongLong:
        destination->vt = VT_I8;
        destination->llVal = source.toLongLong();
        return true;
    case QMetaType::ULongLong:
        destination->vt = VT_UI8;
        destination->ullVal = source.toULongLong();
        return true;
    case QMetaType::Float:
        destination->vt = VT_R4;
        destination->fltVal = source.toFloat();
        return true;
    case QMetaType::Double:
        destination->vt = VT_R8;
        destination->dblVal = source.toDouble();
        return true;
    case QMetaType::QString: {
        destination->vt = VT_BSTR;
        const auto text = source.toString().toStdWString();
        destination->bstrVal =
            SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
        if (!destination->bstrVal && !text.empty()) {
            if (error) {
                *error = QObject::tr("无法分配 ASCOM 字符串参数");
            }
            return false;
        }
        return true;
    }
    default:
        if (error) {
            *error = QObject::tr("不支持的 ASCOM 参数类型：%1")
                         .arg(QString::fromLatin1(source.typeName()));
        }
        return false;
    }
}

QVariant fromComVariant(const VARIANT& source)
{
    if (source.vt & VT_ARRAY) {
        const VARTYPE elementType = source.vt & VT_TYPEMASK;
        SAFEARRAY* array = source.parray;
        if (!array || SafeArrayGetDim(array) != 1) {
            return {};
        }
        LONG lower{};
        LONG upper{-1};
        if (FAILED(SafeArrayGetLBound(array, 1, &lower)) ||
            FAILED(SafeArrayGetUBound(array, 1, &upper))) {
            return {};
        }
        QStringList strings;
        QVariantList values;
        for (LONG index = lower; index <= upper; ++index) {
            if (elementType == VT_BSTR) {
                BSTR value{};
                if (SUCCEEDED(SafeArrayGetElement(array, &index, &value))) {
                    strings.push_back(QString::fromWCharArray(value));
                    SysFreeString(value);
                }
            } else if (elementType == VT_VARIANT) {
                VARIANT value;
                VariantInit(&value);
                if (SUCCEEDED(SafeArrayGetElement(array, &index, &value))) {
                    values.push_back(fromComVariant(value));
                }
                VariantClear(&value);
            }
        }
        return elementType == VT_BSTR ? QVariant::fromValue(strings)
                                      : QVariant::fromValue(values);
    }
    switch (source.vt) {
    case VT_EMPTY:
    case VT_NULL:
        return {};
    case VT_BOOL:
        return source.boolVal != VARIANT_FALSE;
    case VT_I1:
        return static_cast<int>(source.cVal);
    case VT_UI1:
        return static_cast<unsigned int>(source.bVal);
    case VT_I2:
        return static_cast<int>(source.iVal);
    case VT_UI2:
        return static_cast<unsigned int>(source.uiVal);
    case VT_I4:
    case VT_INT:
        return static_cast<qlonglong>(source.lVal);
    case VT_UI4:
    case VT_UINT:
        return static_cast<qulonglong>(source.ulVal);
    case VT_I8:
        return static_cast<qlonglong>(source.llVal);
    case VT_UI8:
        return static_cast<qulonglong>(source.ullVal);
    case VT_R4:
        return static_cast<double>(source.fltVal);
    case VT_R8:
        return source.dblVal;
    case VT_BSTR:
        return source.bstrVal ? QString::fromWCharArray(source.bstrVal) : QString{};
    default:
        return {};
    }
}

IDispatch* retainedDispatch(const VARIANT& value)
{
    if (value.vt == VT_DISPATCH && value.pdispVal) {
        value.pdispVal->AddRef();
        return value.pdispVal;
    }
    if (value.vt == VT_UNKNOWN && value.punkVal) {
        IDispatch* dispatch{};
        if (SUCCEEDED(value.punkVal->QueryInterface(
                IID_IDispatch, reinterpret_cast<void**>(&dispatch)))) {
            return dispatch;
        }
    }
    return nullptr;
}

bool readDispatchProperty(IDispatch* dispatch, const wchar_t* name,
                          QVariant* value, QString* error)
{
    VARIANT result;
    VariantInit(&result);
    const HRESULT callResult = invokeMember(
        dispatch, name, DISPATCH_PROPERTYGET, nullptr, 0, &result, error);
    if (SUCCEEDED(callResult) && value) *value = fromComVariant(result);
    VariantClear(&result);
    return SUCCEEDED(callResult);
}

#endif

} // namespace

class AscomDeviceClient::Impl final {
public:
    explicit Impl(QString selectedProgId) : progId(std::move(selectedProgId))
    {
#ifdef Q_OS_WIN
        const HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        comAvailable = SUCCEEDED(result) || result == RPC_E_CHANGED_MODE;
        ownsComInitialisation = SUCCEEDED(result);
        if (!comAvailable) {
            initialisationError = windowsErrorMessage(result);
        }
#else
        initialisationError = QObject::tr("ASCOM 仅可在 Windows 上使用");
#endif
    }

    ~Impl()
    {
#ifdef Q_OS_WIN
        if (dispatch) {
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_BOOL;
            value.boolVal = VARIANT_FALSE;
            QString ignored;
            if (FAILED(invokeMember(dispatch, L"Connected", DISPATCH_PROPERTYPUT, &value,
                                    1, nullptr, &ignored, true))) {
                invokeMember(dispatch, L"Link", DISPATCH_PROPERTYPUT, &value, 1, nullptr,
                             nullptr, true);
            }
            dispatch->Release();
        }
        if (ownsComInitialisation) {
            CoUninitialize();
        }
#endif
    }

    bool ensureDispatch(QString* error)
    {
#ifdef Q_OS_WIN
        if (dispatch) {
            return true;
        }
        if (!comAvailable) {
            if (error) {
                *error = QObject::tr("无法初始化 Windows COM：%1").arg(initialisationError);
            }
            return false;
        }
        CLSID classId{};
        const auto wideProgId = progId.toStdWString();
        HRESULT result = CLSIDFromProgID(wideProgId.c_str(), &classId);
        if (FAILED(result)) {
            if (error) {
                *error = QObject::tr("ASCOM ProgID 未注册：%1（%2）")
                             .arg(progId, windowsErrorMessage(result));
            }
            return false;
        }
        result = CoCreateInstance(classId, nullptr,
                                  CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER, IID_IDispatch,
                                  reinterpret_cast<void**>(&dispatch));
        if (FAILED(result)) {
            if (error) {
                *error = QObject::tr("无法创建 ASCOM 驱动 %1：%2。若它是仅 32 位的 DLL 驱动，请使用 ASCOM Platform 7 的 JustAHub/Remote。")
                             .arg(progId, windowsErrorMessage(result));
            }
            return false;
        }
        return true;
#else
        if (error) {
            *error = initialisationError;
        }
        return false;
#endif
    }

    QString progId;
    QString initialisationError;
#ifdef Q_OS_WIN
    IDispatch* dispatch{};
    bool comAvailable{};
    bool ownsComInitialisation{};
#endif
};

AscomDeviceClient::AscomDeviceClient(QString progId)
    : impl_(std::make_unique<Impl>(std::move(progId)))
{
}

AscomDeviceClient::~AscomDeviceClient() = default;

QVector<AscomDriverInfo> AscomDeviceClient::registeredDrivers(
    const QString& deviceType, QString* warning)
{
    QVector<AscomDriverInfo> drivers;
#ifdef Q_OS_WIN
    appendRegistryDrivers(drivers, HKEY_CURRENT_USER, KEY_WOW64_64KEY, deviceType);
    appendRegistryDrivers(drivers, HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, deviceType);
    appendRegistryDrivers(drivers, HKEY_CURRENT_USER, KEY_WOW64_32KEY, deviceType);
    appendRegistryDrivers(drivers, HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, deviceType);

    QHash<QString, AscomDriverInfo> unique;
    for (const auto& driver : std::as_const(drivers)) {
        const auto key = driver.progId.toCaseFolded();
        if (!unique.contains(key) || unique.value(key).name == unique.value(key).progId) {
            unique.insert(key, driver);
        }
    }
    drivers = unique.values();
    std::ranges::sort(drivers, [](const AscomDriverInfo& left,
                                  const AscomDriverInfo& right) {
        const int byName = QString::compare(left.name, right.name, Qt::CaseInsensitive);
        return byName == 0
                   ? QString::compare(left.progId, right.progId, Qt::CaseInsensitive) < 0
                   : byName < 0;
    });
    if (warning) {
        warning->clear();
        if (drivers.isEmpty()) {
            *warning = QObject::tr("未发现已注册的 ASCOM %1 驱动").arg(deviceType);
        }
    }
#else
    if (warning) {
        *warning = QObject::tr("ASCOM 仅可在 Windows 上使用");
    }
#endif
    Logger::instance().write(
        LogLevel::Info, "ascom.discovery",
        std::format("device_type={} registered_drivers={}", deviceType.toStdString(),
                    drivers.size()));
    return drivers;
}

bool AscomDeviceClient::showSetupDialog(QString* error)
{
    if (!impl_->ensureDispatch(error)) {
        return false;
    }
#ifdef Q_OS_WIN
    return SUCCEEDED(invokeMember(impl_->dispatch, L"SetupDialog", DISPATCH_METHOD,
                                  nullptr, 0, nullptr, error));
#else
    return false;
#endif
}

bool AscomDeviceClient::setConnected(bool connected, QString* error)
{
    if (!impl_->ensureDispatch(error)) {
        return false;
    }
#ifdef Q_OS_WIN
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_BOOL;
    value.boolVal = connected ? VARIANT_TRUE : VARIANT_FALSE;
    QString connectedError;
    HRESULT result = invokeMember(impl_->dispatch, L"Connected", DISPATCH_PROPERTYPUT,
                                  &value, 1, nullptr, &connectedError, true);
    if (FAILED(result)) {
        QString linkError;
        result = invokeMember(impl_->dispatch, L"Link", DISPATCH_PROPERTYPUT, &value, 1,
                              nullptr, &linkError, true);
        if (FAILED(result) && error) {
            *error = connectedError + QStringLiteral("；") + linkError;
        }
    }
    if (FAILED(result)) {
        return false;
    }
    const bool actual = isConnected(error);
    if (actual != connected) {
        if (error && error->isEmpty()) {
            *error = QObject::tr("驱动没有进入请求的连接状态");
        }
        return false;
    }
    return true;
#else
    Q_UNUSED(connected)
    return false;
#endif
}

bool AscomDeviceClient::isConnected(QString* error)
{
    if (!impl_->ensureDispatch(error)) {
        return false;
    }
#ifdef Q_OS_WIN
    VARIANT result;
    VariantInit(&result);
    QString connectedError;
    HRESULT callResult = invokeMember(impl_->dispatch, L"Connected", DISPATCH_PROPERTYGET,
                                      nullptr, 0, &result, &connectedError);
    if (FAILED(callResult)) {
        VariantClear(&result);
        VariantInit(&result);
        QString linkError;
        callResult = invokeMember(impl_->dispatch, L"Link", DISPATCH_PROPERTYGET, nullptr,
                                  0, &result, &linkError);
        if (FAILED(callResult) && error) {
            *error = connectedError + QStringLiteral("；") + linkError;
        }
    }
    if (FAILED(callResult)) {
        VariantClear(&result);
        return false;
    }
    VARIANT converted;
    VariantInit(&converted);
    const HRESULT conversion = VariantChangeType(&converted, &result, 0, VT_BOOL);
    VariantClear(&result);
    if (FAILED(conversion)) {
        if (error) {
            *error = QObject::tr("ASCOM 驱动返回了无效的连接状态：%1")
                         .arg(windowsErrorMessage(conversion));
        }
        return false;
    }
    const bool connected = converted.boolVal != VARIANT_FALSE;
    VariantClear(&converted);
    return connected;
#else
    return false;
#endif
}

bool AscomDeviceClient::readProperty(const QString& name, QVariant* value,
                                     QString* error)
{
    if (!impl_->ensureDispatch(error)) {
        return false;
    }
#ifdef Q_OS_WIN
    const auto wideName = name.toStdWString();
    VARIANT result;
    VariantInit(&result);
    const HRESULT callResult = invokeMember(impl_->dispatch, wideName.c_str(),
                                            DISPATCH_PROPERTYGET, nullptr, 0,
                                            &result, error);
    if (SUCCEEDED(callResult) && value) {
        *value = fromComVariant(result);
    }
    VariantClear(&result);
    return SUCCEEDED(callResult);
#else
    Q_UNUSED(name)
    Q_UNUSED(value)
    return false;
#endif
}

bool AscomDeviceClient::writeProperty(const QString& name, const QVariant& value,
                                      QString* error)
{
    if (!impl_->ensureDispatch(error)) {
        return false;
    }
#ifdef Q_OS_WIN
    VARIANT argument;
    if (!toComVariant(value, &argument, error)) {
        VariantClear(&argument);
        return false;
    }
    const auto wideName = name.toStdWString();
    const HRESULT callResult = invokeMember(impl_->dispatch, wideName.c_str(),
                                            DISPATCH_PROPERTYPUT, &argument, 1,
                                            nullptr, error, true);
    VariantClear(&argument);
    return SUCCEEDED(callResult);
#else
    Q_UNUSED(name)
    Q_UNUSED(value)
    return false;
#endif
}

bool AscomDeviceClient::invokeMethod(const QString& name,
                                     const QVariantList& arguments,
                                     QVariant* result, QString* error)
{
    if (!impl_->ensureDispatch(error)) {
        return false;
    }
#ifdef Q_OS_WIN
    std::vector<VARIANT> comArguments(arguments.size());
    bool converted = true;
    for (qsizetype index = 0; index < arguments.size(); ++index) {
        converted = toComVariant(arguments.at(arguments.size() - index - 1),
                                 &comArguments[static_cast<std::size_t>(index)], error);
        if (!converted) {
            break;
        }
    }
    if (!converted) {
        for (auto& argument : comArguments) {
            VariantClear(&argument);
        }
        return false;
    }
    VARIANT comResult;
    VariantInit(&comResult);
    const auto wideName = name.toStdWString();
    const HRESULT callResult = invokeMember(
        impl_->dispatch, wideName.c_str(), DISPATCH_METHOD,
        comArguments.empty() ? nullptr : comArguments.data(),
        static_cast<UINT>(comArguments.size()), result ? &comResult : nullptr, error);
    if (SUCCEEDED(callResult) && result) {
        *result = fromComVariant(comResult);
    }
    VariantClear(&comResult);
    for (auto& argument : comArguments) {
        VariantClear(&argument);
    }
    return SUCCEEDED(callResult);
#else
    Q_UNUSED(name)
    Q_UNUSED(arguments)
    Q_UNUSED(result)
    return false;
#endif
}

bool AscomDeviceClient::readAxisRates(int axis, QVector<AscomAxisRate>* rates,
                                      QString* error)
{
    if (rates) rates->clear();
    if (!impl_->ensureDispatch(error)) return false;
#ifdef Q_OS_WIN
    VARIANT axisArgument;
    VariantInit(&axisArgument);
    axisArgument.vt = VT_I4;
    axisArgument.lVal = axis;
    VARIANT collectionValue;
    VariantInit(&collectionValue);
    QString propertyError;
    HRESULT callResult = invokeMember(
        impl_->dispatch, L"AxisRates", DISPATCH_PROPERTYGET, &axisArgument, 1,
        &collectionValue, &propertyError);
    if (FAILED(callResult)) {
        VariantClear(&collectionValue);
        VariantInit(&collectionValue);
        QString methodError;
        callResult = invokeMember(
            impl_->dispatch, L"AxisRates", DISPATCH_METHOD, &axisArgument, 1,
            &collectionValue, &methodError);
        if (FAILED(callResult) && error)
            *error = propertyError + QStringLiteral("；") + methodError;
    }
    if (FAILED(callResult)) {
        VariantClear(&collectionValue);
        return false;
    }

    IDispatch* collection = retainedDispatch(collectionValue);
    VariantClear(&collectionValue);
    if (!collection) {
        if (error) *error = QObject::tr("ASCOM AxisRates 未返回速率集合");
        return false;
    }
    QVariant countValue;
    if (!readDispatchProperty(collection, L"Count", &countValue, error)) {
        collection->Release();
        return false;
    }
    const int count = std::clamp(countValue.toInt(), 0, 128);
    QVector<AscomAxisRate> discovered;
    discovered.reserve(count);
    for (int index = 1; index <= count; ++index) {
        VARIANT itemIndex;
        VariantInit(&itemIndex);
        itemIndex.vt = VT_I4;
        itemIndex.lVal = index;
        VARIANT itemValue;
        VariantInit(&itemValue);
        QString itemError;
        HRESULT itemResult = invokeMember(
            collection, L"Item", DISPATCH_PROPERTYGET, &itemIndex, 1,
            &itemValue, &itemError);
        if (FAILED(itemResult)) {
            VariantClear(&itemValue);
            VariantInit(&itemValue);
            itemResult = invokeMember(
                collection, L"Item", DISPATCH_METHOD, &itemIndex, 1,
                &itemValue, &itemError);
        }
        if (FAILED(itemResult)) {
            VariantClear(&itemValue);
            continue;
        }
        IDispatch* item = retainedDispatch(itemValue);
        VariantClear(&itemValue);
        if (!item) continue;
        QVariant minimum;
        QVariant maximum;
        const bool valid = readDispatchProperty(
                               item, L"Minimum", &minimum, &itemError) &&
                           readDispatchProperty(
                               item, L"Maximum", &maximum, &itemError);
        item->Release();
        if (!valid) continue;
        const double low = minimum.toDouble();
        const double high = maximum.toDouble();
        if (std::isfinite(low) && std::isfinite(high) && high >= low && high > 0.0)
            discovered.push_back({std::max(0.0, low), high});
    }
    collection->Release();
    if (discovered.isEmpty()) {
        if (error) *error = QObject::tr("赤道仪没有公布可用的轴移动速率");
        return false;
    }
    if (rates) *rates = std::move(discovered);
    return true;
#else
    Q_UNUSED(axis)
    if (error) *error = QObject::tr("ASCOM 仅可在 Windows 上使用");
    return false;
#endif
}

QString AscomDeviceClient::progId() const
{
    return impl_->progId;
}

} // namespace planetcapture::ui
