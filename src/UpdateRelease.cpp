#include "UpdateRelease.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QVersionNumber>

namespace UpdateRelease {
bool isTrustedDownload(const QUrl& url)
{
    return url.isValid() && url.scheme() == "https" && url.port(443) == 443 &&
           url.userInfo().isEmpty() && url.fragment().isEmpty() &&
           (url.host() == "github.com" || url.host() == "release-assets.githubusercontent.com" ||
            url.host() == "objects.githubusercontent.com");
}

Status inspect(const QByteArray& json, const QString& runningVersion, Package* package)
{
    *package = {};
    const auto release = QJsonDocument::fromJson(json).object();
    const auto tag = release.value("tag_name").toString();
    static const QRegularExpression versionPattern(
        QStringLiteral(R"(\A(?:0|[1-9][0-9]{0,5})\.(?:0|[1-9][0-9]{0,5})\.(?:0|[1-9][0-9]{0,5})\z)"));
    if (!tag.startsWith('v') || !versionPattern.match(tag.mid(1)).hasMatch() ||
        !versionPattern.match(runningVersion).hasMatch() ||
        release.value("draft") != false || release.value("prerelease") != false ||
        !release.value("assets").isArray())
        return Status::Invalid;
    const QString version = tag.mid(1);
    if (QVersionNumber::fromString(version) <= QVersionNumber::fromString(runningVersion))
        return Status::Current;

    const QString name = QStringLiteral("DeltaRobotSoftware-%1-windows-x64.zip").arg(version);
    const QString expected = QStringLiteral(
        "https://github.com/deltaxrobot/Delta-X-Software/releases/download/%1/%2").arg(tag, name);
    static const QRegularExpression digestPattern(QStringLiteral(R"(\Asha256:([a-fA-F0-9]{64})\z)"));
    bool found = false;
    for (const auto& value : release.value("assets").toArray()) {
        const auto asset = value.toObject();
        if (asset.value("name").toString() != name)
            continue;
        if (found) return Status::Invalid;
        found = true;
        const auto digest = digestPattern.match(asset.value("digest").toString());
        const auto size = asset.value("size").toDouble();
        if (!digest.hasMatch() || size < 1 || size > MaximumArchiveBytes || size != qint64(size) ||
            asset.value("state").toString() != "uploaded" ||
            asset.value("browser_download_url") != expected)
            return Status::Unavailable;
        *package = {version, QUrl(expected), digest.captured(1).toLower().toLatin1(), qint64(size)};
    }
    return found ? Status::Available : Status::Unavailable;
}
}
