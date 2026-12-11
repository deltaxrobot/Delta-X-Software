#ifndef PHONECONTROLDIALOG_H
#define PHONECONTROLDIALOG_H

#include <QDialog>
#include <QHostAddress>
#include <QJsonArray>
#include <QList>
#include <QPair>
#include <QTimer>
#include <QUrl>

#include <functional>

class QComboBox;
class QLabel;
class QPushButton;
class QVBoxLayout;
class QWidget;

// The Phone control dialog: pairs a phone with Web Control through a QR code
// or a link, lists the paired devices and turns phone access off.
class PhoneControlDialog : public QDialog
{
    Q_OBJECT
public:
    using Network = QPair<QString, QHostAddress>;

    // What the dialog asks of the project's web server.
    struct Server
    {
        // Opens phone access on the address and returns a one-device pairing
        // link, or an empty URL when access could not start.
        std::function<QUrl(const QHostAddress&)> pairPhone;
        // A link that opens Web Control in a browser on this computer.
        std::function<QUrl()> desktopLink;
        std::function<void()> turnOff;
        std::function<void(const QString&)> disconnect;
        bool desktopAvailable = false;
    };

    // phoneActive and devices are the phone access state when the dialog opens.
    PhoneControlDialog(const QList<Network>& networks, Server server, bool phoneActive,
                       const QJsonArray& devices, QWidget* parent = nullptr);

    // Private networks this computer can share with a phone, Wi-Fi first,
    // then Ethernet, others and virtual adapters last.
    static QList<Network> pairingNetworks();

    // False when OpenCV is older than 4.5.5, which has no QR encoder. The
    // dialog then offers only the link.
    static bool canShowQrCode();

    QUrl pairingUrl() const { return m_pairUrl; }

public slots:
    // Phone access state and the paired devices (id, name, address, paired).
    void setPhoneState(bool active, const QJsonArray& devices);
    // A pairing link was used; phone is true when a phone redeemed it.
    void pairingRedeemed(bool phone);

private:
    void refreshDevices();
    void clear(const QString& text);
    void generate();
    void showQr();

    Server m_server;
    bool m_phoneActive = false;
    QJsonArray m_devices;
    QUrl m_pairUrl;
    QTimer m_expiry;

    QComboBox* m_network = nullptr;
    QLabel* m_hint = nullptr;
    QLabel* m_qr = nullptr;
    QLabel* m_state = nullptr;
    QPushButton* m_pair = nullptr;
    QPushButton* m_copy = nullptr;
    QPushButton* m_turnOff = nullptr;
    QWidget* m_deviceList = nullptr;
    QVBoxLayout* m_deviceRows = nullptr;
};

#endif // PHONECONTROLDIALOG_H
