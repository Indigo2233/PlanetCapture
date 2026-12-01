#include "preview_access_security.hpp"
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QLibrary>
#include <QDateTime>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QSslSocket>
#include <QUrl>
#include <algorithm>
#include <cstring>
#include <vector>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#endif

namespace planetcapture::ui {
bool initializePreviewTls() {
    return QSslSocket::activeBackend() == "openssl" || QSslSocket::setActiveBackend("openssl");
}
QByteArray previewRandomBytes(int count) {
    QByteArray result(count, Qt::Uninitialized);
    for (int i = 0; i < count; i += 4) {
        const auto value = QRandomGenerator::system()->generate();
        std::memcpy(result.data() + i, &value, std::min(4, count - i));
    }
    return result;
}
bool previewConstantTimeEqual(const QByteArray& left, const QByteArray& right) {
    if (left.size() != right.size()) return false;
    unsigned difference = 0;
    for (qsizetype i = 0; i < left.size(); ++i)
        difference |= static_cast<unsigned char>(left[i]) ^ static_cast<unsigned char>(right[i]);
    return difference == 0;
}
namespace {
QByteArray passwordDigest(const QByteArray& password, const QByteArray& salt) {
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr,
                                   BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0) return {};
    QByteArray result(32, Qt::Uninitialized);
    const auto status = BCryptDeriveKeyPBKDF2(algorithm,
        reinterpret_cast<PUCHAR>(const_cast<char*>(password.constData())), static_cast<ULONG>(password.size()),
        reinterpret_cast<PUCHAR>(const_cast<char*>(salt.constData())), static_cast<ULONG>(salt.size()),
        PreviewPasswordVerifier::Iterations, reinterpret_cast<PUCHAR>(result.data()), 32, 0);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) return {};
    return result;
#else
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, password, salt,
        PreviewPasswordVerifier::Iterations, 32);
#endif
}
#ifdef _WIN32
QByteArray protectKey(const QByteArray& data, bool encrypt) {
    DATA_BLOB input{static_cast<DWORD>(data.size()), reinterpret_cast<BYTE*>(const_cast<char*>(data.constData()))};
    DATA_BLOB output{};
    const bool okay = encrypt
        ? CryptProtectData(&input, L"PlanetCapture preview TLS key", nullptr, nullptr, nullptr,
                           CRYPTPROTECT_UI_FORBIDDEN, &output)
        : CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                             CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!okay) return {};
    QByteArray result(reinterpret_cast<const char*>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}
QByteArray encodeObject(LPCSTR type, const void* object) {
    DWORD size{};
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, type, object,
                             0, nullptr, nullptr, &size)) return {};
    QByteArray result(static_cast<int>(size), Qt::Uninitialized);
    if (!CryptEncodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, type, object,
                             0, nullptr, result.data(), &size)) return {};
    result.resize(size);
    return result;
}
template<class Function>
Function cryptoFunction(QLibrary& library, const char* name) {
    const auto symbol = library.resolve(name);
    if (!symbol) throw std::runtime_error(name);
    return reinterpret_cast<Function>(symbol);
}
PreviewTlsIdentity createIdentity(const QString& host, QString* error) {
    try {
        QLibrary library(QCoreApplication::applicationDirPath() + "/libcrypto-3-x64.dll");
        if (!library.load()) { if (error) *error = library.errorString(); return {}; }
        const auto ctxNew = cryptoFunction<void*(*)(int, void*)>(library, "EVP_PKEY_CTX_new_id");
        const auto keygenInit = cryptoFunction<int(*)(void*)>(library, "EVP_PKEY_keygen_init");
        const auto bits = cryptoFunction<int(*)(void*, int)>(library, "EVP_PKEY_CTX_set_rsa_keygen_bits");
        const auto keygen = cryptoFunction<int(*)(void*, void**)>(library, "EVP_PKEY_keygen");
        const auto ctxFree = cryptoFunction<void(*)(void*)>(library, "EVP_PKEY_CTX_free");
        const auto keyFree = cryptoFunction<void(*)(void*)>(library, "EVP_PKEY_free");
        const auto certNew = cryptoFunction<void*(*)()>(library, "X509_new");
        const auto certFree = cryptoFunction<void(*)(void*)>(library, "X509_free");
        struct Resources {
            void* context{}; void* key{}; void* certificate{};
            void(*freeContext)(void*); void(*freeKey)(void*); void(*freeCertificate)(void*);
            ~Resources(){ if(certificate)freeCertificate(certificate);if(key)freeKey(key);if(context)freeContext(context); }
        } owned{ctxNew(6, nullptr), nullptr, nullptr, ctxFree, keyFree, certFree}; // EVP_PKEY_RSA
        if (!owned.context || keygenInit(owned.context) <= 0 || bits(owned.context, 2048) <= 0 ||
            keygen(owned.context, &owned.key) <= 0 || !(owned.certificate = certNew())) throw std::runtime_error("RSA key generation");
        const auto version = cryptoFunction<int(*)(void*, long)>(library, "X509_set_version");
        const auto serial = cryptoFunction<void*(*)(void*)>(library, "X509_get_serialNumber");
        const auto integerSet = cryptoFunction<int(*)(void*, long)>(library, "ASN1_INTEGER_set");
        const auto before = cryptoFunction<void*(*)(void*)>(library, "X509_getm_notBefore");
        const auto after = cryptoFunction<void*(*)(void*)>(library, "X509_getm_notAfter");
        const auto adjust = cryptoFunction<void*(*)(void*, long)>(library, "X509_gmtime_adj");
        const auto subject = cryptoFunction<void*(*)(void*)>(library, "X509_get_subject_name");
        const auto addName = cryptoFunction<int(*)(void*, const char*, int, const unsigned char*, int, int, int)>(library, "X509_NAME_add_entry_by_txt");
        const auto issuer = cryptoFunction<int(*)(void*, const void*)>(library, "X509_set_issuer_name");
        const auto pubkey = cryptoFunction<int(*)(void*, void*)>(library, "X509_set_pubkey");
        auto* certificate = owned.certificate;
        const QByteArray serialBytes = previewRandomBytes(4); unsigned serialValue{};
        std::memcpy(&serialValue, serialBytes.constData(), 4);
        if (version(certificate, 2) != 1 || integerSet(serial(certificate), static_cast<long>((serialValue & 0x7fffffff) | 1)) != 1 ||
            !adjust(before(certificate), -300) || !adjust(after(certificate), 365 * 24 * 60 * 60) ||
            addName(subject(certificate), "CN", 12, reinterpret_cast<const unsigned char*>("PlanetCapture Preview"), -1, -1, 0) != 1 ||
            issuer(certificate, subject(certificate)) != 1 || pubkey(certificate, owned.key) != 1) throw std::runtime_error("X509 identity");
        const auto extension = cryptoFunction<void*(*)(void*, void*, int, const char*)>(library, "X509V3_EXT_conf_nid");
        const auto addExtension = cryptoFunction<int(*)(void*, void*, int)>(library, "X509_add_ext");
        const auto freeExtension = cryptoFunction<void(*)(void*)>(library, "X509_EXTENSION_free");
        const auto add = [&](int nid, const QByteArray& text) {
            auto* value = extension(nullptr, nullptr, nid, text.constData());
            if (!value) throw std::runtime_error("X509 extension");
            const bool okay = addExtension(certificate, value, -1) == 1;
            freeExtension(value); if (!okay) throw std::runtime_error("X509 add extension");
        };
        QHostAddress address; QByteArray san = (address.setAddress(host) ? "IP:" : "DNS:") + host.toUtf8();
        san += ",DNS:localhost,IP:127.0.0.1";
        for (const auto& local : QNetworkInterface::allAddresses()) {
            if (local.protocol() != QAbstractSocket::IPv4Protocol || san.size() > 1024) continue;
            const auto ip = local.toIPv4Address();
            if ((ip >> 24) == 10 || (ip >> 20) == 0xac1 || (ip >> 16) == 0xc0a8) san += ",IP:" + local.toString().toUtf8();
        }
        add(85, san); // NID_subject_alt_name
        add(87, "critical,CA:FALSE"); // NID_basic_constraints: leaf only
        add(126, "serverAuth"); // NID_ext_key_usage
        const auto sha256 = cryptoFunction<const void*(*)()>(library, "EVP_sha256");
        const auto sign = cryptoFunction<int(*)(void*, void*, const void*)>(library, "X509_sign");
        if (sign(certificate, owned.key, sha256()) <= 0) throw std::runtime_error("X509 SHA256 signature");
        const auto encodeCert = cryptoFunction<int(*)(const void*, unsigned char**)>(library, "i2d_X509");
        const auto encodeKey = cryptoFunction<int(*)(const void*, unsigned char**)>(library, "i2d_PrivateKey");
        const auto encoded = [](auto function, const void* value) {
            const int length = function(value, nullptr);
            if (length <= 0 || length > 16384) throw std::runtime_error("X509 DER size");
            QByteArray bytes(length, Qt::Uninitialized);
            auto* output = reinterpret_cast<unsigned char*>(bytes.data());
            if (function(value, &output) != length) throw std::runtime_error("X509 DER encode");
            return bytes;
        };
        const auto certificateDer = encoded(encodeCert, certificate);
        auto keyDer = encoded(encodeKey, owned.key);
        PreviewTlsIdentity identity{QSslCertificate(certificateDer, QSsl::Der),
                                    QSslKey(keyDer, QSsl::Rsa, QSsl::Der, QSsl::PrivateKey)};
        SecureZeroMemory(keyDer.data(), keyDer.size());
        if (!identity.valid()) throw std::runtime_error("Qt TLS identity import");
        return identity;
    } catch (const std::exception& failure) {
        if (error) *error = QStringLiteral("HTTPS 证书生成失败（%1）；公网服务未启动。").arg(QString::fromLatin1(failure.what()));
        return {};
    }
}
#endif
} // namespace
QByteArray previewProtectSecret(const QByteArray& data) {
#ifdef _WIN32
    return protectKey(data, true);
#else
    Q_UNUSED(data); return {};
#endif
}
QByteArray previewUnprotectSecret(const QByteArray& data) {
#ifdef _WIN32
    return protectKey(data, false);
#else
    Q_UNUSED(data); return {};
#endif
}
bool PreviewPasswordVerifier::valid() const { return salt.size() == 32 && digest.size() == 32; }
bool PreviewPasswordVerifier::verify(const QByteArray& password) const {
    return valid() && previewConstantTimeEqual(passwordDigest(password, salt), digest);
}
PreviewPasswordVerifier PreviewPasswordVerifier::create(const QByteArray& password) {
    PreviewPasswordVerifier result; result.salt = previewRandomBytes(32);
    result.digest = passwordDigest(password, result.salt); return result;
}
QString normalizedPreviewHost(const QString& text) {
    const auto value = text.trimmed();
    QHostAddress address;
    if (address.setAddress(value) && address.protocol() == QAbstractSocket::IPv4Protocol)
        return address.toString();
    const auto dns = QString::fromLatin1(QUrl::toAce(value)).toLower();
    if (dns.isEmpty() || dns.size() > 253 || !QRegularExpression("^[a-z0-9.-]+$").match(dns).hasMatch()) return {};
    for (const auto& label : dns.split('.'))
        if (label.isEmpty() || label.size() > 63 || label.startsWith('-') || label.endsWith('-')) return {};
    return dns;
}
bool PreviewTlsIdentity::valid() const { return !certificate.isNull() && !privateKey.isNull(); }
PreviewTlsIdentity PreviewTlsIdentity::loadOrCreate(const QString& host, QString* error) {
    if (normalizedPreviewHost(host).isEmpty() || !initializePreviewTls()) {
        if (error) *error = QStringLiteral("公网 IP / 域名无效，或安全 TLS 后端不可用；拒绝启动公网服务。");
        return {};
    }
#ifdef _WIN32
    QSettings settings;
    if (settings.value("previewStream/tls/host").toString() == host) {
        auto keyDer = protectKey(settings.value("previewStream/tls/protectedKey").toByteArray(), false);
        PreviewTlsIdentity saved{QSslCertificate(settings.value("previewStream/tls/certificate").toByteArray(), QSsl::Der),
                                QSslKey(keyDer, QSsl::Rsa, QSsl::Der, QSsl::PrivateKey)};
        SecureZeroMemory(keyDer.data(), keyDer.size());
        if (saved.valid() && saved.certificate.expiryDate() > QDateTime::currentDateTimeUtc().addDays(14)) return saved;
    }
    auto identity = createIdentity(host, error);
    if (!identity.valid()) return {};
    auto keyDer = identity.privateKey.toDer();
    const auto encrypted = protectKey(keyDer, true);
    SecureZeroMemory(keyDer.data(), keyDer.size());
    if (encrypted.isEmpty()) { if (error) *error = QStringLiteral("无法保护 TLS 私钥；拒绝启动。"); return {}; }
    settings.setValue("previewStream/tls/host", host);
    settings.setValue("previewStream/tls/certificate", identity.certificate.toDer());
    settings.setValue("previewStream/tls/protectedKey", encrypted);
    settings.sync();
    if (settings.status() != QSettings::NoError) { if (error) *error = QStringLiteral("无法保存证书配置。"); return {}; }
    return identity;
#else
    if (error) *error = QStringLiteral("自动生成预览证书目前仅支持 Windows。");
    return {};
#endif
}
} // namespace planetcapture::ui
