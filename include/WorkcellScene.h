#pragma once
#include "FirmwareMotion.h"
#include <QJsonObject>
#include <array>
#include <QPointF>
#include <QSet>
#include <QVector>
#include <opencv2/core.hpp>

// Plan view in millimetres. Robot commands use the robot mount's local frame.
class WorkcellScene
{
  public:
    static constexpr double FloorDrop = 60; // Distance from belt to floor, in mm.
    static constexpr double CameraHeight = 180;
    static QStringList deviceIds();
    static QString label(const QString& id);
    static QJsonObject defaults(const QString& id);
    static QJsonObject starter();
    static QJsonObject upstreamStarter();
    static QJsonObject inclinedStarter();
    static QJsonObject diagonalStarter();
    static QJsonObject orientedStarter();
    // The narrow stem and broad head give the camera a directed, measurable outline.
    static constexpr std::array<QPointF, 12> paddleOutline{{
        {-14,-5},{-12,-5},{-12,-1.5},{1,-1.5},{1,-5},{14,-5},
        {14,5},{1,5},{1,1.5},{-12,1.5},{-12,5},{-14,5}
    }};
    static QString validate(const QJsonObject& layout);
    static QPointF world(const QJsonObject& mount, QPointF local);
    static QPointF local(const QJsonObject& mount, QPointF world);
    explicit WorkcellScene(const QJsonObject& layout);
    void advance(double seconds);
    QString command(const QString& device, const QString& input);
    QJsonObject snapshot() const;
    FirmwareMotion::State motionState() const
    {
        if (moving || !online.contains("robot0")) return {};
        return {timingModel, {{float(xy.x()),float(xy.y()),float(z)},w},rates,absolute};
    }
    cv::Mat image() const;
    bool setConnected(const QString& id, bool connected);
    const QJsonObject layout;

  private:
    struct Part
    {
        QPointF world;
        bool onBelt;
        double z; // Top contact, in robot Z coordinates.
        double fallSpeed = 0, angle = 0;
        bool delivered = false;
    };
    void moveBelt(double distance);
    void advanceParts(double seconds);
    QSet<QString> online;
    QVector<Part> parts;
    QPointF xy;
    double z = -238, speed = 0, travel = 0, encoderZero = 0, positionSpeed = 50;
    double target = 0;
    bool positioning = false, absolute = true;
    int held = -1;
    qint64 placedCount = 0;
    double lastPlacedHeading = 0;
    FirmwareMotion::Model timingModel;
    FirmwareMotion::Rates rates;
    FirmwareMotion::Pose startPose, goalPose;
    FirmwareMotion::Plan motion;
    double motionTime = 0, w = 0, lastGripError = -1, lastGripW = 0, heldAngleOffset = 0;
    bool moving = false;
    QPointF syncVelocity;
    double syncZ = 0;
};
