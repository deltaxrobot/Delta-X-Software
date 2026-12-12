#pragma once
#include <qstring.h>
#include <qlabel.h>
#include <qtextedit.h>
#include <QElapsedTimer>
#include <QStandardItem>

#define NULL_NUMBER -6789

extern QString ConveyorString;

extern QElapsedTimer ElapsedTimer;
extern QTextEdit* teSoftwareLog;

QString DeleteExcessSpace(QString text);
QString GetValueInGcode(QString key, QString gcode);
bool IsInRange(QPolygonF poly);

void SoftwareLog(QString msg, bool isNewLine = true);

namespace UnityTool
{
    void UpdateVarToModel(QStandardItem *parent, QString fullKey, QVariant value);
}

