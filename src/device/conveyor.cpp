#include "conveyor.h"
#include "DeviceReplies.h"
#include "SerialPortIdentity.h"
Conveyor::Conveyor(QString COM, int baudrate, bool is_open, QObject *parent)
    : Device(COM, baudrate, "IsXConveyor", "YesXConveyor", is_open, parent),
      m_serialScan(new SerialIdentityScan(this, "IsXConveyor\n", "YesXConveyor", tr("X Conveyor"),
          [this](QSerialPort* port, const QString& error) {
              if (port)
                  adoptSerialPort(port);
              emit SerialScanFinished(idName, error);
          }))
{
//    qDebug() << "Conveyor init";

    jsonObject["device"] = "conveyor";

    connect(this, SIGNAL(receivedMsg(QString, QString)), this, SLOT(ProcessResponse(QString, QString)));

}

void Conveyor::ScanSerial(const QString& preferredPath, const QString& preferredIdentity,
                          const QStringList& portsInUse)
{
    QSet<QString> excluded;
    for (const auto& path : portsInUse)
        excluded.insert(SerialPorts::pathKey(path));

    QStringList paths;
    QStringList matchingIdentity;
    QString preferred;
    for (const auto& port : SerialPorts::available()) {
        const QString path = SerialPorts::path(port);
        if (excluded.contains(SerialPorts::pathKey(path)))
            continue;
        if (!SerialPorts::isScanCandidate(port))
            continue;
        paths.append(path);
        const bool samePath = SerialPorts::pathKey(path) == SerialPorts::pathKey(preferredPath);
        const QString identity = SerialPorts::identity(port);
        if (!preferredIdentity.isEmpty() && identity == preferredIdentity)
            matchingIdentity.append(path);
        if (samePath && (preferredIdentity.isEmpty() || identity == preferredIdentity))
            preferred = path;
    }
    if (!preferredIdentity.isEmpty()) {
        if (matchingIdentity.isEmpty()) {
            emit SerialScanFinished(idName, tr("Saved conveyor not found. Select its port under Serial."));
            return;
        }
        paths = matchingIdentity;
        if (paths.size() == 1)
            preferred = paths.first();
    }
    ScanSerialPaths(paths, preferred);
}

void Conveyor::ScanSerialPaths(QStringList paths, const QString& preferredPath)
{
    if (IsOpen()) {
        emit SerialScanFinished(idName, tr("Disconnect the conveyor before scanning."));
        return;
    }
    m_serialScan->start(std::move(paths), preferredPath, 115200);
}

void Conveyor::CancelSerialScan()
{
    m_serialScan->cancel();
}

Conveyor::~Conveyor()
{

}

float Conveyor::CurrentPosition() const
{
    return position.load(std::memory_order_acquire);
}

QString Conveyor::GetInfo()
{
    jsonObject["id_name"] = idName;
    jsonObject["id"] = ID();

    jsonObject["type"] = type;

    QJsonDocument jsonDocument;
    jsonDocument.setObject(jsonObject);
    QString jsonString = jsonDocument.toJson(QJsonDocument::Indented);

    emit infoReady(jsonString);

    return jsonString;
}

void Conveyor::ProcessResponse(QString, QString response)
{
    int channel;
    float value;
    if (DeviceReplies::encoder(response, &value, &channel)) {
        position.store(value, std::memory_order_release);
        emit GotEncoderPosition(ID(), channel, value);
    }
}
