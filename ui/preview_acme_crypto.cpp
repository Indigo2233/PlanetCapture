#include "preview_acme_crypto.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QLibrary>
#include <memory>
#include <stdexcept>

namespace planetcapture::ui {
QByteArray previewBase64Url(const QByteArray& data) {
    return data.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}
QByteArray previewJwkThumbprint(const QJsonObject& jwk) {
    // RFC 7638 requires these exact members in lexicographic order, no whitespace.
    const QByteArray canonical = "{\"e\":\"" + jwk["e"].toString().toLatin1() +
        "\",\"kty\":\"RSA\",\"n\":\"" + jwk["n"].toString().toLatin1() + "\"}";
    return previewBase64Url(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256));
}
namespace {
struct Crypto {
    QLibrary library{QCoreApplication::applicationDirPath() + "/libcrypto-3-x64.dll"};
    Crypto() { if (!library.load()) throw std::runtime_error("OpenSSL runtime unavailable"); }
    template<class F> F get(const char* name) {
        const auto symbol = library.resolve(name);
        if (!symbol) throw std::runtime_error(name);
        return reinterpret_cast<F>(symbol);
    }
    using Pointer = std::unique_ptr<void, void(*)(void*)>;
    Pointer key(const QSslKey& value) {
        auto der = value.toDer();
        const auto* position = reinterpret_cast<const unsigned char*>(der.constData());
        auto* decoded = value.type() == QSsl::PrivateKey
            ? get<void*(*)(void**, const unsigned char**, long)>("d2i_AutoPrivateKey")(nullptr, &position, static_cast<long>(der.size()))
            : get<void*(*)(void**, const unsigned char**, long)>("d2i_PUBKEY")(nullptr, &position, static_cast<long>(der.size()));
        der.fill(0);
        if (!decoded) throw std::runtime_error("RSA key decode");
        return Pointer(decoded, get<void(*)(void*)>("EVP_PKEY_free"));
    }
    QByteArray encode(const char* name, const void* value) {
        const auto function = get<int(*)(const void*, unsigned char**)>(name);
        const auto size = function(value, nullptr);
        if (size <= 0 || size > 16384) throw std::runtime_error("DER size");
        QByteArray result(size, Qt::Uninitialized);
        auto* out = reinterpret_cast<unsigned char*>(result.data());
        if (function(value, &out) != size) throw std::runtime_error("DER encoding");
        return result;
    }
};
void report(QString* error, const std::exception& failure) {
    if (error) *error = QStringLiteral("证书加密操作失败：%1").arg(QString::fromLatin1(failure.what()));
}
}
QSslKey previewGenerateRsaKey(QString* error) {
    try {
        Crypto c;
        Crypto::Pointer context(c.get<void*(*)(int, void*)>("EVP_PKEY_CTX_new_id")(6, nullptr), c.get<void(*)(void*)>("EVP_PKEY_CTX_free"));
        void* generated{};
        if (!context || c.get<int(*)(void*)>("EVP_PKEY_keygen_init")(context.get()) <= 0 ||
            c.get<int(*)(void*, int)>("EVP_PKEY_CTX_set_rsa_keygen_bits")(context.get(), 2048) <= 0 ||
            c.get<int(*)(void*, void**)>("EVP_PKEY_keygen")(context.get(), &generated) <= 0)
            throw std::runtime_error("RSA generation");
        Crypto::Pointer key(generated, c.get<void(*)(void*)>("EVP_PKEY_free"));
        auto der = c.encode("i2d_PrivateKey", key.get());
        QSslKey result(der, QSsl::Rsa, QSsl::Der, QSsl::PrivateKey); der.fill(0);
        if (result.isNull()) throw std::runtime_error("Qt RSA import");
        return result;
    } catch (const std::exception& e) { report(error, e); return {}; }
}
QJsonObject previewRsaJwk(const QSslKey& value, QString* error) {
    try {
        Crypto c; const auto key = c.key(value);
        const auto parameter = [&](const char* name) {
            void* number{};
            if (c.get<int(*)(const void*, const char*, void**)>("EVP_PKEY_get_bn_param")(key.get(), name, &number) != 1)
                throw std::runtime_error("RSA public parameter");
            Crypto::Pointer owned(number, c.get<void(*)(void*)>("BN_free"));
            const int bits = c.get<int(*)(const void*)>("BN_num_bits")(number);
            if (bits <= 0 || bits > 8192) throw std::runtime_error("RSA public size");
            QByteArray data((bits + 7) / 8, Qt::Uninitialized);
            if (c.get<int(*)(const void*, unsigned char*)>("BN_bn2bin")(number, reinterpret_cast<unsigned char*>(data.data())) != data.size())
                throw std::runtime_error("RSA public encoding");
            return QString::fromLatin1(previewBase64Url(data));
        };
        return {{"kty", "RSA"}, {"e", parameter("e")}, {"n", parameter("n")}};
    } catch (const std::exception& e) { report(error, e); return {}; }
}
QByteArray previewRsaSign(const QSslKey& value, const QByteArray& data, QString* error) {
    try {
        Crypto c; const auto key = c.key(value);
        Crypto::Pointer context(c.get<void*(*)()>("EVP_MD_CTX_new")(), c.get<void(*)(void*)>("EVP_MD_CTX_free"));
        const auto sha = c.get<const void*(*)()>("EVP_sha256")();
        if (!context || c.get<int(*)(void*, void**, const void*, void*, void*)>("EVP_DigestSignInit")(context.get(), nullptr, sha, nullptr, key.get()) != 1)
            throw std::runtime_error("RS256 init");
        const auto sign = c.get<int(*)(void*, unsigned char*, size_t*, const unsigned char*, size_t)>("EVP_DigestSign");
        size_t size{};
        const auto* input = reinterpret_cast<const unsigned char*>(data.constData());
        if (sign(context.get(), nullptr, &size, input, data.size()) != 1 || size > 1024) throw std::runtime_error("RS256 size");
        QByteArray result(static_cast<int>(size), Qt::Uninitialized);
        if (sign(context.get(), reinterpret_cast<unsigned char*>(result.data()), &size, input, data.size()) != 1)
            throw std::runtime_error("RS256 signature");
        result.resize(static_cast<int>(size)); return result;
    } catch (const std::exception& e) { report(error, e); return {}; }
}
bool previewRsaVerify(const QSslKey& value, const QByteArray& data, const QByteArray& signature) {
    try {
        Crypto c; const auto key = c.key(value);
        Crypto::Pointer context(c.get<void*(*)()>("EVP_MD_CTX_new")(), c.get<void(*)(void*)>("EVP_MD_CTX_free"));
        if (!context || c.get<int(*)(void*, void**, const void*, void*, void*)>("EVP_DigestVerifyInit")(context.get(), nullptr,
                c.get<const void*(*)()>("EVP_sha256")(), nullptr, key.get()) != 1) return false;
        return c.get<int(*)(void*, const unsigned char*, size_t, const unsigned char*, size_t)>("EVP_DigestVerify")(
            context.get(), reinterpret_cast<const unsigned char*>(signature.constData()), signature.size(),
            reinterpret_cast<const unsigned char*>(data.constData()), data.size()) == 1;
    } catch (...) { return false; }
}
QByteArray previewCertificateRequest(const QSslKey& value, const QString& host, QString* error) {
    if (normalizedPreviewHost(host) != host) return {};
    try {
        Crypto c; const auto key = c.key(value);
        Crypto::Pointer request(c.get<void*(*)()>("X509_REQ_new")(), c.get<void(*)(void*)>("X509_REQ_free"));
        if (!request || c.get<int(*)(void*, long)>("X509_REQ_set_version")(request.get(), 0) != 1 ||
            c.get<int(*)(void*, void*)>("X509_REQ_set_pubkey")(request.get(), key.get()) != 1) throw std::runtime_error("CSR init");
        QHostAddress ip;
        const auto san = (ip.setAddress(host) ? "IP:" : "DNS:") + host.toLatin1();
        Crypto::Pointer extension(c.get<void*(*)(void*, void*, int, const char*)>("X509V3_EXT_conf_nid")(
            nullptr, nullptr, 85, san.constData()), c.get<void(*)(void*)>("X509_EXTENSION_free"));
        Crypto::Pointer stack(c.get<void*(*)()>("OPENSSL_sk_new_null")(), c.get<void(*)(void*)>("OPENSSL_sk_free"));
        if (!extension || !stack || c.get<int(*)(void*, const void*)>("OPENSSL_sk_push")(stack.get(), extension.get()) <= 0 ||
            c.get<int(*)(void*, const void*)>("X509_REQ_add_extensions")(request.get(), stack.get()) != 1 ||
            c.get<int(*)(void*, void*, const void*)>("X509_REQ_sign")(request.get(), key.get(), c.get<const void*(*)()>("EVP_sha256")()) <= 0)
            throw std::runtime_error("CSR SAN / signature");
        return c.encode("i2d_X509_REQ", request.get());
    } catch (const std::exception& e) { report(error, e); return {}; }
}
} // namespace planetcapture::ui
