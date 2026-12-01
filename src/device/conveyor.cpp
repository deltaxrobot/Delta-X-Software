#include "conveyor.h"
#include "DeviceReplies.h"

Conveyor::Conveyor(QString COM, int baudrate, bool is_open, QObject *parent) : Device(COM, baudrate, "M310 1", "Ok", is_open, parent)
{
//    qDebug() << "Conveyor init";

    jsonObject["device"] = "conveyor";

    connect(this, SIGNAL(receivedMsg(QString, QString)), this, SLOT(ProcessResponse(QString, QString)));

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
