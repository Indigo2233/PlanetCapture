#pragma once
#include <QObject>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <functional>

namespace planetcapture::quickstart {
struct ProcessingJob {
    QString id, source, stage, target, objectKind, state{"pending"}, message, result, profileId;
    QJsonArray inputs; // Original file fingerprints; source is the containing date folder for batches.
    qint64 size{}, modified{};
    QJsonObject json() const;
    static ProcessingJob fromJson(const QJsonObject& object);
};
struct ScanResult {
    QVector<ProcessingJob> jobs;
    int sources{}, stacked{}, transitDone{};
    QString error;
};
bool saveJson(const QString& path, const QJsonObject& object, QString* error = nullptr);
QJsonObject readJson(const QString& path);
ScanResult scanCaptureRoot(const QString& root, const QString& transitSubfolder, const QStringList& solarNames);
QStringList parseCsvRow(const QString& line);
bool isProcessingJobComplete(const QString& root, const ProcessingJob& job);
bool processingInputsValid(const QString& root, const ProcessingJob& job);
bool recordProcessingProfile(const QString& stage, const QString& name, const QString& source,
    const QString& library, QJsonObject* profile, QString* error);

class ProcessingRunner final : public QObject {
public:
    explicit ProcessingRunner(QObject* parent = nullptr);
    void run(const QString& root, const ProcessingJob& job, const QJsonObject& settings);
    bool running() const;
    void cancel();
    std::function<void(const QString&)> log;
    std::function<void(bool, const QString&, const QString&)> finished;
private:
    void complete(bool ok, const QString& message);
    QProcess* process_{};
    QTimer timer_;
    ProcessingJob job_;
    QString root_, work_, output_, summary_, failureReason_;
    QJsonArray activeInputs_;
    QStringList stagedLinks_;
    QString parameterHash_;
    bool cancelled_{}, completed_{true};
};
}
