#include "WorkcellScene.h"
#include "WorkcellProjection.h"
#include <QJsonArray>
#include <QLineF>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <cmath>
#include <opencv2/imgproc.hpp>

QStringList WorkcellScene::deviceIds()
{
    return {"robot0", "conveyor0", "camera0", "encoder0"};
}
QString WorkcellScene::label(const QString& id)
{
    if (id == "robot0")
        return "Delta X 2";
    if (id == "conveyor0")
        return "Conveyor";
    if (id == "camera0")
        return "Camera";
    return "Encoder";
}
QJsonObject WorkcellScene::defaults(const QString& id)
{
    QJsonObject m{{"x", 0}, {"y", 0}, {"angle", 0}};
    if (id == "conveyor0")
    {
        m["length"] = 480;
        m["width"] = 75;
        m["contactZ"] = -280;
    }
    if (id == "robot0")
        m["y"] = 45;
    if (id == "camera0")
    {
        m["x"] = -65;
        m["fieldWidth"] = 240;
        m["height"] = CameraHeight;
    }
    if (id == "encoder0")
    {
        m["y"] = -35;
        m["mmPerCount"] = 0.1;
    }
    return m;
}
QJsonObject WorkcellScene::starter()
{
    QJsonObject s;
    for (const auto& id : deviceIds())
        if (id != "encoder0")
            s[id] = defaults(id);
    return s;
}
QJsonObject WorkcellScene::upstreamStarter()
{
    auto layout=starter();
    auto camera=layout["camera0"].toObject();
    camera["x"]=-108;camera["fieldWidth"]=96;
    layout["camera0"]=camera;
    return layout;
}
QJsonObject WorkcellScene::inclinedStarter()
{
    auto layout = upstreamStarter();
    auto belt = layout["conveyor0"].toObject(), camera = layout["camera0"].toObject();
    auto robot=layout["robot0"].toObject();
    robot["placeStand"]=QJsonArray{15,65,-275};
    layout["robot0"]=robot;
    belt["pitch"] = 8.;
    camera["tilt"] = 24.;
    camera["x"] = -203.;
    layout["conveyor0"] = belt;
    layout["camera0"] = camera;
    return layout;
}
QJsonObject WorkcellScene::diagonalStarter()
{
    auto layout = inclinedStarter();
    auto belt = layout["conveyor0"].toObject();
    belt["pitch"] = 0;
    belt["angle"] = 30;
    belt["continuousFeed"] = true;
    layout["conveyor0"] = belt;
    auto camera = layout["camera0"].toObject();
    const auto upstream = world(belt, {-128, 0});
    camera["x"] = upstream.x() - CameraHeight * std::tan(qDegreesToRadians(camera["tilt"].toDouble()));
    camera["y"] = upstream.y();
    layout["camera0"] = camera;
    return layout;
}
QJsonObject WorkcellScene::orientedStarter()
{
    auto cell = diagonalStarter();
    auto belt = cell["conveyor0"].toObject();
    belt["orientedParts"] = true;
    cell["conveyor0"] = belt;
    return cell;
}
QString WorkcellScene::validate(const QJsonObject& s)
{
    auto in = [](QJsonValue v, double low, double high)
    { return v.isDouble() && v.toDouble() >= low && v.toDouble() <= high; };
    for (const auto& id : deviceIds())
    {
        if (id == "encoder0" && !s.contains(id))
            continue;
        const auto m = s[id].toObject();
        if (m.isEmpty())
            return "Add " + label(id);
        if (!in(m["x"], -1000, 1000) || !in(m["y"], -1000, 1000) || !in(m["angle"], -180, 180))
            return "Invalid mount for " + label(id);
        if ((id=="conveyor0" && m.contains("pitch") && !in(m["pitch"],-20,20)) ||
            (id=="camera0" && m.contains("tilt") && !in(m["tilt"],-45,45))) return "Invalid inclination";
        if (id == "robot0" && m.contains("model") &&
            !QStringList{"Delta X 1", "Delta X 2", "Delta X S", "Delta X S V6", "Delta X S V4"}
                 .contains(m["model"].toString()))
            return "Unknown timing profile";
        if (id == "conveyor0" && (!in(m["length"], 100, 1500) || !in(m["width"], 25, 400) ||
                                  !in(m["contactZ"], -330, -200)))
            return "Invalid belt dimensions";
        if (id == "camera0" && m.contains("height") && !in(m["height"], 60, 600))
            return "Invalid camera height";
        if (id == "camera0" && !in(m["fieldWidth"], 40, 1200))
            return "Invalid camera field of view";
        if (id == "encoder0" && !in(m["mmPerCount"], 0.001, 10))
            return "Invalid encoder resolution";
    }
    for (const auto& id : s.keys())
        if (!deviceIds().contains(id))
            return "Unknown device: " + id;
    return {};
}
namespace
{
QPointF rotate(QPointF p, double degrees)
{
    const double a = degrees * std::acos(-1.) / 180.;
    return {p.x() * std::cos(a) - p.y() * std::sin(a), p.x() * std::sin(a) + p.y() * std::cos(a)};
}
QPointF origin(const QJsonObject& m)
{
    return {m["x"].toDouble(), m["y"].toDouble()};
}
double feedAngle(const QJsonObject& belt, const QJsonObject& robot)
{
    if (!belt["orientedParts"].toBool()) return 0;
    const double jointHeading = 5 + 160 * QRandomGenerator::global()->generateDouble();
    return jointHeading + robot["angle"].toDouble() - belt["angle"].toDouble();
}
double wrapped(double n, double length)
{
    return n - length * std::floor((n + length / 2) / length);
}
} // namespace
QPointF WorkcellScene::world(const QJsonObject& m, QPointF p)
{
    p.setX(p.x()*std::cos(qDegreesToRadians(m["pitch"].toDouble())));
    return origin(m) + rotate(p, m["angle"].toDouble());
}
QPointF WorkcellScene::local(const QJsonObject& m, QPointF p)
{
    auto q = rotate(p - origin(m), -m["angle"].toDouble());
    return {q.x()/std::cos(qDegreesToRadians(m["pitch"].toDouble())),q.y()};
}
WorkcellScene::WorkcellScene(const QJsonObject& config) : layout(config)
{
    timingModel = FirmwareMotion::model(layout["robot0"].toObject()["model"].toString("Delta X 2"));
    rates = FirmwareMotion::defaults(timingModel);
    if (layout.isEmpty())
        return;
    const auto belt = layout["conveyor0"].toObject();
    const int count = belt["orientedParts"].toBool() ? 4 : 6;
    for (int i = 0; i < count; ++i)
        parts.append({world(belt, {((i + .5) / count - .5) * belt["length"].toDouble(),
                                   ((i % 3) - 1) * belt["width"].toDouble() / 5}),
                      true, belt["contactZ"].toDouble(), 0, feedAngle(belt, layout["robot0"].toObject())});
    const WorkcellProjection projection(layout);
    for (auto& p : parts) p.z += projection.height(p.world.x(),p.world.y());
}
bool WorkcellScene::setConnected(const QString& id, bool enabled)
{
    if (!layout.contains(id) || id == "camera0")
        return false;
    if (enabled)
        online.insert(id);
    else
    {
        online.remove(id);
        if (id == "conveyor0")
        {
            speed = 0;
            positioning = false;
        }
        if (id == "robot0")
        {
            moving = false;
        }
    }
    return true;
}
void WorkcellScene::moveBelt(double distance)
{
    travel += distance;
    const auto belt = layout["conveyor0"].toObject();
    const double length = belt["length"].toDouble();
    for (int i = 0; i < parts.size(); ++i)
    {
        auto& p = parts[i];
        if (p.delivered && distance > 0 && belt["continuousFeed"].toBool())
        {
            // A fresh part enters when its feed slot returns to the inlet.
            const double phase = (i + .5) * length / parts.size() - length / 2 + travel;
            if (wrapped(phase, length) < wrapped(phase - distance, length) || distance >= length)
                p = {world(belt, {wrapped(phase - distance, length), ((i % 3) - 1) * belt["width"].toDouble() / 5}),
                     true, belt["contactZ"].toDouble(), 0, feedAngle(belt, layout["robot0"].toObject())};
        }
        if (p.onBelt)
        {
            auto q = local(belt, p.world);
            q.setX(wrapped(q.x() + distance, belt["length"].toDouble()));
            p.world = world(belt, q);
            p.z=belt["contactZ"].toDouble()+q.x()*std::sin(qDegreesToRadians(belt["pitch"].toDouble()));
        }
    }
}
void WorkcellScene::advance(double dt)
{
    if (!std::isfinite(dt) || dt <= 0)
        return;
    const double elapsed = dt;
    double step = speed * dt;
    if (positioning && std::abs(step) >= std::abs(target - travel))
    {
        step = target - travel;
        speed = 0;
        positioning = false;
    }
    if (step != 0)
        moveBelt(step);
    if (moving)
    {
        motionTime = std::min(motionTime + dt, motion.seconds);
        const auto pos =
            startPose.xyz + (goalPose.xyz - startPose.xyz) * motion.pathFraction(motionTime);
        xy = {pos.x(), pos.y()};
        z = pos.z();
        w = startPose.w + (goalPose.w - startPose.w) * motion.wFraction(motionTime);
        if (motionTime >= motion.seconds)
            moving = false;
    }
    advanceParts(elapsed);
}
void WorkcellScene::advanceParts(double seconds)
{
    const auto belt = layout["conveyor0"].toObject();
    for (int i = 0; i < parts.size(); ++i)
    {
        auto& part = parts[i];
        if (i == held)
        {
            part.world = world(layout["robot0"].toObject(), xy);
            part.z = z;
            part.angle = w + heldAngleOffset;
            continue;
        }
        if (part.onBelt)
            continue;
        const auto point = local(belt, part.world);
        const bool aboveBelt = std::abs(point.x()) <= belt["length"].toDouble() / 2 &&
                               std::abs(point.y()) <= belt["width"].toDouble() / 2;
        const auto robot=layout["robot0"].toObject();
        const auto stand=robot["placeStand"].toArray();
        const auto rp=local(robot,part.world);
        const bool onStand=stand.size()==3 && std::abs(rp.x()-stand[0].toDouble())<=23 &&
                           std::abs(rp.y()-stand[1].toDouble())<=19;
        const double surface = onStand ? stand[2].toDouble() : belt["contactZ"].toDouble() + (aboveBelt ? point.x()*std::sin(qDegreesToRadians(belt["pitch"].toDouble())) : -FloorDrop);
        constexpr double gravity = 9810; // mm/s²
        part.z -= part.fallSpeed * seconds + gravity * seconds * seconds / 2;
        part.fallSpeed += gravity * seconds;
        if (part.z <= surface)
        {
            part.z = surface;
            part.fallSpeed = 0;
            part.onBelt = aboveBelt && !onStand;
            if (onStand && !part.delivered)
            {
                part.delivered = true;
                lastPlacedHeading = std::remainder(belt["angle"].toDouble() + part.angle - robot["angle"].toDouble(), 360.);
                ++placedCount;
            }
        }
    }
}
QString WorkcellScene::command(const QString& id, const QString& input)
{
    if (!online.contains(id))
        return "error: " + id + " is offline";
    const auto words = input.simplified().toUpper().split(' ');
    const auto op = words.first();
    bool ok = false;
    const double value = words.value(1).toDouble(&ok);
    if (id == "encoder0")
    {
        if (op == "M316" || op == "M423")
        {
            encoderZero = travel;
            return "Ok";
        }
        if (op == "M317" || op == "M422")
            return "Ok";
    }
    if (id == "conveyor0")
    {
        if (words.size() != 2)
            return "error: expected one conveyor parameter";
        if (op == "M310" && ok && (value == 0 || value == 1 || value == 2))
        {
            speed = 0;
            positioning = false;
            return "Ok";
        }
        if ((op == "M311" || op == "M313") && ok && std::isfinite(value) && std::abs(value) <= 500)
        {
            if (op == "M313")
                positionSpeed = std::abs(value);
            else
            {
                speed = value;
                positioning = false;
            }
            return "Ok";
        }
        if (op == "M312" && ok && std::isfinite(value))
        {
            target = value;
            positioning = target != travel;
            speed = positioning ? std::copysign(positionSpeed, target - travel) : 0;
            return "Ok";
        }
    }
    if (id == "robot0")
    {
        if (op == "POSITION" || op == "M114")
            return QString("%1,%2,%3,%4").arg(xy.x()).arg(xy.y()).arg(z).arg(w);
        if (op == "G28")
        {
            xy = {};
            z = -238;
            w = 0;
            advanceParts(0);
            moving = false;
            return "Ok";
        }
        if (op == "G90" || op == "G91")
        {
            absolute = op == "G90";
            return "Ok";
        }
        if (op == "SYNC")
        {
            QString args = input.simplified().mid(4).trimmed();
            args.remove('(');
            args.remove(')');
            const auto coords = args.split(',');
            if (coords.size() != 3)
                return "error: expected XYZ velocity";
            double v[3];
            for (int i = 0; i < 3; ++i)
            {
                v[i] = coords[i].toDouble(&ok);
                if (!ok || !std::isfinite(v[i]))
                    return "error: invalid velocity";
            }
            syncVelocity = {v[0], v[1]};
            syncZ = v[2];
            return "Ok";
        }
        if (op == "G0" || op == "G00" || op == "G1" || op == "G01")
        {
            if (moving)
                return "error: robot is moving";
            double x = xy.x(), y = xy.y(), nextZ = z, nextW = w;
            auto nextRates = rates;
            const bool legacy = timingModel == FirmwareMotion::Model::X1 ||
                                timingModel == FirmwareMotion::Model::X2;
            for (auto word : words.mid(1))
            {
                if (word == "SYNC")
                    continue;
                const double n = word.mid(1).toDouble(&ok);
                if (!ok || !std::isfinite(n))
                    return "error: invalid move";
                double* axis = nullptr;
                if (word[0] == 'X')
                    axis = &x;
                else if (word[0] == 'Y')
                    axis = &y;
                else if (word[0] == 'Z')
                    axis = &nextZ;
                else if (word[0] == 'W')
                    axis = &nextW;
                else if (word[0] == 'F')
                    nextRates.f = n;
                else if (word[0] == 'A')
                {
                    if (!legacy)
                        nextRates.a = n;
                }
                else if (word[0] == 'S')
                {
                    if (!legacy)
                        nextRates.s = n;
                }
                else if (word[0] == 'E')
                {
                    if (!legacy)
                        nextRates.e = n;
                }
                else if (word[0] == 'J')
                {
                    if (!legacy)
                        nextRates.j = n;
                }
                else
                    return "error: unsupported virtual move parameter";
                if (axis)
                    *axis = absolute || (axis == &nextW && legacy) ? n : *axis + n;
            }
            FirmwareMotion::Pose from{{float(xy.x()), float(xy.y()), float(z)}, w};
            FirmwareMotion::Pose to{{float(x), float(y), float(nextZ)}, nextW};
            if (legacy)
                to.w = std::trunc(to.w);
            FirmwareMotion::Plan next;
            if (words.contains("SYNC"))
            {
                if (!FirmwareMotion::intercept(
                        timingModel, from, to,
                        {float(syncVelocity.x()), float(syncVelocity.y()), float(syncZ)}, nextRates,
                        to, next))
                    return "error: conveyor intercept is unreachable";
            }
            else
                next = FirmwareMotion::plan(timingModel, from, to, nextRates);
            if (!next.valid || std::hypot(to.xyz.x(), to.xyz.y()) > 160 || to.xyz.z() > -200 ||
                to.xyz.z() < -330)
                return "error: invalid motion or outside virtual envelope";
            startPose = from;
            goalPose = to;
            rates = nextRates;
            motion = std::move(next);
            motionTime = 0;
            moving = motion.seconds > 0;
            return "Ok";
        }
        if (op == "M03" || op == "M3" || op == "M05" || op == "M5")
        {
            if (words.size() > 2 || (words.size() == 2 && words[1] != "D0"))
                return "error: virtual gripper uses D0";
            const auto tip = world(layout["robot0"].toObject(), xy);
            if (op == "M03" || op == "M3")
            {
                lastGripError = -1;
                lastGripW = w;
                if (held < 0)
                    for (int i = 0; i < parts.size(); ++i)
                        if (std::abs(z - parts[i].z) <= 3 &&
                            QLineF(tip, parts[i].world).length() <= 6)
                        {
                            held = i;
                            lastGripError = QLineF(tip, parts[i].world).length();
                            heldAngleOffset = parts[i].angle - w;
                            parts[i].world = tip;
                            parts[i].onBelt = false;
                            parts[i].z = z;
                            parts[i].fallSpeed = 0;
                            break;
                        }
            }
            else if (held >= 0)
            {
                parts[held] = {tip, false, z, 0, w + heldAngleOffset};
                held = -1;
                advanceParts(0);
            }
            return "Ok";
        }
        if (FirmwareMotion::updateControllerRates(timingModel, input, rates))
            return "Ok";
        if (op == "M84")
        {
            moving = false;
            return "Ok";
        }
        if (op == "M85")
            return "Ok";
    }
    return "error: unsupported virtual command " + op;
}
cv::Mat WorkcellScene::image() const
{
    if (layout.isEmpty())
        return {};
    const auto camera = layout["camera0"].toObject(), belt = layout["conveyor0"].toObject();
    cv::Mat image(480, 640, CV_8UC3, cv::Scalar(22, 27, 34));
    if (camera["tilt"].toDouble()!=0 || belt["pitch"].toDouble()!=0 || belt["orientedParts"].toBool()) {
        const WorkcellProjection projection(layout);
        auto pixel=[&](QVector3D v) { const auto p=projection.pixel(v);return cv::Point(qRound(p.x()),qRound(p.y())); };
        const double l=belt["length"].toDouble()/2, b=belt["width"].toDouble()/2;
        const cv::Point corners[]{pixel(projection.surface(-l,-b)),pixel(projection.surface(l,-b)),
                                  pixel(projection.surface(l,b)),pixel(projection.surface(-l,b))};
        cv::fillConvexPoly(image,corners,4,cv::Scalar(48,54,60));
        for (int i=0;i<parts.size();++i) {
            if (i==held) continue;
            const auto& p=parts[i];
            QVector3D center(p.world.x(),p.world.y(),p.z-belt["contactZ"].toDouble());
            std::vector<cv::Point> outline;
            if (belt["orientedParts"].toBool()) {
                const double angle = qDegreesToRadians(p.angle);
                const auto along = projection.along * cos(angle) + projection.across * sin(angle);
                const auto across = projection.across * cos(angle) - projection.along * sin(angle);
                for (const auto& q : paddleOutline)
                    outline.push_back(pixel(center + along * q.x() + across * q.y()));
                cv::fillPoly(image, std::vector<std::vector<cv::Point>>{outline}, cv::Scalar(225,230,236), cv::LINE_AA);
                continue;
            }
            for(int j=0;j<32;++j) {
                const double theta=j*2*CV_PI/32, angle=qDegreesToRadians(p.angle);
                const auto x=6*cos(theta), y=4*sin(theta);
                outline.push_back(pixel(center+projection.along*(x*cos(angle)-y*sin(angle))+
                                        projection.across*(x*sin(angle)+y*cos(angle))));
            }
            cv::fillConvexPoly(image,outline,cv::Scalar(225,230,236),cv::LINE_AA);
        }
        return image;
    }
    const double scale = 640 / camera["fieldWidth"].toDouble();
    auto pixel = [&](QPointF worldPos, double magnification = 1.)
    {
        const auto p = local(camera, worldPos);
        return cv::Point(qRound(320 + p.x() * scale * magnification),
                         qRound(240 - p.y() * scale * magnification));
    };
    const double height = camera["height"].toDouble(CameraHeight);
    auto magnification = [&](double robotZ)
    {
        const double distance = height - (robotZ - belt["contactZ"].toDouble());
        return distance > 1 ? height / distance : 0.;
    };
    double l = belt["length"].toDouble() / 2, w = belt["width"].toDouble() / 2;
    cv::Point corners[] = {pixel(world(belt, {-l, -w})), pixel(world(belt, {l, -w})),
                           pixel(world(belt, {l, w})), pixel(world(belt, {-l, w}))};
    cv::fillConvexPoly(image, corners, 4, cv::Scalar(48, 54, 60));
    for (int i = 0; i < parts.size(); ++i)
        if (i != held)
        {
            const double magnify = magnification(parts[i].z);
            if (magnify == 0)
                continue;
            auto p = pixel(parts[i].world, magnify);
            cv::ellipse(
                image, p,
                {qMax(1, qRound(6 * scale * magnify)), qMax(1, qRound(4 * scale * magnify))},
                camera["angle"].toDouble() - belt["angle"].toDouble() - parts[i].angle, 0, 360,
                cv::Scalar(225, 230, 236), -1);
        }
    if (online.contains("robot0") && magnification(z) > 0)
    {
        cv::drawMarker(image, pixel(world(layout["robot0"].toObject(), xy), magnification(z)),
                       cv::Scalar(220, 105, 45), cv::MARKER_CROSS, 13, 2);
    }
    return image;
}
QJsonObject WorkcellScene::snapshot() const
{
    QJsonArray objects, connected;
    for (const auto& p : parts)
        objects.append(
            QJsonObject{{"x", p.world.x()}, {"y", p.world.y()}, {"z", p.z}, {"angle", p.angle}});
    for (const auto& id : online)
        connected.append(id);
    double encoder = 0;
    if (layout.contains("encoder0"))
    {
        const double resolution = layout["encoder0"].toObject()["mmPerCount"].toDouble();
        encoder = std::round((travel - encoderZero) / resolution) * resolution;
    }
    return {{"layout", layout},
            {"connected", connected},
            {"x", xy.x()},
            {"y", xy.y()},
            {"z", z},
            {"w", w},
            {"lastGripError", lastGripError},
            {"lastGripW", lastGripW},
            {"plannedSeconds", motion.seconds},
            {"parts", objects},
            {"moving", moving},
            {"speed", speed},
            {"travel", travel},
            {"encoder", encoder},
            {"held", held >= 0},
            {"heldIndex", held},
            {"placedCount", placedCount},
            {"lastPlacedHeading", lastPlacedHeading},
            {"cameraOnline", true},
            {"encoderOnline", online.contains("encoder0")}};
}
