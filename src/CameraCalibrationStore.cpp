#include "CameraCalibrationStore.h"
#include "VariableManager.h"
#include <QJsonDocument>

namespace CameraCalibration {
bool saveToVariables(const QString& projectName, const QString& variableName, const Profile& profile)
{
    const auto json = toJson(profile);
    Profile checked;
    if (json.isEmpty() || !fromJson(json, checked)) return false;
    VariableManager::instance().updateVarScoped(projectName, variableName,
        QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact)));
    return true;
}
bool loadFromVariables(const QString& projectName, const QString& variableName,
                       Profile& profile, QString* errorMessage)
{
    const auto stored = VariableManager::instance().getVarScoped(projectName, variableName);
    if (!stored.isValid() || stored.toString().trimmed().isEmpty()) {
        if (errorMessage) *errorMessage = "No intrinsic camera profile is stored";
        return false;
    }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(stored.toString().toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        if (errorMessage) *errorMessage = "Intrinsic camera profile JSON is invalid";
        return false;
    }
    return fromJson(document.object(), profile, errorMessage);
}
}
