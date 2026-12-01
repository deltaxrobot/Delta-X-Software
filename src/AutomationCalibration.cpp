#include "AutomationCalibration.h"
#include "AutomationWorkflow.h"
#include "ConveyorFrame.h"
#include "AutomationRecipe.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <cmath>
#include <opencv2/calib3d.hpp>

namespace Automation::Calibration
{
namespace
{
using V = cv::Vec3d;
using M = cv::Matx33d;
QJsonArray array(V v)
{
    return {v[0], v[1], v[2]};
}
V vec(const QJsonArray& a, int start = 0)
{
    return {a[start].toDouble(), a[start + 1].toDouble(), a[start + 2].toDouble()};
}
QJsonArray array(M m)
{
    QJsonArray a;
    for (double v : m.val)
        a.append(v);
    return a;
}
M matrix(QJsonArray a)
{
    M m;
    for (int i = 0; i < 9; ++i)
        m.val[i] = a[i].toDouble();
    return m;
}
M rotation(V axis, double degrees)
{
    cv::Mat out;
    cv::Rodrigues(axis * (degrees * CV_PI / 180), out);
    return M(out);
}
QJsonArray pose(const Pose& p)
{
    return {p.x, p.y, p.z, p.w, p.u, p.v};
}
Pose toPose(QJsonArray a)
{
    return {a[0].toDouble(), a[1].toDouble(), a[2].toDouble(),
            a[3].toDouble(), a[4].toDouble(), a[5].toDouble()};
}
QJsonObject jointValues(const Recipe& r, int robot, const QString& axis)
{
    return r.calibration.value(QString("joint/%1/%2").arg(robot).arg(axis))
        .toObject()
        .value("values")
        .toObject();
}
std::pair<M, V> chain(const QJsonArray& joints, const QJsonArray& angles)
{
    M R = M::eye();
    V t(0, 0, 0);
    for (int i = 0; i < joints.size(); ++i)
    {
        auto j = joints[i].toObject();
        V a = vec(j["axis"].toArray()), p = vec(j["origin"].toArray());
        M next = rotation(a, angles[i].toDouble() * j["scale"].toDouble(1));
        t += R * (p - next * p);
        R = R * next;
    }
    return {R, t};
}
QJsonArray joints(const Recipe& r, int robot, int axes)
{
    QJsonArray out;
    QStringList names{"W", "U", "V"};
    for (int i = 0; i < qBound(3, axes, 6) - 3; ++i)
        out.append(jointValues(r, robot, names[i]));
    return out;
}
QJsonObject recipeBinding(const Recipe& r)
{
    auto o = r.toJson();
    for (auto k : {"calibration", "dryRun", "commissioned", "id", "name"})
        o.remove(k);
    if(r.kind!=Kind::Path || r.pathToolEnabled)o.remove("pathToolEnabled");
    // Additive shared-conveyor settings have no effect on legacy camera-per-robot
    // programs. Keep their existing calibration digest byte-compatible.
    if(!r.sharedConveyor) {
        for(const auto& key:{"sharedConveyor","queueTravelMm","queueMaxAgeMs","queueMergeMm"}) o.remove(key);
        auto workers=o["workers"].toArray();
        for(int i=0;i<workers.size();++i) {
            auto w=workers[i].toObject();w.remove("conveyorFrame");w.remove("pickLeadMs");workers[i]=w;
        }
        o["workers"]=workers;
    }
    if(!r.movingPockets) {
        for(auto key:{"runContinuously","movingPockets","pocketPitch","pocketDatum","pocketX","pocketY","pocketZ","pocketTravel","outputMaxSpeed"})o.remove(key);
        auto workers=o["workers"].toArray();for(int i=0;i<workers.size();++i){auto w=workers[i].toObject();w.remove("outputFrame");w.remove("placeZone");w.remove("placeLeadMs");workers[i]=w;}o["workers"]=workers;
    }
    if(!r.controlBelts)for(auto key:{"controlBelts","inputDriveDevice","inputDriveOn","inputDriveOff","outputDriveDevice","outputDriveOn","outputDriveOff"})o.remove(key);
    if(!r.orientParts) {o.remove("orientParts");o.remove("directedAngle");}
    QJsonObject geometry;
    for (auto it = r.calibration.begin(); it != r.calibration.end(); ++it)
        if (it.key().startsWith("joint/") || it.key().startsWith("tool/") || it.key() == "angle" || it.key().startsWith("angle/"))
            geometry[it.key()] = it.value().toObject()["values"];
    o["kinematics"] = geometry;
    return o;
}
QStringList xyz{"X", "Y", "Z"}, six{"X", "Y", "Z", "W", "U", "V"};
} // namespace
static QJsonValue normalized(const QJsonValue& v)
{
    if (v.isDouble())
        return std::round(v.toDouble() * 1e6) / 1e6;
    if (v.isArray())
    {
        QJsonArray a;
        for (auto x : v.toArray())
            a.append(normalized(x));
        return a;
    }
    if (v.isObject())
    {
        auto o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it)
            it.value() = normalized(it.value());
        return o;
    }
    return v;
}
QString digest(const QJsonValue& v)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(
            QJsonDocument(QJsonArray{normalized(v)}).toJson(QJsonDocument::Compact),
            QCryptographicHash::Sha256)
            .toHex());
}
QVector<Task> tasks(const Recipe& r)
{
    QVector<Task> out;
    auto json = r.toJson();
    const auto use = catalog().value(int(r.kind) - 1);
    const bool multi = r.kind == Kind::MultiRobot;
    auto add = [&](QString key, QString title, QString method, QStringList columns,
                   QJsonObject binding, QString help, int fit = 3, int check = 2, double tol = .5)
    {
        if(binding.contains("sharedConveyor") && !binding["sharedConveyor"].toBool()) {
            binding.remove("sharedConveyor");binding.remove("coordinateTarget");
        }
        if (r.calibrationContext.contains("cell")) binding["cell"] = r.calibrationContext["cell"];
        if (r.calibrationContext.contains("layout")) binding["layout"] = r.calibrationContext["layout"];
        Task t{key, title, method, help, "mm", columns, binding, fit, check, tol};
        out.append(t);
    };
    QVector<Worker> ws = r.workers;
    if (!multi)
    {
        Worker w;
        w.robot = r.robot;
        w.axes = r.axes;
        ws = {w};
    }
    for (auto w : ws)
    {
        const auto robot = QString::number(w.robot);
        QJsonObject binding{{"robot", w.robot},
                            {"axes", w.axes},
                            {"hardware", r.calibrationContext["robots"].toObject()[robot]}};
        for (int axis = 0; axis < qBound(3, w.axes, 6) - 3; ++axis)
        {
            QString name = QStringList{"W", "U", "V"}[axis];
            add("joint/" + robot + "/" + name, "R" + robot + " · " + name, "joint",
                {"Cmd °", "Marker X", "Marker Y", "Marker Z"}, binding,
                "Sweep only this joint, with the other wrist joints at zero and XYZ fixed. Enter "
                "measured marker coordinates relative to the Cartesian wrist datum. Start at "
                "command 0; use an arc of 30–160°. Check samples must be separate measurements.",
                4, 2);
        }
        const auto js = joints(r, w.robot, w.axes);
        for (int i = 0; i < (multi ? 1 : r.tools.size()); ++i)
        {
            auto tool = r.tools.value(i);
            auto b = binding;
            b["joints"] = js;
            b["tip"] = QJsonArray{tool.dx, tool.dy, tool.dz};
            if (multi)
                b["tip"] = r.calibration.value("tool/" + robot + "/0")
                               .toObject()
                               .value("values")
                               .toObject()
                               .value("tip")
                               .toArray();
            add(QString("tool/%1/%2").arg(robot).arg(i),
                QString("R%1 · Tool %2").arg(robot).arg(i + 1), "tool",
                {"Flange X", "Flange Y", "Flange Z", "W", "U", "V", "Tip X", "Tip Y", "Tip Z"}, b,
                "Measure the actual tool tip at several joint poses. XYZ is the Cartesian wrist "
                "datum reported by the controller; Tip XYZ is independently measured in the same "
                "robot frame. Joint geometry must be solved first. Never enter tip coordinates as "
                "flange coordinates.");
            auto on = multi && !w.on.isEmpty() ? w.on : tool.on,
                 off = multi && !w.off.isEmpty() ? w.off : tool.off,
                 fb = multi ? w.feedback : tool.feedback;
            if(r.kind!=Kind::Path || r.pathToolEnabled)add(QString("io/%1/%2").arg(robot).arg(i),
                QString("R%1 · I/O %2").arg(robot).arg(i + 1), "check", {"Expected", "Observed"},
                {{"robot", w.robot},
                 {"on", on},
                 {"off", off},
                 {"feedback", fb},
                 {"timed", r.allowTimedGrip},
                 {"settleMs", r.settleMs},
                 {"expected", QJsonArray{"0", "1"}}},
                "Test held and released states with the configured output commands. Read the "
                "feedback signal, or enter physical observations for a timed tool. Both states "
                "must pass.",
                0, 2, 0);
        }
    }
    if (r.indexedBoxes) {
        add("box/io", "Box station · I/O", "check", {"Expected", "Observed"},
            {{"input", r.boxSensor}, {"cakeConveyor", r.cakeConveyor}, {"boxConveyor", r.boxConveyor},
             {"cakeSpeed", r.cakeSpeed}, {"boxSpeed", r.boxSpeed}, {"debounceMs", r.boxDebounceMs}, {"settleMs", r.boxSettleMs},
             {"expected", QJsonArray{"station-clear", "box-stopped", "box-departed", "cake-belt-running"}}},
            "Verify an empty box stops at the taught pattern, remains registered during filling, then leaves and clears the sensor. Check both conveyor outputs independently and measure stopping repeatability.", 0, 4, 0);
    }
    if(r.feederEnabled) {
        add("feeder/io", "Feeder · I/O", "check", {"Expected", "Observed"},
            {{"robot",r.robot},{"on",r.feederOn},{"off",r.feederOff},
             {"pulseMs",r.feederPulseMs},{"settleMs",r.feederSettleMs},
             {"expected",QJsonArray{"stopped","feeding"}}},
            "Observe the feeder stopped and feeding using its configured output channel. Verify pulse and settle timing against the camera and actual parts. Enter independent observations; this panel sends no output commands.",0,2,0);
    }
    auto point = [&](QString key, QString title, Pose p, int robot, int axes)
    {
        add(key, title, "point", six,
            {{"pose", pose(p)},
             {"robot", robot},
             {"axes", axes},
             {"joints", joints(r, robot, axes)},
             {"tool", r.calibration.value(QString("tool/%1/0").arg(robot)).toObject()["values"]},
             {"hardware", r.calibrationContext["robots"].toObject()[QString::number(robot)]}},
            "Teach the same contact/placement pose repeatedly using robot controls, then Capture "
            "or enter XYZ/W/U/V. Check uses new measurements. This measures repeatability; the "
            "final Trial measures achieved accuracy.",
            1, 2);
    };
    if (multi)
    {
        for (int i = 0; i < r.workers.size(); ++i)
        {
            auto w = r.workers[i];
            Pose p = r.source;
            p.z = w.pickZ;
            if(!r.sharedConveyor) point(QString("pose/pick%1").arg(i), QString("R%1 · Pick plane").arg(w.robot), p,
                  w.robot, w.axes);
            point(QString("pose/worker%1").arg(i), QString("R%1 · Place").arg(w.robot),
                  w.destination, w.robot, w.axes);
        }
    }
    else if (r.kind != Kind::Path)
    {
        point("pose/source", "Pick", r.source, r.robot, r.axes);
        point("pose/destination", "Place", r.destination, r.robot, r.axes);
    }
    const bool routes = r.kind == Kind::Sort || r.kind == Kind::Inspect || r.kind == Kind::Kit ||
                        r.kind == Kind::Assembly || r.kind == Kind::Machine ||
                        r.kind == Kind::Trace;
    if (routes)
        for (int i = 0; i < r.jobs.size(); ++i)
            point("pose/job" + QString::number(i), "Destination " + QString::number(i + 1),
                  r.jobs[i].destination, r.robot, r.axes);
    auto frame = [&](QString role)
    {
        add("frame/" + role,
            role == "source" ? "Input frame"
            : role == "path" ? "Path frame"
                             : "Output frame",
            "frame", {"Local X", "Local Y", "Local Z", "Robot X", "Robot Y", "Robot Z"},
            {{"robot", r.robot},
             {"grid", json[role + "Grid"]}, {"tiltedPlane",r.tiltedPlane},
             {"pose", json[role]},
             {"path", role == "path" ? json["path"] : QJsonValue()}},
            "Measure at least three non-collinear local/robot point pairs. Use separate check "
            "points. Apply sets the origin and basis of the tray, or transforms path waypoints. "
            "Joint angles stay in robot joint coordinates.",
            3, 2);
    };
    if (r.kind == Kind::Tray || r.kind == Kind::Assembly || r.kind == Kind::MultiTool)
        frame("source");
    if (r.kind == Kind::Pack || r.kind == Kind::Batch || r.kind == Kind::MultiTool || r.indexedBoxes)
        frame("destination");
    if (r.kind == Kind::Path)
        frame("path");
    if(multi && r.sharedConveyor) for(int i=0;i<r.workers.size();++i) {
        const auto& w=r.workers[i];
        add("frame/conveyor"+QString::number(i),QString("Conveyor → R%1").arg(w.robot),"frame",
            {"Conveyor X","Conveyor Y","Conveyor Z","Robot X","Robot Y","Robot Z"},
            {{"robot",w.robot},{"axes",w.axes},{"tracking",r.inputBelt.tracking},
             {"frame",w.conveyorFrame},{"joints",joints(r,w.robot,w.axes)},
             {"tool",r.calibration[QString("tool/%1/0").arg(w.robot)].toObject()["values"]},
             {"hardware",r.calibrationContext["robots"].toObject()[QString::number(w.robot)]}},
            "Stop the conveyor. Teach at least three widely separated, non-collinear reference points in this robot's reach. "
            "Enter their coordinates in the same conveyor datum used by the camera (product contact plane Z=0). "
            "Capture the robot tool tip at each point. Verify with at least two independent points. W/U/V remain joint angles.",3,2);
    }
    if(multi && r.movingPockets) {
        for(int i=0;i<r.workers.size();++i) {
            const auto w=r.workers[i];
            add("frame/output"+QString::number(i),QString("Output → R%1").arg(w.robot),"frame",
                {"Conveyor X","Conveyor Y","Conveyor Z","Robot X","Robot Y","Robot Z"},
                {{"robot",w.robot},{"frame",w.outputFrame},{"joints",joints(r,w.robot,w.axes)},{"tool",r.calibration[QString("tool/%1/0").arg(w.robot)].toObject()["values"]},
                 {"hardware",r.calibrationContext["robots"].toObject()[QString::number(w.robot)]}},
                "Stop output belt. Teach three non-collinear references in its own datum, Z=0 at the spoon placement contact plane inside the box. Check two independent points. Do not reuse the input conveyor frame.");
        }
        add("pockets/phase","Box pitch / datum","scalar",{"Box index","Encoder mm"},
            {{"tracking",r.outputBelt.tracking},{"pitch",r.pocketPitch},{"datum",r.pocketDatum},{"origin",QJsonArray{r.pocketX,r.pocketY,r.pocketZ}},{"travel",r.pocketTravel}},
            "Stop each consecutive reference box at the same fixed datum. Record index 0,1,2 and its calibrated encoder reading. Check two other boxes. Solve gives pitch and the encoder reading for box 0. Re-register runtime phase after each restart.",3,2);
        add("pockets/check","Fixed boxes","check",{"Expected","Observed"},
            {{"controls",r.controlBelts},{"inputDevice",r.inputDriveDevice},{"inputOn",r.inputDriveOn},{"inputOff",r.inputDriveOff},{"outputDevice",r.outputDriveDevice},{"outputOn",r.outputDriveOn},{"outputOff",r.outputDriveOff},{"expected",QJsonArray{"all-fixtures-populated","boxes-fixed","one-spoon-per-box","stopped-reference","release-on-moving-belt"}},{"pitch",r.pocketPitch},{"datum",r.pocketDatum},{"maxSpeed",r.outputMaxSpeed}},
            "Verify every pocket has an empty box, box clamps do not slip, one spoon fits its taught placement pose, and phase is measured with the belt stopped. Verify moving placement in each robot's Trial.",0,5,0);
    }
    if(multi && r.orientParts) for(const auto& w:r.workers) {
        add("angle/"+QString::number(w.robot),QString("R%1 · Conveyor angle → W").arg(w.robot),"scalar",{"Conveyor °","Joint W °"},
            {{"robot",w.robot},{"camera",r.calibrationContext["cameras"].toObject()[r.camera]},{"directed",r.directedAngle},{"joint",jointValues(r,w.robot,"W")}},
            "Use the claimed spoon's conveyor-frame angle. Teach W to align this robot's gripper at several angles, including head/handle reversal. W is a joint command. Keep U/V at their taught values; check independent angles and limits.",3,2,.5);
    }
    QSet<QString> seen;
    auto camera = [&](QString id, int robot, bool mapped, double height)
    {
        if (id.isEmpty() || seen.contains(id))
            return;
        seen.insert(id);
        auto c = r.calibrationContext["cameras"].toObject()[id].toObject();
        const bool shared=multi && r.sharedConveyor;
        const bool tilted=r.tiltedPlane && !shared;
        if (mapped)
            add("camera/" + id, id + (shared ? " · Conveyor" : tilted ? " · XYZ" : " · XY"), "camera",
                tilted ? QStringList{"Pixel X", "Pixel Y", "Robot X", "Robot Y", "Robot Z"}
                       : shared ? QStringList{"Pixel X","Pixel Y","Conveyor X","Conveyor Y"}
                                : QStringList{"Pixel X", "Pixel Y", "Robot X", "Robot Y"},
                {{"camera", c},
                 {"robot", robot},
                 {"workZ", height}, {"tiltedPlane", tilted}, {"sharedConveyor",shared},
                 {"coordinateTarget",shared ? "conveyor"+QString::number(r.inputBelt.tracking) : "robot"+QString::number(robot)},
                 {"hardware", r.calibrationContext["robots"].toObject()[QString::number(robot)]}},
                shared ? "Correct lens distortion first. Enter four or more well-spread pixel/conveyor XY pairs on the product contact plane Z=0, plus two independent check points. Use a measured conveyor datum shared by every robot; do not enter robot coordinates here."
                : "After lens correction, pick at least four non-collinear pixel/robot pairs on the "
                "actual product contact plane. For a tilted plane, capture XYZ at every point. "
                "Enter at least two independent check points. The map is "
                "valid only at this height, resolution, lens and image transform.",
                4, 2);
        if (!mapped || r.kind == Kind::Inspect)
            add("inspection/" + id, id + " · Inspection", "check", {"Expected", "Observed"},
                {{"camera", c}, {"expected", QJsonArray{"OK", "NG"}}},
                "Run independent OK and NG reference parts through this camera's inspection "
                "recipe. Enter the expected label and observed result.",
                0, 2, 0);
    };
    if (multi)
    {
        if(r.sharedConveyor) camera(r.camera,-1,true,0);
        else for (auto w : r.workers)
            camera(w.camera, w.robot, true, w.pickZ);
    }
    else if (use.vision)
        camera(r.camera, r.robot, true, r.source.z);
    if (use.movingOutput || r.kind == Kind::MultiCamera)
        camera(r.targetCamera, r.robot, true, r.destination.z);
    if (r.kind == Kind::MultiCamera)
        camera(r.verifyCamera, r.robot, false, r.destination.z);
    auto conveyor = [&](QString role, Belt b, int robot)
    {
        if (b.tracking < 0)
            return;
        auto context =
            r.calibrationContext["trackings"].toObject()[QString::number(b.tracking)].toObject();
        const bool shared=multi && r.sharedConveyor && (role=="input" || (role=="output" && r.movingPockets));
        const bool tilted=r.tiltedPlane && !shared;
        QJsonObject binding{{"tracking", b.tracking},
                            {"encoder", context},
                            {"robot", robot},
                            {"direction", QJsonArray{b.dx, b.dy, b.dz}}, {"tiltedPlane", tilted}, {"sharedConveyor",shared}};
        if (shared && role == "input" && context["type"].toString() == "Webcam markers") {
            binding["markerCamera"] = r.calibrationContext["cameras"].toObject()[context["camera"].toString()];
            add("belt/" + role, "Input · Webcam travel", "optical", {"Measured mm", "Webcam mm"}, binding,
                "Compare the webcam travel display with two independently measured distances. Use separate runs.", 0, 2);
        } else if (shared && role == "input" && context["type"].toString() == "Virtual Encoder")
            add("belt/" + role, "Input · Measured speed", "speed", {"Elapsed ms", "Travel mm"}, binding,
                "Align conveyor +X with travel. At production speed, time a marker between two measured positions. "
                "Enter elapsed time and signed travel for each run. Reserve independent runs for Check.", 3, 2);
        else add("belt/" + role, role + " · Encoder", "belt", tilted ? QStringList{"Raw", "Robot X", "Robot Y", "Robot Z"}
                                    : shared ? QStringList{"Raw","Conveyor X","Conveyor Y"}
                                             : QStringList{"Raw", "Robot X", "Robot Y"}, binding,
            shared ? "Measure a marker at several stopped encoder readings in the shared conveyor XY datum. Apply sets mm/raw-unit and positive travel. Include independent check readings."
            : "Measure a marker at several encoder readings, in the robot frame. Keep the belt "
            "stopped for each measurement. Apply sets mm/raw-unit and positive travel direction. "
            "Include separate check readings.");
        if(role=="output" && r.movingPockets) return; // Encoder fixtures have no camera latency.
        const QString cameraId = role == "input"    ? r.camera
                                 : role == "output" ? r.targetCamera
                                                    : r.workers.value(role.mid(6).toInt()).camera;
        binding["camera"] = r.calibrationContext["cameras"].toObject()[cameraId];
        binding["workZ"] = role == "input"    ? r.source.z
                           : role == "output" ? r.destination.z
                                              : r.workers.value(role.mid(6).toInt()).pickZ;
        binding["latencyMs"] = b.latencyMs;
        add("latency/" + role, role + " · Delay", "latency", {"Speed mm/s", "Error mm"}, binding,
            "At several signed conveyor speeds, measure how far the object is ahead of the "
            "image-mapped location along positive travel. Error = speed × latency. Use separate "
            "trials to check the fit. Stop the belt to verify static mapping first.",
            3, 2);
    };
    if (multi)
    {
        if(r.sharedConveyor) conveyor("input",r.inputBelt,-1);
        else for (int i = 0; i < r.workers.size(); ++i)
            conveyor("worker" + QString::number(i), r.workers[i].inputBelt, r.workers[i].robot);
    }
    else if (use.movingInput)
        conveyor("input", r.inputBelt, r.robot);
    if (use.movingOutput || r.movingPockets)
        conveyor("output", r.outputBelt, r.robot);
    if (r.kind == Kind::Orient)
        add("angle", "Angle → W", "scalar", {"Vision °", "Joint W °"},
            {{"angle", r.angleVariable},
             {"nativeCamera", r.angleVariable.isEmpty() ? r.camera : QString()},
             {"algorithm", r.algorithm},
             {"uid", r.angleUidVariable},
             {"joint", jointValues(r, r.robot, "W")}},
            "Use matching object UIDs. Enter the observed angle and the taught W joint command "
            "that aligns the gripper. Unwrap angles consistently across the configured working "
            "range.",
            3, 2, .5);
    if (r.kind == Kind::Trace)
    {
        QJsonArray codes;
        for (auto j : r.jobs)
            codes.append(j.code);
        add("codes", "Code routes", "check", {"Expected", "Observed"},
            {{"variable", r.barcodeVariable}, {"uid", r.barcodeUidVariable}, {"expected", codes},
             {"nativeCamera", r.barcodeVariable.isEmpty() ? r.camera : QString()},
             {"algorithm", r.algorithm}},
            "Read a reference part for every configured code; compare expected and decoded code. "
            "UID correlation is checked again at runtime.",
            0, qMax(2, codes.size()), 0);
    }
    if (r.kind == Kind::Machine)
        add("machine", "Machine I/O", "check", {"Expected", "Observed"},
            {{"ready", r.machineReady},
             {"done", r.machineDone},
             {"device", r.machineDevice},
             {"command", r.machineCommand},
             {"expected", QJsonArray{"ready", "busy", "done", "reset"}}},
            "Verify the machine handshake in order: ready, busy, done, reset. Enter observed state "
            "after each independent machine test.",
            0, 4, 0);
    for (auto w : ws)
    {
        auto b = recipeBinding(r);
        b["robot"] = w.robot;
        add(QString("trial/%1").arg(w.robot), QString("R%1 · Trial").arg(w.robot), "trial",
            w.axes > 3 ? QStringList{"Target X", "Target Y", "Target Z", "Target W", "Target U",
                                     "Target V", "Actual X", "Actual Y", "Actual Z", "Actual W",
                                     "Actual U", "Actual V"}
                       : QStringList{"Target X", "Target Y", "Target Z", "Actual X", "Actual Y",
                                     "Actual Z"},
            b,
            "Run controlled test cycles using existing robot/manual controls. Measure achieved "
            "positions independently at the configured speed, tool and work height. Include "
            "workspace edges and every destination. This page only records measurements; it never "
            "starts motion.",
            0, 3);
    }
    return out;
}
Result solve(const Task& t, const QJsonObject& record)
{
    Result out;
    auto fit = record["fit"].toArray(), check = record["check"].toArray();
    auto fail = [&](QString text)
    {
        out.error = text;
        return out;
    };
    if (fit.size() < t.fitCount || check.size() < t.checkCount || fit.size() > 200 ||
        check.size() > 200)
        return fail(QString("Need %1 fit / %2 check samples").arg(t.fitCount).arg(t.checkCount));
    double tolerance = record.value("tolerance").toDouble(t.tolerance);
    if (!std::isfinite(tolerance) || tolerance < 0 || tolerance > 100 ||
        (t.method != "check" && tolerance <= 0))
        return fail("Invalid tolerance");
    for (auto rows : {fit, check})
        for (auto row : rows)
        {
            if (!row.isArray() || row.toArray().size() != t.columns.size())
                return fail(
                    QString("Incomplete sample: %1/%2 columns (%3)")
                        .arg(row.toArray().size())
                        .arg(t.columns.size())
                        .arg(QString::fromUtf8(
                            QJsonDocument(QJsonArray{row}).toJson(QJsonDocument::Compact))));
            if (t.method != "check")
                for (auto n : row.toArray())
                    if (!n.isDouble() || !std::isfinite(n.toDouble()) ||
                        std::abs(n.toDouble()) > 1e9)
                        return fail("Samples must be finite numbers");
        }
    if (t.method == "check")
    {
        QSet<QString> covered;
        for (auto row : check)
        {
            auto a = row.toArray();
            QString e = a[0].toVariant().toString(), v = a[1].toVariant().toString();
            if (e.isEmpty() || e != v)
                return fail("Observed state does not match expected state");
            covered.insert(e);
        }
        for (auto e : t.binding["expected"].toArray())
            if (!covered.contains(e.toString()))
                return fail("Missing reference: " + e.toString());
        out.valid = true;
        return out;
    }
    std::function<double(QJsonArray)> residual;
    double angular = 0;
    double angleTolerance = record.value("angleTolerance").toDouble(1);
    if (!std::isfinite(angleTolerance) || angleTolerance <= 0 || angleTolerance > 20)
        return fail("Invalid angular tolerance");
    try
    {
        if (t.method == "point")
        {
            QJsonArray p;
            for (int k = 0; k < 6; ++k)
            {
                double sum = 0;
                for (auto row : fit)
                    sum += row.toArray()[k].toDouble();
                p.append(sum / fit.size());
            }
            out.values["pose"] = p;
            residual = [&, p](QJsonArray a)
            {
                for (int k = 3; k < 6; ++k)
                    angular = qMax(angular, std::abs(a[k].toDouble() - p[k].toDouble()));
                return cv::norm(vec(a) - vec(p));
            };
        }
        else if (t.method == "frame")
        {
            V a(0, 0, 0), b(0, 0, 0);
            for (auto row : fit)
            {
                auto v = row.toArray();
                a += vec(v);
                b += vec(v, 3);
            }
            a /= double(fit.size());
            b /= double(fit.size());
            M H = M::zeros();
            for (auto row : fit)
            {
                auto v = row.toArray();
                V x = vec(v) - a, y = vec(v, 3) - b;
                H += x * y.t();
            }
            cv::SVD svd{cv::Mat(H)};
            if (svd.w.at<double>(1) < 1e-8)
                return fail("Reference points are collinear");
            M u(svd.u), v(cv::Mat(svd.vt.t()));
            M d = M::eye();
            d(2, 2) = cv::determinant(v * u.t()) < 0 ? -1 : 1;
            M R = v * d * u.t();
            V tr = b - R * a;
            out.values = {{"rotation", array(R)}, {"origin", array(tr)}};
            residual = [R, tr](QJsonArray a) { return cv::norm(R * vec(a) + tr - vec(a, 3)); };
        }
        else if (t.method == "camera")
        {
            std::vector<cv::Point2d> a, b;
            for (auto row : fit)
            {
                auto v = row.toArray();
                a.emplace_back(v[0].toDouble(), v[1].toDouble());
                b.emplace_back(v[2].toDouble(), v[3].toDouble());
            }
            auto H = cv::findHomography(a, b, 0);
            if (H.empty() || !cv::checkRange(H) || std::abs(cv::determinant(H)) < 1e-12)
                return fail("Degenerate camera references");
            M m(H);
            out.values["matrix"] = array(m);
            V plane(0, 0, t.binding["workZ"].toDouble());
            const bool xyz = t.columns.size() == 5;
            if (xyz) {
                cv::Mat A(fit.size(), 3, CV_64F), Z(fit.size(), 1, CV_64F);
                for (int i = 0; i < fit.size(); ++i) {
                    auto a = fit[i].toArray();
                    A.at<double>(i,0)=a[2].toDouble(); A.at<double>(i,1)=a[3].toDouble(); A.at<double>(i,2)=1;
                    Z.at<double>(i)=a[4].toDouble();
                }
                cv::SVD svd(A);
                if (svd.w.at<double>(2) < 1e-8) return fail("Spread references across the working plane");
                cv::Mat P;
                if (!cv::solve(A, Z, P, cv::DECOMP_SVD)) return fail("Working plane fit failed");
                plane = V(P.at<double>(0),P.at<double>(1),P.at<double>(2));
                if (!cv::checkRange(P) || 1/std::sqrt(1+plane[0]*plane[0]+plane[1]*plane[1]) < .1)
                    return fail("Working plane is too steep for XY camera mapping");
                out.values["plane"] = array(plane);
            }
            residual = [m, plane, xyz](QJsonArray a)
            {
                V p = m * V(a[0].toDouble(), a[1].toDouble(), 1);
                if (std::abs(p[2]) < 1e-12)
                    return 1e12;
                const double x=p[0]/p[2], y=p[1]/p[2];
                const double zError=xyz ? plane[0]*x+plane[1]*y+plane[2]-a[4].toDouble() : 0;
                return std::hypot(std::hypot(x-a[2].toDouble(),y-a[3].toDouble()),zError);
            };
        }
        else if (t.method == "optical")
        {
            for (const auto& row : check)
                if (row.toArray()[0].toDouble() <= 0)
                    return fail("Measure a positive distance along conveyor +X");
            residual = [](QJsonArray row) { return std::abs(row[0].toDouble() - row[1].toDouble()); };
        }
        else if (t.method == "speed")
        {
            double tt = 0, td = 0;
            for (const auto& row : fit) {
                const auto values = row.toArray();
                const double seconds = values[0].toDouble() / 1000.;
                tt += seconds * seconds;
                td += seconds * values[1].toDouble();
            }
            if (tt <= 0) return fail("Measure a positive elapsed time");
            const double speed = td / tt;
            if (std::abs(speed) < 0.001) return fail("Measure travel with the belt running");
            for (const auto& rows : {fit, check})
                for (const auto& row : rows) {
                    const auto values = row.toArray();
                    if (values[0].toDouble() <= 0 || values[1].toDouble() * speed <= 0)
                        return fail("Every run needs a positive time and travel in the same direction");
                }
            out.values["speed"] = speed;
            residual = [speed](QJsonArray a) {
                return std::abs(speed * a[0].toDouble() / 1000. - a[1].toDouble());
            };
        }
        else if (t.method == "joint")
        {
            if (std::abs(fit[0].toArray()[0].toDouble()) > 1e-6)
                return fail("First sample must be at joint command 0");
            V center(0, 0, 0);
            for (auto row : fit)
                center += vec(row.toArray(), 1);
            center /= double(fit.size());
            cv::Mat points(fit.size(), 3, CV_64F);
            for (int i = 0; i < fit.size(); ++i)
            {
                V p = vec(fit[i].toArray(), 1) - center;
                for (int k = 0; k < 3; ++k)
                    points.at<double>(i, k) = p[k];
            }
            cv::SVD svd(points, cv::SVD::FULL_UV);
            if (svd.w.at<double>(1) < 1e-6)
                return fail("Sweep a larger arc");
            V ex(svd.vt.at<double>(0, 0), svd.vt.at<double>(0, 1), svd.vt.at<double>(0, 2)),
                ey(svd.vt.at<double>(1, 0), svd.vt.at<double>(1, 1), svd.vt.at<double>(1, 2));
            V axis = ex.cross(ey);
            cv::Mat A(fit.size(), 3, CV_64F), B(fit.size(), 1, CV_64F), sol;
            for (int i = 0; i < fit.size(); ++i)
            {
                V p = vec(fit[i].toArray(), 1) - center;
                double x = p.dot(ex), y = p.dot(ey);
                A.at<double>(i, 0) = 2 * x;
                A.at<double>(i, 1) = 2 * y;
                A.at<double>(i, 2) = 1;
                B.at<double>(i) = x * x + y * y;
            }
            cv::solve(A, B, sol, cv::DECOMP_SVD);
            V origin = center + ex * sol.at<double>(0) + ey * sol.at<double>(1);
            V start = vec(fit[0].toArray(), 1) - origin;
            if (cv::norm(start) < 1e-4)
                return fail("Marker must be away from the rotation axis");
            double numerator = 0, denominator = 0;
            for (auto row : fit)
            {
                auto a = row.toArray();
                double command = a[0].toDouble();
                V p = vec(a, 1) - origin;
                double measured = std::atan2(axis.dot(start.cross(p)), start.dot(p)) * 180 / CV_PI;
                if (std::abs(command) > 160)
                    return fail("Keep the identification sweep within ±160°");
                numerator += command * measured;
                denominator += command * command;
            }
            if (denominator < 900)
                return fail("Use at least a 30° sweep");
            double scale = numerator / denominator;
            if (scale < 0)
            {
                axis = -axis;
                scale = -scale;
            }
            if (scale < .1 || scale > 10)
                return fail("Joint scale is out of range");
            out.values = {{"axis", array(axis)},
                          {"origin", array(origin)},
                          {"scale", scale},
                          {"marker", array(start + origin)}};
            residual = [axis, origin, start, scale](QJsonArray a)
            {
                return cv::norm(origin + rotation(axis, a[0].toDouble() * scale) * start -
                                vec(a, 1));
            };
        }
        else if (t.method == "tool")
        {
            auto js = t.binding["joints"].toArray();
            for (auto j : js)
                if (j.toObject()["axis"].toArray().size() != 3)
                    return fail("Solve joint geometry first");
            V tip(0, 0, 0);
            for (auto row : fit)
            {
                auto a = row.toArray();
                auto c = chain(js, {a[3], a[4], a[5]});
                tip += c.first.t() * (vec(a, 6) - vec(a) - c.second);
            }
            tip /= double(fit.size());
            out.values["tip"] = array(tip);
            residual = [js, tip](QJsonArray a)
            {
                auto c = chain(js, {a[3], a[4], a[5]});
                return cv::norm(vec(a) + c.first * tip + c.second - vec(a, 6));
            };
        }
        else if (t.method == "belt" || t.method == "scalar" || t.method == "latency")
        {
            double x = 0;
            V y(0, 0, 0);
            for (auto row : fit)
            {
                auto a = row.toArray();
                x += a[0].toDouble();
                y += V(a[1].toDouble(), t.method == "belt" ? a[2].toDouble() : 0, t.method == "belt" && t.columns.size()==4 ? a[3].toDouble() : 0);
            }
            x /= double(fit.size());
            y /= double(fit.size());
            double denominator = 0;
            V slope(0, 0, 0);
            for (auto row : fit)
            {
                auto a = row.toArray();
                double dx = a[0].toDouble() - (t.method == "latency" ? 0 : x);
                V dy = V(a[1].toDouble(), t.method == "belt" ? a[2].toDouble() : 0, t.method == "belt" && t.columns.size()==4 ? a[3].toDouble() : 0) -
                       (t.method == "latency" ? V(0, 0, 0) : y);
                denominator += dx * dx;
                slope += dx * dy;
            }
            if (denominator < 1e-8)
                return fail("Use distinct readings / nonzero speeds");
            slope /= denominator;
            V origin = t.method == "latency" ? V(0, 0, 0) : y - slope * x;
            if (t.method == "belt")
            {
                double scale = cv::norm(slope);
                if (scale < 1e-9)
                    return fail("No measured travel");
                out.values = {{"scale", scale},
                              {"direction", array(slope / scale)},
                              {"rawReference", x},
                              {"origin", array(origin)}};
            }
            else if (t.method == "latency")
            {
                double delay = slope[0] * 1000;
                if (delay < 0 || delay > 1000)
                    return fail("Delay must be 0–1000 ms; check the error sign and static mapping");
                out.values["latencyMs"] = delay;
            }
            else
            {
                if (std::abs(slope[0]) < 1e-6)
                    return fail("Angle mapping has zero scale");
                out.values = {{"scale", slope[0]}, {"offset", origin[0]}};
            }
            residual = [slope, origin, t](QJsonArray a)
            {
                return cv::norm(slope * a[0].toDouble() + origin -
                                V(a[1].toDouble(), t.method == "belt" ? a[2].toDouble() : 0, t.method == "belt" && t.columns.size()==4 ? a[3].toDouble() : 0));
            };
        }
        else if (t.method == "trial")
        {
            residual = [&](QJsonArray a)
            {
                if (a.size() == 12)
                {
                    for (int i = 3; i < 6; ++i)
                        angular = qMax(angular, std::abs(a[i].toDouble() - a[i + 6].toDouble()));
                    return cv::norm(vec(a) - vec(a, 6));
                }
                return cv::norm(vec(a) - vec(a, 3));
            };
        }
        else
            return fail("Unknown calibration method");
        double sum = 0;
        int count = 0;
        for (auto rows : {fit, check})
            for (auto row : rows)
            {
                double error = residual(row.toArray());
                if (!std::isfinite(error))
                    return fail("Non-finite calibration result");
                out.maximum = qMax(out.maximum, error);
                sum += error * error;
                ++count;
            }
        out.rms = std::sqrt(sum / qMax(1, count));
        out.values["angularError"] = angular;
        if (out.maximum > tolerance || angular > angleTolerance)
            return fail(QString("Error %1 %2 / %3° exceeds tolerance")
                            .arg(out.maximum, 0, 'f', 3)
                            .arg(t.method == "scalar" && t.key!="pockets/phase" ? "°" : "mm")
                            .arg(angular, 0, 'f', 3));
        out.valid = true;
    }
    catch (const cv::Exception&)
    {
        return fail("Degenerate samples");
    }
    return out;
}
QString status(const Task& t, const QJsonObject& r)
{
    if (r.isEmpty())
        return "Missing";
    if (r["binding"].toString() != digest(t.binding))
        return "Changed";
    auto s = solve(t, r);
    if (s.valid && digest(s.values) != digest(r["values"]))
        return "Changed result";
    return s.valid ? "Ready" : s.error;
}
QStringList pending(const Recipe& r)
{
    QStringList out;
    for (auto t : tasks(r))
    {
        auto state = status(t, r.calibration[t.key].toObject());
        if (state != "Ready")
            out << t.title + ": " + state;
    }
    return out;
}
QJsonArray toolOffset(const Recipe& r, int robot, const QJsonArray& angles, const QJsonArray& tip)
{
    int axes = r.axes;
    for (auto w : r.workers)
        if (r.kind == Kind::MultiRobot && w.robot == robot)
            axes = w.axes;
    auto c = chain(joints(r, robot, axes), angles);
    return array(c.first * vec(tip) + c.second);
}
static bool applyValues(Recipe& r, const Task& t, QJsonObject record, QJsonObject* hardware,
                        QString* error)
{
    auto result = solve(t, record);
    if (!result.valid)
    {
        if (error)
            *error = result.error;
        return false;
    }
    auto values = result.values;
    auto parts = t.key.split('/');
    if (t.method == "point")
    {
        auto p = toPose(values["pose"].toArray());
        QString role = parts[1];
        if (role == "source")
            r.source = p;
        else if (role == "destination")
            r.destination = p;
        else if (role.startsWith("job"))
            r.jobs[role.mid(3).toInt()].destination = p;
        else if (role.startsWith("worker"))
            r.workers[role.mid(6).toInt()].destination = p;
        else if (role.startsWith("pick"))
            r.workers[role.mid(4).toInt()].pickZ = p.z;
    }
    if (t.method == "frame")
    {
        QString role = parts[1];
        V origin = vec(values["origin"].toArray());
        M R = matrix(values["rotation"].toArray());
        if(role.startsWith("output") && role!="output") {
            if(!ConveyorFrame::valid(values)) {if(error)*error="Output conveyor normal must face accessible robot +Z";return false;}
            r.workers[role.mid(6).toInt()].outputFrame=values;
        }
        else if(role.startsWith("conveyor")) {
            if(!ConveyorFrame::valid(values)) { if(error)*error="Conveyor normal must face accessible robot +Z"; return false; }
            r.workers[role.mid(8).toInt()].conveyorFrame=values;
        }
        else if (role == "path")
        {
            auto old = r.calibration[t.key].toObject()["values"].toObject();
            M oldR = old.contains("rotation") ? matrix(old["rotation"].toArray()) : M::eye();
            V oldT = old.contains("origin") ? vec(old["origin"].toArray()) : V(0, 0, 0);
            for (auto& p : r.path)
            {
                V next = R * (oldR.t() * (V(p.x, p.y, p.z) - oldT)) + origin;
                p.x = next[0];
                p.y = next[1];
                p.z = next[2];
            }
        }
        else
        {
            Pose& p = role == "source" ? r.source : r.destination;
            p.x = origin[0];
            p.y = origin[1];
            p.z = origin[2];
            Grid& g = role == "source" ? r.sourceGrid : r.destinationGrid;
            g.basis = array(R);
        }
    }
    if(t.key=="pockets/phase") {
        if(values["scale"].toDouble()<1) {if(error)*error="Box pitch must be positive and at least 1 mm";return false;}
        r.pocketPitch=values["scale"].toDouble();r.pocketDatum=values["offset"].toDouble();
    }
    if (t.method == "tool" && r.kind != Kind::MultiRobot)
    {
        auto tip = vec(values["tip"].toArray());
        auto& tool = r.tools[parts[2].toInt()];
        tool.dx = tip[0];
        tool.dy = tip[1];
        tool.dz = tip[2];
    }
    if (t.method == "camera")
    {
        auto cameras = r.calibrationContext["cameras"].toObject();
        auto c = cameras[parts[1]].toObject();
        auto geometry = c["geometry"].toObject();
        auto map = values;
        map["points"] = record["fit"];
        map["width"] = c["width"];
        map["height"] = c["height"];
        map["target"] = t.binding["coordinateTarget"].toString("robot"+QString::number(t.binding["robot"].toInt()));
        if(t.binding["sharedConveyor"].toBool()) map["plane"]=QJsonArray{0,0,0};
        map["rmsMm"] = result.rms;
        if (map["width"].toInt() <= 0 || map["height"].toInt() <= 0)
        {
            if (error)
                *error = "Start the camera to capture its image size";
            return false;
        }
        geometry["mapping"] = map;
        c["geometry"] = geometry;
        cameras[parts[1]] = c;
        r.calibrationContext["cameras"] = cameras;
        if (hardware)
            (*hardware)["camera"] = QJsonObject{{"id", parts[1]}, {"geometry", geometry}};
    }
    if (t.method == "optical") {
        r.inputBelt.dx = 1;
        r.inputBelt.dy = r.inputBelt.dz = 0;
    }
    if (t.method == "speed")
    {
        auto& belt = r.inputBelt;
        const QString key = QString::number(belt.tracking);
        auto trackings = r.calibrationContext["trackings"].toObject();
        auto item = trackings[key].toObject();
        if (item["type"] != "Virtual Encoder") {
            if (error) *error = "Select Virtual Encoder for this tracking source";
            return false;
        }
        item["speed"] = double(float(values["speed"].toDouble()));
        belt.dx = item["reverse"].toBool() ? -1 : 1;
        belt.dy = belt.dz = 0;
        trackings[key] = item;
        r.calibrationContext["trackings"] = trackings;
        if (hardware) (*hardware)["estimatedSpeed"] = QJsonObject{{"id", belt.tracking}, {"speed", item["speed"]}};
    }
    if (t.method == "belt" || t.method == "latency")
    {
        QString role = parts[1];
        Belt& b = role == "input"    ? r.inputBelt
                  : role == "output" ? r.outputBelt
                                     : r.workers[role.mid(6).toInt()].inputBelt;
        if (t.method == "latency")
            b.latencyMs = values["latencyMs"].toDouble();
        else
        {
            b.dx = values["direction"].toArray()[0].toDouble();
            b.dy = values["direction"].toArray()[1].toDouble();
            b.dz = values["direction"].toArray()[2].toDouble();
            auto trackings = r.calibrationContext["trackings"].toObject();
            auto c = trackings[QString::number(b.tracking)].toObject();
            if (c["reverse"].toBool())
            {
                b.dx = -b.dx;
                b.dy = -b.dy;
                b.dz = -b.dz;
            }
            if (c["encoder"].toString().isEmpty())
            {
                if (error)
                    *error = "Bind a physical encoder to this tracking ID";
                return false;
            }
            auto profile = QJsonObject{{"IsValid", true},
                                       {"Scale", values["scale"]},
                                       {"RawReference", values["rawReference"]},
                                       {"WorldReference", 0}};
            c["profile"] = profile;
            trackings[QString::number(b.tracking)] = c;
            r.calibrationContext["trackings"] = trackings;
            if (hardware)
                (*hardware)["encoder"] = QJsonObject{{"id", c["encoder"]}, {"profile", profile}};
        }
    }
    record["values"] = values;
    record["rms"] = result.rms;
    record["maximum"] = result.maximum;
    record["updatedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    r.calibration[t.key] = record;
    for (auto current : tasks(r))
        if (current.key == t.key)
        {
            record["binding"] = digest(current.binding);
            r.calibration[t.key] = record;
            break;
        }
    r.commissioned = false;
    return true;
}
bool apply(Recipe& r, const Task& t, QJsonObject record, QJsonObject* hardware, QString* error)
{
    Recipe candidate = r;
    QJsonObject effects;
    if (!applyValues(candidate, t, record, &effects, error))
        return false;
    r = candidate;
    if (!effects.isEmpty())
        effects["calibrationKey"] = t.key;
    if (hardware)
        *hardware = effects;
    return true;
}
QString guardComment(const Recipe& r)
{
    return "; @calibration " +
           QString::fromLatin1(
               QJsonDocument(r.toJson()).toJson(QJsonDocument::Compact).toBase64()) +
           "\n";
}
bool checkProgram(const QString& source, const QJsonObject& context, QString* error)
{
    QString normalizedSource = source;
    normalizedSource.replace("\r\n", "\n");
    if(normalizedSource.contains("; Automation workflow ")&&!normalizedSource.contains("; @workflow ")) {
        if(error)*error="Workflow metadata is missing; regenerate this program in Workflow Composer";
        return false;
    }
    if (normalizedSource.contains("; @calibration ") || normalizedSource.contains("; @workflow "))
    {
        const QString prefix = "; @calibration-source ";
        const int seal = normalizedSource.lastIndexOf(prefix);
        if (seal < 0 || normalizedSource.mid(seal + prefix.size()).trimmed() !=
                            digest(normalizedSource.left(seal)))
        {
            if (error)
                *error = "Generated program changed; regenerate it from the calibrated recipe";
            return false;
        }
    }
    else if (normalizedSource.contains("; Automation recipe ") &&
             normalizedSource.contains(".DryRun = 0"))
    {
        if (error)
            *error = "Open this recipe in Automation Setup and complete calibration";
        return false;
    }
    if(!Workflow::checkProgram(normalizedSource,error))return false;
    for (auto line : normalizedSource.split('\n'))
        if (line.startsWith("; @calibration "))
        {
            auto bytes = QByteArray::fromBase64(line.mid(15).toLatin1());
            Recipe r;
            QString problem;
            if (!Recipe::fromJson(QJsonDocument::fromJson(bytes).object(), &r, &problem))
            {
                if (error)
                    *error = "Invalid calibration record: " + problem;
                return false;
            }
            if(r.calibrationContext["simulation"].toBool()!=context["simulation"].toBool()) {
                if(error)*error="Simulation calibration cannot be used on hardware; calibrate and regenerate for this cell";
                return false;
            }
            if(!context["simulation"].toBool()) {
                QStringList used{r.camera,r.targetCamera,r.verifyCamera};for(const auto& worker:r.workers)used.append(worker.camera);
                for(const auto& id:used)if(!id.isEmpty()&&context["cameras"].toObject()[id].toObject()["source"].toString()=="Simulation") {
                    if(error)*error="A virtual camera cannot commission a hardware program";return false;
                }
            }
            r.calibrationContext = context;
            auto missing = pending(r);
            if (!missing.isEmpty())
            {
                if (error)
                    *error = "Calibration required: " + missing.join("; ");
                return false;
            }
        }
    return true;
}
} // namespace Automation::Calibration
