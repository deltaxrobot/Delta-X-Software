#pragma once

#include "DeviceCommandBroker.h"
#include "GcodeMotionStream.h"
#include "MouseReach.h"
#include <QPointer>
#include <QVector3D>

// One mouse-follow session: lease, read the position, follow absolute targets
// inside the reach, then hand the braking tail to the stream.
class MouseJogController final : public QObject
{
    Q_OBJECT
public:
    MouseJogController(DeviceCommandBroker* broker, QString device, const QString& model,
                       QObject* parent = nullptr);
    ~MouseJogController() override;
    // Required before start(). floorZ is in G-code coordinates.
    void setLimits(const MouseReach& reach, double floorZ);
    bool start();
    bool beginHold();
    // Absolute G-code target; clamped to the reach and the Z floor.
    bool aim(QVector3D target);
    // Like aim(), then reports arrived() once the tool is there and nothing is queued.
    bool goTo(QVector3D target);
    void endHold();
    void shutdown();
    bool hasStream() const { return !m_stream.isNull(); }
    bool ready() const { return m_ready; }
    void setSpeed(float speed);
    QVector3D position() const { return m_position; }
    QVector3D target() const { return m_target; }
    // Position - PositionOffset: where the robot axis sits in G-code XY.
    QVector3D offset() const { return m_offset; }

signals:
    void prepared();
    void failed(QString reason);
    void settled();
    void statusChanged(QString text);
    void moved(QVector3D position, QVector3D target);
    void clampedChanged(bool clamped);
    void arrived();

private:
    enum class Request { None, StopJog, Absolute, Position, RawPosition };
    void send(Request request, const QString& command);
    void response(const QString& text);
    void tick();
    void fail(const QString& reason);
    DeviceCommandBroker* m_broker;
    QString m_device;
    QString m_owner;
    const GcodeMotionStream::Profile m_profile;
    QTimer m_timer;
    Request m_request = Request::None;
    QVector3D m_position, m_target, m_offset;
    MouseReach m_reach;
    double m_floorZ = 0;
    QPointer<GcodeMotionStream> m_stream;
    float m_speed = 100.0f;
    bool m_leased = false;
    bool m_ready = false;
    bool m_held = false;
    bool m_clamped = false;
    bool m_goal = false;
};
