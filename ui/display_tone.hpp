#pragma once
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointF>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace planetcapture::ui {
struct DisplayTone {
    bool stfEnabled{};
    double shadows{}, midtones{0.5}, highlights{1.0};
    bool curvesEnabled{};
    std::array<std::vector<QPointF>, 4> channels = [] {
        std::array<std::vector<QPointF>, 4> result;
        for (auto& points : result) points = {{0, 0}, {1, 1}};
        return result;
    }();
    [[nodiscard]] bool identity() const noexcept { return !stfEnabled && !curvesEnabled; }
};
inline QJsonObject toneToJson(const DisplayTone& tone) {
    QJsonArray channels;
    for (const auto& points : tone.channels) {
        QJsonArray channel;
        for (const auto& p : points) channel.append(QJsonArray{static_cast<int>(std::lround(p.x()*255)), static_cast<int>(std::lround(p.y()*255))});
        channels.append(channel);
    }
    return {{"stfEnabled", tone.stfEnabled}, {"stf", QJsonArray{tone.shadows, tone.midtones, tone.highlights}},
            {"enabled", tone.curvesEnabled}, {"channels", channels}};
}
inline bool toneFromJson(const QJsonObject& object, DisplayTone* result) {
    DisplayTone tone;
    if ((!object.value("stfEnabled").isUndefined() && !object.value("stfEnabled").isBool()) ||
        (!object.value("enabled").isUndefined() && !object.value("enabled").isBool())) return false;
    tone.stfEnabled = object.value("stfEnabled").toBool();
    tone.curvesEnabled = object.value("enabled").toBool();
    if (object.contains("stf")) {
        const auto stf = object.value("stf").toArray();
        if (stf.size() != 3) return false;
        for (auto value : stf) if (!value.isDouble() || !std::isfinite(value.toDouble())) return false;
        tone.shadows = stf[0].toDouble(); tone.midtones = stf[1].toDouble(); tone.highlights = stf[2].toDouble();
        if (tone.shadows < 0 || tone.highlights > 1 || tone.highlights-tone.shadows < .001 ||
            tone.midtones < .0001 || tone.midtones > .9999) return false;
    }
    if (object.contains("channels")) {
        const auto channels = object.value("channels").toArray();
        if (channels.size() != 4) return false;
        for (int c = 0; c < 4; ++c) {
            const auto points = channels[c].toArray();
            if (points.size() < 2 || points.size() > 16) return false;
            tone.channels[c].clear(); int last = -1;
            for (auto value : points) {
                const auto p = value.toArray();
                if (p.size() != 2 || !p[0].isDouble() || !p[1].isDouble()) return false;
                const double x=p[0].toDouble(), y=p[1].toDouble();
                if (!std::isfinite(x) || !std::isfinite(y) || x!=std::floor(x) || y!=std::floor(y) ||
                    x <= last || x > 255 || y < 0 || y > 255) return false;
                last=static_cast<int>(x); tone.channels[c].emplace_back(x/255.,y/255.);
            }
            if (tone.channels[c].front().x()!=0 || tone.channels[c].back().x()!=1) return false;
        }
    }
    *result = std::move(tone); return true;
}
inline QByteArray toneKey(const DisplayTone& tone) {
    return QJsonDocument(toneToJson(tone)).toJson(QJsonDocument::Compact).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}
inline double toneCurveValue(const std::vector<QPointF>& points, double x) {
    if (points.size() < 2) return x;
    const auto count = points.size();
    std::vector<double> slopes(count-1), tangent(count);
    for (std::size_t i=0;i+1<count;++i) slopes[i]=(points[i+1].y()-points[i].y())/(points[i+1].x()-points[i].x());
    tangent.front()=slopes.front(); tangent.back()=slopes.back();
    for (std::size_t i=1;i+1<count;++i) {
        if (slopes[i-1]*slopes[i] <= 0) tangent[i]=0;
        else {
            const double a=points[i].x()-points[i-1].x(), b=points[i+1].x()-points[i].x();
            tangent[i]=3*(a+b)/((a+2*b)/slopes[i-1]+(2*a+b)/slopes[i]);
        }
    }
    auto upper=std::upper_bound(points.begin(),points.end(),x,[](double v,const QPointF& p){return v<p.x();});
    const auto i=std::min(count-2, upper==points.begin()?std::size_t{0}:static_cast<std::size_t>(upper-points.begin()-1));
    const double h=points[i+1].x()-points[i].x(), t=std::clamp((x-points[i].x())/h,0.,1.);
    return std::clamp((2*t*t*t-3*t*t+1)*points[i].y()+(t*t*t-2*t*t+t)*h*tangent[i]+
                      (-2*t*t*t+3*t*t)*points[i+1].y()+(t*t*t-t*t)*h*tangent[i+1],0.,1.);
}
inline std::array<std::array<uchar,256>,3> toneLookup(const DisplayTone& tone) {
    std::array<std::array<uchar,256>,3> lut{};
    for (int v=0;v<256;++v) {
        double x=v/255.;
        if (tone.stfEnabled) {
            x=std::clamp((x-tone.shadows)/std::max(.001,tone.highlights-tone.shadows),0.,1.);
            if (x>0 && x<1) x=(tone.midtones-1)*x/((2*tone.midtones-1)*x-tone.midtones);
        }
        if (tone.curvesEnabled) x=toneCurveValue(tone.channels[0],x);
        for (int c=0;c<3;++c) lut[c][v]=static_cast<uchar>(std::lround(255*(tone.curvesEnabled?toneCurveValue(tone.channels[c+1],x):x)));
    }
    return lut;
}
inline QImage applyDisplayTone(const QImage& source, const DisplayTone& tone) {
    if (tone.identity() || source.isNull()) return source;
    auto output=source.convertToFormat(QImage::Format_RGB32);
    const auto lut=toneLookup(tone);
    for (int y=0;y<output.height();++y) {
        auto* row=reinterpret_cast<QRgb*>(output.scanLine(y));
        for (int x=0;x<output.width();++x) row[x]=qRgb(lut[0][qRed(row[x])],lut[1][qGreen(row[x])],lut[2][qBlue(row[x])]);
    }
    return output;
}
}
