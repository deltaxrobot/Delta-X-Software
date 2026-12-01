#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QVariant>

namespace CellPackage
{
struct Contents
{
    QString name, sourceScope;
    QHash<QString, QVariant> variables;
    QJsonArray cameras, programs;
    QJsonObject automation;
    QMap<QString, QByteArray> assets;
};
// No device connection, program execution or variable mutation occurs during read.
bool save(const QString& path, const QString& scope, const QString& name,
          const QJsonArray& programs, const QJsonObject& automation, QString* error);
bool read(const QString& path, Contents* result, QString* error);
// The caller supplies a fresh scope and asset folder. Failed installs roll back files.
bool install(const Contents& contents, const QString& scope, const QString& assetDirectory,
             QString* error);
} // namespace CellPackage
