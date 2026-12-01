#pragma once
#include "preview_access_security.hpp"
#include <QJsonObject>

namespace planetcapture::ui {
// RFC 7515 / 7638: canonical RSA JWK, RS256 signature and PKCS#10 CSR.
// Private keys never leave this computer; requests carry signatures and public CSR only.
QSslKey previewGenerateRsaKey(QString* error);
QJsonObject previewRsaJwk(const QSslKey& key, QString* error);
QByteArray previewRsaSign(const QSslKey& key, const QByteArray& data, QString* error);
bool previewRsaVerify(const QSslKey& key, const QByteArray& data, const QByteArray& signature);
QByteArray previewCertificateRequest(const QSslKey& key, const QString& host, QString* error);
QByteArray previewBase64Url(const QByteArray& data);
QByteArray previewJwkThumbprint(const QJsonObject& jwk);
} // namespace planetcapture::ui
