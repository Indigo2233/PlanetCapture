#pragma once
#include <QObject>
#include <QDateTime>
#include <QImage>
#include <QJsonObject>
#include <QUrl>
#include <functional>

namespace planetcapture::ui {
struct LunarDownload { QByteArray bytes; QString error; int status{}; };
[[nodiscard]] QJsonObject lunarAnnualRecord(const QByteArray& bytes, const QDateTime& utc, const QUrl& series);
[[nodiscard]] bool validLunarMetadata(const QJsonObject& object, const QDateTime& utc);
class LunarReferenceClient final : public QObject {
public:
    using Reply = std::function<void(LunarDownload)>;
    using Transport = std::function<void(const QUrl&,int,qsizetype,Reply)>;
    LunarReferenceClient(QString cacheDirectory, QObject* parent=nullptr, Transport transport={});
    void request(const QDateTime& utc);
    void cancel();
    std::function<void(const QJsonObject&,const QString&)> onMetadata;
    std::function<void(const QJsonObject&,const QImage&,const QString&)> onFinished;
    std::function<void(const QString&)> onError;
private:
    void get(const QUrl& url,int timeout,qsizetype limit,Reply done);
    void fallbackMetadata(const QString& reason);
    void acceptMetadata(const QJsonObject& object,const QString& source);
    void fetchImage(int index);
    QString cacheDirectory_, key_, source_, imageError_;
    QDateTime utc_;
    QJsonObject metadata_;
    quint64 generation_{};
    Transport transport_;
};
}
