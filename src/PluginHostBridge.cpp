#include "PluginHostBridge.h"

#include "ActivityLog.h"
#include "CellSupervisor.h"
#include "DeviceCommandBroker.h"
#include "TrackingManager.h"
#include "VariableManager.h"

#include <QDateTime>
#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <QSettings>
#include <QThread>

QString PluginSystemSettings::builtInDirectory(const QString& applicationDirectory)
{
    return QDir(applicationDirectory).filePath(QStringLiteral("plugin"));
}

PluginSystemSettings PluginSystemSettings::read(QSettings& settings,
                                                const QString& applicationDirectory,
                                                const QString& userPluginDirectory)
{
    PluginSystemSettings result;
    for (const QString& id :
         settings.value(QStringLiteral("PluginSystem/DisabledPluginIds")).toStringList())
        result.disabledIds.insert(id);
    for (const QString& id :
         settings.value(QStringLiteral("PluginSystem/EnabledPluginIds")).toStringList())
        result.enabledIds.insert(id);

    settings.beginGroup(QStringLiteral("PluginSystem/GrantedPermissions"));
    for (const QString& pluginId : settings.childKeys()) {
        QSet<QString> permissions;
        for (const QString& permission : settings.value(pluginId).toStringList())
            permissions.insert(permission.trimmed().toLower());
        result.grantedPermissions.insert(pluginId.trimmed().toLower(), permissions);
    }
    settings.endGroup();

    const QDir applicationDir(applicationDirectory);
    result.searchDirectories.append(builtInDirectory(applicationDirectory));
#ifdef Q_OS_MACOS
    result.searchDirectories.append(
        applicationDir.filePath(QStringLiteral("../PlugIns/deltax")));
#endif
    if (settings.value(QStringLiteral("PluginSystem/EnableUserPluginDirectory"), false)
            .toBool())
        result.searchDirectories.append(userPluginDirectory);
    result.searchDirectories.append(
        settings.value(QStringLiteral("PluginSystem/AdditionalDirectories")).toStringList());
    return result;
}

namespace PluginHostBridge
{
namespace
{
Tracking* trackingAt(const QPointer<TrackingManager>& manager, int trackingId,
                     QString* error)
{
    if (!manager || trackingId < 0 || trackingId >= manager->Trackings.size()) {
        if (error)
            *error = QStringLiteral("trackingId is out of range");
        return nullptr;
    }
    return manager->Trackings.at(trackingId);
}

// Runs work on the thread that owns target and waits for it.
template <typename Work>
void runOn(QObject* target, Work work)
{
    if (QThread::currentThread() == target->thread())
        work();
    else
        QMetaObject::invokeMethod(target, work, Qt::BlockingQueuedConnection);
}

bool rejectInvalidKey(const QString& normalized, const QString& message, QString* error)
{
    if (!normalized.isEmpty())
        return false;
    if (error)
        *error = message;
    return true;
}
} // namespace

bool toDetections(const QVariantMap& frame, VisionDetections* detections, QString* error)
{
    VisionDetections result;
    result.frameId = frame.value(QStringLiteral("frameId")).toULongLong();
    result.requestId = frame.value(QStringLiteral("requestId")).toULongLong();
    result.trackingId = frame.value(QStringLiteral("trackingId"), 0).toInt();
    result.coordinateSpace = frame.value(QStringLiteral("coordinateSpace"),
                                         QStringLiteral("conveyor"))
                                 .toString()
                                 .trimmed()
                                 .toLower();
    if (!result.frameId || result.coordinateSpace != QStringLiteral("conveyor")) {
        if (error)
            *error = QStringLiteral(
                "frameId is required and coordinateSpace must be 'conveyor'");
        return false;
    }
    const QVariantList objects = frame.value(QStringLiteral("objects")).toList();
    for (const QVariant& value : objects) {
        const QVariantMap item = value.toMap();
        bool xOk = false;
        bool yOk = false;
        const float x = item.value(QStringLiteral("x")).toFloat(&xOk);
        const float y = item.value(QStringLiteral("y")).toFloat(&yOk);
        if (!xOk || !yOk) {
            if (error)
                *error = QStringLiteral("every detection requires numeric x and y");
            return false;
        }
        result.objects.append(ObjectInfo(
            item.value(QStringLiteral("uid"), 0).toInt(),
            item.value(QStringLiteral("type"), 0).toInt(),
            QVector3D(x, y, item.value(QStringLiteral("z"), 0.0).toFloat()),
            item.value(QStringLiteral("width"), 0.0).toDouble(),
            item.value(QStringLiteral("height"), 0.0).toDouble(),
            item.value(QStringLiteral("angle"), 0.0).toDouble(), false, QVector3D(),
            QString(), 0,
            qBound(0.0, item.value(QStringLiteral("confidence"), 1.0).toDouble(), 1.0),
            item.value(QStringLiteral("label")).toString(),
            item.value(QStringLiteral("externalId")).toString()));
    }
    if (detections)
        *detections = result;
    return true;
}

QVariantMap toVariant(const ObjectInfo& object)
{
    return QVariantMap{
        {QStringLiteral("uid"), object.uid},
        {QStringLiteral("type"), object.type},
        {QStringLiteral("x"), object.center.x()},
        {QStringLiteral("y"), object.center.y()},
        {QStringLiteral("z"), object.center.z()},
        {QStringLiteral("width"), object.width},
        {QStringLiteral("height"), object.height},
        {QStringLiteral("angle"), object.angle},
        {QStringLiteral("confidence"), object.confidence},
        {QStringLiteral("label"), object.label},
        {QStringLiteral("confirmed"), object.confirmed},
        {QStringLiteral("claimOwner"), object.claimOwner},
    };
}

PluginHostServices services(const Dependencies& dependencies)
{
    const QString project = dependencies.project;
    const QPointer<DeviceCommandBroker> broker = dependencies.broker;
    const QPointer<TrackingManager> trackingManager = dependencies.tracking;
    const QPointer<CellSupervisor> supervisor = dependencies.supervisor;

    PluginHostServices services;
    services.projectScope = project;
    services.readVariable = [project](const QString& key, const QVariant& fallback) {
        return VariableManager::instance().getVarScoped(project, key, fallback);
    };
    services.writeVariable = [project](const QString& key, const QVariant& value,
                                       bool persistent, QString* error) {
        const QString normalized = VariableManager::normalizeKey(key);
        if (rejectInvalidKey(normalized, QStringLiteral("variable key is invalid"), error))
            return false;
        VariableManager::instance().updateVarScoped(
            project, normalized, value,
            persistent ? VariableManager::Persistence::Persistent
                       : VariableManager::Persistence::Runtime);
        if (persistent)
            VariableManager::instance().scheduleSave();
        return true;
    };
    services.removeVariable = [project](const QString& key, QString* error) {
        const QString normalized = VariableManager::normalizeKey(key);
        if (rejectInvalidKey(normalized, QStringLiteral("variable key is invalid"), error))
            return false;
        VariableManager::instance().removeVarScoped(project, normalized);
        return true;
    };

    services.submitDeviceCommand = [broker](const QString& owner, const QString& deviceId,
                                            const QString& command, bool waitForResponse,
                                            int timeoutMs, QString* error) {
        quint64 requestId = 0;
        if (broker) {
            DeviceCommandBroker* target = broker;
            runOn(target, [target, &requestId, owner, deviceId, command, waitForResponse,
                           timeoutMs]() {
                requestId = target->Submit(owner, deviceId, command,
                                           DeviceCommandBroker::Origin::Plugin,
                                           waitForResponse, timeoutMs);
            });
        }
        if (!requestId && error)
            *error = QStringLiteral("device command was rejected by the control plane");
        return requestId;
    };
    services.completeDeviceCommand = [broker](const QString& deviceId,
                                              const QString& response, QString* error) {
        if (deviceId.trimmed().isEmpty()) {
            if (error)
                *error = QStringLiteral("device id is required");
            return false;
        }
        if (broker) {
            DeviceCommandBroker* target = broker;
            QMetaObject::invokeMethod(
                target,
                [target, deviceId, response]() {
                    target->HandleDeviceResponse(deviceId, response);
                },
                Qt::QueuedConnection);
        }
        return true;
    };
    services.registerDevice = [broker](const QString& deviceId) {
        if (!broker)
            return;
        DeviceCommandBroker* target = broker;
        QMetaObject::invokeMethod(
            target, [target, deviceId]() { target->RegisterDevice(deviceId); },
            Qt::QueuedConnection);
    };

    services.submitDetections = [trackingManager](const QVariantMap& frame,
                                                  QString* error) {
        const int trackingId = frame.value(QStringLiteral("trackingId"), 0).toInt();
        if (!trackingAt(trackingManager, trackingId, error))
            return false;
        VisionDetections detections;
        if (!toDetections(frame, &detections, error))
            return false;
        QMetaObject::invokeMethod(trackingManager.data(), "SubmitDetections",
                                  Qt::QueuedConnection,
                                  Q_ARG(VisionDetections, detections));
        return true;
    };
    services.trackingSnapshot = [trackingManager](int trackingId, QString* error) {
        QVariantList result;
        Tracking* tracking = trackingAt(trackingManager, trackingId, error);
        if (!tracking)
            return result;
        QVector<ObjectInfo> snapshot;
        runOn(tracking, [tracking, &snapshot]() {
            snapshot = tracking->getTrackedObjectsCopy();
        });
        for (const ObjectInfo& object : snapshot)
            result.append(toVariant(object));
        return result;
    };
    services.claimObject = [trackingManager](int trackingId, const QVariantMap& request,
                                             QString* error) {
        QVariantMap result;
        Tracking* tracking = trackingAt(trackingManager, trackingId, error);
        if (!tracking)
            return result;
        const QString owner = request.value(QStringLiteral("owner")).toString().trimmed();
        if (owner.isEmpty()) {
            if (error)
                *error = QStringLiteral("claim owner is required");
            return result;
        }
        runOn(tracking, [tracking, request, owner, &result]() {
            result = tracking->ClaimObject(
                owner, request.value(QStringLiteral("minX"), -1.0e9).toFloat(),
                request.value(QStringLiteral("maxX"), 1.0e9).toFloat(),
                request.value(QStringLiteral("minY"), -1.0e9).toFloat(),
                request.value(QStringLiteral("maxY"), 1.0e9).toFloat(),
                request.value(QStringLiteral("type"), -1).toInt(),
                request.value(QStringLiteral("leaseMs"), 30000).toInt());
        });
        return result;
    };
    services.releaseObject = [trackingManager](int trackingId, int uid,
                                               const QString& owner, QString* error) {
        Tracking* tracking = trackingAt(trackingManager, trackingId, error);
        if (!tracking)
            return false;
        bool result = false;
        runOn(tracking, [tracking, uid, owner, &result]() {
            result = tracking->ReleaseObject(uid, owner);
        });
        return result;
    };
    services.completeObject = [trackingManager](int trackingId, int uid,
                                                const QString& owner, QString* error) {
        Tracking* tracking = trackingAt(trackingManager, trackingId, error);
        if (!tracking)
            return false;
        bool result = false;
        runOn(tracking, [tracking, uid, owner, &result]() {
            result = tracking->CompleteObject(uid, owner);
        });
        return result;
    };

    services.gscriptWorkers = dependencies.gscriptWorkers;
    services.validateGScript = dependencies.validateGScript;
    services.loadGScript = dependencies.loadGScript;
    services.runGScript = dependencies.runGScript;
    services.stopGScript = dependencies.stopGScript;

    services.reportHealth = [project](const QString& pluginId, const QString& state,
                                      const QString& message, const QVariantMap& details,
                                      QString*) {
        VariableManager::instance().updateBatchScoped(
            project,
            {{QStringLiteral("PluginSystem.%1.Health.State").arg(pluginId), state},
             {QStringLiteral("PluginSystem.%1.Health.Message").arg(pluginId), message},
             {QStringLiteral("PluginSystem.%1.Health.Details").arg(pluginId), details},
             {QStringLiteral("PluginSystem.%1.Health.UpdatedAt").arg(pluginId),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}},
            VariableManager::Persistence::Runtime);
        return true;
    };
    services.publishTelemetry = [project](const QString& pluginId, const QString& metric,
                                          const QVariant& value,
                                          const QVariantMap& attributes, QString* error) {
        const QString normalized = VariableManager::normalizeKey(metric);
        if (rejectInvalidKey(normalized, QStringLiteral("telemetry metric is invalid"),
                             error))
            return false;
        VariableManager::instance().updateBatchScoped(
            project,
            {{QStringLiteral("PluginSystem.%1.Telemetry.%2.Value").arg(pluginId, normalized),
              value},
             {QStringLiteral("PluginSystem.%1.Telemetry.%2.Attributes")
                  .arg(pluginId, normalized),
              attributes}},
            VariableManager::Persistence::Runtime);
        return true;
    };
    services.requestControlledStop = [supervisor](const QString& reason, QString* error) {
        if (!supervisor) {
            if (error)
                *error = QStringLiteral("cell supervisor is unavailable");
            return false;
        }
        CellSupervisor* target = supervisor;
        QMetaObject::invokeMethod(
            target, [target, reason]() { target->ReportFault(reason); },
            Qt::QueuedConnection);
        return true;
    };
    services.log = [project](const QString& pluginId, const QString& level,
                             const QString& message) {
        ActivityEntry entry{QStringLiteral("Plugin [%1] %2: %3")
                                .arg(pluginId, level.trimmed().toUpper(), message),
                            project};
        entry.error = level.compare(QStringLiteral("error"), Qt::CaseInsensitive) == 0;
        recordActivity(entry);
    };
    return services;
}

} // namespace PluginHostBridge
