#pragma once
#include "AutomationRecipe.h"
#include <QHash>
#include <QMap>

namespace Automation::Workflow
{
// Structured control flow is independent of the legacy use-case catalogue.
// Calibrated operations adapt existing motion/vision recipes without duplicating
// kinematics, claims, checkpointing or device drivers.
struct Field
{
    QString key, title, type, help;
    QJsonValue initial;
    int minimum = 0, maximum = 1000000;
};
struct StepSpec
{
    QString key, title, help;
    QVector<Field> fields;
    QStringList branches;
};
struct Worker
{
    QString id = "worker1", name = "Worker 1", stage = "production";
    int robot = 0;
    QJsonArray steps;
};
struct Document
{
    QString id, name = "New workflow";
    bool dryRun = true;
    int executionLimit = 1000000;
    QVector<Worker> workers;
    QMap<QString, Recipe> operations;
    QMap<QString, QJsonArray> procedures;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject&, Document*, QString* error);
};
QVector<StepSpec> steps();
QJsonObject step(const QString& type);
Document blank();
Document fromRecipe(const Recipe&);
QStringList roles(const Recipe&);
Build compile(const Document&);
bool save(const QString&, const Document&, QString* error);
bool load(const QString&, Document*, QString* error); // Imports are always disarmed.
bool checkProgram(const QString& source, QString* error);
QHash<QString, QStringList> stopCommands(const QString& source);
} // namespace Automation::Workflow
