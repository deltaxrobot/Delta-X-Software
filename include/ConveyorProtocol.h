#pragma once

#include <QString>

namespace ConveyorProtocol {
// Indices are saved in each project's ConveyorType and ConveyorMode settings.
enum Profile { Desktop, XConveyor, Hub, Custom };
enum UiMode { Local, Velocity, Position, Outputs };

inline bool hasModeQuery(int profile)
{
    return profile == XConveyor;
}

inline int firmwareMode(int profile, int uiMode)
{
    return profile == Desktop ? (uiMode == Local ? 0 : 1) : Outputs - uiMode;
}

inline QString encoderCommand(int channel, const QString& command)
{
    const auto words = command.simplified().toUpper().split(' ');
    const QString code = words.value(0);
    const QString option = words.value(1);
    if (channel == 0) {
        if (code == "M422") return QStringLiteral("M317");
        if (code == "M423") return QStringLiteral("M317 R");
        if (code == "M421" && option.contains(':'))
            return QStringLiteral("M317 T") + option.section(':', 1);
    } else {
        if (code == "M422" || (code == "M317" && option.isEmpty()))
            return QStringLiteral("M422 C%1").arg(channel);
        if (code == "M423" || (code == "M317" && option == "R"))
            return QStringLiteral("M423 C%1").arg(channel);
        if (code == "M317" && option.startsWith('T'))
            return QStringLiteral("M421 C%1:%2").arg(channel).arg(option.mid(1));
        if (code == "M421" && option.contains(':'))
            return QStringLiteral("M421 C%1:%2").arg(channel).arg(option.section(':', 1));
    }
    return command;
}
}
