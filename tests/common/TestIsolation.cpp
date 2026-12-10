#include "TestIsolation.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QString>

namespace {

// Before main(): nothing has resolved a standard path yet. This also covers
// suites that never create a QCoreApplication.
[[maybe_unused]] const bool testModeBeforeMain = [] {
    QStandardPaths::setTestModeEnabled(true);
    return true;
}();

void isolateUserData()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QString::fromLatin1(DeltaXTests::kOrganization));
    QCoreApplication::setApplicationName(
        QFileInfo(QCoreApplication::applicationFilePath()).completeBaseName());

    const QString configRoot =
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configRoot);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                       configRoot + QStringLiteral("/system"));
}

}  // namespace

Q_COREAPP_STARTUP_FUNCTION(isolateUserData)
