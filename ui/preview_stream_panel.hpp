#pragma once
#include "preview_export.hpp"
#include "preview_access_security.hpp"
#include "preview_login_guard.hpp"
#include <QElapsedTimer>
#include <QThreadPool>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QWidget>
#include <functional>
class QTcpServer; class QTcpSocket; class QSpinBox; class QLabel; class QPushButton; class QTimer;
class QCheckBox; class QComboBox; class QGroupBox; class QLineEdit;
namespace planetcapture::ui {
class PreviewAcmeClient;
class PreviewStreamPanel final:public QWidget {
public:
    explicit PreviewStreamPanel(QWidget* parent=nullptr);
    ~PreviewStreamPanel() override;
    void setFrameProvider(std::function<QImage(const PreviewExportOptions&)> provider);
    bool start(quint16 port=0); void stop();
    [[nodiscard]] quint16 port() const;
    [[nodiscard]] PreviewExportOptions exportOptions() const;
    bool setAccessPassword(const QString& password, QString* error = nullptr);
    bool exportCertificate(const QString& path, QString* error = nullptr);
private:
    void accept(); void produceFrame();
    void handleRequest(QTcpSocket* socket, const QByteArray& method, const QByteArray& path,
                       const QHash<QByteArray, QByteArray>& headers, const QByteArray& body);
    void serveRoute(QTcpSocket* socket, const QByteArray& path, const QByteArray& session = {});
    [[nodiscard]] QString viewingUrl() const;
    [[nodiscard]] PreviewExportOptions clientOptions(const QTcpSocket* socket) const;
    [[nodiscard]] QString clientVariant(const QTcpSocket* socket) const;
    bool saveVerifier(const PreviewPasswordVerifier& verifier);
    QByteArray authenticatedSession(QTcpSocket* socket, const QHash<QByteArray, QByteArray>& headers);
    void lockConnectionControls(bool locked);
    void refreshAddresses(); void updateStatus(); void invalidateFrame();
    void requestCertificate(bool staging, bool automatic = false);
    void maintainCertificate();
    void showCertificateStatus();
    QTcpServer* server_{}; QTimer* timer_{}; QSpinBox* port_{}; QSpinBox* fps_{}; QLabel* status_{}; QPushButton* toggle_{};
    QList<QPointer<QTcpSocket>> clients_; QHash<QString, QByteArray> frames_; bool encoding_{};
    qsizetype nextVariant_{};
    quint64 generation_{};
    QCheckBox* lan_{}; QComboBox* address_{}; QComboBox* resolution_{}; QComboBox* view_{};
    QGroupBox* overlays_{}; QLabel* dimensions_{};
    std::array<QCheckBox*, static_cast<std::size_t>(PreviewExportLayer::Count)> layers_{};
    QSize lastFrameSize_;
    QCheckBox* publicAccess_{}; QLineEdit* publicHost_{}; QLineEdit* password_{};
    QCheckBox* requirePassword_{}; QSpinBox* publicPort_{};
    QPushButton* savePassword_{}; QPushButton* generatePassword_{}; QLabel* certificateStatus_{};
    PreviewPasswordVerifier verifier_; PreviewTlsIdentity identity_;
    QComboBox* certificateMode_{};
    QSpinBox* validationPort_{};
    QCheckBox* certificateTerms_{}; QCheckBox* certificateRenew_{};
    QPushButton* requestCertificate_{}; QPushButton* testCertificate_{}; QPushButton* cancelCertificate_{};
    QLabel* certificateMapping_{}; QLabel* certificateJobStatus_{};
    PreviewAcmeClient* acme_{}; QTimer* certificateTimer_{};
    bool publicListening_{};
    bool passwordRequired_{};
    quint64 authGeneration_{};
    // Password KDF work must never queue behind long-running image jobs.
    QThreadPool passwordPool_;
    QThreadPool imagePool_;
    QElapsedTimer loginClock_;
    PreviewLoginGuard loginGuard_;
    struct Session { QString peer; qint64 expiresAt{}; };
    QHash<QByteArray, Session> sessions_;
    QList<QPointer<QTcpSocket>> connections_;
    std::function<QImage(const PreviewExportOptions&)> provider_;
};
}
