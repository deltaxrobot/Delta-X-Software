#pragma once
#include "CameraCalibration.h"

// Workspace adapter; calibration math/codec never depends on project storage.
namespace CameraCalibration {
bool saveToVariables(const QString& projectName, const QString& variableName, const Profile& profile);
bool loadFromVariables(const QString& projectName, const QString& variableName,
                       Profile& profile, QString* errorMessage = nullptr);
}
