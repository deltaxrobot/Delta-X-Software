#include "slider.h"

Slider::Slider(QString COM, int baudrate, bool is_open, QObject *parent) : Device(COM, baudrate, "M323", "Ok", is_open, parent)
{
    connect(this, SIGNAL(receivedMsg(QString, QString)), this, SLOT(ProcessResponse(QString, QString)));
    jsonObject["device"] = "slider";
}

void Slider::ProcessResponse(QString id, QString response)
{
}

QString Slider::SendGcode(QString gcode, bool is_wait, int time_out)
{
    if (!gcode.endsWith("\n"))
        gcode.append("\n");

    WriteData(gcode);

    if (is_wait)
    {
        BlockIODeviceSignals(true);

        QString response = this->GetResponse(time_out);
        BlockIODeviceSignals(false);
        return response;
    }
    else
    {

    }

    return "";
}
