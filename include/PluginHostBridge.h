#ifndef PLUGINHOSTBRIDGE_H
#define PLUGINHOSTBRIDGE_H

#include "ObjectInfo.h"
#include "PluginHostServices.h"
#include "VisionDetections.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

class CellSupervisor;
class DeviceCommandBroker;
class QSettings;
class TrackingManager;

// Plugin system options stored in the application settings.
struct PluginSystemSettings
{
    QSet<QString> disabledIds;
    QSet<QString> enabledIds;
    // Plugin id -> granted permissions, both trimmed and in lower case.
    QHash<QString, QSet<QString>> grantedPermissions;
    // Where plugins are looked for, the bundled folder first.
    QStringList searchDirectories;

    // The folder bundled with the application, searched first.
    static QString builtInDirectory(const QString& applicationDirectory);

    // userPluginDirectory is searched only when the user plugin folder is
    // enabled in the settings.
    static PluginSystemSettings read(QSettings& settings,
                                     const QString& applicationDirectory,
                                     const QString& userPluginDirectory);
};

// Connects the plugin API to the application: project variables, the device
// command broker, tracking, G-Script workers, health, telemetry and the cell
// supervisor. Plugins call these from their own threads.
namespace PluginHostBridge
{
struct Dependencies
{
    QString project;
    DeviceCommandBroker* broker = nullptr;
    TrackingManager* tracking = nullptr;
    CellSupervisor* supervisor = nullptr;

    std::function<QVariantList(QString*)> gscriptWorkers;
    std::function<QVariantList(const QString&, QString*)> validateGScript;
    std::function<bool(int, const QString&, QString*)> loadGScript;
    std::function<bool(int, const QString&, QString*)> runGScript;
    std::function<bool(int, QString*)> stopGScript;
};

PluginHostServices services(const Dependencies& dependencies);

// Reads a detection frame sent by a plugin. The frame needs a frame id,
// coordinate space "conveyor" and numeric x and y on every object.
bool toDetections(const QVariantMap& frame, VisionDetections* detections,
                  QString* error);

// A tracked object as a plugin sees it.
QVariantMap toVariant(const ObjectInfo& object);
} // namespace PluginHostBridge

#endif // PLUGINHOSTBRIDGE_H
