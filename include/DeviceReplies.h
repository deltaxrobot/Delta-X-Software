#pragma once

#include <QRegularExpression>
#include <QStringList>
#include <QtGlobal>

namespace DeviceReplies {
inline bool isRobotInfoQuery(const QString& device, const QString& command)
{
    static const QRegularExpression robot(QStringLiteral("^robot\\d+$"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression query(
        QStringLiteral("^(POSITION|POSITIONOFFSET|ANGLE|G93|M114|ISDELTA|ROBOTMODEL|FIRMWAREVERSION)$"),
        QRegularExpression::CaseInsensitiveOption);
    return robot.match(device.trimmed()).hasMatch() && query.match(command.trimmed()).hasMatch();
}

inline bool number(const QString& text, float* value = nullptr)
{
    bool ok = false;
    const float parsed = text.trimmed().toFloat(&ok);
    if (!ok || !qIsFinite(parsed))
        return false;
    if (value)
        *value = parsed;
    return true;
}

inline bool position(const QString& text)
{
    const auto axes = text.split(',');
    if (axes.size() < 3 || axes.size() > 6)
        return false;
    for (const auto& axis : axes)
        if (!number(axis))
            return false;
    return true;
}

inline bool encoder(const QString& text, float* position = nullptr, int* channel = nullptr)
{
    static const QRegularExpression pattern(QStringLiteral("^P(?:(\\d*):)?(.+)$"));
    const auto match = pattern.match(text.trimmed());
    if (!match.hasMatch() || !number(match.captured(2), position))
        return false;
    if (channel) {
        bool ok = false;
        const int oneBased = match.captured(1).toInt(&ok);
        if (!ok || oneBased < 0)
            return false;
        // P0 is the built-in encoder; P1..Pn are Conveyor Hub channels.
        *channel = oneBased - 1;
    }
    return true;
}
}
