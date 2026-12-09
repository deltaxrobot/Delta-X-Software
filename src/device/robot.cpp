#include "robot.h"
#include "DeviceReplies.h"
#include "SerialPortIdentity.h"
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace {
// The fixed-point search for a synchronised target converges in a few steps;
// the cap keeps a belt faster than the robot from spinning the device thread.
constexpr int kSyncIterationLimit = 64;
}

Robot::Robot(QString COM, int baudrate, bool is_open, QObject *parent) : Device(COM, baudrate, "IsDelta", "YesDelta", is_open, parent),
    m_serialScan(new SerialIdentityScan(this, "IsDelta\n", "YesDelta", tr("Robot"),
        [this](QSerialPort* port, const QString& error) {
            if (port)
                adoptSerialPort(port);
            else
                publishConnection("connect", error);
        }))
{
//    qDebug() << "Robot init";
    connect(this, SIGNAL(receivedMsg(QString, QString)), this, SLOT(ProcessResponse(QString, QString)));
    this->scurve_tool = Scurve_Interpolator();
    x2Clock.start();
    connect(this, &Device::transportClosed, this, [this] {
        ++syncReplyGeneration;
        syncReplyDelayMs = 0;
        StepVector = {};
    });


    StepVector = QVector3D(0, 0, 0);

    X = 0;
    Y = 0;
    Z = 0;
    W = 0;
    U = 0;
    V = 0;
    F = 500;
    A = 8000;
    S = 30;
    E = 40;
    J = 255000;

    done_msg = "Ok";

    path_type = "line";
    path_vel = 100;

    jsonObject["device"] = "robot";

    GetInfo();
}

Robot::~Robot()
{

}

void Robot::Connect()
{
    if (GetSerialPortName().compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0) {
        m_serialScan->cancel();
        Device::Connect();
        return;
    }
    if (IsOpen() || m_serialScan->active())
        return;

    const auto& vars = VariableManager::instance();
    const QString key = idName + ".COM.";
    const QString savedPath = SerialPorts::pathKey(vars.getVarScoped(ProjectName,
        key + "LastSerialPort", vars.getVarScoped(ProjectName, key + "Name")).toString());
    const QString savedIdentity = vars.getVarScoped(ProjectName, key + "SerialIdentity").toString();
    QStringList candidates, matchingIdentity;
    QString preferred;
    for (const auto& port : SerialPorts::available()) {
        if (!SerialPorts::isScanCandidate(port))
            continue;
        const auto path = SerialPorts::path(port);
        const auto identity = SerialPorts::identity(port);
        candidates.append(path);
        if (!savedIdentity.isEmpty() && identity == savedIdentity)
            matchingIdentity.append(path);
        if (SerialPorts::pathKey(path) == savedPath &&
            (savedIdentity.isEmpty() || identity.isEmpty() || savedIdentity == identity))
            preferred = path;
    }
    if (matchingIdentity.size() == 1)
        preferred = matchingIdentity.first();
    ScanSerialPaths(candidates, preferred, GetSerialPortBaudrate());
}

void Robot::ScanSerialPaths(QStringList paths, const QString& preferred, int baudrate)
{
    if (!IsOpen())
        m_serialScan->start(std::move(paths), preferred, baudrate);
}

void Robot::Disconnect()
{
    if (m_serialScan->active()) {
        m_serialScan->cancel();
        return;
    }
    Device::Disconnect();
}

QString Robot::SendGcode(QString gcode, bool is_wait, int time_out)
{
    const QString code = gcode.simplified().section(' ', 0, 0).toUpper();
    ++syncReplyGeneration;
    syncReplyDelayMs = 0;
    if (code == "M84" || code == "M112" || code == "M410")
        StepVector = {};
    if (checkJoggingCmd(gcode))
    {
        IsGcodeDone = true;
        emit receivedMsg(idName, "Ok");
        return "";
    }

    if (code == "SYNC" || code.startsWith("SYNC("))
    {
        const bool accepted = checkSetSyncPathCmd(gcode);
        const QString reply = accepted ? QStringLiteral("Ok")
                                       : QStringLiteral("error: invalid synchronization vector");
        IsGcodeDone = true;
        emit receivedMsg(idName, reply);
        return is_wait ? reply : QString();
    }

    static const QRegularExpression dwell(QStringLiteral(R"(^G0?4\s+P(\d+)\s+SYNC$)"),
                                          QRegularExpression::CaseInsensitiveOption);
    if ((code == "G04" || code == "G4") && gcode.contains("SYNC", Qt::CaseInsensitive)) {
        const auto match = dwell.match(gcode.trimmed());
        bool valid = false;
        const int milliseconds = match.captured(1).toInt(&valid);
        gcode = valid && milliseconds <= 86400000 ? synchronizedDwell(milliseconds) : QString();
        if (gcode.isEmpty()) {
            const QString reply = !valid ? QStringLiteral("error: invalid synchronized dwell duration") :
                QStringLiteral("error: synchronized dwell has no reachable timed move; check the vector, pose and duration");
            emit receivedMsg(idName, reply);
            return is_wait ? reply : QString();
        }
    } else {
        gcode = syncGcode(gcode);
    }

    if (code == "G90" || code == "G91")
        absoluteMoveCoordinates = code == "G90";

    WriteData(gcode);
    trackDeltaX2Command(gcode);
    emit Log(idName, gcode, 1);

    last_gcode = now_gcode;
    now_gcode = gcode;

    jsonObject["gcode"] = now_gcode;

    bool isMovingGcode = this->getPara(gcode);

    GetInfo();

    if (is_wait)
    {
        BlockIODeviceSignals(true);
        if (isMovingGcode)
        {
            this->calMoveTime();
            time_out = this->scurve_tool.t_target * 1000 + 1000;
        }

        QString response = this->GetResponse(time_out);
//        qDebug() << response;
        BlockIODeviceSignals(false);
        return response;
    }
    else
    {

    }

    return "";
}

void Robot::deliverLine(const QString& line)
{
    if (syncReplyDelayMs <= 0 || line.trimmed().compare("Ok", Qt::CaseInsensitive) != 0) {
        Device::deliverLine(line);
        return;
    }
    const auto generation = syncReplyGeneration;
    const auto remaining = syncReplyDelayMs;
    syncReplyDelayMs = 0;
    QTimer::singleShot(remaining, Qt::PreciseTimer, this, [this, generation, line] {
        if (generation == syncReplyGeneration && IsOpen())
            Device::deliverLine(line);
    });
}

void Robot::ProcessResponse(QString id, QString response) {

    jsonObject["response"] = response;
//    emit Log(idName, response, 0);

    const bool acknowledged = response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0;
    const auto command = now_gcode.simplified().section(' ', 0, 0).toUpper();

    if (command == "G28" || command == "M85")
    {
        if (acknowledged)
            SendGcode("Position");
        return;
    }
    if (acknowledged)
        ProcessNextMove();

//    qDebug() << response;

    if (now_gcode.count("Position") > 0) {
        if (DeviceReplies::position(response)) {
            QStringList paras = response.split(",");
            if (last_gcode.count("G28") > 0)
            {
                for (int i = 0; i < paras.size(); i++)
                {
                    if (i == 0) {
                        X = home_X = paras[i].toFloat();
                    }
                    if (i == 1) {
                        Y = home_Y = paras[i].toFloat();
                    }
                    if (i == 2) {
                        Z = home_Z = paras[i].toFloat();
                    }
                    if (i == 3) {
                        W = home_W = paras[i].toFloat();
                    }
                    if (i == 4) {
                        U = home_U = paras[i].toFloat();
                    }
                    if (i == 5) {
                        V = home_V = paras[i].toFloat();
                    }
                }

                QHash<QString, QVariant> homeValues;
                homeValues.insert(QString("%1.HOME_X").arg(idName), home_X);
                homeValues.insert(QString("%1.HOME_Y").arg(idName), home_Y);
                homeValues.insert(QString("%1.HOME_Z").arg(idName), home_Z);
                homeValues.insert(QString("%1.HOME_W").arg(idName), home_W);
                homeValues.insert(QString("%1.HOME_U").arg(idName), home_U);
                homeValues.insert(QString("%1.HOME_V").arg(idName), home_V);
                VariableManager::instance().updateBatchScoped(ProjectName, homeValues);
            }

            else
            {
                for (int i = 0; i < paras.size(); i++)
                {
                    if (i == 0) {
                        X = paras[i].toFloat();
                    }
                    if (i == 1) {
                        Y = paras[i].toFloat();
                    }
                    if (i == 2) {
                        Z = paras[i].toFloat();
                    }
                    if (i == 3) {
                        W = paras[i].toFloat();
                    }
                    if (i == 4) {
                        U = paras[i].toFloat();
                    }
                    if (i == 5) {
                        V = paras[i].toFloat();
                    }
                }
            }

            saveParaVar();

            GetInfo();
        }
    }
}

bool Robot::getPara(QString gcode)
{
    QStringList paras = gcode.split(" ");

    if (paras[0].indexOf("G01") < 0 && paras[0].indexOf("G1") < 0 && paras[0].indexOf("M203") < 0 && paras[0].indexOf("M204") < 0 && paras[0].indexOf("M205") < 0)
        return false;

    old_X = X;
    old_Y = Y;
    old_Z = Z;

    for (int i = 0; i < paras.size(); ++i)
    {
        QString para = paras.at(i);
        float value = para.mid(1).toFloat();
        if (para[0] == 'X')
            X = value;
        else if (para[0] == 'Y')
            Y = value;
        else if (para[0] == 'Z')
            Z = value;
        else if (para[0] == 'W')
            W = value;
        else if (para[0] == 'U')
            U = value;
        else if (para[0] == 'V')
            V = value;
        else if (para[0] == 'F')
        {
//            if (isSyncDelay == false)
            F = value;
        }
        else if (para[0] == 'A')
            A = value;
        else if (para[0] == 'S')
            S = value;
        else if (para[0] == 'E')
            E = value;
        else if (para[0] == 'J')
            J = value;
    }

    saveParaVar();

    scurve_tool.setMaxAcc(A);
    scurve_tool.setMaxVel(F);
    scurve_tool.setMaxJerk(J);
    scurve_tool.setVelStart(S);
    scurve_tool.setVelEnd(E);

    return true;
}

void Robot::calMoveTime()
{
    float xy = sqrt(pow(this->X - this->old_X, 2) + pow(this->Y - this->old_Y, 2));
    float xyz = sqrt(pow(xy, 2) + pow(this->Z - this->old_Z, 2));
    this->scurve_tool.p_target = xyz;
    this->scurve_tool.start();
}

bool Robot::checkSetSyncPathCmd(QString cmd)
{
    static const QRegularExpression syntax(QStringLiteral(R"(^SYNC\s*\(([^()]*)\)$)"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(cmd.trimmed());
    if (!match.hasMatch())
        return false;
    const auto values = match.captured(1);
    const auto parts = values.contains(',') ? values.split(',')
        : values.split(QRegularExpression(QStringLiteral(R"(\s+)")), Qt::SkipEmptyParts);
    float x = 0, y = 0, z = 0;
    if ((parts.size() != 2 && parts.size() != 3) ||
        !DeviceReplies::number(parts[0], &x) || !DeviceReplies::number(parts[1], &y) ||
        (parts.size() == 3 && !DeviceReplies::number(parts[2], &z)))
        return false;

    // The two-value syntax is the legacy speed and angle in degrees.
    const float radians = qDegreesToRadians(y);
    const auto vector = parts.size() == 3 ? QVector3D(x, y, z)
        : QVector3D(x * std::cos(radians), x * std::sin(radians), 0);
    if (!qIsFinite(vector.length()))
        return false;
    sync_vector = vector;
    path_vel = vector.length();
    path_angle = std::atan2(vector.y(), vector.x());
    syncVectorConfigured = true;
    return true;
}

QString Robot::syncGcode(QString cmd)
{
    if (!cmd.contains("SYNC"))
        return cmd;

    QString result = cmd;
    QStringList params = cmd.split(' ');

    old_X = X;
    old_Y = Y;
    old_Z = Z;

    if (cmd.contains("G01"))
    {
        // Extract the values of X, Y, Z, W, U, V, F, A, and J from the command string
        for (int i = 1; i < params.size(); i++)
        {
            QString param = params[i];
            if (param.startsWith("X"))
            {
                X = param.mid(1).toFloat();
            } else if (param.startsWith("Y"))
            {
                Y = param.mid(1).toFloat();
            } else if (param.startsWith("Z"))
            {
                Z = param.mid(1).toFloat();
            } else if (param.startsWith("W"))
            {
                W = param.mid(1).toFloat();
            } else if (param.startsWith("U"))
            {
                U = param.mid(1).toFloat();
            } else if (param.startsWith("V"))
            {
                V = param.mid(1).toFloat();
            } else if (param.startsWith("F"))
            {
                F = param.mid(1).toFloat();
            } else if (param.startsWith("A"))
            {
                A = param.mid(1).toFloat();
            } else if (param.startsWith("J"))
            {
                J = param.mid(1).toFloat();
            }
        }        

        if (robotModel == "Delta X 2")
        {
            const QVector3D target = calculateSyncPositionDeltaX2(cmd, QVector3D(X, Y, Z), sync_vector);
            return deltaX2SyncCommand(target, cmd);
        }

        QVector3D newPosition = calculateSyncPosition(QVector3D(old_X, old_Y, old_Z), QVector3D(X, Y, Z), sync_vector);

        if (robotModel == "Delta X S" || robotModel == "Delta X 3")
        {
            return QString("G01 X%1 Y%2 Z%3 W%4 F%5 A%6 S%7 E%8 J%9").arg(newPosition.x()).arg(newPosition.y()).arg(newPosition.z()).arg(W).arg(F).arg(A).arg(S).arg(E).arg(J);
        }
        else if (robotModel == "Delta X 1")
        {
            return QString("G01 X%1 Y%2 Z%3").arg(newPosition.x()).arg(newPosition.y()).arg(newPosition.z());
        }
    }
    return cmd;
}

QString Robot::synchronizedDwell(int milliseconds)
{
    if (!syncVectorConfigured)
        return {};
    if (milliseconds == 0 || sync_vector.isNull())
        return QString("G04 P%1").arg(milliseconds);

    const auto delta = sync_vector * (milliseconds / 1000.0f);
    QVector3D target = delta;
    if (robotModel == "Delta X 2") {
        if (!x2Firmware.isHomed())
            return {};
        const auto position = x2Firmware.commandPosition();
        target += QVector3D(position.x, position.y, position.z);
    } else if (absoluteMoveCoordinates) {
        target += QVector3D(X, Y, Z);
    }
    if (!qIsFinite(target.x()) || !qIsFinite(target.y()) || !qIsFinite(target.z()))
        return {};

    const auto axisWords = QString("G01 X%1 Y%2 Z%3 F")
        .arg(target.x(), 0, 'f', 4).arg(target.y(), 0, 'f', 4).arg(target.z(), 0, 'f', 4);
    const auto commandAtFeed = [&](double feed) { return axisWords + QString::number(feed, 'f', 4); };
    if (robotModel != "Delta X 2")
        return commandAtFeed(path_vel);

    using namespace Delta::Motion::X2;
    const auto settings = x2Firmware.settings();
    const double feedScale = settings.printerMode ? 60.0 : 1.0;
    const double desiredUs = milliseconds * 1000.0;
    const double toleranceUs = std::max(3000.0, desiredUs * 0.05);
    const double minimumFeed = std::clamp<double>(path_vel * 0.8, 0.1, kMaxVelocity);
    MoveTiming bestTiming;
    QString bestCommand;
    double bestError = std::numeric_limits<double>::max();
    auto evaluate = [&](double feed) {
        const QString command = commandAtFeed(feed * feedScale);
        auto timing = x2Firmware.previewLine(command.toStdString());
        if (timing.status != MoveStatus::Moved || !std::isfinite(timing.motionUs))
            return std::numeric_limits<double>::quiet_NaN();
        const double error = timing.motionUs - desiredUs;
        if (std::abs(error) < bestError) {
            bestError = std::abs(error);
            bestTiming = timing;
            bestCommand = command;
        }
        return error;
    };

    // The firmware's acceleration profile can make short moves slower at
    // higher feeds. Sample the range before refining each bracketed root.
    const double nominalError = evaluate(std::clamp<double>(path_vel, 0.1, kMaxVelocity));
    if (!std::isfinite(nominalError))
        return {};
    double previousFeed = minimumFeed;
    double previousError = evaluate(previousFeed);
    for (int sample = 1; sample <= 32 && bestError > 1000.0; ++sample) {
        const double feed = minimumFeed + (kMaxVelocity - minimumFeed) * sample / 32.0;
        const double error = evaluate(feed);
        if (std::isfinite(error) && std::isfinite(previousError) && (error < 0) != (previousError < 0)) {
            double low = previousFeed;
            double high = feed;
            for (int attempt = 0; attempt < 14 && bestError > 1000.0; ++attempt) {
                const double middle = (low + high) * 0.5;
                const double midError = evaluate(middle);
                if (!std::isfinite(midError))
                    break;
                if ((midError < 0) == (previousError < 0))
                    low = middle;
                else
                    high = middle;
            }
        }
        previousFeed = feed;
        previousError = error;
    }
    if (bestError > toleranceUs)
        return {};

    syncReplyDelayMs = qCeil(std::max(0.0, bestTiming.motionUs - bestTiming.okUs) / 1000.0);
    return bestCommand;
}

double Robot::calculateMovingTime(double distance)
{
    if (robotModel == "Delta X S" || robotModel == "Delta X 3")
    {
        scurve_tool.setMaxVel(F);
        scurve_tool.setMaxAcc(A);
        scurve_tool.setVelStart(S);
        scurve_tool.setVelEnd(E);
        scurve_tool.setMaxJerk(J);
        scurve_tool.p_target = distance;

        scurve_tool.start();

        return scurve_tool.t_target;
    }
    else if (robotModel == "Delta X 2")
    {
        // Distance-only fallback; synchronised moves use the full firmware
        // replica (calculateSyncPositionDeltaX2). Acceleration and begin/end
        // velocity come from M204/M205 as tracked by the replica.
        Delta::Motion::X2::Settings settings = x2Firmware.settings();
        settings.velocity = F;
        return Delta::Motion::X2::FirmwareModel::estimateDistanceUs(static_cast<float>(distance), settings) / 1e6;
    }
    else
    {
        float t1, t2, t3, t_total;
        float v_max = F;
        float a_max = A;
        float s = distance;

        t1 = (v_max) / a_max;
        t3 = (v_max) / a_max;

        float s1, s3;
        s1 = s3 = 0.5 * a_max * t1 * t1;

        if (s > s1 + s3)
        {
            float s2 = s - s1 - s3;
            t2 = s2 / v_max;

            t_total = t1 + t2 + t3;
        }
        else
        {
            float new_v_max = sqrt(a_max * s);
            float t1 = (new_v_max) / a_max;

            t_total = t1 * 2;
        }

        return t_total;
    }
    
}

QVector3D Robot::calculateSyncPosition(QVector3D robotPos, QVector3D objectPos, QVector3D beltVelocity, double tolerance) {
    double t, t_new, distance_initial, distance_new;
    QVector3D estimatedObjectPos;

    // Estimate the initial distance and travel time.
    distance_initial = (objectPos - robotPos).length();
    t = calculateMovingTime(distance_initial);
    estimatedObjectPos = objectPos + beltVelocity * t;

    for (int iteration = 0; iteration < kSyncIterationLimit; ++iteration) {
        // Update the object's predicted position.
        estimatedObjectPos = objectPos + beltVelocity * t;

        // Calculate the updated distance.
        distance_new = (estimatedObjectPos - robotPos).length();

        // Update the time estimate.
        t_new = calculateMovingTime(distance_new);

        // Check the termination condition.
        if (!std::isfinite(t_new) || std::abs(t_new - t) < tolerance) {
            break;
        }

        t = t_new;
    }

    return estimatedObjectPos;
}

double Robot::deltaX2NowUs() const
{
    return x2Clock.isValid() ? static_cast<double>(x2Clock.nsecsElapsed()) / 1000.0 : 0.0;
}

void Robot::trackDeltaX2Command(const QString& gcode)
{
    if (robotModel != "Delta X 2")
        return;

    using namespace Delta::Motion::X2;
    const double submittedAtUs = deltaX2NowUs();
    const MoveTiming timing = x2Firmware.applyLine(gcode.toStdString());
    if (timing.status != MoveStatus::Moved)
        return;

    // The firmware prints "Ok" before a move ends (AlmostDone), so the next
    // move is usually queued behind it and starts when the timer reaches it.
    const double startUs = std::max(submittedAtUs + serialTransferUs(static_cast<std::size_t>(gcode.size()) + 1),
                                    x2MotionEndsAtUs);
    x2MotionEndsAtUs = startUs + timing.motionUs;
}

double Robot::deltaX2ArrivalSeconds(const QString& moveCommand, double queuedUs, bool* reachable) const
{
    using namespace Delta::Motion::X2;
    const MoveTiming timing = x2Firmware.previewLine(moveCommand.toStdString());

    const double startDelayUs = std::max(serialTransferUs(static_cast<std::size_t>(moveCommand.size()) + 1),
                                         queuedUs);

    double motionUs = 0.0;
    bool accepted = true;
    switch (timing.status) {
    case MoveStatus::Moved:
        motionUs = timing.lastStepUs;
        break;
    case MoveStatus::NoMotion:
    case MoveStatus::NotMotion:
        break;
    default: {
        // The firmware will reject this target ("Unknown:"). Give the search a
        // finite seed from the straight-line distance, bounded to the cell size.
        accepted = false;
        const Point from = x2Firmware.currentPoint();
        const float dx = timing.target.x - from.x;
        const float dy = timing.target.y - from.y;
        const float dz = timing.target.z - from.z;
        Settings settings = x2Firmware.settings();
        settings.velocity = timing.velocity;
        const float distance = std::min(std::sqrt(dx * dx + dy * dy + dz * dz), 1000.0f);
        motionUs = FirmwareModel::estimateDistanceUs(distance, settings);
        break;
    }
    }
    if (reachable)
        *reachable = accepted;
    return (startDelayUs + motionUs) / 1e6;
}

QString Robot::deltaX2SyncCommand(const QVector3D& position, const QString& original) const
{
    // Keep the rotation (W) and speed (F) of the original line: the firmware
    // uses F for this move and the timing replica must see the same value.
    // Keep decimal precision stable: dropping trailing zeros changes UART
    // arrival time for otherwise adjacent targets and can create false roots.
    QString command = QString("G01 X%1 Y%2 Z%3")
        .arg(position.x(), 0, 'f', 4).arg(position.y(), 0, 'f', 4).arg(position.z(), 0, 'f', 4);
    const QStringList words = original.split(' ', Qt::SkipEmptyParts);
    for (const QString& word : words) {
        if (word.startsWith('W') || word.startsWith('F'))
            command += ' ' + word;
    }
    return command;
}

QVector3D Robot::calculateSyncPositionDeltaX2(const QString& original, QVector3D objectPos, QVector3D beltVelocity,
                                              double tolerance)
{
    // Find t such that the robot, sent to objectPos + v * t now, arrives after t.
    // Once the predicted target leaves the reachable cell the firmware rejects
    // the line anyway, and further iterations only move it farther away.
    // All trial commands refer to the same observation and queue snapshot.
    const double queuedUs = std::max(0.0, x2MotionEndsAtUs - deltaX2NowUs());
    bool reachable = true;
    double t = deltaX2ArrivalSeconds(deltaX2SyncCommand(objectPos, original), queuedUs, &reachable);
    if (!reachable)
        return objectPos + beltVelocity * static_cast<float>(t);

    // Timer/step quantization can make fixed-point iteration oscillate across
    // a jump. Once residuals straddle zero, refine the bracket and retain the
    // best evaluated command even when there is no exact fixed point.
    QVector3D best = objectPos;
    double bestResidual = t;
    struct Sample { double time, error; };
    Sample previous{0.0, t}, lower{}, upper{};
    bool bracketed = false;
    for (int iteration = 0; iteration < kSyncIterationLimit; ++iteration) {
        const QVector3D estimate = objectPos + beltVelocity * static_cast<float>(t);
        const double next = deltaX2ArrivalSeconds(deltaX2SyncCommand(estimate, original), queuedUs, &reachable);
        if (!std::isfinite(next))
            break;
        if (!reachable)  // the part leaves the cell first; let the firmware reject it
            return objectPos + beltVelocity * static_cast<float>(next);
        const Sample sample{t, next - t};
        const double residual = std::abs(sample.error);
        if (residual < bestResidual) {
            bestResidual = residual;
            best = estimate;
        }
        if (residual < tolerance)
            break;
        if (bracketed) {
            if ((sample.error < 0) == (lower.error < 0))
                lower = sample;
            else
                upper = sample;
        } else if ((sample.error < 0) != (previous.error < 0)) {
            bracketed = true;
            lower = sample.time < previous.time ? sample : previous;
            upper = sample.time < previous.time ? previous : sample;
        }
        previous = sample;
        if (bracketed) {
            if (upper.time - lower.time < 1e-7)
                break;
            t = (lower.time + upper.time) * 0.5;
        } else {
            t = next;
        }
    }
    return best;
}

QString Robot::GetInfo()
{
    jsonObject["id"] = ID();
    jsonObject["id_name"] = idName;
    jsonObject["home_x"] = home_X;
    jsonObject["home_y"] = home_Y;
    jsonObject["home_z"] = home_Z;
    jsonObject["home_w"] = home_W;
    jsonObject["home_u"] = home_U;
    jsonObject["home_v"] = home_V;

    jsonObject["x"] = X;
    jsonObject["y"] = Y;
    jsonObject["z"] = Z;
    jsonObject["w"] = W;
    jsonObject["u"] = U;
    jsonObject["v"] = V;

    jsonObject["F"] = F;
    jsonObject["A"] = A;
    jsonObject["S"] = S;
    jsonObject["E"] = E;
    jsonObject["J"] = J;

    QJsonDocument jsonDocument;
    jsonDocument.setObject(jsonObject);
    QString jsonString = jsonDocument.toJson(QJsonDocument::Indented);

    emit infoReady(jsonString);

    return jsonString;
}

void Robot::saveParaVar()
{
    QHash<QString, QVariant> values;
    values.insert(QString("%1.X").arg(idName), X);
    values.insert(QString("%1.Y").arg(idName), Y);
    values.insert(QString("%1.Z").arg(idName), Z);
    values.insert(QString("%1.W").arg(idName), W);
    values.insert(QString("%1.U").arg(idName), U);
    values.insert(QString("%1.V").arg(idName), V);
    values.insert(QString("%1.F").arg(idName), F);
    values.insert(QString("%1.A").arg(idName), A);
    values.insert(QString("%1.J").arg(idName), J);
    values.insert(QString("%1.OLD_X").arg(idName), old_X);
    values.insert(QString("%1.OLD_Y").arg(idName), old_Y);
    values.insert(QString("%1.OLD_Z").arg(idName), old_Z);
    VariableManager::instance().updateBatchScoped(
        ProjectName, values, VariableManager::Persistence::Runtime);
}

QString Robot::SetInput(int pin)
{
    QString gcode = QString("M07 I%1").arg(pin);
    QString state = SendGcode(gcode);
    QStringList paras = state.split(" ");
    for (QString para : paras)
    {
        if (para[0] == 'V') {
            return para.mid(1);
        }
    }

    return "";
}

void Robot::SetOutput(int pin, bool state)
{
    QString gcode;
    if (state != 0) {
        gcode = QString("M03 S%1").arg(pin);
    } else {
        gcode = QString("M05 S%1").arg(pin);
    }
    SendGcode(gcode);
}

void Robot::GoHome()
{
    SendGcode("G28");
    SendGcode("Position");
}

void Robot::Sleep(int time_ms=1000, bool sync=false)
{
    SendGcode(QString("G04 P%1%2").arg(time_ms).arg(sync ? " SYNC" : ""));
}

void Robot::Move(float x, float y, float z, float w = 0, float u = 0, float v = 0, float f = 0, float a = 0, float s = 0, float e = 0, float j = 0, bool sync = false, float time_offset = 0)
{
    old_X = X;
    old_Y = Y;
    old_Z = Z;

    X = x;
    Y = y;
    Z = z;
    QString gcode = QStringLiteral("G01 X%1 Y%2 Z%3").arg(X).arg(Y).arg(Z);
    if (w != 0.0f)
    {
        W = w;
        gcode += " W" + QString::number(W);
    }
    if (u != 0.0f)
    {
        U = u;
        gcode += " U" + QString::number(U);
    }
    if (v != 0.0f)
    {
        V = v;
        gcode += " V" + QString::number(V);
    }
    if (f != 0.0f)
    {
        F = f;
        scurve_tool.setMaxVel(F);
        gcode += " F" + QString::number(F);
    }
    if (a != 0.0f)
    {
        A = a;
        scurve_tool.setMaxAcc(A);
        gcode += " A" + QString::number(A);
    }
    if (s != 0.0f)
    {
        S = s;
        scurve_tool.setVelStart(S);
        gcode += " S" + QString::number(S);
    }
    if (e != 0.0f)
    {
        E = e;
        scurve_tool.setVelEnd(E);
        gcode += " E" + QString::number(E);
    }
    if (j != 0.0f)
    {
        J = j;
        scurve_tool.setMaxJerk(J);
        gcode += " J" + QString::number(J);
    }

    if (!sync)
    {
        SendGcode(gcode);
    }
    else
    {
        float new_x, new_y;
        std::pair<double, double> new_point = scurve_tool.find_sync_point(old_X, old_Y, old_Z, X, Y, Z, path_vel, path_angle, time_offset);
        new_x = round(float(new_point.first) * 100) / 100;
        new_y = round(float(new_point.second) * 100) / 100;

        SendGcode(QString("G01 X%1 Y%2 Z%3 W%4 F%5 A%6 S%7 E%8 J%9").arg(new_x).arg(new_y).arg(Z).arg(W).arg(F).arg(A).arg(S).arg(E).arg(J));
    }
}

void Robot::MoveStep(QString direction, float step) {
    direction = direction.toLower();
    if (direction == "left") {
        QString pos = "X" + QString::number(X - step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "right") {
        QString pos = "X" + QString::number(X + step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "forward") {
        QString pos = "Y" + QString::number(Y + step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "backward") {
        QString pos = "Y" + QString::number(Y - step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "up") {
        QString pos = "Z" + QString::number(Z + step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "down") {
        QString pos = "Z" + QString::number(Z - step);
        SendGcode("G01 " + pos);
    }
}

void Robot::MovePoint(QVector3D point)
{
    // A held jog step repeats the current end velocity and jerk on every line.
    Move(point.x(), point.y(), point.z(), 0, 0, 0, 0, 0, 0, E, J);
}

void Robot::SetRobotModel(QString robot)
{
    robotModel = robot;
}

bool Robot::checkJoggingCmd(QString cmd)
{
    QRegularExpression re("^\\s*jogging\\s*\\(\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*,\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*,\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*\\)\\s*$");

    QRegularExpressionMatch match = re.match(cmd);
    if (!match.hasMatch()) {
        // The format is invalid.
        return false;
    }

    // Convert a successful match to a floating-point value.
    float x = match.captured(1).toDouble();
    float y = match.captured(2).toDouble();
    float z = match.captured(3).toDouble();

    StepVector.setX(x);
    StepVector.setY(y);
    StepVector.setZ(z);

    return true;
}



void Robot::ProcessNextMove()
{
    if (IsGcodeDone == false || StepVector == QVector3D(0,0,0))
        return;

    QVector3D desPoint = StepVector + QVector3D(X, Y, Z);
    MovePoint(desPoint);
}
