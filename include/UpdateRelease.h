#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

namespace UpdateRelease {
inline constexpr auto LatestApi = "https://api.github.com/repos/deltaxrobot/Delta-X-Software/releases/latest";
inline constexpr qint64 MaximumArchiveBytes = 512 * 1024 * 1024;

struct Package {
    QString version;
    QUrl url;
    QByteArray sha256;
    qint64 bytes = 0;
};

enum class Status { Invalid, Current, Unavailable, Available };
Status inspect(const QByteArray& json, const QString& runningVersion, Package* package);
bool isTrustedDownload(const QUrl& url);
}
