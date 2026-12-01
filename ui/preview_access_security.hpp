#pragma once
#include <QByteArray>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>

namespace planetcapture::ui {

// Select the bundled OpenSSL backend before the application creates TLS objects.
// Do not use the old Qt Schannel server backend (CVE-2025-6338).
bool initializePreviewTls();
QByteArray previewRandomBytes(int count);
bool previewConstantTimeEqual(const QByteArray& left, const QByteArray& right);

struct PreviewPasswordVerifier {
    static constexpr int Iterations = 600000;
    QByteArray salt;
    QByteArray digest;
    [[nodiscard]] bool valid() const;
    [[nodiscard]] bool verify(const QByteArray& password) const;
    static PreviewPasswordVerifier create(const QByteArray& password);
};

struct PreviewTlsIdentity {
    QSslCertificate certificate{};
    QSslKey privateKey{};
    QList<QSslCertificate> chain{};
    [[nodiscard]] bool valid() const;
    // Private keys are protected with Windows DPAPI, never shipped in a build
    // or saved as plaintext. Each host/user gets its own key and certificate.
    static PreviewTlsIdentity loadOrCreate(const QString& host, QString* error);
};

QString normalizedPreviewHost(const QString& text);
// Persist only DPAPI-protected private material; empty means protection failed.
QByteArray previewProtectSecret(const QByteArray& data);
QByteArray previewUnprotectSecret(const QByteArray& data);
} // namespace planetcapture::ui
