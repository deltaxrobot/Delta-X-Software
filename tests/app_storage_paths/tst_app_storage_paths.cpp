#include "AppStoragePaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {
bool writeFile(const QString& path, const QByteArray& contents)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
} // namespace

class AppStoragePathsTest : public QObject
{
    Q_OBJECT

private slots:
    void immutableBundleWritesToAppData()
    {
        QCOMPARE(AppStoragePaths::writableRoot("/Apps/X.app/Contents/MacOS", "/Users/u/Data", true),
                 QStringLiteral("/Users/u/Data"));
        QCOMPARE(AppStoragePaths::writableRoot("C:/Program/X", "C:/Users/u/Data", false),
                 QStringLiteral("C:/Program/X"));
    }

    void migrationCopiesOnceAndKeepsTheLegacyFile()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString legacy = root.filePath("app/customUI.ini");
        const QString target = root.filePath("data/nested/customUI.ini");
        QVERIFY(writeFile(legacy, "legacy"));

        QVERIFY(AppStoragePaths::migrateLegacyFile(legacy, target));
        QCOMPARE(readFile(target), QByteArray("legacy"));
        QVERIFY(QFileInfo::exists(legacy));

        QVERIFY(writeFile(target, "edited"));
        QVERIFY(!AppStoragePaths::migrateLegacyFile(legacy, target));
        QCOMPARE(readFile(target), QByteArray("edited"));
    }

    void migrationNeedsADistinctExistingLegacyFile()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString target = root.filePath("data/customUI.ini");
        QVERIFY(!AppStoragePaths::migrateLegacyFile(root.filePath("missing.ini"), target));
        QVERIFY(!QFileInfo::exists(target));

        const QString same = root.filePath("same.ini");
        QVERIFY(writeFile(same, "same"));
        QVERIFY(!AppStoragePaths::migrateLegacyFile(same, same));
    }

    void operatorSettingsMoveOutOfAnImmutableBundle()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString application = root.filePath("DeltaRobotSoftware.app/Contents/MacOS");
        const QString data = root.filePath("Application Support/DeltaRobotSoftware");
        QVERIFY(writeFile(QDir(application).filePath("customUI.ini"), "operator"));

        const QString path = AppStoragePaths::operatorSettingsFile(application, data, true);
        QCOMPARE(path, QDir(data).filePath("customUI.ini"));
        QCOMPARE(readFile(path), QByteArray("operator"));
    }

    void operatorSettingsStayBesideAWritableApplication()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString application = root.filePath("Delta X Software");
        const QString data = root.filePath("data");
        QVERIFY(writeFile(QDir(application).filePath("customUI.ini"), "operator"));

        const QString path = AppStoragePaths::operatorSettingsFile(application, data, false);
        QCOMPARE(path, QDir(application).filePath("customUI.ini"));
        QVERIFY(!QFileInfo::exists(data));
    }

    void runningProcessPathsShareOneRoot()
    {
        const QString root = AppStoragePaths::writableRoot();
        QCOMPARE(AppStoragePaths::gcodeDirectory(), QDir(root).filePath("gcode"));
        QCOMPARE(AppStoragePaths::imageDirectory(), QDir(root).filePath("Images"));
        QCOMPARE(AppStoragePaths::operatorSettingsFile(), QDir(root).filePath("customUI.ini"));
        if (AppStoragePaths::bundleIsImmutable()) {
            QCOMPARE(root, QDir::cleanPath(QStandardPaths::writableLocation(
                               QStandardPaths::AppDataLocation)));
            QVERIFY(QFileInfo(AppStoragePaths::logFile()).isAbsolute());
        } else {
            QCOMPARE(root, QDir::cleanPath(QCoreApplication::applicationDirPath()));
            QCOMPARE(AppStoragePaths::logFile(), QStringLiteral("mylog.txt"));
        }
    }
};

QTEST_GUILESS_MAIN(AppStoragePathsTest)
#include "tst_app_storage_paths.moc"
