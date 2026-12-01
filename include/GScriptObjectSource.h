#pragma once
#include <QString>
#include <QRegularExpression>

// A camera's quint64 UID and a legacy tracking integer UID are separate domains.
// Unified script calls carry an explicit source, and operate on a result prefix.
namespace GScriptObjectSource {
struct Source {
    enum Backend { Camera, Tracking } backend = Camera;
    QString id, canonical;
};
inline bool parse(const QString& text, Source& out)
{
    const auto value = text.trimmed();
    const auto camera = QRegularExpression("^camera:([A-Za-z0-9_.-]+)$").match(value);
    if (camera.hasMatch()) { out = {Source::Camera, camera.captured(1), value}; return true; }
    const auto tracking = QRegularExpression("^tracking:(0|[1-9][0-9]{0,2})$").match(value);
    if (tracking.hasMatch()) { out = {Source::Tracking, tracking.captured(1), value}; return true; }
    return false;
}
}
