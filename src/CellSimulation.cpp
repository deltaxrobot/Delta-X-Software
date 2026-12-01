#include "CellSimulation.h"
#include <QHash>
#include <QLineF>
#include <QMutexLocker>
#include <QRegularExpression>
#include <cmath>
#include <opencv2/imgproc.hpp>
namespace
{
QMutex registryMutex;
QHash<QString, std::weak_ptr<CellSimulation>> registry;
} // namespace
std::shared_ptr<CellSimulation> CellSimulation::create(const QString& scope, bool conveyorPacking)
{
    QMutexLocker lock(&registryMutex);
    if (auto existing = registry.value(scope).lock())
        return existing;
    auto model = std::shared_ptr<CellSimulation>(new CellSimulation(conveyorPacking));
    registry[scope] = model;
    return model;
}
std::shared_ptr<CellSimulation> CellSimulation::find(const QString& scope)
{
    QMutexLocker lock(&registryMutex);
    return registry.value(scope).lock();
}
CellSimulation::CellSimulation(bool moving) : conveyorPacking(moving)
{
    Automation::Recipe recipe;
    recipe.kind = Automation::Kind::Pack;
    recipe.destination = {40, -30, -250, 0, 0, 0};
    recipe.destinationGrid = {2, 3, 1, 30, 30, 10};
    configureTray(recipe);
    refill();
}
void CellSimulation::refill()
{
    parts.clear();
    available.clear();
    for (int i = 0; i < 6; ++i)
    {
        parts.append(conveyorPacking ? QPointF(-80, -85 + i * 32) : QPointF(-105 + (i % 2) * 43 + (i % 3) * 2, -60 + (i / 2) * 55));
        available.append(true);
    }
}
MultiVision::Config CellSimulation::cameraConfig(const QString& scope)
{
    MultiVision::Config c;
    c.id = "feeder";
    c.name = "Feeder camera";
    c.source = "Simulation";
    c.address = scope;
    c.blobs = true;
    c.minArea = 120;
    c.maxArea = 2000;
    c.fps = 20;
    c.confirmFrames = 2;
    c.geometry = {{"width", 640},
                  {"height", 480},
                  {"mapping", QJsonObject{{"matrix", QJsonArray{.4, 0, -140, 0, .4, -96, 0, 0, 1}},
                                          {"width", 640},
                                          {"height", 480},
                                          {"target", "robot0"}}}};
    if(auto model=find(scope); model && model->snapshot()["inclined"].toBool()) {
        auto geometry=c.geometry; auto mapping=geometry["mapping"].toObject();
        mapping["matrix"]=QJsonArray{.4,.04,-150,.015,.4,-96,.0003,-.0001,1};
        geometry["mapping"]=mapping; c.geometry=geometry;
    }
    return c;
}
bool CellSimulation::setInclined(bool enabled,QString* error) {
    QMutexLocker lock(&mutex);
    if(held>=0 || totalPlaced || cakeVelocity || boxVelocity) {
        if(error) *error="Reset and stop the scene before changing its geometry";
        return false;
    }
    inclined=enabled; return true;
}
bool CellSimulation::configureTray(const Automation::Recipe& r, QString* error)
{
    QMutexLocker lock(&mutex);
    auto fail = [&](QString message)
    {
        if (error)
            *error = message;
        return false;
    };
    if (held >= 0)
        return fail("Release the held part before changing the tray");
    if (r.axes != 3 || r.destinationGrid.layers != 1)
        return fail("This scene supports a planar tray and a 3-axis robot");
    if (r.destinationGrid.rows < 1 || r.destinationGrid.columns < 1 ||
        r.destinationGrid.rows * r.destinationGrid.columns > 100)
        return fail("Use a tray with 1–100 pockets");
    QVector<QPointF> next;
    QVector<double> heights;
    const auto b = r.destinationGrid.basis;
    if (b.size() != 9)
        return fail("Invalid tray basis");
    for (int row = 0; row < r.destinationGrid.rows; ++row)
        for (int col = 0; col < r.destinationGrid.columns; ++col)
        {
            const auto x = r.destination.x + b[0].toDouble() * col * r.destinationGrid.dx +
                           b[1].toDouble() * row * r.destinationGrid.dy;
            const auto y = r.destination.y + b[3].toDouble() * col * r.destinationGrid.dx +
                           b[4].toDouble() * row * r.destinationGrid.dy;
            if (!std::isfinite(x) || !std::isfinite(y) || x < 15 || x > 155 || y < -85 || y > 85)
                return fail("Tray extends outside the simulated placement area");
            next.append({x, y});
            heights.append(r.destination.z+b[6].toDouble()*col*r.destinationGrid.dx+b[7].toDouble()*row*r.destinationGrid.dy);
        }
    for (int i = 0; i < next.size(); ++i)
        for (int j = 0; j < i; ++j)
            if (QLineF(next[i], next[j]).length() < 15)
                return fail("Tray pockets overlap; use at least 15 mm spacing");
    if (r.source.z < -300 || r.source.z > -220 || r.destination.z < -300 || r.destination.z > -220)
        return fail("Contact heights must be between -300 and -220 mm in this scene");
    if (occupied.contains(true))
    {
        if (next == pockets && heights == pocketZ && pickZ == r.source.z && placeZ == r.destination.z)
            return true;
        return fail("Reset the scene before changing a tray containing parts");
    }
    pockets = next; pocketZ=heights;
    occupied.fill(false, pockets.size());
    pickZ = r.source.z;
    placeZ = r.destination.z;
    return true;
}
void CellSimulation::enableSceneClock()
{
    QMutexLocker lock(&mutex);
    sceneClock.start();sceneNanoseconds=0;
}
void CellSimulation::advanceSceneClock() const
{
    if(!sceneClock.isValid() || !scene)return;
    const auto now=sceneClock.nsecsElapsed();
    scene->advance(double(now-sceneNanoseconds)*1e-9);
    sceneNanoseconds=now;
}
bool CellSimulation::configureScene(const QJsonObject& layout, QString* error)
{
    QMutexLocker lock(&mutex);
    QString issue = WorkcellScene::validate(layout);
    if (scene) {
        const auto state = scene->snapshot();
        if (state["held"].toBool() || state["moving"].toBool() || state["speed"].toDouble()!=0)
            issue = "Stop the robot and conveyor, then release the part before editing";
    }
    if (!issue.isEmpty()) {
        if (!scene) scene = std::make_unique<WorkcellScene>(QJsonObject{});
        if (error) *error = issue;
        return false;
    }
    const auto connected = scene ? scene->snapshot()["connected"].toArray() : QJsonArray{};
    scene=std::make_unique<WorkcellScene>(layout);
    for(const auto& id:connected)scene->setConnected(id.toString(),true);
    return true;
}
bool CellSimulation::setDeviceConnected(const QString& id,bool enabled)
{
    QMutexLocker lock(&mutex);advanceSceneClock();return scene && scene->setConnected(id,enabled);
}
FirmwareMotion::State CellSimulation::motionState(const QString& robot) const
{
    QMutexLocker lock(&mutex);
    advanceSceneClock();
    return scene && robot=="robot0" ? scene->motionState() : FirmwareMotion::State{};
}
bool CellSimulation::customScene() const
{
    QMutexLocker lock(&mutex);return bool(scene);
}
void CellSimulation::advance(double seconds)
{
    QMutexLocker lock(&mutex);
    if(scene){if(sceneClock.isValid())advanceSceneClock();else scene->advance(seconds);return;}
    if (!conveyorPacking || !std::isfinite(seconds) || seconds <= 0) return;
    simulationTime += seconds;
    encoderPosition += cakeVelocity * seconds;
    if (following) { pose.x += followVelocity.x() * seconds; pose.y += followVelocity.y() * seconds; pose.z += followZ * seconds; }
    for (int i = 0; i < parts.size(); ++i) {
        if (i == held) continue;
        parts[i].ry() += cakeVelocity * seconds / (inclined ? std::hypot(1.,.08) : 1);
        if (parts[i].y() > 115) {
            if (available[i]) ++missedParts;
            parts[i].setY(-115);
            available[i] = !feedJammed;
        }
    }
    if (boxVelocity > 0 && !noBoxes) {
        const double previous = boxPosition;
        boxPosition += boxVelocity * seconds;
        // Spaced boxes cross a single station. The guide assumes repeatable mechanical registration.
        if (previous < 0 && boxPosition >= 0) boxAtStation = true;
        if (boxPosition >= 28) {
            if (boxAtStation) {
                int count = 0; for (bool pocket : occupied) count += pocket;
                completedBoxes.append(count);
                if (count == pockets.size()) ++boxesCompleted;
            }
            boxAtStation = false;
            occupied.fill(false, pockets.size());
            boxPosition = -70;
        }
    }
}
bool CellSimulation::reset(QString* error)
{
    QMutexLocker lock(&mutex);
    if (held >= 0)
    {
        if (error)
            *error = "Reconcile the held part before resetting the scene";
        return false;
    }
    refill();
    occupied.fill(false, pockets.size());
    pose = {0, 0, -200, 0, 0, 0};
    commands = feeds = grips = 0;
    cakeVelocity = boxVelocity = encoderPosition = 0;
    boxPosition = -70; boxAtStation = false; following = false; followVelocity = {};
    boxesCompleted = totalPlaced = missedParts = 0;
    completedBoxes = {};
    encoderOnline = true; sensorStuck = sensorChatter = noBoxes = false; simulationTime = 0;
    lastError.clear();
    lastCommand.clear();
    vibrating = false;
    missGrip = false;
    cameraOnline = true;
    feedJammed = false;
    absolute = true;
    return true;
}
void CellSimulation::fault(const QString& name, bool enabled)
{
    QMutexLocker lock(&mutex);
    if (name == "encoder") encoderOnline = !enabled;
    else if (name == "sensor") sensorStuck = enabled;
    else if (name == "chatter") sensorChatter = enabled;
    else if (name == "boxes") noBoxes = enabled;
    else if (name == "remove-box") { boxAtStation = false; boxPosition = -70; }
    else if (name == "camera")
        cameraOnline = !enabled;
    else if (name == "grip")
        missGrip = enabled;
    else if (name == "jam")
        feedJammed = enabled;
    else if (name == "empty")
        available.fill(false);
    else if (name == "release")
    {
        if (held >= 0)
        {
            available[held] = true;
            held = -1;
        }
    }
}
QString CellSimulation::command(const QString& device, const QString& input)
{
    QMutexLocker lock(&mutex);
    advanceSceneClock();
    if(scene)return scene->command(device,input);
    ++commands;
    if (!device.startsWith("encoder")) { lastCommand = input; lastError.clear(); }
    auto fail = [&](QString problem)
    {
        lastError = problem;
        return "error: " + problem;
    };
    const auto text = input.trimmed().toUpper();
    const auto opcode = text.section(' ', 0, 0);
    if (conveyorPacking && device == "encoder0" && (opcode == "M317" || opcode == "M422"))
        return "Ok";
    if (conveyorPacking && (device == "conveyor0" || device == "conveyor1")) {
        if (opcode != "M311" && opcode != "M313" && opcode != "M401") return fail("Unsupported conveyor command");
        bool ok = false; double speed = text.section(' ', 1).toDouble(&ok);
        if (opcode == "M401" && text.endsWith(":0")) { ok = true; speed = 0; }
        if (!ok || !std::isfinite(speed) || speed < 0 || speed > 500) return fail("Invalid belt speed");
        if (device == "conveyor1" && speed > 0 && (held >= 0 || pose.z < -210)) return fail("Retract and release the cake before moving boxes");
        if (device == "conveyor0") cakeVelocity = speed; else boxVelocity = speed;
        return "Ok";
    }
    if (device != "robot0") {
        if (text == "M205 S0" || text == "M311 0" || text == "M313 0" || text == "M323" || (opcode == "M401" && text.endsWith(":0"))) return "Ok";
        return fail("Device does not exist in this simulation");
    }
    if (opcode == "SYNC" && conveyorPacking) {
        auto vector = text.mid(4).trimmed(); vector.remove('('); vector.remove(')');
        const auto components = vector.split(',');
        if (components.size() != 3) return fail("SYNC requires three velocity components");
        bool xok=false,yok=false,zok=false;
        const double x=components[0].toDouble(&xok), y=components[1].toDouble(&yok), z=components[2].toDouble(&zok);
        if (!xok || !yok || !zok || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return fail("Invalid XYZ tracking velocity");
        followVelocity={x,y}; followZ=z; return "Ok";
    }
    if (opcode == "M07" && conveyorPacking) {
        if (text != "M07 I0") return fail("Only I0 (box sensor) is simulated");
        return (sensorChatter ? (int(simulationTime * 40) % 2 == 1) : boxAtStation || sensorStuck) ? "1" : "0";
    }
    if (opcode == "G90")
    {
        absolute = true;
        return "Ok";
    }
    if (opcode == "G91")
    {
        absolute = false;
        return "Ok";
    }
    if (opcode == "G28")
    {
        pose = {0, 0, -200, 0, 0, 0};
        return "Ok";
    }
    if (opcode == "POSITION" || opcode == "M114")
        return QString("X:%1 Y:%2 Z:%3 W:0 U:0 V:0").arg(pose.x).arg(pose.y).arg(pose.z);
    if (opcode == "G0" || opcode == "G00" || opcode == "G1" || opcode == "G01")
    {
        auto next = pose;
        static QRegularExpression axes(
            "([XYZWUVF])\\s*([-+]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:E[-+]?[0-9]+)?)");
        auto matches = axes.globalMatch(text);
        while (matches.hasNext())
        {
            auto match = matches.next();
            const auto axis = match.captured(1);
            const double value = match.captured(2).toDouble();
            if (!std::isfinite(value))
                return fail("Invalid motion coordinate");
            if (axis == "X")
                next.x = absolute ? value : pose.x + value;
            else if (axis == "Y")
                next.y = absolute ? value : pose.y + value;
            else if (axis == "Z")
                next.z = absolute ? value : pose.z + value;
            else if (axis != "F" && value != 0)
                return fail("The simulated robot has three axes");
        }
        if (next.x < -160 || next.x > 160 || next.y < -100 || next.y > 100 || next.z < -310 ||
            next.z > -180)
            return fail("Motion exceeds the simulated robot workspace");
        if (QLineF({pose.x, pose.y}, {next.x, next.y}).length() > 3 && qMin(pose.z, next.z) < -210)
            return fail("Retract to Safe Z before travelling between pockets");
        pose = next;
        following = conveyorPacking && text.endsWith("SYNC");
        return "Ok";
    }
    if (opcode == "M03" || opcode == "M3" || opcode == "M05" || opcode == "M5" || opcode == "M6")
    {
        following = false;
        static QRegularExpression port("\\bD([0-9]+)\\b");
        const auto channel = port.match(text);
        const int id = channel.hasMatch() ? channel.captured(1).toInt() : 0;
        const bool on = opcode == "M03" || opcode == "M3";
        if (id == 1)
        {
            vibrating = on;
            if (on)
            {
                ++feeds;
                if (!feedJammed && held < 0)
                {
                    bool remaining = false;
                    for (bool item : available)
                        remaining |= item;
                    if (!remaining)
                        refill();
                }
            }
            return "Ok";
        }
        if (id != 0)
            return fail("Only D0 (gripper) and D1 (feeder) are simulated");
        if (on)
        {
            if (held >= 0)
                return "Ok";
            if (missGrip)
            {
                missGrip = false;
                return "Ok";
            }
            if (vibrating)
                return fail("Stop the feeder before gripping");
            if (conveyorPacking && (!boxAtStation || boxVelocity != 0)) return fail("No stationary box available for this cake");
            if (std::abs(pose.z - (pickZ+(inclined ? .12*pose.x+.08*pose.y : 0))) < 1)
                for (int i = 0; i < parts.size(); ++i)
                    if (available[i] && QLineF(parts[i], {pose.x, pose.y}).length() < 5)
                    {
                        held = i;
                        available[i] = false;
                        ++grips;
                        break;
                    }
        }
        else if (held >= 0)
        {
            if (conveyorPacking && (!boxAtStation || boxVelocity != 0)) return fail("Box absent or moving during placement");
            int pocket = -1;
            for (int i = 0; i < pockets.size(); ++i)
                if (QLineF(pockets[i], {pose.x, pose.y}).length() < 3)
                    pocket = i;
            if (pocket < 0 || std::abs(pose.z - pocketZ.value(pocket,placeZ)) > 1)
                return fail("Release must happen at a tray pocket contact pose");
            if (occupied[pocket])
                return fail("The tray pocket is occupied");
            occupied[pocket] = true;
            ++totalPlaced;
            held = -1;
        }
        return "Ok";
    }
    if (opcode == "M84" || opcode == "M85" || opcode == "M203" || opcode == "M204" ||
        opcode == "M205") { following = false; return "Ok"; }
    return fail("Unsupported simulated command: " + opcode);
}
cv::Mat CellSimulation::cameraFrame() const
{
    QMutexLocker lock(&mutex);
    advanceSceneClock();
    if(scene)return scene->image();
    if (!cameraOnline)
        return {};
    cv::Mat image(480, 640, CV_8UC3, cv::Scalar(22, 27, 34));
    for (int i = 0; i < parts.size(); ++i)
        if (available[i])
        {
            const int x = qRound((parts[i].x() + 140) / .4), y = qRound((parts[i].y() + 96) / .4);
            cv::rectangle(image, {x - 15, y - 9, 31, 19}, cv::Scalar(226, 233, 241), cv::FILLED);
        }
    if(inclined) {
        cv::Mat warped;
        cv::Mat base=(cv::Mat_<double>(3,3)<<.4,0,-140,0,.4,-96,0,0,1);
        cv::Mat oblique=(cv::Mat_<double>(3,3)<<.4,.04,-150,.015,.4,-96,.0003,-.0001,1);
        cv::warpPerspective(image,warped,oblique.inv()*base,image.size(),cv::INTER_LINEAR,cv::BORDER_CONSTANT,cv::Scalar(22,27,34));
        return warped;
    }
    return image;
}
QJsonObject CellSimulation::snapshot() const
{
    QMutexLocker lock(&mutex);
    advanceSceneClock();
    if(scene)return scene->snapshot();
    QJsonArray p, s;
    int remaining = 0, placed = 0;
    for (int i = 0; i < parts.size(); ++i)
    {
        p.append(
            QJsonObject{{"x", parts[i].x()}, {"y", parts[i].y()}, {"z",pickZ+(inclined ? .12*parts[i].x()+.08*parts[i].y() : 0)}, {"available", available[i]}});
        remaining += available[i];
    }
    for (int i = 0; i < pockets.size(); ++i)
    {
        s.append(
            QJsonObject{{"x", pockets[i].x()}, {"y", pockets[i].y()}, {"z",pocketZ.value(i,placeZ)}, {"occupied", occupied[i]}});
        placed += occupied[i];
    }
    return {{"conveyorPacking", conveyorPacking}, {"inclined",inclined}, {"followingZ",followZ},
            {"cakeSpeed", cakeVelocity}, {"boxSpeed", boxVelocity},
            {"encoder", encoderPosition}, {"encoderOnline", encoderOnline},
            {"boxPresent", sensorChatter ? (int(simulationTime * 40) % 2 == 1) : boxAtStation || sensorStuck}, {"boxPhysical", boxAtStation},
            {"boxPosition", boxPosition}, {"boxesCompleted", boxesCompleted},
            {"totalPlaced", totalPlaced}, {"completedBoxes", completedBoxes}, {"missedParts", missedParts},
            {"parts", p},
            {"pockets", s},
            {"remaining", remaining},
            {"placed", placed},
            {"capacity", pockets.size()},
            {"held", held >= 0},
            {"x", pose.x},
            {"y", pose.y},
            {"z", pose.z},
            {"commands", commands},
            {"feeds", feeds},
            {"grips", grips},
            {"cameraOnline", cameraOnline},
            {"vibrating", vibrating},
            {"lastCommand", lastCommand},
            {"error", lastError}};
}
