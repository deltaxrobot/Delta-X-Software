#pragma once

#include <QString>

// Where the application keeps the files it creates while it runs.
//
// On macOS the application folder is inside a signed .app bundle. Writing
// there breaks the code signature that Gatekeeper and the camera permission
// rely on, so these files go to the per-user application data folder instead.
// Other platforms keep them beside the executable, as before.
namespace AppStoragePaths {

// Testable core: the folder for files the application creates.
QString writableRoot(const QString& applicationDirectory, const QString& appDataDirectory,
                     bool bundleIsImmutable);

// Copies legacyPath to targetPath once: only when the target does not exist
// and the legacy file does. The legacy file is left in place.
bool migrateLegacyFile(const QString& legacyPath, const QString& targetPath);

// Operator settings (customUI.ini). Moves an older file from the application
// folder the first time it resolves to a different folder.
QString operatorSettingsFile(const QString& applicationDirectory,
                             const QString& appDataDirectory, bool bundleIsImmutable);

// The same paths for the running process.
bool bundleIsImmutable();
QString writableRoot();
QString operatorSettingsFile();
QString gcodeDirectory();
QString imageDirectory();
// Relative to the working directory on platforms with a writable application
// folder, as before; absolute on macOS.
QString logFile();

} // namespace AppStoragePaths
