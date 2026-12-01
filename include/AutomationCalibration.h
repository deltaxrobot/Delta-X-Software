#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QVector>
namespace Automation
{
struct Recipe;
}
namespace Automation::Calibration
{
struct Task
{
    QString key, title, method, help, unit = "mm";
    QStringList columns;
    QJsonObject binding;
    int fitCount = 3, checkCount = 2;
    double tolerance = .5;
};
struct Result
{
    QJsonObject values;
    QString error;
    double rms = 0, maximum = 0;
    bool valid = false;
};
QVector<Task> tasks(const Recipe&);
Result solve(const Task&, const QJsonObject& record);
QString digest(const QJsonValue&);
QStringList pending(const Recipe&);
QString status(const Task&, const QJsonObject&);
// Apply solved values to the recipe. Hardware changes are returned explicitly to the host.
bool apply(Recipe&, const Task&, QJsonObject record, QJsonObject* hardware, QString* error);
QJsonArray toolOffset(const Recipe&, int robot, const QJsonArray& joints, const QJsonArray& tip);
QString guardComment(const Recipe&);
bool checkProgram(const QString& source, const QJsonObject& liveContext, QString* error);
} // namespace Automation::Calibration
