#pragma once
#include <QJsonObject>
#include <QUrl>

namespace planetcapture::ui {
// Dial-A-Moon still publishes http image links even though the same NASA
// resources support TLS. Upgrade only this exact host; do not allow an
// arbitrary metadata URL, credentials, port or HTTPS downgrade.
inline QUrl nasaLunarImageUrl(const QJsonObject& metadata)
{
    auto url = QUrl(metadata.value("image_highres").toObject().value("url").toString());
    if (url.isEmpty()) url = QUrl(metadata.value("image").toObject().value("url").toString());
    if (url.isEmpty()) return {};
    if (url.isRelative()) url = QUrl("https://svs.gsfc.nasa.gov/").resolved(url);
    if (!url.isValid() || url.host().compare("svs.gsfc.nasa.gov", Qt::CaseInsensitive) != 0 ||
        (url.scheme() != "http" && url.scheme() != "https") ||
        !url.userInfo().isEmpty() || (url.port(-1) != -1 && url.port() != 443) ||
        !url.path().startsWith("/vis/")) return {};
    url.setScheme("https");
    auto path = url.path();
    path.replace("/fancy/comp.", "/plain/moon.");
    url.setPath(path);
    return url;
}
}
