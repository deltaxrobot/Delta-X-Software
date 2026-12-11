#pragma once

#include <QList>
#include <QString>

namespace UsbCameraDiscovery
{
struct Endpoint
{
    int index = -1;
    QString name;
    QString nativeId;
};

// Both Windows capture backends may expose the same USB interface under
// different media-category GUIDs. Keep the complete, port/instance-specific
// device interface stem for matching; never use it as an OS activation path.
inline QString identityKey(QString path)
{
#ifdef Q_OS_WIN
    path = path.trimmed().toLower();
    if (path.startsWith(QStringLiteral("@device:pnp:")))
        path.remove(0, 12);
    const int category = path.indexOf(QStringLiteral("#{"));
    if (category > 0 && path.contains(QStringLiteral("usb#vid_")))
        path.truncate(category);
#endif
    return path;
}

inline bool sameIdentity(const QString& a, const QString& b)
{
    return !a.isEmpty() && !b.isEmpty() && identityKey(a) == identityKey(b);
}

inline bool matchesSaved(const QString& saved, int index, const QString& nativeId)
{
    if (saved.startsWith(QStringLiteral("webcam:")))
        return sameIdentity(saved.mid(7), nativeId);
    return nativeId.isEmpty() && saved == QStringLiteral("webcam-index:%1").arg(index);
}

// The order is specific to the supplied OpenCV backend.
QList<Endpoint> enumerate(int backend);
}
