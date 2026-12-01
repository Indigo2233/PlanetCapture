#include "lunar_reference_client.hpp"
#include "lunar_reference_metadata.hpp"
#include "lunar_reference_registration.hpp"
#include "planetcapture/core/logging.hpp"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>
#include <QTimeZone>
#include <cmath>

namespace planetcapture::ui {
namespace {
const QUrl Series2026("https://svs.gsfc.nasa.gov/vis/a000000/a005500/a005587/");
QByteArray readFile(const QString& path) { QFile file(path); return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{}; }
void saveFile(const QString& path,const QByteArray& bytes) { QSaveFile file(path);if(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size())file.commit(); }
QString timeKey(const QDateTime& utc) { return utc.toUTC().toString("yyyy-MM-ddTHH:mm"); }
}
bool validLunarMetadata(const QJsonObject& object,const QDateTime& utc) {
    if(object.value("time").toString()!=timeKey(utc))return false;
    for(const auto* key:{"phase","age","diameter","subearth_lon","subearth_lat","posangle"})
        if(!object.value(key).isDouble()||!std::isfinite(object.value(key).toDouble()))return false;
    return object["phase"].toDouble()>=0 && object["phase"].toDouble()<=100 &&
        object["age"].toDouble()>=0 && object["age"].toDouble()<32 &&
        object["diameter"].toDouble()>1500 && object["diameter"].toDouble()<2300 &&
        std::abs(object["subearth_lon"].toDouble())<=180 && std::abs(object["subearth_lat"].toDouble())<=90;
}
QJsonObject lunarAnnualRecord(const QByteArray& bytes,const QDateTime& observation,const QUrl& series) {
    const auto utc=observation.toUTC();const auto document=QJsonDocument::fromJson(bytes);
    if(!document.isArray() || !series.isValid() || series.scheme()!="https" || series.host()!="svs.gsfc.nasa.gov" ||
       !series.userInfo().isEmpty() || series.port(-1)!=-1 || !series.path().startsWith("/vis/"))return {};
    const QDateTime start(QDate(utc.date().year(),1,1),QTime(0,0),QTimeZone::UTC);
    const qint64 frame=start.secsTo(utc)/3600;const auto array=document.array();
    if(frame<0 || frame>=array.size())return {};
    const auto row=array[static_cast<qsizetype>(frame)].toObject();
    if(row["time"].toString()!=QLocale::c().toString(utc,"dd MMM yyyy HH:mm 'UT'"))return {};
    QJsonObject result=row;result["time"]=timeKey(utc);
    result["subearth_lon"]=row["subearth"].toObject()["lon"];result["subearth_lat"]=row["subearth"].toObject()["lat"];
    const auto number=QString::number(frame+1).rightJustified(4,'0');
    result["image_highres"]=QJsonObject{{"url",series.resolved(QUrl("frames/5760x3240_16x9_30p/plain/moon."+number+".tif")).toString()}};
    result["image"]=QJsonObject{{"url",series.resolved(QUrl("frames/730x730_1x1_30p/moon."+number+".jpg")).toString()}};
    return validLunarMetadata(result,utc)?result:QJsonObject{};
}
LunarReferenceClient::LunarReferenceClient(QString cacheDirectory,QObject* parent,Transport transport)
    :QObject(parent),cacheDirectory_(std::move(cacheDirectory)),transport_(std::move(transport)) {
    QDir().mkpath(cacheDirectory_);
    if(!transport_) {
        auto* manager=new QNetworkAccessManager(this);
        transport_=[manager](const QUrl& url,int timeout,qsizetype limit,Reply done){
            QNetworkRequest request(url);request.setTransferTimeout(timeout);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
            request.setRawHeader("User-Agent","PlanetCapture lunar-reference");
            auto* reply=manager->get(request);
            QTimer::singleShot(timeout,reply,[reply]{if(reply->isRunning())reply->abort();});
            QObject::connect(reply,&QNetworkReply::downloadProgress,reply,[reply,limit](qint64 received,qint64 total){if(received>limit || total>limit)reply->abort();});
            QObject::connect(reply,&QNetworkReply::finished,reply,[reply,limit,done=std::move(done)]{
                LunarDownload result{reply->readAll(),{},reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()};
                if(reply->error()!=QNetworkReply::NoError)result.error=reply->errorString();
                else if(result.bytes.size()>limit)result.error=QStringLiteral("响应超过大小限制");
                reply->deleteLater();done(std::move(result));
            });
        };
    }
}
void LunarReferenceClient::get(const QUrl& url,int timeout,qsizetype limit,Reply done) {
    const auto generation=generation_;QPointer<LunarReferenceClient> guard(this);
    transport_(url,timeout,limit,[guard,generation,done=std::move(done)](LunarDownload result){
        if(guard && guard->generation_==generation) {
            if(result.error.isEmpty() && (result.status<200 || result.status>=300))
                result.error=QStringLiteral("HTTP %1").arg(result.status);
            done(std::move(result));
        }
    });
}
void LunarReferenceClient::cancel(){++generation_;}
void LunarReferenceClient::request(const QDateTime& utc) {
    ++generation_;utc_=utc.toUTC();key_=timeKey(utc_);metadata_={};imageError_.clear();
    get(QUrl("https://svs.gsfc.nasa.gov/api/dialamoon/"+key_),8000,4*1024*1024,[this](LunarDownload response){
        const auto json=QJsonDocument::fromJson(response.bytes);const auto object=json.object();
        if(!response.error.isEmpty() || !json.isObject() || !validLunarMetadata(object,utc_) || nasaLunarImageUrl(object).isEmpty()) {
            fallbackMetadata(response.error.isEmpty()?QStringLiteral("HTTP %1 / 元数据无效").arg(response.status):response.error);return;
        }
        acceptMetadata(object,QStringLiteral("NASA Dial-A-Moon 主通道"));
    });
}
void LunarReferenceClient::fallbackMetadata(const QString& reason) {
    Logger::instance().write(LogLevel::Warning,"lunar.reference",QString("primary failed time=%1 error=%2; trying annual/cache backup").arg(key_,reason).toStdString());
    QString safeKey=key_;safeKey.replace(':','-');
    const auto cached=QJsonDocument::fromJson(readFile(QDir(cacheDirectory_).filePath("ephemeris-"+safeKey+".json"))).object();
    if(validLunarMetadata(cached,utc_) && !nasaLunarImageUrl(cached).isEmpty()) { acceptMetadata(cached,QStringLiteral("同一时刻星历缓存备用"));return; }
    const int year=utc_.date().year();
    QUrl series=year==2026?Series2026:QUrl(QString::fromUtf8(readFile(QDir(cacheDirectory_).filePath(QString("series-%1.txt").arg(year)))));
    auto annual=lunarAnnualRecord(readFile(QDir(cacheDirectory_).filePath(QString("mooninfo_%1.json").arg(year))),utc_,series);
    if(!annual.isEmpty()){acceptMetadata(annual,QStringLiteral("NASA 年度逐小时缓存备用"));return;}
    if(year==2026) {
        annual=lunarAnnualRecord(readFile(":/data/mooninfo_2026.json"),utc_,series);
        if(!annual.isEmpty()){acceptMetadata(annual,QStringLiteral("NASA 年度逐小时内置备用"));return;}
    }
    if(series.scheme()=="https" && series.host()=="svs.gsfc.nasa.gov" && series.path().startsWith("/vis/") && series.userInfo().isEmpty() && series.port(-1)==-1) {
        get(series.resolved(QUrl(QString("mooninfo_%1.json").arg(year))),12000,4*1024*1024,[this,series,year,reason](LunarDownload data){
            const auto record=lunarAnnualRecord(data.bytes,utc_,series);
            if(data.error.isEmpty()&&!record.isEmpty()){saveFile(QDir(cacheDirectory_).filePath(QString("mooninfo_%1.json").arg(year)),data.bytes);acceptMetadata(record,QStringLiteral("NASA 年度静态文件备用"));}
            else if(onError)onError(QStringLiteral("主通道失败：%1；该年份年度备用数据暂不可用。").arg(reason));
        });return;
    }
    if(onError)onError(QStringLiteral("主通道失败：%1；该年份尚无已缓存的年度备用数据。").arg(reason));
}
void LunarReferenceClient::acceptMetadata(const QJsonObject& object,const QString& source) {
    metadata_=object;source_=source;
    QString safeKey=key_;safeKey.replace(':','-');saveFile(QDir(cacheDirectory_).filePath("ephemeris-"+safeKey+".json"),QJsonDocument(object).toJson(QJsonDocument::Compact));
    const auto imageUrl=nasaLunarImageUrl(object);QString path=imageUrl.path();const int frames=path.indexOf("/frames/");
    if(frames>0) {
        const QUrl series("https://svs.gsfc.nasa.gov"+path.left(frames+1));const int year=utc_.date().year();
        saveFile(QDir(cacheDirectory_).filePath(QString("series-%1.txt").arg(year)),series.toEncoded());
        // Cache the full year after the first successful primary request for
        // years beyond the bundled dataset. Future API outages then work offline.
        if(year!=2026 && !QFile::exists(QDir(cacheDirectory_).filePath(QString("mooninfo_%1.json").arg(year))))
            get(series.resolved(QUrl(QString("mooninfo_%1.json").arg(year))),12000,4*1024*1024,[this,year,series](LunarDownload data){
                if(data.error.isEmpty()&&!lunarAnnualRecord(data.bytes,utc_,series).isEmpty())saveFile(QDir(cacheDirectory_).filePath(QString("mooninfo_%1.json").arg(year)),data.bytes);
            });
    }
    if(onMetadata)onMetadata(metadata_,source_);
    fetchImage(0);
}
void LunarReferenceClient::fetchImage(int index) {
    if(index>=2) {
        QString safeKey=key_;safeKey.replace(':','-');const QImage cache(QDir(cacheDirectory_).filePath("dialamoon-surface-v1-"+safeKey+".png"));
        if(!cache.isNull() && cache.width()>=128) { if(onFinished)onFinished(metadata_,cache,source_+QStringLiteral(" / 同一时刻影像缓存备用")); }
        else if(onError)onError(QStringLiteral("%1 已取得月相与秤动；高清与小图备用均失败：%2；保留原参考图。").arg(source_,imageError_));
        return;
    }
    QJsonObject imageMetadata=metadata_;
    if(index==1)imageMetadata.remove("image_highres");
    const auto url=nasaLunarImageUrl(imageMetadata);
    if(url.isEmpty()){imageError_=QStringLiteral("影像地址无效");fetchImage(index+1);return;}
    get(url,index==0?25000:12000,24*1024*1024,[this,index,url](LunarDownload response){
        const auto image=response.error.isEmpty()?decodeLunarReferenceImage(response.bytes):QImage{};
        if(image.isNull()||image.width()<128||image.height()<128) {
            imageError_=response.error.isEmpty()?QStringLiteral("HTTP %1 / 影像解码失败").arg(response.status):response.error;
            Logger::instance().write(LogLevel::Warning,"lunar.reference",QString("image fallback time=%1 source=%2 bytes=%3 error=%4").arg(key_,url.toString()).arg(response.bytes.size()).arg(imageError_).toStdString());
            fetchImage(index+1);return;
        }
        Logger::instance().write(LogLevel::Info,"lunar.reference",QString("loaded time=%1 source=%2 image=%3 size=%4x%5").arg(key_,source_,url.toString()).arg(image.width()).arg(image.height()).toStdString());
        if(onFinished)onFinished(metadata_,image,source_+(index==0?QStringLiteral(" / 高清影像"):QStringLiteral(" / 小图影像备用")));
    });
}
}
