#include <QtTest>

#include "PhoneControlDialog.h"
#include "SocketConnectionManager.h"

#include <QClipboard>
#include <QComboBox>
#include <QGuiApplication>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>

namespace
{
const QList<PhoneControlDialog::Network> TwoNetworks{
    {QStringLiteral("Wi-Fi"), QHostAddress(QStringLiteral("192.168.1.5"))},
    {QStringLiteral("Ethernet"), QHostAddress(QStringLiteral("10.0.0.7"))}};

template <typename T>
T* child(const QDialog& dialog, const char* name)
{
    T* widget = dialog.findChild<T*>(QString::fromLatin1(name));
    if (!widget)
        qFatal("Missing widget %s", name);
    return widget;
}

QString stateText(const QDialog& dialog)
{
    return child<QLabel>(dialog, "webControlPairState")->text();
}

bool stateShown(const QDialog& dialog)
{
    return !child<QLabel>(dialog, "webControlPairState")->isHidden();
}
} // namespace

class PhoneControlDialogTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void withoutANetworkNothingCanBePaired();
    void pairingShowsAQrAndTheLink();
    void aFailedPairingSaysSo();
    void aRedeemedLinkIsCleared();
    void remembersTheNetworkUsedLastTime();
    void listsAndDisconnectsPairedDevices();
    void turnsPhoneAccessOff();
    void desktopLinkFollowsTheServer();
    void pairingNetworksArePrivateAndUnique();

private:
    QTemporaryDir m_settings;
};

void PhoneControlDialogTest::initTestCase()
{
    QVERIFY(m_settings.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
    QCoreApplication::setOrganizationName(QStringLiteral("DeltaXTests"));
    QCoreApplication::setApplicationName(QStringLiteral("phone_control_dialog"));
}

void PhoneControlDialogTest::init()
{
    QSettings().clear();
}

void PhoneControlDialogTest::withoutANetworkNothingCanBePaired()
{
    PhoneControlDialog dialog({}, {}, false, {});
    QVERIFY(!child<QPushButton>(dialog, "webControlPairPhone")->isEnabled());
    QVERIFY(child<QComboBox>(dialog, "webControlNetwork")->isHidden());
    QVERIFY(stateShown(dialog));
    QCOMPARE(stateText(dialog), QStringLiteral("No private network available for pairing."));
    QVERIFY(child<QPushButton>(dialog, "webControlTurnOff")->isHidden());
}

void PhoneControlDialogTest::pairingShowsAQrAndTheLink()
{
    QList<QHostAddress> asked;
    const QUrl link(QStringLiteral("http://10.0.0.7:8844/pair?token=abc"));
    PhoneControlDialog::Server server;
    server.pairPhone = [&](const QHostAddress& address) {
        asked.append(address);
        return link;
    };
    PhoneControlDialog dialog(TwoNetworks, server, false, {});
    QVERIFY(!stateShown(dialog));
    auto* network = child<QComboBox>(dialog, "webControlNetwork");
    QVERIFY(!network->isHidden());
    QCOMPARE(network->count(), 2);
    network->setCurrentIndex(1);

    auto* pair = child<QPushButton>(dialog, "webControlPairPhone");
    pair->click();
    QCOMPARE(asked, QList<QHostAddress>{QHostAddress(QStringLiteral("10.0.0.7"))});
    QCOMPARE(QSettings().value(QStringLiteral("Network/WebControlAddress")).toString(),
             QStringLiteral("10.0.0.7"));
    QCOMPARE(dialog.pairingUrl(), link);
    QCOMPARE(pair->text(), QStringLiteral("New QR"));
    auto* qr = child<QLabel>(dialog, "webControlQr");
    if (PhoneControlDialog::canShowQrCode()) {
        QCOMPARE(stateText(dialog), QStringLiteral("Valid for 2 minutes · One device"));
        QVERIFY(!qr->isHidden());
        QVERIFY(!qr->pixmap().isNull());
        QVERIFY(qr->pixmap().width() >= 200);
    } else {
        // Ubuntu 22.04 ships OpenCV 4.5.4: the link is the only way to pair.
        QCOMPARE(stateText(dialog), QStringLiteral("QR is unavailable. Use Copy link instead."));
        QVERIFY(qr->isHidden());
    }

    auto* copy = child<QPushButton>(dialog, "webControlCopy");
    QVERIFY(!copy->isHidden());
    QVERIFY(copy->isEnabled());
    copy->click();
    QCOMPARE(QGuiApplication::clipboard()->text(), link.toString(QUrl::FullyEncoded));
    QCOMPARE(copy->text(), QStringLiteral("Link copied"));
}

void PhoneControlDialogTest::aFailedPairingSaysSo()
{
    PhoneControlDialog::Server server;
    server.pairPhone = [](const QHostAddress&) { return QUrl(); };
    PhoneControlDialog dialog(TwoNetworks, server, false, {});
    child<QPushButton>(dialog, "webControlPairPhone")->click();
    QVERIFY(stateShown(dialog));
    QCOMPARE(stateText(dialog), QStringLiteral("Network access could not start. Try another adapter."));
    QVERIFY(child<QPushButton>(dialog, "webControlCopy")->isHidden());
    QVERIFY(child<QLabel>(dialog, "webControlQr")->isHidden());
    QCOMPARE(child<QPushButton>(dialog, "webControlPairPhone")->text(), QStringLiteral("Pair phone"));
}

void PhoneControlDialogTest::aRedeemedLinkIsCleared()
{
    PhoneControlDialog::Server server;
    server.pairPhone = [](const QHostAddress&) { return QUrl(QStringLiteral("http://192.168.1.5/p")); };
    PhoneControlDialog dialog(TwoNetworks, server, false, {});
    child<QPushButton>(dialog, "webControlPairPhone")->click();
    QVERIFY(!dialog.pairingUrl().isEmpty());

    // A link opened on this computer does not end phone pairing.
    dialog.pairingRedeemed(false);
    QVERIFY(!dialog.pairingUrl().isEmpty());

    dialog.pairingRedeemed(true);
    QVERIFY(dialog.pairingUrl().isEmpty());
    QCOMPARE(stateText(dialog), QStringLiteral("Device paired."));
    QVERIFY(child<QLabel>(dialog, "webControlQr")->isHidden());
    QVERIFY(child<QPushButton>(dialog, "webControlCopy")->isHidden());
}

void PhoneControlDialogTest::remembersTheNetworkUsedLastTime()
{
    QSettings().setValue(QStringLiteral("Network/WebControlAddress"), QStringLiteral("10.0.0.7"));
    PhoneControlDialog dialog(TwoNetworks, {}, false, {});
    QCOMPARE(child<QComboBox>(dialog, "webControlNetwork")->currentData().toString(),
             QStringLiteral("10.0.0.7"));
}

void PhoneControlDialogTest::listsAndDisconnectsPairedDevices()
{
    QStringList disconnected;
    PhoneControlDialog::Server server;
    server.disconnect = [&](const QString& id) { disconnected.append(id); };
    PhoneControlDialog dialog(TwoNetworks, server, true, {});
    QCOMPARE(stateText(dialog), QStringLiteral("Phone access is on."));
    QVERIFY(!child<QPushButton>(dialog, "webControlTurnOff")->isHidden());
    QVERIFY(!child<QWidget>(dialog, "webControlDevices")->isHidden());
    QCOMPARE(child<QLabel>(dialog, "webControlDeviceDetail")->text(),
             QStringLiteral("No device is paired yet."));

    const QJsonArray devices{QJsonObject{{"id", "s1"},
                                         {"name", "Line phone"},
                                         {"address", "192.168.1.40"},
                                         {"paired", "2026-12-09T08:15:00"}}};
    dialog.setPhoneState(true, devices);
    QCOMPARE(child<QLabel>(dialog, "webControlDeviceName")->text(), QStringLiteral("Line phone"));
    QVERIFY(child<QLabel>(dialog, "webControlDeviceDetail")->text().startsWith(
        QStringLiteral("192.168.1.40 · paired at ")));
    auto* disconnect = child<QPushButton>(dialog, "webControlDisconnect");
    QCOMPARE(disconnect->accessibleName(), QStringLiteral("Disconnect Line phone"));
    disconnect->click();
    QCOMPARE(disconnected, QStringList{QStringLiteral("s1")});
    QVERIFY(!disconnect->isEnabled());
    // Updates keep the opening message.
    QCOMPARE(stateText(dialog), QStringLiteral("Phone access is on."));

    dialog.setPhoneState(false, {});
    QVERIFY(child<QWidget>(dialog, "webControlDevices")->isHidden());
    QVERIFY(child<QPushButton>(dialog, "webControlTurnOff")->isHidden());
    QVERIFY(!dialog.findChild<QPushButton*>(QStringLiteral("webControlDisconnect")));
}

void PhoneControlDialogTest::turnsPhoneAccessOff()
{
    int turnedOff = 0;
    PhoneControlDialog::Server server;
    server.turnOff = [&] { ++turnedOff; };
    PhoneControlDialog dialog(TwoNetworks, server, true, {});
    child<QPushButton>(dialog, "webControlTurnOff")->click();
    QCOMPARE(turnedOff, 1);
    QCOMPARE(stateText(dialog), QStringLiteral("Phone access is off."));
}

void PhoneControlDialogTest::desktopLinkFollowsTheServer()
{
    PhoneControlDialog closed(TwoNetworks, {}, false, {});
    QVERIFY(!child<QPushButton>(closed, "webControlOpenDesktop")->isEnabled());

    int asked = 0;
    PhoneControlDialog::Server server;
    server.desktopAvailable = true;
    // An empty link opens nothing.
    server.desktopLink = [&] {
        ++asked;
        return QUrl();
    };
    PhoneControlDialog dialog(TwoNetworks, server, false, {});
    auto* open = child<QPushButton>(dialog, "webControlOpenDesktop");
    QVERIFY(open->isEnabled());
    open->click();
    QCOMPARE(asked, 1);
}

void PhoneControlDialogTest::pairingNetworksArePrivateAndUnique()
{
    QSet<QHostAddress> seen;
    for (const auto& [name, address] : PhoneControlDialog::pairingNetworks()) {
        QVERIFY(!name.isEmpty());
        QVERIFY(SocketConnectionManager::isPrivateWebAddress(address));
        QVERIFY(!seen.contains(address));
        seen.insert(address);
    }
}

QTEST_MAIN(PhoneControlDialogTest)
#include "tst_phone_control_dialog.moc"
