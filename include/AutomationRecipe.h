#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QVector>

namespace Automation
{
enum class Kind
{
    Fixed = 1,
    Tray,
    Random,
    MovingPick,
    MovingPlace,
    Transfer,
    Sort,
    Inspect,
    Orient,
    Space,
    Batch,
    Kit,
    Pack,
    Machine,
    Assembly,
    MultiTool,
    MultiRobot,
    MultiCamera,
    Trace,
    Path
};
struct UseCase
{
    Kind kind;
    QString name, summary;
    bool vision = false, movingInput = false, movingOutput = false;
};
struct Pose
{
    double x = 0, y = 0, z = -250, w = 0, u = 0, v = 0;
};
struct Grid
{
    int rows = 1, columns = 1, layers = 1;
    double dx = 20, dy = 20, dz = 10;
    QJsonArray basis{1, 0, 0, 0, 1, 0, 0, 0, 1};
};
struct Zone
{
    double minX = -180, maxX = 180, minY = -180, maxY = 180;
};
struct Belt
{
    int tracking = 0;
    double dx = 0, dy = 1;
    double latencyMs = 0;
    double dz = 0;
};
struct Tool
{
    QString on = "M03", off = "M05", feedback;
    double dx = 0, dy = 0, dz = 0;
};
struct Job
{
    int type = -1, quantity = 1;
    QString code;
    Pose destination;
};
struct Worker
{
    int robot = 0;
    QString camera;
    Zone zone;
    int axes = 3;
    double pickZ = -250;
    Pose destination{80, 0, -250, 0};
    QString on, off, feedback;
    Belt inputBelt;
    QJsonObject conveyorFrame;
    int pickLeadMs = 500;
    QJsonObject outputFrame;
    Zone placeZone;
    int placeLeadMs = 1500;
};
struct Recipe
{
    QString id, name = "New recipe";
    Kind kind = Kind::Fixed;
    int robot = 0, axes = 3, cycles = 1, attempts = 3, timeoutMs = 1000;
    bool dryRun = true, commissioned = false, disjointWorkspaces = false, allowTimedGrip = false;
    bool tiltedPlane = false;
    bool pathToolEnabled = true;
    bool sharedConveyor = false;
    bool movingPockets = false, orientParts = false, directedAngle = true, runContinuously = false;
    double pocketPitch = 100, pocketDatum = 0, pocketX = 0, pocketY = 0, pocketZ = 0;
    double pocketTravel = 2000, outputMaxSpeed = 300;
    bool controlBelts = false;
    QString inputDriveDevice = "robot0", inputDriveOn = "M03 D1", inputDriveOff = "M05 D1";
    QString outputDriveDevice = "robot0", outputDriveOn = "M03 D2", outputDriveOff = "M05 D2";
    double queueTravelMm = 2000, queueMergeMm = 3;
    int queueMaxAgeMs = 120000;
    double approachMm = 10;
    double safeZ = -200, travelFeed = 100, processFeed = 50, confidence = .6;
    Pose source, destination;
    Grid sourceGrid, destinationGrid;
    Zone sourceZone, targetZone;
    QString camera, targetCamera, verifyCamera, algorithm = "Blob";
    Belt inputBelt, outputBelt;
    int classId = -1;
    // Optional handshakes; adapters publish project-scoped variables.
    QString inputReady, outputReady, machineReady, machineDone;
    QString machineDevice = "device0", machineCommand = "START";
    QString qualityVariable; // Deprecated, preserved in JSON; inspection uses native verdicts.
    QString angleVariable, angleUidVariable, barcodeVariable, barcodeUidVariable;
    int settleMs = 60;
    // Moving camera pickup into a stationary, sensor-indexed box.
    bool indexedBoxes = false;
    int cakeConveyor = 0, boxConveyor = 1;
    double cakeSpeed = 8, boxSpeed = 60;
    QString boxSensor = "robot0.Input0";
    int boxDebounceMs = 80, boxSettleMs = 200, boxTimeoutMs = 8000;
    bool feederEnabled = false;
    QString feederOn = "M03 D1", feederOff = "M05 D1";
    int feederPulseMs = 400, feederSettleMs = 300;
    QVector<Tool> tools{Tool{}};
    QVector<Job> jobs{Job{}};
    QVector<Worker> workers;
    QVector<Pose> path;
    QJsonObject calibration, calibrationContext;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject&, Recipe*, QString* error);
};
struct Program
{
    QString name, source;
    int robot = 0;
};
struct Build
{
    QStringList errors, requirements;
    QVector<Program> programs;
    bool valid() const
    {
        return errors.isEmpty() && !programs.isEmpty();
    }
};
QVector<UseCase> catalog();
Recipe defaults(Kind kind);
bool usesPlannedPick(const Recipe&);
Build compile(const Recipe& recipe);
bool save(const QString& path, const Recipe& recipe, QString* error);
bool load(const QString& path, Recipe* recipe, QString* error);
} // namespace Automation
