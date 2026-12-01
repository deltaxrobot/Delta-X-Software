#pragma once

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace CliProtocol {
constexpr int MaxMessageBytes = 4 * 1024 * 1024;
inline QString serverName()
{
    if (QStandardPaths::isTestModeEnabled())
        return QStringLiteral("deltax-cli-test-%1").arg(QCoreApplication::applicationPid());
    const auto user = QCryptographicHash::hash(QDir::homePath().toUtf8(),
                                              QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("deltax-cli-v1-") + QString::fromLatin1(user);
}
inline QByteArray encode(const QJsonObject& message)
{
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}
}
