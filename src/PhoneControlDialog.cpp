#include "PhoneControlDialog.h"

#include "SocketConnectionManager.h"
#include "UiTheme.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QNetworkInterface>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <opencv2/core.hpp>
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && \
    (CV_VERSION_MINOR > 5 || (CV_VERSION_MINOR == 5 && CV_VERSION_REVISION >= 5)))
#include <opencv2/objdetect.hpp>
#define DELTA_X_HAS_QR_ENCODER 1
#endif

namespace
{
const QString addressKey = QStringLiteral("Network/WebControlAddress");
}

bool PhoneControlDialog::canShowQrCode()
{
#ifdef DELTA_X_HAS_QR_ENCODER
    return true;
#else
    return false;
#endif
}

QList<PhoneControlDialog::Network> PhoneControlDialog::pairingNetworks()
{
    struct Candidate { QString name; QHostAddress address; int priority; };
    QList<Candidate> candidates;
    const QRegularExpression virtualNetwork(
        "virtual|vethernet|vmware|hyper-v|docker|wsl|tailscale|zerotier|vpn|wireguard",
        QRegularExpression::CaseInsensitiveOption);
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning) ||
            (flags & QNetworkInterface::IsLoopBack))
            continue;
        const auto name = interface.humanReadableName();
        int priority = interface.type() == QNetworkInterface::Wifi ? 0
                     : interface.type() == QNetworkInterface::Ethernet ? 1 : 2;
        if (virtualNetwork.match(name).hasMatch())
            priority = 3;
        for (const auto& entry : interface.addressEntries()) {
            if (SocketConnectionManager::isPrivateWebAddress(entry.ip()))
                candidates.append({name, entry.ip(), priority});
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.priority < b.priority;
    });
    QList<Network> result;
    QSet<QHostAddress> seen;
    for (const auto& candidate : candidates) {
        if (seen.contains(candidate.address))
            continue;
        seen.insert(candidate.address);
        result.append({candidate.name, candidate.address});
    }
    return result;
}

PhoneControlDialog::PhoneControlDialog(const QList<Network>& networks, Server server,
                                       bool phoneActive, const QJsonArray& devices,
                                       QWidget* parent)
    : QDialog(parent), m_server(std::move(server)), m_phoneActive(phoneActive), m_devices(devices)
{
    setObjectName("webControlPairDialog");
    setWindowTitle(tr("Phone control"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 14);
    layout->setSpacing(14);
    layout->setSizeConstraint(QLayout::SetFixedSize);

    auto* phone = new QFrame(this);
    phone->setObjectName("webPhonePanel");
    auto* phoneLayout = new QVBoxLayout(phone);
    phoneLayout->setContentsMargins(16, 14, 16, 14);
    phoneLayout->setSpacing(10);
    layout->addWidget(phone);
    auto* heading = new QLabel(tr("Pair a phone"), phone);
    heading->setObjectName("webPhoneHeading");
    phoneLayout->addWidget(heading);
    m_hint = new QLabel(tr("Connect both devices to the same Wi-Fi."), phone);
    m_hint->setProperty("textRole", "hint");
    m_hint->setWordWrap(true);
    phoneLayout->addWidget(m_hint);

    m_network = new QComboBox(phone);
    m_network->setObjectName("webControlNetwork");
    m_network->setAccessibleName(tr("Network adapter"));
    m_network->setToolTip(tr("Choose the private network shared with your device."));
    for (const auto& [name, address] : networks)
        m_network->addItem(tr("%1 · %2").arg(name, address.toString()), address.toString());
    const auto previous = QSettings().value(addressKey).toString();
    if (const int index = m_network->findData(previous); index >= 0)
        m_network->setCurrentIndex(index);
    m_network->setVisible(m_network->count() > 1);
    phoneLayout->addWidget(m_network);

    m_qr = new QLabel(phone);
    m_qr->setObjectName("webControlQr");
    m_qr->setAccessibleName(tr("Web Control pairing QR"));
    m_qr->setAlignment(Qt::AlignCenter);
    m_qr->hide();
    phoneLayout->addWidget(m_qr, 0, Qt::AlignHCenter);
    m_state = new QLabel(phone);
    m_state->setObjectName("webControlPairState");
    m_state->setWordWrap(true);
    phoneLayout->addWidget(m_state);

    auto* actions = new QHBoxLayout;
    m_pair = new QPushButton(tr("Pair phone"), phone);
    m_copy = new QPushButton(tr("Copy link"), phone);
    m_pair->setObjectName("webControlPairPhone");
    m_pair->setAutoDefault(false);
    m_copy->setObjectName("webControlCopy");
    m_copy->setAutoDefault(false);
    m_pair->setEnabled(!networks.isEmpty());
    m_copy->setEnabled(false);
    m_copy->hide();
    actions->addWidget(m_pair);
    actions->addWidget(m_copy);
    actions->addStretch();
    m_turnOff = new QPushButton(tr("Turn off access"), phone);
    m_turnOff->setObjectName("webControlTurnOff");
    m_turnOff->setAccessibleName(tr("Turn off phone access"));
    m_turnOff->setToolTip(
        tr("Close phone access for this project and disconnect every paired device."));
    m_turnOff->setAutoDefault(false);
    m_turnOff->hide();
    actions->addWidget(m_turnOff);
    phoneLayout->addLayout(actions);

    // Paired devices, each with its own Disconnect.
    m_deviceList = new QWidget(phone);
    m_deviceList->setObjectName("webControlDevices");
    auto* devicesLayout = new QVBoxLayout(m_deviceList);
    devicesLayout->setContentsMargins(0, 6, 0, 0);
    devicesLayout->setSpacing(6);
    auto* devicesTitle = new QLabel(tr("Paired devices"), m_deviceList);
    devicesTitle->setObjectName("webControlDevicesTitle");
    devicesLayout->addWidget(devicesTitle);
    m_deviceRows = new QVBoxLayout;
    m_deviceRows->setSpacing(6);
    devicesLayout->addLayout(m_deviceRows);
    m_deviceList->hide();
    phoneLayout->addWidget(m_deviceList);

    auto* footer = new QHBoxLayout;
    auto* open = new QPushButton(tr("Open on this computer"), this);
    open->setObjectName("webControlOpenDesktop");
    open->setFlat(true);
    open->setAutoDefault(false);
    open->setCursor(Qt::PointingHandCursor);
    open->setToolTip(
        tr("Open Web Control in a browser on this computer. Phone access is not needed."));
    open->setEnabled(m_server.desktopAvailable);
    auto* close = new QPushButton(tr("Done"), this);
    close->setObjectName("webControlDone");
    close->setAutoDefault(false);
    footer->addWidget(open);
    footer->addStretch();
    footer->addWidget(close);
    layout->addLayout(footer);
    UiTheme::prepareForm(this);
    UiTheme::setControlRole(m_pair, QStringLiteral("primary"));
    // prepareForm makes frame layouts impose their minimum size, which would
    // shrink the panel to its narrowest content. A fixed width keeps the hint
    // on one line and the dialog width steady when the QR or the device list
    // appears.
    phoneLayout->setSizeConstraint(QLayout::SetDefaultConstraint);
    phone->setFixedWidth(416);

    m_expiry.setSingleShot(true);
    connect(m_pair, &QPushButton::clicked, this, &PhoneControlDialog::generate);
    connect(m_copy, &QPushButton::clicked, this, [this] {
        if (m_pairUrl.isEmpty())
            return;
        QApplication::clipboard()->setText(m_pairUrl.toString(QUrl::FullyEncoded));
        m_copy->setText(tr("Link copied"));
    });
    connect(open, &QPushButton::clicked, this, [this] {
        const QUrl desktopUrl = m_server.desktopLink ? m_server.desktopLink() : QUrl();
        if (!desktopUrl.isEmpty())
            QDesktopServices::openUrl(desktopUrl);
    });
    connect(m_turnOff, &QPushButton::clicked, this, [this] {
        if (m_server.turnOff)
            m_server.turnOff();
        clear(tr("Phone access is off."));
    });
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(&m_expiry, &QTimer::timeout, this,
            [this] { clear(tr("QR expired. Select Pair phone for a new code.")); });

    refreshDevices();
    if (networks.isEmpty())
        clear(tr("No private network available for pairing."));
    else if (m_phoneActive)
        clear(tr("Phone access is on."));
    else
        m_state->hide();
    close->setFocus();
}

void PhoneControlDialog::setPhoneState(bool active, const QJsonArray& devices)
{
    m_phoneActive = active;
    m_devices = devices;
    refreshDevices();
}

void PhoneControlDialog::pairingRedeemed(bool phone)
{
    if (phone)
        clear(tr("Device paired."));
}

void PhoneControlDialog::refreshDevices()
{
    while (auto* item = m_deviceRows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    m_turnOff->setVisible(m_phoneActive);
    m_deviceList->setVisible(m_phoneActive);
    if (!m_phoneActive)
        return;
    if (m_devices.isEmpty()) {
        auto* none = new QLabel(tr("No device is paired yet."), m_deviceList);
        none->setObjectName("webControlDeviceDetail");
        m_deviceRows->addWidget(none);
    }
    for (const auto& value : std::as_const(m_devices)) {
        const auto device = value.toObject();
        auto* row = new QWidget(m_deviceList);
        row->setObjectName("webControlDevice");
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        auto* text = new QVBoxLayout;
        text->setSpacing(0);
        auto* name = new QLabel(device.value("name").toString(), row);
        name->setObjectName("webControlDeviceName");
        const auto paired =
            QDateTime::fromString(device.value("paired").toString(), Qt::ISODate);
        auto* detail = new QLabel(
            tr("%1 · paired at %2")
                .arg(device.value("address").toString(),
                     QLocale().toString(paired.time(), QLocale::ShortFormat)),
            row);
        detail->setObjectName("webControlDeviceDetail");
        text->addWidget(name);
        text->addWidget(detail);
        rowLayout->addLayout(text, 1);
        auto* disconnect = new QPushButton(tr("Disconnect"), row);
        disconnect->setObjectName("webControlDisconnect");
        disconnect->setAutoDefault(false);
        disconnect->setAccessibleName(tr("Disconnect %1").arg(name->text()));
        rowLayout->addWidget(disconnect);
        const auto id = device.value("id").toString();
        connect(disconnect, &QPushButton::clicked, this, [this, id, disconnect] {
            disconnect->setEnabled(false);
            if (m_server.disconnect)
                m_server.disconnect(id);
        });
        m_deviceRows->addWidget(row);
    }
    UiTheme::polishWidgetTree(m_deviceList);
}

void PhoneControlDialog::clear(const QString& text)
{
    m_expiry.stop();
    m_pairUrl.clear();
    m_qr->clear();
    m_qr->hide();
    m_copy->setEnabled(false);
    m_copy->hide();
    m_copy->setText(tr("Copy link"));
    m_pair->setText(tr("Pair phone"));
    m_hint->setText(tr("Connect both devices to the same Wi-Fi."));
    m_state->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_state->setVisible(!text.isEmpty());
    m_state->setText(text);
}

void PhoneControlDialog::generate()
{
    clear(QString());
    if (m_network->count() == 0) {
        m_state->setText(tr("Connect this computer and your device to the same private network."));
        return;
    }
    const QHostAddress address(m_network->currentData().toString());
    QSettings().setValue(addressKey, address.toString());
    m_pairUrl = m_server.pairPhone ? m_server.pairPhone(address) : QUrl();
    if (m_pairUrl.isEmpty()) {
        m_state->show();
        m_state->setText(tr("Network access could not start. Try another adapter."));
        return;
    }
    m_pair->setText(tr("New QR"));
    m_copy->show();
    m_copy->setEnabled(true);
    m_expiry.start(SocketConnectionManager::ControlPairingLifetimeMs);
    m_hint->setText(tr("Scan with your phone camera to open Web Control."));
    m_state->show();
    m_state->setText(tr("Valid for 2 minutes · One device"));
    showQr();
}

void PhoneControlDialog::showQr()
{
#ifdef DELTA_X_HAS_QR_ENCODER
    try {
        cv::Mat matrix;
        cv::QRCodeEncoder::create()->encode(m_pairUrl.toString(QUrl::FullyEncoded).toStdString(),
                                            matrix);
        if (!matrix.empty()) {
            const QImage data(matrix.data, matrix.cols, matrix.rows, int(matrix.step),
                              QImage::Format_Grayscale8);
            QImage framed(matrix.cols + 8, matrix.rows + 8, QImage::Format_RGB32);
            framed.fill(Qt::white);
            QPainter painter(&framed);
            painter.drawImage(4, 4, data);
            painter.end();
            const int pixels = framed.width() * qMax(1, 250 / framed.width());
            m_qr->setPixmap(QPixmap::fromImage(framed).scaled(pixels, pixels, Qt::KeepAspectRatio,
                                                              Qt::FastTransformation));
            m_state->setAlignment(Qt::AlignCenter);
            m_qr->show();
            return;
        }
    } catch (const cv::Exception&) {
        // The pairing link still works on builds without a QR encoder.
    }
#endif
    m_state->setText(tr("QR is unavailable. Use Copy link instead."));
}
