#include "UpdateRelease.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace UpdateRelease;

class UpdateReleaseTest : public QObject
{
    Q_OBJECT

    static QJsonObject asset()
    {
        return {{"name", "DeltaRobotSoftware-2.1.1-windows-x64.zip"},
                {"browser_download_url", "https://github.com/deltaxrobot/Delta-X-Software/releases/download/"
                                         "v2.1.1/DeltaRobotSoftware-2.1.1-windows-x64.zip"},
                {"state", "uploaded"}, {"size", 64},
                {"digest", QStringLiteral("sha256:") + QString(64, 'a')}};
    }
    static QJsonObject release(QJsonArray assets)
    {
        return {{"tag_name", "v2.1.1"}, {"draft", false}, {"prerelease", false}, {"assets", assets}};
    }
    static Status inspectRelease(const QJsonObject& value, Package* result, const QString& version = "2.1.0")
    {
        return inspect(QJsonDocument(value).toJson(), version, result);
    }

private slots:
    void acceptsOnlyNewerStableRelease()
    {
        Package package;
        auto data = release({asset()});
        QVERIFY(inspectRelease(data, &package) == Status::Available);
        QCOMPARE(package.version, QStringLiteral("2.1.1"));
        QCOMPARE(package.bytes, 64);
        QCOMPARE(package.sha256, QByteArray(64, 'a'));
        QVERIFY(inspectRelease(data, &package, "2.1.1") == Status::Current);
        QVERIFY(inspectRelease(data, &package, "2.1.10") == Status::Current);
        data["prerelease"] = true;
        QVERIFY(inspectRelease(data, &package) == Status::Invalid);
        data["prerelease"] = false;
        data["draft"] = true;
        QVERIFY(inspectRelease(data, &package) == Status::Invalid);
        data["draft"] = false;
        data["tag_name"] = "v2.10.0-extra";
        QVERIFY(inspectRelease(data, &package) == Status::Invalid);
        QVERIFY(inspect("not json", "2.1.0", &package) == Status::Invalid);
    }

    void requiresMatchingUploadAndDigest()
    {
        Package package;
        auto a = asset();
        a.remove("digest");
        QVERIFY(inspectRelease(release({a}), &package) == Status::Unavailable);
        a = asset();
        a["browser_download_url"] = "https://github.com/other/project/releases/download/v2.1.1/"
                                    "DeltaRobotSoftware-2.1.1-windows-x64.zip";
        QVERIFY(inspectRelease(release({a}), &package) == Status::Unavailable);
        a = asset();
        a["size"] = MaximumArchiveBytes + 1;
        QVERIFY(inspectRelease(release({a}), &package) == Status::Unavailable);
        QVERIFY(inspectRelease(release({asset(), asset()}), &package) == Status::Invalid);
        QVERIFY(inspectRelease(release({}), &package) == Status::Unavailable);
    }

    void validatesDownloadRedirects()
    {
        QVERIFY(isTrustedDownload(QUrl("https://release-assets.githubusercontent.com/asset?token=123")));
        QVERIFY(!isTrustedDownload(QUrl("https://github.com.attacker.invalid/asset")));
        QVERIFY(!isTrustedDownload(QUrl("http://github.com/asset")));
        QVERIFY(!isTrustedDownload(QUrl("https://github.com:444/asset")));
        QVERIFY(!isTrustedDownload(QUrl("https://user@github.com/asset")));
    }

    void setupAssetDoesNotReplaceTheUpdateZip()
    {
        Package package;
        auto setup = asset();
        setup["name"] = "DeltaRobotSoftware-2.1.1-windows-x64-setup.exe";
        QVERIFY(inspectRelease(release({setup}), &package) == Status::Unavailable);
        QVERIFY(inspectRelease(release({setup, asset()}), &package) == Status::Available);
        QVERIFY(package.url.path().endsWith("/DeltaRobotSoftware-2.1.1-windows-x64.zip"));
    }
};

QTEST_APPLESS_MAIN(UpdateReleaseTest)
#include "tst_update_release.moc"
