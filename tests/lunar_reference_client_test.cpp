#include "lunar_reference_client.hpp"
#include "lunar_reference_registration.hpp"
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <QTimer>
#include <QTimeZone>
#include <cstdio>
#include <stdexcept>
using namespace planetcapture::ui;
namespace {
void require(bool condition,const char* text){if(!condition)throw std::runtime_error(text);}
void wait(bool& done){QElapsedTimer timer;timer.start();while(!done && timer.elapsed()<4000)QCoreApplication::processEvents(QEventLoop::AllEvents,20);require(done,"asynchronous fallback did not complete");}
const QDateTime Observation(QDate(2026,10,27),QTime(15,0),QTimeZone::UTC);
const QUrl Series("https://svs.gsfc.nasa.gov/vis/a000000/a005500/a005587/");
QByteArray png(){QImage image(256,256,QImage::Format_RGB32);image.fill(QColor(90,110,130));QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"PNG");return bytes;}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{
        if(app.arguments().contains("--online-backup")) {
            QTemporaryDir cache;QNetworkAccessManager network;bool done=false;QString error,source;QImage image;
            LunarReferenceClient client(cache.path(),nullptr,[&](const QUrl& url,int timeout,qsizetype limit,LunarReferenceClient::Reply completion) {
                if(url.path().contains("/api/")) { QTimer::singleShot(0,&app,[completion]{completion({{},QStringLiteral("forced primary outage for online fallback test"),503});});return; }
                QNetworkRequest request(url);request.setTransferTimeout(timeout);
                auto* reply=network.get(request);QTimer::singleShot(timeout,reply,[reply]{if(reply->isRunning())reply->abort();});
                QObject::connect(reply,&QNetworkReply::downloadProgress,reply,[reply,limit](qint64 received,qint64 total){if(received>limit||total>limit)reply->abort();});
                QObject::connect(reply,&QNetworkReply::finished,reply,[reply,completion]{LunarDownload data{reply->readAll(),{},reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()};if(reply->error()!=QNetworkReply::NoError)data.error=reply->errorString();reply->deleteLater();completion(data);});
            });
            client.onFinished=[&](const QJsonObject& value,const QImage& frame,const QString& channel){require(validLunarMetadata(value,Observation),"online fallback time mismatch");image=frame;source=channel;done=true;};
            client.onError=[&](const QString& reason){error=reason;done=true;};client.request(Observation);
            QElapsedTimer timer;timer.start();while(!done&&timer.elapsed()<50000)QCoreApplication::processEvents(QEventLoop::AllEvents,20);
            require(done&&error.isEmpty()&&!image.isNull(),qPrintable(error.isEmpty()?QStringLiteral("online annual fallback failed"):error));
            std::printf("PASS online forced-primary-outage annual backup; reference %dx%d; %s\n",image.width(),image.height(),source.toUtf8().constData());return 0;
        }
        QFile annual(":/data/mooninfo_2026.json");require(annual.open(QIODevice::ReadOnly),"bundled annual backup missing");
        const auto annualBytes=annual.readAll();const auto record=lunarAnnualRecord(annualBytes,Observation,Series);
        require(validLunarMetadata(record,Observation),"hourly NASA metadata normalization");
        require(std::abs(record["subearth_lat"].toDouble()+6.548)<.001 && record["phase"].toDouble()==96.92,"actual NASA record changed / wrong hour or hemisphere");
        require(record["image"].toObject()["url"].toString().contains("moon.7192.jpg"),"annual frame index off by one");
        require(lunarAnnualRecord(annualBytes,Observation.addYears(1),Series).isEmpty(),"wrong-year annual data accepted");
        require(lunarAnnualRecord(annualBytes,Observation,QUrl("https://evil.example/vis/")).isEmpty(),"annual asset host widened");
        for(int mode=0;mode<5;++mode){
            QTemporaryDir root;bool done=false,metadata=false;int requests=0;QString source,error;QImage image;
            LunarReferenceClient client(root.path(),nullptr,[&](const QUrl& url,int,qsizetype,LunarReferenceClient::Reply reply){
                ++requests;LunarDownload response;
                if(url.path().contains("/api/"))response=mode==0?LunarDownload{QJsonDocument(record).toJson(),{},200}:mode==4?LunarDownload{"not json",{},200}:LunarDownload{"not json",QStringLiteral("simulated primary timeout"),503};
                else if(mode==1 && url.path().endsWith(".tif"))response={"broken TIFF",{},200};
                else if(mode>=2)response={{},QStringLiteral("simulated image failure"),503};
                else response={png(),{},200};
                QTimer::singleShot(0,&app,[reply,response]{reply(response);});
            });
            if(mode==2){QImage cache(256,256,QImage::Format_RGB32);cache.fill(Qt::gray);cache.save(QDir(root.path()).filePath("dialamoon-surface-v1-2026-10-27T15-00.png"));}
            client.onMetadata=[&](const QJsonObject& value,const QString&){metadata=validLunarMetadata(value,Observation);};
            client.onFinished=[&](const QJsonObject&,const QImage& value,const QString& channel){image=value;source=channel;done=true;};
            client.onError=[&](const QString& reason){error=reason;done=true;};
            client.request(Observation);wait(done);
            require(metadata,"ephemeris lost when API or image download failed");
            if(mode==0)require(!image.isNull()&&source.contains(QStringLiteral("主通道")),"primary pipeline failed");
            if(mode==1)require(!image.isNull()&&source.contains(QStringLiteral("内置备用"))&&source.contains(QStringLiteral("小图"))&&requests==3,"API to annual and bad TIFF to JPEG fallback");
            if(mode==2)require(!image.isNull()&&source.contains(QStringLiteral("缓存备用")),"same-hour image cache fallback");
            if(mode>=3)require(image.isNull()&&!error.isEmpty(),"missing all image channels must report failure");
        }
        {
            QTemporaryDir root;int completions=0;QString time;bool done=false;
            LunarReferenceClient client(root.path(),nullptr,[&](const QUrl& url,int,qsizetype,LunarReferenceClient::Reply reply){
                const auto response=url.path().contains("/api/")?LunarDownload{{},QStringLiteral("offline"),503}:LunarDownload{png(),{},200};
                QTimer::singleShot(0,&app,[reply,response]{reply(response);});
            });
            client.onFinished=[&](const QJsonObject& record,const QImage&,const QString&){++completions;time=record["time"].toString();done=true;};
            client.request(Observation);client.request(Observation.addSecs(3600));wait(done);
            require(completions==1&&time=="2026-10-27T16:00","stale request overwrote a newer observation time");
        }
        std::puts("PASS NASA primary, bundled annual ephemeris, correct southern libration, bad image fallback, exact-hour cache, errors and stale generations");return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}
}
