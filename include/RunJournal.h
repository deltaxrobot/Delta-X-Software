#pragma once
#include <QJsonObject>
#include <QString>
namespace RunJournal
{
QString path(const QString& scope);
bool append(const QString& scope, const QString& event, const QJsonObject& fields = {});
} // namespace RunJournal
