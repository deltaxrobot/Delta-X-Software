#include "MouseJogController.h"
#include <QUuid>
#include <cmath>
#include <optional>

namespace {
// Delta X 2 leaves out moves shorter than its 0.2 mm minimum step.
constexpr float ArrivalTolerance = 0.25f;

GcodeMotionStream::Profile motionProfile(const QString& model)
{
    using Profile = GcodeMotionStream::Profile;
    if (model == QStringLiteral("Delta X 2"))
        return Profile::DeltaX2;
    if (model == QStringLiteral("Delta X 3") || model == QStringLiteral("Delta X S"))
        return Profile::EdgeSpeeds;
    return Profile::PositionOnly;
}

std::optional<QVector3D> parsePosition(const QString& text)
{
    const auto axes = text.trimmed().split(',');
    if (axes.size() < 3)
        return std::nullopt;
    QVector3D position;
    for (int i = 0; i < 3; ++i) {
        bool ok = false;
        position[i] = axes[i].trimmed().toFloat(&ok);
        if (!ok || !std::isfinite(position[i]) || std::abs(position[i]) > 100000)
            return std::nullopt;
    }
    return position;
}
}

MouseJogController::MouseJogController(DeviceCommandBroker* broker, QString device,
                                       const QString& model, QObject* parent)
    : QObject(parent), m_broker(broker), m_device(device.trimmed().toLower()),
      m_owner(QStringLiteral("manual/mouse/") + QUuid::createUuid().toString()),
      m_profile(motionProfile(model))
{
    m_timer.setInterval(16);
    connect(&m_timer, &QTimer::timeout, this, &MouseJogController::tick);
    connect(broker, &DeviceCommandBroker::ResponseForOwner, this,
            [this](const QString& owner, const QString&, const QString& text, quint64) {
        if (owner == m_owner && m_leased) response(text);
    });
    connect(broker, &DeviceCommandBroker::CommandRejected, this,
            [this](const QString& owner, const QString&, const QString&, const QString& reason) {
        if (owner == m_owner && !m_stream) fail(reason);
    });
    connect(broker, &DeviceCommandBroker::CommandDispatched, this,
            [this](quint64, const QString& owner, const QString& deviceId,
                   const QString&, DeviceCommandBroker::Origin) {
        if (m_leased && deviceId == m_device && owner != m_owner)
            fail(tr("Another command interrupted mouse control. Hold the map again to retry."));
    });
}
MouseJogController::~MouseJogController() { shutdown(); }

void MouseJogController::setLimits(const MouseReach& reach, double floorZ)
{
    m_reach = reach;
    m_floorZ = floorZ;
}

bool MouseJogController::start()
{
    if (m_leased || m_stream) return false;
    if (!m_reach.valid() || !std::isfinite(m_floorZ)) {
        fail(tr("Set the robot's reach before using mouse control."));
        return false;
    }
    if (!m_broker->acquireManualControl(m_owner, m_device)) {
        fail(tr("Robot unavailable. Check the connection and cell state, then retry."));
        return false;
    }
    m_leased = true;
    emit statusChanged(tr("Reading controller position..."));
    m_timer.start();
    send(Request::StopJog, QStringLiteral("jogging (0, 0, 0)"));
    return m_leased || m_ready;
}
void MouseJogController::send(Request request, const QString& command)
{
    m_request = request;
    m_broker->Submit(m_owner, m_device, command, DeviceCommandBroker::Origin::Manual, true, 3000);
}
void MouseJogController::response(const QString& text)
{
    const Request completed = m_request;
    m_request = Request::None;
    if (completed == Request::Position) {
        const auto position = parsePosition(text);
        if (!position) { fail(tr("Invalid position response. Mouse control stopped.")); return; }
        m_position = m_target = *position;
        send(Request::RawPosition, QStringLiteral("Position"));
        return;
    }
    if (completed == Request::RawPosition) {
        const auto raw = parsePosition(text);
        if (!raw) { fail(tr("Invalid position response. Mouse control stopped.")); return; }
        m_offset = *raw - m_position;
        // The stream retains this lease through a closing session's braking tail.
        m_leased = false;
        m_stream = new GcodeMotionStream(m_broker, m_owner, m_device, m_position, m_profile);
        connect(m_stream, &QObject::destroyed, this, &MouseJogController::settled);
        m_stream->setSpeed(int(m_speed));
        connect(m_stream, &GcodeMotionStream::progress, this,
            [this](QVector3D completed, QVector3D, int pending, double) {
                m_position = completed;
                emit moved(m_position, m_target);
                if (m_goal && pending == 0 && (m_position - m_target).length() < ArrivalTolerance) {
                    m_goal = false;
                    emit arrived();
                }
            });
        connect(m_stream, &GcodeMotionStream::failed, this, &MouseJogController::fail);
        m_ready = true;
        emit moved(m_position, m_target);
        emit prepared();
        return;
    }
    if (text.trimmed().compare(QStringLiteral("Ok"), Qt::CaseInsensitive) != 0) {
        fail(tr("Mouse control stopped: %1").arg(text)); return;
    }
    if (completed == Request::StopJog) send(Request::Absolute, QStringLiteral("G90"));
    else if (completed == Request::Absolute) send(Request::Position, QStringLiteral("PositionOffset"));
}
bool MouseJogController::beginHold()
{
    if (!m_ready || !m_stream)
        return false;
    if (m_broker->cellState() != QStringLiteral("Ready")) {
        fail(tr("Cell is not Ready. Mouse control stopped."));
        return false;
    }
    if (!m_stream->idle()) {
        emit statusChanged(tr("The previous move is still finishing. Release and hold again once it stops."));
        return false;
    }
    m_target = m_position;
    m_held = true;
    emit statusChanged(tr("Following. Release to stop."));
    return true;
}
bool MouseJogController::aim(QVector3D desired)
{
    if (!m_held || !m_stream) return false;
    QVector3D allowed;
    bool clamped = false;
    if (!clampMouseTarget(m_reach, m_offset, m_floorZ, desired, &allowed, &clamped)) {
        fail(tr("The Z floor is outside the robot's reach. Mouse control stopped."));
        return false;
    }
    m_target = allowed;
    if (!m_stream->setTarget(m_target)) {
        fail(tr("Mouse target is out of range. Mouse control stopped."));
        return false;
    }
    if (clamped != m_clamped) {
        m_clamped = clamped;
        emit clampedChanged(clamped);
    }
    emit moved(m_position, m_target);
    return true;
}
bool MouseJogController::goTo(QVector3D target)
{
    m_goal = false;
    if (!aim(target)) return false;
    m_goal = true;
    if ((m_position - m_target).length() < ArrivalTolerance)
        QTimer::singleShot(0, this, [this] {
            if (m_goal) { m_goal = false; emit arrived(); }
        });
    return true;
}
void MouseJogController::endHold()
{
    if (!m_held) return;
    m_held = false;
    if (m_stream) m_stream->stop();
    if (m_ready) emit statusChanged(tr("Released. Finishing committed moves and the braking tail."));
}
void MouseJogController::setSpeed(float speed)
{
    if (std::isfinite(speed)) {
        m_speed = qBound(10.0f, speed, 150.0f);
        if (m_stream) m_stream->setSpeed(int(m_speed));
    }
}
void MouseJogController::tick()
{
    if (m_broker->cellState() != QStringLiteral("Ready"))
        fail(tr("Cell left Ready state. Mouse control stopped."));
}
void MouseJogController::fail(const QString& reason)
{
    emit statusChanged(reason);
    emit failed(reason);
    shutdown();
}
void MouseJogController::shutdown()
{
    m_ready = m_held = m_goal = false;
    m_timer.stop();
    if (m_stream) {
        auto stream = m_stream;
        m_stream = nullptr;
        stream->close();
    }
    if (m_leased) {
        m_leased = false;
        m_broker->releaseManualControl(m_owner, m_device);
    }
}
