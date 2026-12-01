#pragma once
#include <QElapsedTimer>
#include "AutomationRecipe.h"
#include "MultiCameraVision.h"
#include "WorkcellScene.h"
#include <QMutex>
#include <memory>

// A scoped virtual cell. Camera workers and the device manager share this model;
// commands still travel through the normal broker and G-Script response path.
class CellSimulation final
{
  public:
    static std::shared_ptr<CellSimulation> create(const QString& scope, bool conveyorPacking = false);
    static std::shared_ptr<CellSimulation> find(const QString& scope);
    static MultiVision::Config cameraConfig(const QString& scope);
    void enableSceneClock();
    bool configureScene(const QJsonObject& layout, QString* error = nullptr);
    bool setDeviceConnected(const QString& id, bool enabled);
    bool customScene() const;
    FirmwareMotion::State motionState(const QString& robot) const;
    void advance(double seconds);
    bool setInclined(bool enabled,QString* error=nullptr);
    QString command(const QString& device, const QString& command);
    cv::Mat cameraFrame() const;
    QJsonObject snapshot() const;
    bool configureTray(const Automation::Recipe&, QString* error = nullptr);
    bool reset(QString* error = nullptr);
    void fault(const QString& name, bool enabled = true);

  private:
    explicit CellSimulation(bool conveyorPacking = false);
    void refill();
    void advanceSceneClock() const;
    QElapsedTimer sceneClock;
    mutable qint64 sceneNanoseconds=0;
    mutable QMutex mutex;
    std::unique_ptr<WorkcellScene> scene;
    QVector<QPointF> parts, pockets;
    QVector<double> pocketZ;
    bool inclined = false;
    double followZ = 0;
    QVector<bool> available, occupied;
    Automation::Pose pose{0, 0, -200, 0, 0, 0};
    int held = -1, commands = 0, feeds = 0, grips = 0;
    double pickZ = -250, placeZ = -250;
    bool absolute = true, cameraOnline = true, missGrip = false, feedJammed = false,
         vibrating = false;
    bool conveyorPacking = false, encoderOnline = true, sensorStuck = false, sensorChatter = false, noBoxes = false;
    double simulationTime = 0;
    double cakeVelocity = 0, boxVelocity = 0, encoderPosition = 0, boxPosition = -70;
    int boxesCompleted = 0, totalPlaced = 0, missedParts = 0;
    bool boxAtStation = false, following = false;
    QPointF followVelocity;
    QJsonArray completedBoxes;
    QString lastCommand, lastError;
};
