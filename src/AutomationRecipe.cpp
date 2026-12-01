#include "AutomationRecipe.h"
#include "ConveyorFrame.h"
#include "AutomationCalibration.h"
#include "WorkPlane.h"
#include "GScriptAnalyzer.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <cmath>
#include <functional>

namespace Automation
{
namespace
{
QString n(double value)
{
    return QString::number(value, 'g', 12);
}
QJsonObject poseJson(const Pose& p)
{
    return {{"x", p.x}, {"y", p.y}, {"z", p.z}, {"w", p.w}, {"u", p.u}, {"v", p.v}};
}
Pose pose(const QJsonObject& o)
{
    return {o["x"].toDouble(), o["y"].toDouble(), o["z"].toDouble(-250),
            o["w"].toDouble(), o["u"].toDouble(), o["v"].toDouble()};
}
QJsonObject gridJson(const Grid& g)
{
    return {{"rows", g.rows}, {"columns", g.columns}, {"layers", g.layers}, {"dx", g.dx},
            {"dy", g.dy},     {"dz", g.dz},           {"basis", g.basis}};
}
Grid grid(const QJsonObject& o)
{
    return {o["rows"].toInt(1),
            o["columns"].toInt(1),
            o["layers"].toInt(1),
            o["dx"].toDouble(20),
            o["dy"].toDouble(20),
            o["dz"].toDouble(10),
            o["basis"].isArray() ? o["basis"].toArray() : QJsonArray{1, 0, 0, 0, 1, 0, 0, 0, 1}};
}
QJsonObject zoneJson(const Zone& z)
{
    return {{"minX", z.minX}, {"maxX", z.maxX}, {"minY", z.minY}, {"maxY", z.maxY}};
}
Zone zone(const QJsonObject& o)
{
    return {o["minX"].toDouble(-180), o["maxX"].toDouble(180), o["minY"].toDouble(-180),
            o["maxY"].toDouble(180)};
}
QJsonObject beltJson(const Belt& b)
{
    return {{"tracking", b.tracking}, {"dx", b.dx}, {"dy", b.dy}, {"latencyMs", b.latencyMs}, {"dz", b.dz}};
}
Belt belt(const QJsonObject& o)
{
    return {o["tracking"].toInt(), o["dx"].toDouble(), o["dy"].toDouble(1),
            o["latencyMs"].toDouble(), o["dz"].toDouble()};
}
bool identifier(const QString& s)
{
    return QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z0-9_]+)*$").match(s).hasMatch();
}
bool cameraId(const QString& s)
{
    return QRegularExpression("^[A-Za-z0-9_-]+$").match(s).hasMatch();
}
QString quote(const QString& s)
{
    return '"' + s + '"';
}
QString gvar(const QString& s)
{
    return "#" + s;
}
int capacity(const Grid& g)
{
    return g.rows * g.columns * g.layers;
}
} // namespace

QVector<UseCase> catalog()
{
    return {
        {Kind::Fixed, "01 · Fixed pick & place", "Transfer between taught poses."},
        {Kind::Tray, "02 · Tray / grid", "Visit input cells in row, column and layer order."},
        {Kind::Random, "03 · Random stationary pick", "Claim a mapped object from Object Detector.",
         true},
        {Kind::MovingPick, "04 · Moving conveyor pick", "Follow input objects using an encoder.",
         true, true},
        {Kind::MovingPlace, "05 · Moving target place",
         "Reserve and follow a detected output slot.", false, false, true},
        {Kind::Transfer, "06 · Conveyor to conveyor",
         "Track input parts and output slots independently.", true, true, true},
        {Kind::Sort, "07 · Class sorting", "Route detected classes to configured destinations.",
         true},
        {Kind::Inspect, "08 · Inspect / reject", "Route from a fresh quality result to OK or NG.",
         true},
        {Kind::Orient, "09 · Orient parts", "Use an angle result correlated with the claimed UID.",
         true},
        {Kind::Space, "10 · Space / singulate", "Fill consecutive moving output fixtures.", true,
         true, true},
        {Kind::Batch, "11 · Count / group", "Fill a group of N parts before the next container.",
         true},
        {Kind::Kit, "12 · Mixed kit", "Collect configured quantities of each class.", true},
        {Kind::Pack, "13 · Pattern packing", "Fill rows, columns and layers; stop at capacity.",
         true},
        {Kind::Machine, "14 · Machine tending", "Ready → load → start → done → unload."},
        {Kind::Assembly, "15 · Light assembly", "Place a sequence of components into a fixture."},
        {Kind::MultiTool, "16 · Multiple suction cups",
         "Pick with independent cups, then unload the group."},
        {Kind::MultiRobot, "17 · Conveyor robots",
         "Generate workers for separate calibrated work zones.", true, true},
        {Kind::MultiCamera, "18 · Multiple cameras",
         "Input pick, output slot and post-place verification.", true},
        {Kind::Trace, "19 · Code / order routing",
         "Route by a code result correlated with the object UID.", true},
        {Kind::Path, "20 · Path process",
         "Follow configured waypoints with a tool on/off sequence."}};
}
Recipe defaults(Kind kind)
{
    Recipe r;
    r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    r.kind = kind;
    for (const auto& c : catalog())
        if (c.kind == kind)
            r.name = c.name;
    r.destination.x = 80;
    r.jobs[0].destination = r.destination;
    if (kind == Kind::Tray || kind == Kind::Pack || kind == Kind::Batch)
    {
        r.sourceGrid = {2, 3, 1, 20, 20, 10};
        r.destinationGrid = {2, 3, 1, 20, 20, 10};
        if (kind != Kind::Batch)
            r.cycles = 6;
        else
            r.jobs[0].quantity = 6;
    }
    if (kind == Kind::Sort || kind == Kind::Inspect || kind == Kind::Trace || kind == Kind::Kit ||
        kind == Kind::Assembly)
    {
        r.jobs = {{0, 1, "A", r.destination}, {1, 1, "B", {100, 40, -250, 0}}};
    }
    if (kind == Kind::MultiTool)
    {
        r.tools.append(Tool{"M03 D1", "M05 D1", "", 20, 0});
        r.sourceGrid.columns = 2;
        r.destinationGrid.columns = 2;
    }
    if (kind == Kind::MultiRobot)
    {
        Worker a, b;
        b.robot = 1;
        b.inputBelt.tracking = 1;
        r.workers = {a, b};
    }
    if (kind == Kind::Path)
        r.path = {{0, 0, -250, 0}, {20, 0, -250, 0}, {20, 20, -250, 0}};
    if (kind == Kind::Orient)
        r.axes = 4;
    if (kind == Kind::Trace)
        r.algorithm = "QR";
    if (kind == Kind::Assembly)
        r.sourceGrid.columns = 2;
    if (kind == Kind::Machine)
        r.jobs[0].destination.x = 160;
    return r;
}

QJsonObject Recipe::toJson() const
{
    QJsonObject o{{"schema", 1}, {"id", id}, {"name", name}, {"kind", int(kind)}};
#define FIELD(key) o[#key] = key
    FIELD(robot);
    FIELD(axes);
    FIELD(cycles);
    FIELD(attempts);
    FIELD(timeoutMs);
    FIELD(dryRun);
    FIELD(pathToolEnabled);
    FIELD(indexedBoxes);
    FIELD(cakeConveyor);
    FIELD(boxConveyor);
    FIELD(cakeSpeed);
    FIELD(boxSpeed);
    FIELD(boxSensor);
    FIELD(boxDebounceMs);
    FIELD(boxSettleMs);
    FIELD(boxTimeoutMs);
    FIELD(feederEnabled);
    FIELD(feederOn);
    FIELD(feederOff);
    FIELD(feederPulseMs);
    FIELD(feederSettleMs);
    FIELD(commissioned);
    FIELD(disjointWorkspaces);
    FIELD(allowTimedGrip);
    FIELD(safeZ);
    FIELD(tiltedPlane);
    FIELD(sharedConveyor);
    FIELD(movingPockets);
    FIELD(runContinuously);
    FIELD(controlBelts);
    FIELD(inputDriveDevice);
    FIELD(inputDriveOn);
    FIELD(inputDriveOff);
    FIELD(outputDriveDevice);
    FIELD(outputDriveOn);
    FIELD(outputDriveOff);

    FIELD(orientParts);
    FIELD(directedAngle);
    FIELD(pocketPitch);
    FIELD(pocketDatum);
    FIELD(pocketX);
    FIELD(pocketY);
    FIELD(pocketZ);
    FIELD(pocketTravel);
    FIELD(outputMaxSpeed);

    FIELD(queueTravelMm);
    FIELD(queueMergeMm);
    FIELD(queueMaxAgeMs);
    FIELD(approachMm);
    FIELD(travelFeed);
    FIELD(processFeed);
    FIELD(confidence);
    FIELD(classId);
    FIELD(camera);
    FIELD(targetCamera);
    FIELD(verifyCamera);
    FIELD(algorithm);
    FIELD(inputReady);
    FIELD(outputReady);
    FIELD(machineReady);
    FIELD(machineDone);
    FIELD(machineDevice);
    FIELD(machineCommand);
    FIELD(qualityVariable);
    FIELD(angleVariable);
    FIELD(angleUidVariable);
    FIELD(barcodeVariable);
    FIELD(barcodeUidVariable);
    FIELD(settleMs);
    FIELD(calibration);
    FIELD(calibrationContext);
#undef FIELD
    o["source"] = poseJson(source);
    o["destination"] = poseJson(destination);
    o["sourceGrid"] = gridJson(sourceGrid);
    o["destinationGrid"] = gridJson(destinationGrid);
    o["sourceZone"] = zoneJson(sourceZone);
    o["targetZone"] = zoneJson(targetZone);
    o["inputBelt"] = beltJson(inputBelt);
    o["outputBelt"] = beltJson(outputBelt);
    QJsonArray t, j, w, p;
    for (const auto& v : tools)
        t.append(QJsonObject{{"on", v.on},
                             {"off", v.off},
                             {"feedback", v.feedback},
                             {"dx", v.dx},
                             {"dy", v.dy},
                             {"dz", v.dz}});
    for (const auto& v : jobs)
        j.append(QJsonObject{{"type", v.type},
                             {"quantity", v.quantity},
                             {"code", v.code},
                             {"destination", poseJson(v.destination)}});
    for (const auto& v : workers)
        w.append(QJsonObject{{"robot", v.robot},
                             {"camera", v.camera},
                             {"zone", zoneJson(v.zone)},
                             {"axes", v.axes},
                             {"pickZ", v.pickZ},
                             {"destination", poseJson(v.destination)},
                             {"on", v.on},
                             {"off", v.off},
                             {"feedback", v.feedback},
                             {"inputBelt", beltJson(v.inputBelt)}, {"conveyorFrame", v.conveyorFrame}, {"pickLeadMs",v.pickLeadMs}, {"outputFrame",v.outputFrame}, {"placeZone",zoneJson(v.placeZone)}, {"placeLeadMs",v.placeLeadMs}});
    for (const auto& v : path)
        p.append(poseJson(v));
    o["tools"] = t;
    o["jobs"] = j;
    o["workers"] = w;
    o["path"] = p;
    return o;
}
bool Recipe::fromJson(const QJsonObject& input, Recipe* output, QString* error)
{
    QJsonObject o = input;
    const auto feederDefaults=Recipe{}.toJson();
    if(!o.contains("pathToolEnabled"))o["pathToolEnabled"]=true;
    for(const auto& key:{"controlBelts","inputDriveDevice","inputDriveOn","inputDriveOff","outputDriveDevice","outputDriveOn","outputDriveOff","runContinuously","movingPockets","orientParts","directedAngle","pocketPitch","pocketDatum","pocketX","pocketY","pocketZ","pocketTravel","outputMaxSpeed","sharedConveyor","queueTravelMm","queueMergeMm","queueMaxAgeMs","feederEnabled","feederOn","feederOff","feederPulseMs","feederSettleMs","tiltedPlane","approachMm","indexedBoxes","cakeConveyor","boxConveyor","cakeSpeed","boxSpeed","boxSensor","boxDebounceMs","boxSettleMs","boxTimeoutMs"})
        if(!o.contains(key))o[key]=feederDefaults[key];
    // Additive schema-1 migration; old recipes remain disarmed and need measured calibration.
    if (!o.contains("calibration"))
        o["calibration"] = QJsonObject{};
    if (!o.contains("calibrationContext"))
        o["calibrationContext"] = QJsonObject{};
    for (auto key : {"sourceGrid", "destinationGrid"})
    {
        auto g = o[key].toObject();
        if (!g.contains("basis"))
            g["basis"] = QJsonArray{1, 0, 0, 0, 1, 0, 0, 0, 1};
        o[key] = g;
    }
    for (auto key : {"inputBelt", "outputBelt"})
    {
        auto b = o[key].toObject();
        if (!b.contains("dz")) b["dz"] = 0;
        if (!b.contains("latencyMs"))
            b["latencyMs"] = 0;
        o[key] = b;
    }
    auto tools = o["tools"].toArray();
    for (int i = 0; i < tools.size(); ++i)
    {
        auto t = tools[i].toObject();
        if (!t.contains("dz"))
            t["dz"] = 0;
        tools[i] = t;
    }
    if (o["tools"].isArray())
        o["tools"] = tools;
    auto workers = o["workers"].toArray();
    for (int i = 0; i < workers.size(); ++i)
    {
        auto w = workers[i].toObject();
        if(!w.contains("outputFrame")) w["outputFrame"]=QJsonObject{};
        if(!w.contains("placeZone")) w["placeZone"]=zoneJson(Zone{});
        if(!w.contains("placeLeadMs")) w["placeLeadMs"]=1500;
        if(!w.contains("pickLeadMs")) w["pickLeadMs"]=500;
        if(!w.contains("conveyorFrame")) w["conveyorFrame"]=QJsonObject{};
        auto b = w["inputBelt"].toObject();
        if (!b.contains("dz")) b["dz"] = 0;
        if (!b.contains("latencyMs"))
            b["latencyMs"] = 0;
        w["inputBelt"] = b;
        workers[i] = w;
    }
    if (o["workers"].isArray())
        o["workers"] = workers;
    if (!output || o["schema"].toInt() != 1 || o["kind"].toInt() < 1 || o["kind"].toInt() > 20)
    {
        if (error)
            *error = "Unsupported automation recipe schema or use case.";
        return false;
    }
    for (const auto& key : {QString("tools"), QString("jobs"), QString("workers"), QString("path")})
    {
        const int maximum = key == "path" ? 500 : key == "jobs" ? 100 : 8;
        if (!o[key].isArray() || o[key].toArray().size() > maximum)
        {
            if (error)
                *error = "Missing or oversized recipe table: " + key;
            return false;
        }
    }
    // A recipe is executable configuration: reject wrong types and missing geometry
    // instead of silently converting malformed coordinates into default positions.
    const QSet<QString> integers{"schema",   "kind",      "robot",    "axes",     "cycles",
                                 "attempts", "timeoutMs", "classId",  "settleMs", "rows",
                                 "columns",  "layers",    "tracking", "type",     "quantity",
                                 "placeLeadMs","pickLeadMs","queueMaxAgeMs","feederPulseMs","feederSettleMs","cakeConveyor","boxConveyor","boxDebounceMs","boxSettleMs","boxTimeoutMs"};
    std::function<bool(const QJsonValue&, const QJsonValue&, const QString&)> shape;
    shape = [&](const QJsonValue& value, const QJsonValue& prototype, const QString& key)
    {
        bool ok = value.type() == prototype.type();
        if (ok && prototype.isObject())
        {
            const auto expected = prototype.toObject(), actual = value.toObject();
            for (auto it = expected.begin(); it != expected.end(); ++it)
                if (!shape(actual.value(it.key()), it.value(), it.key()))
                    return false;
        }
        else if (ok && prototype.isDouble())
        {
            ok = std::isfinite(value.toDouble());
            if (integers.contains(key))
                ok = ok && std::floor(value.toDouble()) == value.toDouble();
        }
        if (!ok && error)
            *error = "Missing or invalid recipe field: " + key;
        return ok;
    };
    auto prototype = defaults(Kind(o["kind"].toInt())).toJson();
    if (!shape(o, prototype, "recipe"))
        return false;
    Worker exampleWorker;
    auto examples = defaults(Kind::Fixed);
    examples.workers = {exampleWorker};
    examples.path = {Pose{}};
    const auto exampleJson = examples.toJson();
    for (const auto& key : {QString("tools"), QString("jobs"), QString("workers"), QString("path")})
        for (const auto& item : o[key].toArray())
            if (!shape(item, exampleJson[key].toArray().first(), key))
                return false;
    Recipe r = defaults(Kind(o["kind"].toInt()));
#define STRING(key) r.key = o.value(#key).toString(r.key)
#define INTEGER(key) r.key = o.value(#key).toInt(r.key)
#define NUMBER(key) r.key = o.value(#key).toDouble(r.key)
#define BOOLEAN(key) r.key = o.value(#key).toBool(r.key)
    STRING(id);
    STRING(name);
    STRING(camera);
    STRING(targetCamera);
    STRING(verifyCamera);
    STRING(algorithm);
    STRING(inputReady);
    STRING(outputReady);
    STRING(machineReady);
    STRING(machineDone);
    STRING(machineDevice);
    STRING(machineCommand);
    STRING(feederOn);
    STRING(feederOff);
    INTEGER(feederPulseMs);
    INTEGER(feederSettleMs);
    BOOLEAN(feederEnabled);
    BOOLEAN(indexedBoxes);
    INTEGER(cakeConveyor);
    INTEGER(boxConveyor);
    NUMBER(cakeSpeed);
    NUMBER(boxSpeed);
    STRING(boxSensor);
    INTEGER(boxDebounceMs);
    INTEGER(boxSettleMs);
    INTEGER(boxTimeoutMs);

    STRING(qualityVariable);
    STRING(angleVariable);
    STRING(angleUidVariable);
    STRING(barcodeVariable);
    STRING(barcodeUidVariable);
    INTEGER(robot);
    INTEGER(axes);
    INTEGER(cycles);
    INTEGER(attempts);
    INTEGER(timeoutMs);
    INTEGER(classId);
    INTEGER(settleMs);
    NUMBER(safeZ);
    BOOLEAN(tiltedPlane);
    BOOLEAN(sharedConveyor);
    BOOLEAN(movingPockets);
    BOOLEAN(runContinuously);
    BOOLEAN(controlBelts);
    STRING(inputDriveDevice);
    STRING(inputDriveOn);
    STRING(inputDriveOff);
    STRING(outputDriveDevice);
    STRING(outputDriveOn);
    STRING(outputDriveOff);

    BOOLEAN(orientParts);
    BOOLEAN(directedAngle);
    NUMBER(pocketPitch);
    NUMBER(pocketDatum);
    NUMBER(pocketX);
    NUMBER(pocketY);
    NUMBER(pocketZ);
    NUMBER(pocketTravel);
    NUMBER(outputMaxSpeed);

    NUMBER(queueTravelMm);
    NUMBER(queueMergeMm);
    INTEGER(queueMaxAgeMs);
    NUMBER(approachMm);
    NUMBER(travelFeed);
    NUMBER(processFeed);
    NUMBER(confidence);
    BOOLEAN(dryRun);
    BOOLEAN(pathToolEnabled);
    BOOLEAN(commissioned);
    BOOLEAN(disjointWorkspaces);
    BOOLEAN(allowTimedGrip);
#undef STRING
#undef INTEGER
#undef NUMBER
#undef BOOLEAN
    r.calibration = o["calibration"].toObject();
    r.calibrationContext = o["calibrationContext"].toObject();
    r.source = pose(o["source"].toObject());
    r.destination = pose(o["destination"].toObject());
    r.sourceGrid = grid(o["sourceGrid"].toObject());
    r.destinationGrid = grid(o["destinationGrid"].toObject());
    r.sourceZone = zone(o["sourceZone"].toObject());
    r.targetZone = zone(o["targetZone"].toObject());
    r.inputBelt = belt(o["inputBelt"].toObject());
    r.outputBelt = belt(o["outputBelt"].toObject());
    r.tools.clear();
    r.jobs.clear();
    r.workers.clear();
    r.path.clear();
    for (auto v : o["tools"].toArray())
    {
        auto a = v.toObject();
        r.tools.append({a["on"].toString(), a["off"].toString(), a["feedback"].toString(),
                        a["dx"].toDouble(), a["dy"].toDouble(), a["dz"].toDouble()});
    }
    for (auto v : o["jobs"].toArray())
    {
        auto a = v.toObject();
        r.jobs.append({a["type"].toInt(-1), a["quantity"].toInt(1), a["code"].toString(),
                       pose(a["destination"].toObject())});
    }
    for (auto v : o["workers"].toArray())
    {
        auto a = v.toObject();
        r.workers.append({a["robot"].toInt(), a["camera"].toString(), zone(a["zone"].toObject()),
                          a["axes"].toInt(3), a["pickZ"].toDouble(-250),
                          pose(a["destination"].toObject()), a["on"].toString(),
                          a["off"].toString(), a["feedback"].toString(),
                          belt(a["inputBelt"].toObject()), a["conveyorFrame"].toObject(),a["pickLeadMs"].toInt(500),a["outputFrame"].toObject(),zone(a["placeZone"].toObject()),a["placeLeadMs"].toInt(1500)});
    }
    for (auto v : o["path"].toArray())
        r.path.append(pose(v.toObject()));
    // Imported recipes always need an explicit local motion commissioning step.
    r.dryRun = true;
    r.commissioned = false;
    *output = r;
    return true;
}
bool save(const QString& path, const Recipe& r, QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(r.toJson()).toJson()) < 0 ||
        !file.commit())
    {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}
bool load(const QString& path, Recipe* r, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        if (error)
            *error = file.errorString();
        return false;
    }
    if (file.size() > 1024 * 1024)
    {
        if (error)
            *error = "Recipe exceeds 1 MiB.";
        return false;
    }
    QJsonParseError parse;
    auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
    {
        if (error)
            *error = "Invalid recipe JSON: " + parse.errorString();
        return false;
    }
    if (!Recipe::fromJson(doc.object(), r, error))
        return false;
    const auto checked = compile(*r);
    if (!checked.errors.isEmpty())
    {
        if (error)
            *error = checked.errors.join('\n');
        return false;
    }
    return true;
}

bool usesPlannedPick(const Recipe& r)
{
    return r.kind == Kind::MultiRobot && r.sharedConveyor && r.workers.size() == 1 &&
           r.workers.first().axes <= 4 && !r.orientParts && !r.movingPockets;
}

Build compile(const Recipe& r)
{
    Build build;
    const int kind = int(r.kind);
    if (kind < 1 || kind > 20)
    {
        build.errors << "Select one of the 20 supported workflows.";
        return build;
    }
    const auto use = catalog().at(kind - 1);
    const bool targetVision = use.movingOutput || r.kind == Kind::MultiCamera;
    const bool movingOutput = use.movingOutput || r.movingPockets;
    const bool outputTarget = targetVision || r.movingPockets;
    const bool sourceGrid =
        r.kind == Kind::Tray || r.kind == Kind::Assembly || r.kind == Kind::MultiTool;
    const bool targetGrid =
        r.kind == Kind::Pack || r.kind == Kind::Batch || r.kind == Kind::MultiTool || r.indexedBoxes;
    auto require = [&](bool ok, const QString& message)
    {
        if (!ok)
        {
            build.requirements << message;
            if (!r.dryRun)
                build.errors << message;
        }
    };
    auto check = [&](bool ok, const QString& message)
    {
        if (!ok)
            build.errors << message;
    };
    auto finite = [](double v) { return std::isfinite(v) && std::abs(v) <= 1000000; };
    check(!r.sharedConveyor || r.kind==Kind::MultiRobot,"Shared conveyor mode requires Multiple robots.");
    if(r.movingPockets) {
        check(r.kind==Kind::MultiRobot && r.sharedConveyor,"Encoder pockets require Multiple robots with one shared camera");
        check(!r.indexedBoxes,"Moving pockets cannot use stopped-box indexing");
        const auto inputEncoder=r.calibrationContext["trackings"].toObject()[QString::number(r.inputBelt.tracking)].toObject()["encoder"].toString();
        const auto outputEncoder=r.calibrationContext["trackings"].toObject()[QString::number(r.outputBelt.tracking)].toObject()["encoder"].toString();
        check(inputEncoder.isEmpty() || outputEncoder.isEmpty() || inputEncoder!=outputEncoder,"Each belt needs its own physical encoder");
        check(r.outputBelt.tracking!=r.inputBelt.tracking,"Input and output need distinct tracking encoders");
        check(finite(r.pocketPitch) && r.pocketPitch>=1 && r.pocketPitch<=100000 && finite(r.pocketTravel) && r.pocketTravel>=r.pocketPitch && r.pocketTravel<=100000 && r.pocketTravel/r.pocketPitch<=4095,"Invalid pocket pitch / travel window");
        check(finite(r.pocketDatum)&&finite(r.pocketX)&&finite(r.pocketY)&&finite(r.pocketZ)&&std::abs(r.pocketZ)<1e-8,"Pocket origin must be finite on output contact plane Z=0");
        check(finite(r.outputMaxSpeed)&&r.outputMaxSpeed>0&&r.outputMaxSpeed<=10000,"Output maximum speed must be 0..10000 mm/s");
        check(std::abs(r.outputBelt.dz)<1e-8 && std::abs(std::hypot(r.outputBelt.dx,r.outputBelt.dy)-1)<1e-5,"Output pocket direction must be a unit vector in its conveyor plane");
        build.requirements<<"Every indexed fixture must contain an empty, mechanically registered box; register phase with both belts stopped before each run";
    }
    check(!r.controlBelts || r.movingPockets,"Belt controls require the moving-box workflow");
    if(r.controlBelts) {
        QSet<QString> channels;
        for(int i=0;i<2;++i) {
            const QString device=i?r.outputDriveDevice:r.inputDriveDevice,on=i?r.outputDriveOn:r.inputDriveOn,off=i?r.outputDriveOff:r.inputDriveOff;
            const auto start=QRegularExpression("^M0?3 D([0-9]+)$").match(on.toUpper());const auto stop=QRegularExpression("^M0?(?:5|6) D([0-9]+)$").match(off.toUpper());
            if(device.startsWith("robot")) {
                bool startPortValid=false,stopPortValid=false;
                const int startPort=start.captured(1).toInt(&startPortValid),stopPort=stop.captured(1).toInt(&stopPortValid);
                check(QRegularExpression("^robot[0-9]{1,3}$").match(device).hasMatch() && start.hasMatch() && stop.hasMatch() && startPortValid && stopPortValid && startPort==stopPort,"Robot belt drives require matching M03 Dn / M05 Dn (or M6 Dn)");
                const QString channel=device+"/"+QString::number(startPort);check(!channels.contains(channel),"Belts need separate output channels");channels.insert(channel);
                for(const auto& w:r.workers)if(device=="robot"+QString::number(w.robot)) {
                    for (const auto& command : {w.on.isEmpty()?r.tools.value(0).on:w.on,
                                                 w.off.isEmpty()?r.tools.value(0).off:w.off}) {
                        const auto grip=QRegularExpression("(?:^| )D([0-9]+)(?:$| )").match(command.toUpper());
                        check(startPort!=(grip.hasMatch()?grip.captured(1).toInt():0),"Belt and gripper outputs must be separate");
                    }
                }
            } else {
                check(QRegularExpression("^conveyor[0-9]{1,3}$").match(device).hasMatch() && QRegularExpression("^M311 [0-9]+(?:\\.[0-9]+)?$").match(on).hasMatch() && off=="M311 0","Conveyor drives require M311 speed / M311 0");
                check(!channels.contains(device),"Belts need separate conveyor devices");channels.insert(device);
            }
        }
    }
    check(!r.runContinuously || r.movingPockets,"Continuous workers require encoder-indexed moving boxes");
    check(!r.orientParts || (r.kind==Kind::MultiRobot && r.sharedConveyor),"Multi-robot orientation requires a shared conveyor");
    if (r.indexedBoxes) {
        check(r.kind == Kind::MovingPick && !r.feederEnabled, "Indexed boxes require conveyor pickup without feeder pulses");
        check(r.cakeConveyor >= 0 && r.cakeConveyor < 32 && r.boxConveyor >= 0 && r.boxConveyor < 32 && r.cakeConveyor != r.boxConveyor, "Select two distinct conveyor devices");
        check(finite(r.cakeSpeed) && finite(r.boxSpeed) && r.cakeSpeed > 0 && r.boxSpeed > 0, "Conveyor speeds must be finite and positive");
        check(QRegularExpression("^[A-Za-z_][A-Za-z0-9_.]*$").match(r.boxSensor).hasMatch(), "Bind a box presence input variable");
        check(r.boxDebounceMs >= 20 && r.boxDebounceMs <= 1000 && r.boxSettleMs >= 0 && r.boxSettleMs <= 5000 && r.boxTimeoutMs >= r.boxDebounceMs + 100 && r.boxTimeoutMs <= 120000, "Invalid box debounce, settle or exchange timeout");
        check(r.tools.size() == 1, "Indexed packing uses one gripper");
        build.requirements << "Register empty boxes at a repeatable stop position; verify the box sensor and both conveyors";
    }
    if(r.feederEnabled) {
        check(use.vision&&!use.movingInput&&r.kind!=Kind::MultiRobot,"Feeder refill requires a stationary vision pickup");
        check(r.feederPulseMs>=20&&r.feederPulseMs<=10000&&r.feederSettleMs>=50&&r.feederSettleMs<=10000,"Invalid feeder pulse / settle time");
        const auto on=QRegularExpression("^M0?3\\s+D([0-9]+)$").match(r.feederOn.trimmed().toUpper());
        const auto off=QRegularExpression("^M0?(?:5|6)\\s+D([0-9]+)$").match(r.feederOff.trimmed().toUpper());
        check(on.hasMatch()&&off.hasMatch()&&on.captured(1)==off.captured(1),
              "Use M03 Dn / M05 Dn on the same feeder output");
        for(const auto& tool:r.tools) {
            for(const auto& command:{tool.on,tool.off}) {
                const auto channel=QRegularExpression("(?:^|\\s)D([0-9]+)(?:$|\\s)").match(command.toUpper());
                check(!on.hasMatch()||on.captured(1).toInt()!=(channel.hasMatch()?channel.captured(1).toInt():0),
                      "Feeder and gripper must use separate output channels");
            }
        }
    }
    check(QRegularExpression("^[A-Za-z0-9_-]{1,64}$").match(r.id).hasMatch(),
          "Recipe ID is invalid.");
    check(r.robot >= 0 && r.robot <= 999 && r.axes >= 3 && r.axes <= 6,
          "Robot ID / axis count is invalid.");
    check(r.cycles >= 1 && r.cycles <= 10000 && r.attempts >= 1 && r.attempts <= 20,
          "Cycles 1..10000; attempts 1..20.");
    check(r.timeoutMs >= 20 && r.timeoutMs <= 120000 && r.settleMs >= 0 && r.settleMs <= 10000,
          "Invalid timeout / settle time.");
    check(finite(r.safeZ) && finite(r.travelFeed) && finite(r.processFeed) && r.travelFeed > 0 &&
              r.processFeed > 0,
          "Finite Z and positive feed rates are required.");
    check(std::isfinite(r.confidence) && r.confidence >= 0 && r.confidence <= 1,
          "Confidence must be 0..1.");
    check(r.classId >= -1 && r.classId <= 10000, "Class ID must be -1..10000.");
    check(QStringList{"Blob", "Circle", "Template", "YOLO", "QR", "External"}.contains(r.algorithm),
          "Unsupported detector algorithm.");
    for (const auto& missing : Calibration::pending(r))
        require(false, "Calibrate: " + missing);
    auto validatePose = [&](const Pose& p, const QString& name, int axisCount = -1)
    {
        const int axes = axisCount < 0 ? r.axes : axisCount;
        check(finite(p.x) && finite(p.y) && finite(p.z) && finite(p.w) && finite(p.u) &&
                  finite(p.v),
              name + ": pose must be finite.");
        check(r.safeZ > p.z, name + ": Safe Z must be above process Z.");
        check(axes >= 4 || p.w == 0, name + ": W requires at least 4 axes.");
        check(axes >= 5 || p.u == 0, name + ": U requires at least 5 axes.");
        check(axes >= 6 || p.v == 0, name + ": V requires 6 axes.");
    };
    check(finite(r.approachMm) && r.approachMm > 0 && r.approachMm <= 100, "Approach clearance must be 0–100 mm.");
    validatePose(r.source, "Input");
    validatePose(r.destination, "Output");
    auto validateGrid = [&](const Grid& g, const Pose& base, const QString& label)
    {
        check(g.rows >= 1 && g.rows <= 100 && g.columns >= 1 && g.columns <= 100 && g.layers >= 1 &&
                  g.layers <= 100,
              label + ": grid dimensions 1..100.");
        check(g.basis.size() == 9, "Grid basis must be a 3×3 matrix.");
        if (g.basis.size() == 9)
        {
            for (auto value : g.basis)
                check(value.isDouble() && finite(value.toDouble()), "Invalid grid basis");
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                {
                    double dot = 0;
                    for (int k = 0; k < 3; ++k)
                        dot += g.basis[k * 3 + i].toDouble() * g.basis[k * 3 + j].toDouble();
                    check(std::abs(dot - (i == j ? 1 : 0)) < 1e-5,
                          "Grid basis must be orthonormal");
                }
            const double top = base.z + qMax(0., (g.columns - 1) * g.dx * g.basis[6].toDouble()) +
                               qMax(0., (g.rows - 1) * g.dy * g.basis[7].toDouble()) +
                               qMax(0., (g.layers - 1) * g.dz * g.basis[8].toDouble());
            check(r.safeZ > top + (r.tiltedPlane ? r.approachMm : 0), label + ": rotated grid / approach crosses Safe Z.");
            if(r.tiltedPlane) check(g.basis[8].toDouble() >= .1,label+": grid normal must face accessible +Z.");
        }
        check(finite(g.dx) && finite(g.dy) && finite(g.dz), label + ": finite pitch is required.");
        check((g.columns == 1 || g.dx != 0) && (g.rows == 1 || g.dy != 0) &&
                  (g.layers == 1 || g.dz != 0),
              label + ": repeated cells need nonzero pitch.");
    };
    if (sourceGrid)
        validateGrid(r.sourceGrid, r.source, "Input");
    if (targetGrid)
        validateGrid(r.destinationGrid, r.destination, "Output");
    auto validateZone = [&](const Zone& z)
    {
        check(finite(z.minX) && finite(z.maxX) && finite(z.minY) && finite(z.maxY) &&
                  z.minX < z.maxX && z.minY < z.maxY,
              "Pick zones need finite ordered bounds.");
    };
    validateZone(r.sourceZone);
    validateZone(r.targetZone);
    const QStringList bindings{r.inputReady,       r.outputReady,     r.machineReady,
                               r.machineDone,      r.angleVariable,
                               r.angleUidVariable, r.barcodeVariable, r.barcodeUidVariable};
    for (const auto& binding : bindings)
        check(binding.isEmpty() || identifier(binding), "Invalid variable binding: " + binding);
    auto validateCamera = [&](const QString& id, const QString& role, const Zone* workerZone = nullptr)
    {
        check(id.isEmpty() || cameraId(id), role + ": invalid camera ID.");
        const auto mapping=r.calibrationContext["cameras"].toObject()[id].toObject()["geometry"].toObject()["mapping"].toObject();
        double a,b,c;
        const bool plane=WorkPlane::read(mapping,a,b,c);
        if(mapping.contains("plane")) check(plane,role+": invalid XYZ plane.");
        if(plane && !r.tiltedPlane) check(std::abs(a)+std::abs(b)<1e-8,role+": enable Tilted work plane for this camera.");
        if(r.tiltedPlane && plane && !r.sharedConveyor) {
            const auto z=workerZone ? *workerZone : role=="Output-slot camera" ? r.targetZone : r.sourceZone;
            double top=-1e100;
            for(double x:{z.minX,z.maxX}) for(double y:{z.minY,z.maxY}) top=qMax(top,a*x+b*y+c);
            check(top+r.approachMm < r.safeZ,role+": working plane / approach crosses Safe Z.");
        }
        require(!id.isEmpty(),
                role + ": select a configured camera with robot-space calibration and tracking.");
    };
    auto planeBelt = [&](const QString& id,const Belt& belt) {
        if(!r.tiltedPlane || belt.tracking<0) return;
        double a,b,c;
        const auto mapping=r.calibrationContext["cameras"].toObject()[id].toObject()["geometry"].toObject()["mapping"].toObject();
        if(WorkPlane::read(mapping,a,b,c)) {
            const double length=std::hypot(std::hypot(belt.dx,belt.dy),belt.dz);
            check(length>1e-8 && std::abs(belt.dz-a*belt.dx-b*belt.dy)/length < .001,
                  "Encoder travel must lie on the calibrated camera plane.");
        }
    };
    if(use.movingInput && r.kind!=Kind::MultiRobot) planeBelt(r.camera,r.inputBelt);
    if(use.movingOutput) planeBelt(r.targetCamera,r.outputBelt);
    for(const auto& w:r.workers) if(!r.sharedConveyor && w.inputBelt.tracking>=0) planeBelt(w.camera,w.inputBelt);
    if (use.vision && r.kind != Kind::MultiRobot)
        validateCamera(r.camera, "Input camera");
    if (targetVision)
    {
        validateCamera(r.targetCamera, "Output-slot camera");
        check(r.camera.isEmpty() || r.camera != r.targetCamera,
              "Input and output-slot cameras must be distinct.");
    }
    if (r.kind == Kind::MultiCamera)
    {
        validateCamera(r.verifyCamera, "Verification camera");
        check(r.verifyCamera.isEmpty() ||
                  (r.verifyCamera != r.camera && r.verifyCamera != r.targetCamera),
              "Verification needs a separate camera/ROI.");
    }
    auto validateBelt = [&](const Belt& b, bool stationaryAllowed = false)
    {
        check(b.tracking >= (stationaryAllowed ? -1 : 0) && b.tracking <= 999 && finite(b.dx) &&
                  finite(b.dy) && finite(b.dz) && std::hypot(std::hypot(b.dx, b.dy), b.dz) > .0001,
              "Conveyor needs a tracking ID and nonzero encoder direction.");
        check(r.tiltedPlane || std::abs(b.dz)<1e-8,"Enable Tilted work plane for encoder Z travel.");
    };
    const auto trackingContext = r.calibrationContext["trackings"].toObject();
    const auto webcamSource = [&](const Belt& belt) {
        return trackingContext[QString::number(belt.tracking)].toObject();
    };
    const auto webcamInput = webcamSource(r.inputBelt);
    if (webcamInput["type"] == "Webcam markers") {
        const auto markerCamera = webcamInput["camera"].toString();
        const auto camera = r.calibrationContext["cameras"].toObject()[markerCamera].toObject();
        const auto markerMap = camera["geometry"].toObject()["mapping"].toObject();
        require(r.kind == Kind::MultiRobot && r.sharedConveyor, "Webcam belt tracking requires Upstream camera.");
        require(!markerCamera.isEmpty() && camera["beltMarkers"].toBool() &&
                    camera["beltTracking"].toInt(-1) == r.inputBelt.tracking &&
                    camera["source"] == "USB camera" && !camera["cameraDeviceId"].toString().isEmpty() &&
                    !camera["external"].toObject()["enabled"].toBool() &&
                    markerMap["target"].toString() == "conveyor" + QString::number(r.inputBelt.tracking),
                "Configure one named webcam with a matching calibrated conveyor frame.");
        require(r.inputBelt.dx > 0 && std::abs(r.inputBelt.dy) < 1e-8 && std::abs(r.inputBelt.dz) < 1e-8,
                "Apply the Input · Webcam travel calibration to set direction +X.");
    }
    if (movingOutput || r.movingPockets)
        check(webcamSource(r.outputBelt)["type"] != "Webcam markers",
              "Webcam belt tracking supports input pickup. Moving output requires its own source.");
    auto checkDelay = [&](const Belt& b)
    {
        check(std::isfinite(b.latencyMs) && b.latencyMs >= 0 && b.latencyMs <= 1000,
              "Camera delay must be 0–1000 ms.");
    };
    checkDelay(r.inputBelt);
    checkDelay(r.outputBelt);
    for (auto w : r.workers)
        checkDelay(w.inputBelt);
    if (use.movingInput)
        validateBelt(r.inputBelt);
    if (movingOutput)
        validateBelt(r.outputBelt);
    if (use.movingOutput)
        build.requirements << "Output camera must detect empty fixtures/slots; fresh encoder "
                              "feedback is required.";
    check(!r.tools.isEmpty() && r.tools.size() <= 8, "Configure 1..8 tool channels.");
    if (r.kind != Kind::MultiTool)
        check(r.tools.size() == 1, "This workflow uses one tool channel; choose Multiple suction "
                                   "cups for grouped picking.");
    if (r.kind == Kind::MultiTool)
        check(r.tools.size() >= 2,
              "Multiple suction cups needs at least two independent channels.");
    for (const auto& t : r.tools)
    {
        // Command payloads are quoted strings in generated Psend calls.
        for (const auto& command : {t.on, t.off})
            check(!command.trimmed().isEmpty() && command.size() <= 256 &&
                      !command.contains(QRegularExpression("[\"\\r\\n]")),
                  "Tool commands must be one line without double quotes.");
        check(t.feedback.isEmpty() || identifier(t.feedback), "Invalid tool feedback variable.");
        check(finite(t.dx) && finite(t.dy) && finite(t.dz), "Tool offsets must be finite.");
        require(!t.feedback.isEmpty() || r.allowTimedGrip || r.kind == Kind::Path ||
                    r.kind == Kind::MultiRobot,
                "Bind a grip-confirmed signal for each tool channel.");
    }
    check(!r.jobs.isEmpty() && r.jobs.size() <= 100, "Configure 1..100 destination/kit rows.");
    int batch = 0;
    QSet<int> classes;
    QSet<QString> codes;
    for (const auto& job : r.jobs)
    {
        validatePose(job.destination, "Destination row");
        check(job.quantity >= 1 && job.quantity <= 1000 && job.type >= -1 && job.type <= 10000,
              "Invalid row quantity / class ID.");
        batch += qBound(0, job.quantity, 1000);
        check(job.code.size() <= 128 && !job.code.contains(QRegularExpression("[\"\\r\\n]")),
              "Route code must be one line without double quotes.");
        if (r.kind == Kind::Sort)
        {
            check(job.type >= 0 && !classes.contains(job.type),
                  "Sorting needs unique nonnegative class IDs.");
            classes.insert(job.type);
        }
        if (r.kind == Kind::Trace)
        {
            check(!job.code.isEmpty() && !codes.contains(job.code),
                  "Code routes must be nonempty and unique.");
            codes.insert(job.code);
        }
        if (r.kind == Kind::Kit)
            check(job.type >= 0, "Each kit component needs a class ID.");
    }
    if (r.kind == Kind::Inspect)
        check(r.jobs.size() == 2, "Inspection uses exactly two rows: OK, then NG.");
    if (r.kind == Kind::Orient)
    {
        check(r.axes >= 4, "Orientation requires at least 4 robot axes.");
        check(r.angleVariable.isEmpty() == r.angleUidVariable.isEmpty(),
              "External angle and object UID must be bound together.");
        if (r.angleVariable.isEmpty())
            check(r.algorithm == "Blob" || r.algorithm == "QR" || r.algorithm == "External",
                  "Orientation requires Blob/QR angles or measured External angles.");
    }
    if (r.kind == Kind::Trace)
    {
        check(r.barcodeVariable.isEmpty() == r.barcodeUidVariable.isEmpty(),
              "External code and object UID must be bound together.");
        if (r.barcodeVariable.isEmpty())
            check(r.algorithm == "QR" || r.algorithm == "External", "Code routing requires QR or External decoded codes.");
    }
    if (r.kind == Kind::Inspect)
        build.requirements << "Inspection requires exactly one detected object and an enabled "
                              "OK/NG inspection recipe.";
    if (r.kind == Kind::Machine)
    {
        require(!r.machineReady.isEmpty() && !r.machineDone.isEmpty(),
                "Bind machine Ready and Done signals; Done must return to 0 before Start.");
        check(QRegularExpression("^(robot|device|conveyor|slider)[0-9]+$")
                  .match(r.machineDevice)
                  .hasMatch(),
              "Select a concrete machine device ID.");
        check(!r.machineCommand.isEmpty() &&
                  !r.machineCommand.contains(QRegularExpression("[\"\\r\\n]")),
              "Machine Start command must be one quoted-safe line.");
        if (!r.jobs.isEmpty())
            check(r.jobs[0].destination.x != r.destination.x ||
                      r.jobs[0].destination.y != r.destination.y ||
                      r.jobs[0].destination.z != r.destination.z,
                  "Machine unload destination must differ from its load pose.");
    }
    const int grouped = r.kind == Kind::Batch       ? (r.jobs.isEmpty() ? 1 : r.jobs[0].quantity)
                        : r.kind == Kind::MultiTool ? r.tools.size()
                        : r.kind == Kind::Assembly  ? batch
                                                    : 1;
    if (sourceGrid && build.errors.isEmpty())
        check(r.cycles * grouped <= capacity(r.sourceGrid),
              "Input grid does not contain enough cells for this batch.");
    if (targetGrid && !r.indexedBoxes && build.errors.isEmpty())
        check((r.kind == Kind::Batch ? grouped : r.cycles * grouped) <= capacity(r.destinationGrid),
              "Output pattern has insufficient capacity.");
    if ((r.kind == Kind::Batch || r.kind == Kind::Kit) && r.cycles > 1)
        require(!r.outputReady.isEmpty(),
                "Bind output Ready for container exchange between groups (1 → 0 → 1).");
    if (r.kind == Kind::Path)
    {
        check(r.path.size() >= 2 && r.path.size() <= 500, "Path requires 2..500 waypoints.");
        for (const auto& p : r.path)
            validatePose(p, "Waypoint");
    }
    if (r.kind == Kind::MultiRobot)
    {
        check(r.workers.size() >= (r.sharedConveyor?1:2) && r.workers.size() <= 8,
              r.sharedConveyor?"Configure 1..8 conveyor robots.":"Configure 2..8 robot workers.");
        require(r.workers.size()==1 || r.disjointWorkspaces, "Confirm physically separate robot motion envelopes.");
        if(r.sharedConveyor) {
            validateCamera(r.camera,"Shared conveyor camera");
            validateBelt(r.inputBelt);
            check(std::abs(r.inputBelt.dz)<1e-8,"Conveyor frame Z=0 is the product contact plane.");
            check(finite(r.queueTravelMm) && r.queueTravelMm>=10 && r.queueTravelMm<=100000,
                  "Queue travel must be 10..100000 mm.");
            check(r.queueMaxAgeMs>=1000 && r.queueMaxAgeMs<=600000,"Queue age must be 1000..600000 ms.");
            check(finite(r.queueMergeMm) && r.queueMergeMm>=.1 && r.queueMergeMm<=50,
                  "Queue identity tolerance must be 0.1..50 mm.");
            const auto map=r.calibrationContext["cameras"].toObject()[r.camera].toObject()["geometry"].toObject()["mapping"].toObject();
            require(map["target"].toString()=="conveyor"+QString::number(r.inputBelt.tracking),
                    "Calibrate the shared camera in the selected conveyor frame.");
        }
        QSet<int> robots;
        QSet<QString> cameras, feedbackSignals;
        for (const auto& w : r.workers)
        {
            check(w.robot >= 0 && w.robot <= 999 && !robots.contains(w.robot),
                  "Each worker needs a distinct robot ID.");
            robots.insert(w.robot);
            if(!r.sharedConveyor) validateCamera(w.camera, "Worker camera", &w.zone);
            else {
                const bool valid=ConveyorFrame::valid(w.conveyorFrame);
                require(valid,QString("Calibrate conveyor → robot%1 frame.").arg(w.robot));
                if(!w.conveyorFrame.isEmpty()) check(valid,"Invalid conveyor-to-robot rigid frame.");
                if(valid) {
                    const auto R=w.conveyorFrame["rotation"].toArray(), t=w.conveyorFrame["origin"].toArray();
                    for(double x:{w.zone.minX,w.zone.maxX}) for(double y:{w.zone.minY,w.zone.maxY}) {
                        const double z=t[2].toDouble()-(R[2].toDouble()*(x-t[0].toDouble())+R[5].toDouble()*(y-t[1].toDouble()))/R[8].toDouble();
                        check(z+r.approachMm < r.safeZ,"Worker plane / approach crosses Safe Z.");
                    }
                }
            }
            if(r.movingPockets) {
                require(ConveyorFrame::valid(w.outputFrame),QString("Calibrate output conveyor → robot%1 frame.").arg(w.robot));
                if(!w.outputFrame.isEmpty()) check(ConveyorFrame::valid(w.outputFrame),"Invalid output-conveyor rigid frame");
                validateZone(w.placeZone);
                check(w.placeLeadMs>=0&&w.placeLeadMs<=30000,"Place lead must cover claim to release, 0..30000 ms");
                if(ConveyorFrame::valid(w.outputFrame)) {
                    const auto R=w.outputFrame["rotation"].toArray(),T=w.outputFrame["origin"].toArray();
                    for(double x:{w.placeZone.minX,w.placeZone.maxX}) for(double y:{w.placeZone.minY,w.placeZone.maxY}) {
                        double z=T[2].toDouble()-(R[2].toDouble()*(x-T[0].toDouble())+R[5].toDouble()*(y-T[1].toDouble()))/R[8].toDouble();
                        check(z+r.approachMm<r.safeZ,"Output pocket plane / approach crosses Safe Z");
                    }
                }
            }
            if(r.orientParts) check(w.axes>=4,"Spoon orientation requires a calibrated rotation joint on every robot");
            validateZone(w.zone);
            check(w.pickLeadMs>=0 && w.pickLeadMs<=30000,"Worker pick lead time must be 0..30000 ms.");
            if(!r.sharedConveyor) validateBelt(w.inputBelt, true);
            check(w.axes >= 3 && w.axes <= 6 && finite(w.pickZ) && r.safeZ > w.pickZ,
                  "Worker axes / pick height is invalid.");
            validatePose(w.destination, "Worker output", w.axes);
            check((w.axes >= 4 || w.destination.w == 0) && (w.axes >= 5 || w.destination.u == 0) &&
                      (w.axes >= 6 || w.destination.v == 0),
                  "Worker output exceeds its axis count.");
            for (const auto& command : {w.on, w.off})
                check(command.size() <= 256 && !command.contains(QRegularExpression("[\"\\r\\n]")),
                      "Worker tool command is invalid.");
            check(w.feedback.isEmpty() || identifier(w.feedback),
                  "Invalid worker feedback variable.");
            require(r.allowTimedGrip || !w.feedback.isEmpty(),
                    "Bind each worker gripper feedback signal.");
            check(w.feedback.isEmpty() || !feedbackSignals.contains(w.feedback),
                  "Each robot needs its own gripper feedback signal.");
            feedbackSignals.insert(w.feedback);
            check(r.sharedConveyor || w.camera.isEmpty() || !cameras.contains(w.camera),
                  "Each worker camera must be calibrated directly to that robot.");
            cameras.insert(w.camera);
        }
    }
    build.requirements.removeDuplicates();
    if (!build.errors.isEmpty())
        return build;

    Worker single;
    single.robot = r.robot;
    single.camera = r.camera;
    single.zone = r.sourceZone;
    QVector<Worker> workers = r.kind == Kind::MultiRobot ? r.workers : QVector<Worker>{single};
    if(r.kind==Kind::MultiRobot && r.sharedConveyor)
        for(auto& w:workers) { w.camera=r.camera; w.inputBelt=r.inputBelt; }
    QString pocketName="Pockets_"+r.id;pocketName.remove('-');
    const QString pocketSetup="M98 PpocketSetup("+quote(pocketName)+", "+QString::number(r.outputBelt.tracking)+", "+n(r.pocketPitch)+", "+n(r.pocketDatum)+", "+n(r.pocketX)+", "+n(r.pocketY)+", "+n(r.pocketZ)+", "+n(r.outputBelt.dx)+", "+n(r.outputBelt.dy)+", "+n(r.outputBelt.dz)+", "+n(r.pocketTravel)+", "+n(r.outputMaxSpeed)+")";
    if(r.movingPockets) {
        QString phase=(r.dryRun?QString():Calibration::guardComment(r))+"; Automation recipe "+r.id+" / box phase\n; STOP both belts; CLEAR boxes in both robot zones. Align reference box at taught datum.\n";
        if(!r.dryRun) {
            phase+="M98 PpocketClear("+quote(pocketName)+")\nM98 PvisionStart("+quote(r.camera)+")\n";
            phase+="FOR #PhaseCheck = 1 TO 5\nM98 PvisionWait("+quote(r.camera)+", #PhaseImage, "+QString::number(r.timeoutMs)+")\nIF #PhaseImage.Ready == 1 AND #PhaseImage.Count == 0 AND #PhaseImage.TrackCount == 0\nBREAK\nENDIF\nENDFOR\n";
            phase+="M98 Passert(#PhaseImage.Ready == 1 AND #PhaseImage.Count == 0 AND #PhaseImage.TrackCount == 0, \"Clear the entire source belt before registering phase\")\nM98 PvisionQueueReset("+quote(r.camera)+")\n";
            phase+=pocketSetup+"\nM98 Pdelay(150)\nM98 PpocketArm("+quote(pocketName)+")\n";
        }
        else phase+="M98 PlogMessage(\"Phase preview: no encoder access\")\n";
        if(!r.dryRun) phase+="; @calibration-source "+Calibration::digest(phase)+"\n";
        build.programs.append({r.name+" · Register empty box phase",phase,workers.first().robot});
    }
    if(r.controlBelts) for(bool start:{true,false}) {
        QString drive=(r.dryRun?QString():Calibration::guardComment(r))+"; Automation recipe "+r.id+" / belt controls\n";
        if(!r.dryRun) {
            if(start) drive+="M98 PvisionRead("+quote(r.camera)+", #DriveCamera)\nM98 Passert(#DriveCamera.Ready == 1, \"Source camera must be live before starting belts\")\nM98 PpocketStatus("+quote(pocketName)+", #DrivePhase)\nM98 Passert(#DrivePhase.Ready == 1, \"Register empty box phase before starting belts\")\n";
            for(int i=0;i<2;++i) drive+="M98 Psend("+(i?r.outputDriveDevice:r.inputDriveDevice)+", "+quote(start?(i?r.outputDriveOn:r.inputDriveOn):(i?r.outputDriveOff:r.inputDriveOff))+", #DriveReply, 5000)\n";
            drive+="; @calibration-source "+Calibration::digest(drive)+"\n";
        } else drive+="M98 PlogMessage(\"Belt controls preview: no output commands\")\n";
        build.programs.append({r.name+(start?" · Start belts":" · Stop belts"),drive,workers.first().robot});
    }
    for (const auto& worker : workers)
    {
        const bool plannedPick = usesPlannedPick(r);
        const bool planeMotion=r.tiltedPlane || (r.kind==Kind::MultiRobot && r.sharedConveyor);
        const int axes = r.kind == Kind::MultiRobot ? worker.axes : r.axes;
        const bool inputMoving =
            r.kind == Kind::MultiRobot ? worker.inputBelt.tracking >= 0 : use.movingInput;
        QVector<Tool> tools = r.tools;
        Pose inputPose = r.source, outputPose = r.destination;
        if (r.kind == Kind::MultiRobot)
        {
            inputPose.z = worker.pickZ;
            outputPose = worker.destination;
            if (!worker.on.isEmpty())
                tools[0].on = worker.on;
            if (!worker.off.isEmpty())
                tools[0].off = worker.off;
            tools[0].feedback = worker.feedback;
            const auto tip = r.calibration.value(QString("tool/%1/0").arg(worker.robot))
                                 .toObject()
                                 .value("values")
                                 .toObject()
                                 .value("tip")
                                 .toArray();
            if (tip.size() == 3)
            {
                tools[0].dx = tip[0].toDouble();
                tools[0].dy = tip[1].toDouble();
                tools[0].dz = tip[2].toDouble();
            }
        }
        QString cleanId = r.id;
        cleanId.remove('-');
        const QString ns = "Auto_" + cleanId + "_R" + QString::number(worker.robot);
        auto v = [&](const QString& field) { return "#" + ns + "." + field; };
        QString code = (r.dryRun ? QString() : Calibration::guardComment(r)) +
                       "; Automation recipe " + r.id + " / use case " + QString::number(kind) +
                       "\n";
        auto line = [&](const QString& text) { code += text + '\n'; };
        auto set = [&](const QString& field, const QString& expression)
        { line(v(field) + " = " + expression); };
        auto assertion = [&](const QString& expression, const QString& message)
        { line("M98 Passert(" + expression + ", " + quote(message) + ")"); };
        auto log = [&](const QString& message) { line("M98 PlogMessage(" + quote(message) + ")"); };
        auto motion = [&](const QString& command)
        {
            if (r.indexedBoxes) assertion("#" + r.boxSensor + " == 1", "Box removed during filling");
            line("M98 Psend(robot" + QString::number(worker.robot) + ", " + quote(command) + ", " +
                 v("Reply") + ", 120000)");
        };
        auto checkpoint = [&](const QString& phase, int tip, const QString& uid) {
            const auto evidence = r.calibrationContext["simulation"].toBool() ? "simulation" : (phase == "processing" || phase == "completed") ? "controller" : (tools[tip].feedback.isEmpty() ? "timed" : "sensor");
            line("M98 Pcheckpoint(" + quote(phase) + ", " + v("Cycle") + ", " + uid + ", robot" +
                 QString::number(worker.robot) + ", " + QString::number(tip) + ", " + quote(evidence) + ")");
        };
        Tool activeTool = tools.first();
        auto rawMove = [&](const QString& xyz, bool follow = false)
        {
            if (r.indexedBoxes) assertion("#" + r.boxSensor + " == 1", "Box removed during filling");
            const bool retract = xyz.startsWith('Z') && !xyz.contains('X') && !xyz.contains('Y');
            QString corrected = xyz;
            if (!retract)
            {
                set("OX", n(activeTool.dx));
                set("OY", n(activeTool.dy));
                set("OZ", n(activeTool.dz));
                const QStringList xyzNames{"X", "Y", "Z"}, angleNames{"W", "U", "V"};
                for (int joint = axes - 4; joint >= 0; --joint)
                {
                    const auto profile =
                        r.calibration
                            .value(QString("joint/%1/%2").arg(worker.robot).arg(angleNames[joint]))
                            .toObject()
                            .value("values")
                            .toObject();
                    const auto a = profile["axis"].toArray(), p = profile["origin"].toArray();
                    if (a.size() != 3 || p.size() != 3)
                        continue; // Dry-run preview before calibration.
                    set("Cos", "#cos(" + v(angleNames[joint]) + " * " +
                                   n(profile["scale"].toDouble(1)) + ")");
                    set("Sin", "#sin(" + v(angleNames[joint]) + " * " +
                                   n(profile["scale"].toDouble(1)) + ")");
                    for (auto name : xyzNames)
                        set("Old" + name, v("O" + name));
                    double cross[3][3] = {{0, -a[2].toDouble(), a[1].toDouble()},
                                          {a[2].toDouble(), 0, -a[0].toDouble()},
                                          {-a[1].toDouble(), a[0].toDouble(), 0}};
                    for (int i = 0; i < 3; ++i)
                    {
                        QString expression = n(p[i].toDouble());
                        for (int j = 0; j < 3; ++j)
                        {
                            const double product = a[i].toDouble() * a[j].toDouble();
                            const QString coefficient =
                                "(" + n(product) + " + " + n((i == j ? 1 : 0) - product) + " * " +
                                v("Cos") + " + " + n(cross[i][j]) + " * " + v("Sin") + ")";
                            expression += " + " + coefficient + " * (" + v("Old" + xyzNames[j]) +
                                          " - " + n(p[j].toDouble()) + ")";
                        }
                        set("O" + xyzNames[i], expression);
                    }
                }
                QRegularExpression coordinates("([XYZ])(?:\\[([^\\]]*)\\]|([^\\s]+))");
                auto matches = coordinates.globalMatch(xyz);
                QStringList commands;
                while (matches.hasNext())
                {
                    auto match = matches.next();
                    auto axis = match.captured(1);
                    auto expression =
                        match.captured(2).isEmpty() ? match.captured(3) : match.captured(2);
                    if (axis == "Z" && expression == n(r.safeZ))
                        commands << "Z" + expression;
                    else
                    {
                        if (axis == "Z")
                            assertion("(" + expression + ") - " + v("OZ") + " < " + n(r.safeZ),
                                      "Calibrated process pose crosses Safe Z");
                        commands << axis + "[(" + expression + ") - " + v("O" + axis) + "]";
                    }
                }
                corrected = commands.join(' ');
            }
            line("IF " + v("AbsoluteMode") + " == 0");
            motion("G90");
            set("AbsoluteMode", "1");
            line("ENDIF");
            line("G01 " + corrected + (!retract && axes >= 4 ? " W[" + v("W") + "]" : "") +
                 (!retract && axes >= 5 ? " U[" + v("U") + "]" : "") +
                 (!retract && axes >= 6 ? " V[" + v("V") + "]" : "") + " F[" + v("Feed") + "]" +
                 (follow ? " SYNC" : ""));
        };
        auto wait = [&](const QString& binding, const QString& message, const QString& value = "1")
        {
            if (!binding.isEmpty())
                line("M98 PwaitUntil(#" + binding + " == " + value + ", " +
                     QString::number(r.timeoutMs) + ", 10, " + quote(message) + ")");
        };
        auto poseSet = [&](const QString& prefix, const Pose& p)
        {
            set(prefix + "X", n(p.x));
            set(prefix + "Y", n(p.y));
            set(prefix + "Z", n(p.z));
            set(prefix + "W", n(p.w));
            set(prefix + "U", n(p.u));
            set(prefix + "V", n(p.v));
            set(prefix+"NX","0"); set(prefix+"NY","0"); set(prefix+"NZ","1");
        };
        auto gridSet =
            [&](const QString& prefix, const Grid& g, const Pose& base, const QString& index)
        {
            assertion(index + " >= 0 AND " + index + " < " + QString::number(capacity(g)),
                      "Pattern exhausted; exchange the tray before starting a new batch");
            const QStringList steps{
                "(" + index + " % " + QString::number(g.columns) + ") * " + n(g.dx),
                "(#floor(" + index + " / " + QString::number(g.columns) + ") % " +
                    QString::number(g.rows) + ") * " + n(g.dy),
                "#floor(" + index + " / " + QString::number(g.rows * g.columns) + ") * " + n(g.dz)};
            const QStringList axes{"X", "Y", "Z"};
            const double origin[3] = {base.x, base.y, base.z};
            for (int i = 0; i < 3; ++i)
            {
                QString expression = n(origin[i]);
                for (int j = 0; j < 3; ++j)
                    expression +=
                        " + " + n(g.basis[i * 3 + j].toDouble()) + " * (" + steps[j] + ")";
                set(prefix + axes[i], expression);
            }
            if(planeMotion) for(int i=0;i<3;++i) set(prefix+"N"+axes[i],n(g.basis[i*3+2].toDouble()));
            set(prefix + "W", n(base.w));
            set(prefix + "U", n(base.u));
            set(prefix + "V", n(base.v));
        };
        auto binding = [&](const QString& camera, const Belt& b, bool moving)
        {
            if(r.sharedConveyor) line("M98 PvisionStart(" + quote(camera) + ")");
            line("M98 PvisionConveyor(" + quote(camera) + ", " +
                 QString::number(moving ? b.tracking : -1) + ", " + n(b.dx) + ", " + n(b.dy) +
                 ", " + n(b.latencyMs) + (r.tiltedPlane || b.dz != 0 ? ", " + n(b.dz) : QString()) + ")");
            if(r.sharedConveyor && r.kind==Kind::MultiRobot) {
                QStringList args{quote(camera),"robot"+QString::number(worker.robot)};
                for(auto x:worker.conveyorFrame["origin"].toArray()) args<<n(x.toDouble());
                for(auto x:worker.conveyorFrame["rotation"].toArray()) args<<n(x.toDouble());
                // Uncalibrated preview stays dry; emit a readable placeholder frame.
                if(args.size()!=14) args={quote(camera),"robot"+QString::number(worker.robot),"0","0","-250","1","0","0","0","1","0","0","0","1"};
                line("M98 PvisionRobotFrame("+args.join(", ")+")");
                line("M98 PvisionQueue("+quote(camera)+", "+n(r.queueTravelMm)+", "+QString::number(r.queueMaxAgeMs)+", "+n(r.queueMergeMm)+")");
                if (plannedPick) {
                    const QJsonArray tip{tools[0].dx,tools[0].dy,tools[0].dz};
                    const auto joint = r.calibration.value(QString("joint/%1/W").arg(worker.robot))
                                           .toObject().value("values").toObject();
                    const auto offset = worker.axes == 4 && joint["axis"].toArray().size() == 3 &&
                                        joint["origin"].toArray().size() == 3
                        ? Calibration::toolOffset(r,worker.robot,{r.source.w,0,0},tip) : tip;
                    const QStringList route{quote(camera),args[1],n(r.approachMm),n(r.travelFeed),
                        n(r.processFeed),n(r.source.w),n(offset[0].toDouble()),n(offset[1].toDouble()),
                        n(offset[2].toDouble()),QString::number(worker.axes == 4)};
                    line("M98 PvisionRoute("+route.join(", ")+")");
                }
            }
            if(!r.sharedConveyor) line("M98 PvisionStart(" + quote(camera) + ")");
        };
        auto orient = [&]() {
            if(!r.orientParts) return;
            assertion(v("Part.ConveyorAngleValid")+" == 1","Part needs a calibrated conveyor angle");
            if(r.directedAngle) assertion(v("Part.ConveyorAngleAxial")+" == 0","Head / handle orientation is ambiguous");
            const auto profile=r.calibration.value("angle/"+QString::number(worker.robot)).toObject()["values"].toObject();
            set("SW",v("Part.ConveyorAngle")+" * "+n(profile["scale"].toDouble(1))+" + "+n(profile["offset"].toDouble()));
        };
        auto refresh =
            [&](const QString& camera, const QString& result, const QString& prefix, bool moving)
        {
            line("M98 P"+QString(r.movingPockets && result=="Slot"?"pocketRefresh":"visionRefresh")+"(" + quote(r.movingPockets && result=="Slot"?pocketName:camera) + ", " + v(result + ".Token") + ", " +
                 v(result) + ")");
            set(prefix + "X", v(result + ".X"));
            set(prefix + "Y", v(result + ".Y"));
            if(planeMotion) {
                assertion(v(result + ".PlaneValid") + " == 1", "Camera needs measured XYZ plane calibration");
                set(prefix + "Z", v(result + ".Z"));
                for(const auto& axis:QStringList{"X","Y","Z"}) set(prefix+"N"+axis,v(result+".Normal"+axis));
            }
            if(result=="Part" && r.orientParts) {orient();set("W",v("SW"));}
            if (r.kind == Kind::Orient && result == "Part") {
                const auto angle = r.calibration.value("angle").toObject().value("values").toObject();
                if (r.angleVariable.isEmpty())
                    assertion(v("Part.AngleValid") + " == 1", "Object angle lost during approach");
                else
                    assertion(gvar(r.angleUidVariable) + " == " + v("Part.UID"),
                              "Angle result does not match refreshed object UID");
                const auto sourceAngle = r.angleVariable.isEmpty() ? v("Part.Angle") : gvar(r.angleVariable);
                set("SW", "(" + sourceAngle + ") * " + n(angle.value("scale").toDouble(1)) + " + " +
                          n(angle.value("offset").toDouble()));
                set("W", v("SW"));
            }
            if (moving)
                line("SYNC robot" + QString::number(worker.robot) + " ([" +
                     v(result + ".VelocityX") + "],[" + v(result + ".VelocityY") + "],[" + v(result + ".VelocityZ") + "])");
        };
        auto acquire = [&](const QString& camera, const Zone& zone, const QString& result,
                           const QString& prefix, const QString& type)
        {
            set(result + ".Found", "0");
            // Allow observations to travel downstream before the first eligible claim.
            // Moving-pocket workers already reserve a destination with its own lease.
            const int searchFrames = r.sharedConveyor && !r.movingPockets && result == "Part" ? qBound(1, r.attempts*r.timeoutMs/50, 2400) : r.attempts;
            line("FOR " + v("Search") + " = 1 TO " + QString::number(searchFrames));
            line("M98 PvisionWait(" + quote(camera) + ", " + v("Frame") + ", " +
                 QString::number(r.timeoutMs) + ")");
            line("M98 PvisionPick(" + quote(camera) + ", " + v(result) + ", robot" +
                 QString::number(worker.robot) + ", " + n(zone.minX) + ", " + n(zone.maxX) + ", " +
                 n(zone.minY) + ", " + n(zone.maxY) + ", " + r.algorithm + ", " + type +
                 ", 30000" + (r.sharedConveyor && !plannedPick ? ", "+QString::number(worker.pickLeadMs) : QString()) + (r.orientParts && result=="Part"?", "+QString::number(r.directedAngle?2:1):QString()) + ")");
            line("IF " + v(result + ".Found") + " == 1");
            line("IF " + v(result + ".Confidence") + " >= " + n(r.confidence));
            line("BREAK");
            line("ENDIF");
            line("M98 PvisionRelease(" + quote(camera) + ", " + v(result + ".Token") + ")");
            set(result + ".Found", "0");
            line("ENDIF");
            if (r.indexedBoxes && result == "Part") line("M98 Pdelay(500)");
            if(r.feederEnabled && result=="Part") {
                line("IF "+v("Search")+" < "+QString::number(r.attempts));
                line("SELECT robot"+QString::number(worker.robot));
                line(r.feederOn);line("M98 Pdelay("+QString::number(r.feederPulseMs)+")");
                line(r.feederOff);line("M98 Pdelay("+QString::number(r.feederSettleMs)+")");
                line("ENDIF");
            }
            line("ENDFOR");
            if(r.movingPockets && result=="Part") {
                line("IF "+v("Part.Found")+" == 0");
                line("M98 PpocketRelease("+quote(pocketName)+", "+v("Slot.Token")+")");log("Waiting for eligible spoon");line("M98 Pdelay(50)");line("CONTINUE");line("ENDIF");
            } else if (plannedPick) {
                line("IF "+v(result+".Found")+" == 0");
                line("M98 Passert(0, "+v(result+".Reason")+")");
                line("ENDIF");
            } else assertion(v(result + ".Found") + " == 1", "No eligible " + result + " after bounded retries");
            set(prefix + "X", v(result + ".X"));
            set(prefix + "Y", v(result + ".Y"));
            if(planeMotion) {
                assertion(v(result + ".PlaneValid") + " == 1", "Camera needs measured XYZ plane calibration");
                set(prefix + "Z", v(result + ".Z"));
                for(const auto& axis:QStringList{"X","Y","Z"}) set(prefix+"N"+axis,v(result+".Normal"+axis));
            }
        };
        auto complete = [&](const QString& camera, const QString& result)
        { line("M98 P"+QString(r.movingPockets && result=="Slot"?"pocketComplete":"visionComplete")+"(" + quote(r.movingPockets && result=="Slot"?pocketName:camera) + ", " + v(result + ".Token") + ")"); };
        set("AbsoluteMode", "0");
        set("DryRun", r.dryRun ? "1" : "0");
        set("Commissioned", Calibration::pending(r).isEmpty() ? "1" : "0");
        set("Completed", "0");
        set("SourceIndex", "0");
        set("DestinationIndex", "0");
        set("State", "0");
        line("IF " + v("DryRun") + " == 0");
        assertion(v("Commissioned") + " == 1", "Commission the configured cell before motion");
        line("SELECT robot" + QString::number(worker.robot));
        const auto gripperResource = quote(QString("robot%1.gripper").arg(worker.robot));
        if (plannedPick) {
            line("M98 PresourceLock("+gripperResource+", 2000)");
            if (!worker.feedback.isEmpty())
                line("M98 PwaitSignal("+quote(worker.feedback)+", 0, "+QString::number(r.timeoutMs)+")");
        }
        if (use.vision)
            binding(worker.camera, r.kind == Kind::MultiRobot ? worker.inputBelt : r.inputBelt,
                    inputMoving);
        if(r.movingPockets) {
            line(pocketSetup);QStringList args{quote(pocketName),"robot"+QString::number(worker.robot)};
            for(auto x:worker.outputFrame["origin"].toArray())args<<n(x.toDouble());for(auto x:worker.outputFrame["rotation"].toArray())args<<n(x.toDouble());
            if(args.size()!=14)args={quote(pocketName),"robot"+QString::number(worker.robot),"0","0","-250","1","0","0","0","1","0","0","0","1"};
            line("M98 PpocketFrame("+args.join(", ")+")");
        }
        if (targetVision)
            binding(r.targetCamera, r.outputBelt, movingOutput);
        if (r.kind == Kind::MultiCamera)
            line("M98 PvisionStart(" + quote(r.verifyCamera) + ")");
        line("ENDIF");

        auto beltCommand = [&](int device, double speed) {
            line("M98 Psend(conveyor" + QString::number(device) + ", " + quote("M311 " + n(speed)) + ", " + v("BeltReply") + ", 5000)");
        };
        auto stableBox = [&](bool present) {
            set("StableSamples", "0");
            line("FOR " + v("SensorPoll") + " = 1 TO " + QString::number(r.boxTimeoutMs / 20));
            line("IF #" + r.boxSensor + " == " + (present ? "1" : "0"));
            set("StableSamples", v("StableSamples") + " + 1");
            line("ELSE"); set("StableSamples", "0"); line("ENDIF");
            line("IF " + v("StableSamples") + " >= " + QString::number((r.boxDebounceMs + 19) / 20 + 1));
            line("BREAK"); line("ENDIF"); line("M98 Pdelay(20)"); line("ENDFOR");
            assertion(v("StableSamples") + " >= " + QString::number((r.boxDebounceMs + 19) / 20 + 1), present ? "No stable box at station" : "Box sensor did not clear; check departing box");
        };
        auto normalMove = [&](const QString& prefix,bool follow) {
            if(!planeMotion) return;
            rawMove("X["+v(prefix+"X")+" + "+v(prefix+"NX")+" * "+n(r.approachMm)+"] Y["+v(prefix+"Y")+" + "+v(prefix+"NY")+" * "+n(r.approachMm)+"] Z["+v(prefix+"Z")+" + "+v(prefix+"NZ")+" * "+n(r.approachMm)+"]",follow);
        };
        // Small functions keep repeated tool cycles identical across use cases.
        for (int tip = 0; tip < tools.size(); ++tip)
        {
            const auto& tool = tools[tip];
            activeTool = tool;
            line("FUNCTION " + ns + "_Pick" + QString::number(tip) + "()");
            set("State", "2");
            set("HeldUID" + QString::number(tip), use.vision ? v("Part.UID") : quote(""));
            line("IF " + v("DryRun") + " == 0");
            checkpoint("approaching", tip, v("HeldUID" + QString::number(tip)));
            set("GripOK", "0");
            line("FOR " + v("GripAttempt") + " = 1 TO " + QString::number(r.attempts));
            set("W", v("SW"));
            set("U", v("SU"));
            set("V", v("SV"));
            set("Feed", n(r.travelFeed));
            if (plannedPick) {
                const auto args = quote(worker.camera) + ", " + v("Part.Token") + ", ";
                line("M98 PvisionMove(" + args + "approach)");
                line("M98 PvisionMove(" + args + "contact)");
            } else {
                rawMove("Z" + n(r.safeZ));
                if (use.vision)
                {
                    line("IF " + v("SourceVision") + " == 1");
                    refresh(worker.camera, "Part", "S", inputMoving);
                    line("ENDIF");
                }
                rawMove("X[" + v("SX") + "] Y[" + v("SY") + "] Z" + n(r.safeZ), inputMoving);
                if (use.vision)
                {
                    line("IF " + v("SourceVision") + " == 1");
                    refresh(worker.camera, "Part", "S", inputMoving);
                    line("ENDIF");
                }
                set("Feed", n(r.processFeed));
                normalMove("S",inputMoving);
                if(planeMotion && use.vision) {
                    line("IF "+v("SourceVision")+" == 1"); refresh(worker.camera,"Part","S",inputMoving); line("ENDIF");
                }
                rawMove("X[" + v("SX") + "] Y[" + v("SY") + "] Z[" + v("SZ") + "]", inputMoving);
            }
            checkpoint("gripping", tip, v("HeldUID" + QString::number(tip)));
            motion(tool.on);
            if (!tool.feedback.isEmpty())
                line("M98 PwaitUntil(#" + tool.feedback + " == 1, " + QString::number(r.timeoutMs) +
                     ", 10, \"Grip failed\", " + v("GripOK") + ")");
            else
            {
                line("M98 Pdelay(" + QString::number(r.settleMs) + ")");
                set("GripOK", "1");
            }
            line("IF " + v("GripOK") + " == 1");
            checkpoint("gripped", tip, v("HeldUID" + QString::number(tip)));
            line("BREAK");
            line("ENDIF");
            if (plannedPick) assertion(v("GripOK") + " == 1", "Grip uncertain; inspect the tool in Recovery");
            motion(tool.off);
            checkpoint("approaching", tip, v("HeldUID" + QString::number(tip)));
            if (!plannedPick) normalMove("S",false);
            set("Feed", n(r.travelFeed));
            rawMove("Z" + n(r.safeZ));
            line("ENDFOR");
            assertion(v("GripOK") + " == 1", "Grip confirmation failed; cycle stopped");
            if (use.vision)
            {
                line("IF " + v("SourceVision") + " == 1");
                if(!plannedPick && planeMotion && inputMoving) refresh(worker.camera,"Part","S",inputMoving);
                complete(worker.camera, "Part");
                line("ENDIF");
            }
            if (!plannedPick) normalMove("S",false);
            set("Feed", n(r.travelFeed));
            rawMove("Z" + n(r.safeZ));
            line("ENDIF");
            set("HeldUID" + QString::number(tip), use.vision ? v("Part.UID") : quote(""));
            line("IF " + v("DryRun") + " == 0");
            line("M98 PcycleEvent(\"gripped\", " + v("Cycle") + ", " +
                 v("HeldUID" + QString::number(tip)) + ", robot" + QString::number(worker.robot) +
                 ", " + quote(r.calibrationContext["simulation"].toBool() ? "simulation" : tool.feedback.isEmpty() ? "timed" : "sensor") + ")");
            line("ELSE");
            line("M98 PcycleEvent(\"gripped\", " + v("Cycle") + ", " +
                 v("HeldUID" + QString::number(tip)) + ", robot" + QString::number(worker.robot) + ", \"dry-run\")");
            line("ENDIF");
            log("Pick channel " + QString::number(tip + 1));
            line("ENDFUNCTION");
            line("FUNCTION " + ns + "_Place" + QString::number(tip) + "()");
            set("State", "3");
            line("IF " + v("DryRun") + " == 0");
            checkpoint("placing", tip, v("HeldUID" + QString::number(tip)));
            set("W", v("DW"));
            set("U", v("DU"));
            set("V", v("DV"));
            set("Feed", n(r.travelFeed));
            rawMove("Z" + n(r.safeZ));
            if (outputTarget)
                refresh(r.targetCamera, "Slot", "D", movingOutput);
            rawMove("X[" + v("DX") + "] Y[" + v("DY") + "] Z" + n(r.safeZ), movingOutput);
            if (outputTarget)
                refresh(r.targetCamera, "Slot", "D", movingOutput);
            set("Feed", n(r.processFeed));
            normalMove("D",movingOutput);
            if(planeMotion && outputTarget) refresh(r.targetCamera,"Slot","D",movingOutput);
            rawMove("X[" + v("DX") + "] Y[" + v("DY") + "] Z[" + v("DZ") + "]", movingOutput);
            motion(tool.off);
            line("M98 Pdelay(" + QString::number(r.settleMs) + ")");
            if (!tool.feedback.isEmpty())
                wait(tool.feedback, "Release confirmation failed", "0");
            checkpoint("released", tip, v("HeldUID" + QString::number(tip)));
            if (outputTarget) {
                if(planeMotion && movingOutput) refresh(r.targetCamera,"Slot","D",movingOutput);
                complete(r.targetCamera, "Slot");
            }
            normalMove("D",r.movingPockets);
            set("Feed", n(r.travelFeed));
            rawMove("Z" + n(r.safeZ));
            line("ENDIF");
            line("IF " + v("DryRun") + " == 0");
            checkpoint("placed", tip, v("HeldUID" + QString::number(tip)));
            line("M98 PcycleEvent(\"placed\", " + v("Cycle") + ", " +
                 v("HeldUID" + QString::number(tip)) + ", robot" + QString::number(worker.robot) +
                 ", " + quote(r.calibrationContext["simulation"].toBool() ? "simulation" : tool.feedback.isEmpty() ? "timed" : "sensor") + ")");
            line("ELSE");
            line("M98 PcycleEvent(\"placed\", " + v("Cycle") + ", " +
                 v("HeldUID" + QString::number(tip)) + ", robot" + QString::number(worker.robot) + ", \"dry-run\")");
            line("ENDIF");
            log("Place channel " + QString::number(tip + 1));
            line("ENDFUNCTION");
        }
        auto prepare = [&]()
        {
            set("State", "1");
            poseSet("S", inputPose);
            poseSet("D", outputPose);
            if (sourceGrid)
                gridSet("S", r.sourceGrid, inputPose, v("SourceIndex"));
            set("SourceVision", use.vision ? "1" : "0");
            line("IF " + v("DryRun") + " == 0");
            wait(r.inputReady, "Input not ready");
            wait(r.outputReady, "Output not ready");
            if(r.movingPockets) {
                set("Slot.Found","0");
                line("FOR "+v("SlotSearch")+" = 1 TO "+QString::number(qMax(1,qMin(1200,r.attempts*r.timeoutMs/50))));
                line("M98 PpocketClaim("+quote(pocketName)+", "+v("Slot")+", robot"+QString::number(worker.robot)+", "+n(worker.placeZone.minX)+", "+n(worker.placeZone.maxX)+", "+n(worker.placeZone.minY)+", "+n(worker.placeZone.maxY)+", "+QString::number(worker.placeLeadMs)+", 30000)");
                line("IF "+v("Slot.Found")+" == 1");line("BREAK");line("ENDIF");line("M98 Pdelay(50)");line("ENDFOR");
                line("IF "+v("Slot.Found")+" == 0");log("Waiting for empty box");line("M98 Pdelay(50)");line("CONTINUE");line("ENDIF");
                refresh(QString(),"Slot","D",true);
            }
            if (plannedPick) {
                motion("G90");
                motion("Position");
                set("AbsoluteMode","1");
                set("Feed",n(r.travelFeed));
                rawMove("Z"+n(r.safeZ));
            }
            if (use.vision)
                acquire(worker.camera, worker.zone, "Part", "S", v("Class"));
            if(r.movingPockets) refresh(QString(),"Slot","D",true);
            orient();
            if (targetVision)
                acquire(r.targetCamera, r.targetZone, "Slot", "D", "-1");
            line("ELSE");
            set("Part.Type", r.kind == Kind::Sort ? QString::number(r.jobs.first().type)
                                                  : v("Class") + " * (" + v("Class") + " >= 0)");
            set("Part.Pass", "1");
            set("Part.UID", "1");
            line("ENDIF");
            if (r.kind == Kind::Orient)
            {
                line("IF " + v("DryRun") + " == 0");
                if (r.angleVariable.isEmpty())
                    assertion(v("Part.AngleValid") + " == 1",
                              "Object has no calibrated robot-frame angle");
                else
                    assertion(gvar(r.angleUidVariable) + " == " + v("Part.UID"),
                              "Angle result does not match claimed object UID");
                const auto angle =
                    r.calibration.value("angle").toObject().value("values").toObject();
                const auto sourceAngle = r.angleVariable.isEmpty() ? v("Part.Angle")
                                                                  : gvar(r.angleVariable);
                set("SW", "(" + sourceAngle + ") * " +
                          n(angle.value("scale").toDouble(1)) + " + " +
                          n(angle.value("offset").toDouble()));
                line("ENDIF");
            }
        };
        auto callPick = [&](int tip)
        {
            line(ns + "_Pick" + QString::number(tip) + "()");
            set("SourceIndex", v("SourceIndex") + " + 1");
        };
        auto callPlace = [&](int tip)
        {
            line(ns + "_Place" + QString::number(tip) + "()");
            set("Completed", v("Completed") + " + 1");
            set("DestinationIndex", v("DestinationIndex") + " + 1");
        };
        activeTool = tools.first();
        if (r.indexedBoxes) {
            set("Cycle", "0");
            set("BoxesCompleted", "0");
            line("IF " + v("DryRun") + " == 0");
            // Do not accept an already occupied station as a new empty box on restart.
            assertion("#" + r.boxSensor + " == 0", "Clear the box station before starting a new job");
            beltCommand(r.boxConveyor, 0);
            beltCommand(r.cakeConveyor, r.cakeSpeed);
            line("ENDIF");
            line("FOR " + v("Box") + " = 1 TO " + QString::number(r.cycles));
            set("State", "6");
            line("IF " + v("DryRun") + " == 0");
            stableBox(false);
            beltCommand(r.boxConveyor, r.boxSpeed);
            stableBox(true);
            beltCommand(r.boxConveyor, 0);
            line("M98 Pdelay(" + QString::number(r.boxSettleMs) + ")");
            assertion("#" + r.boxSensor + " == 1", "Box lost while settling");
            line("ENDIF");
            set("DestinationIndex", "0");
            line("FOR " + v("Pocket") + " = 1 TO " + QString::number(capacity(r.destinationGrid)));
            set("Cycle", v("Cycle") + " + 1");
        } else if(r.movingPockets) {
            line("WHILE "+QString(r.runContinuously && !r.dryRun ? "1" : v("Completed")+" < "+QString::number(r.cycles)));
            set("Cycle",v("Completed")+" + 1");
        } else line("FOR " + v("Cycle") + " = 1 TO " + QString::number(r.cycles));
        set("Class", QString::number(r.classId));
        if (r.kind == Kind::Path)
        {
            set("State", "2");
            line("IF " + v("DryRun") + " == 0");
            checkpoint("processing", 0, quote(""));
            set("W", n(r.path.first().w));
            set("U", n(r.path.first().u));
            set("V", n(r.path.first().v));
            set("Feed", n(r.travelFeed));
            rawMove("Z" + n(r.safeZ));
            rawMove("X" + n(r.path.first().x) + " Y" + n(r.path.first().y) + " Z" + n(r.safeZ));
            set("Feed", n(r.processFeed));
            rawMove("X" + n(r.path.first().x) + " Y" + n(r.path.first().y) + " Z" +
                    n(r.path.first().z));
            if(r.pathToolEnabled)motion(tools[0].on);
            for (const auto& point : r.path)
            {
                set("W", n(point.w));
                set("U", n(point.u));
                set("V", n(point.v));
                rawMove("X" + n(point.x) + " Y" + n(point.y) + " Z" + n(point.z));
            }
            if(r.pathToolEnabled)motion(tools[0].off);
            set("Feed", n(r.travelFeed));
            rawMove("Z" + n(r.safeZ));
            line("ENDIF");
            set("Completed", v("Completed") + " + 1");
            line("IF " + v("DryRun") + " == 0");
            checkpoint("completed", 0, quote(""));
            line("ENDIF");
            log("Path complete");
        }
        else if (r.kind == Kind::MultiTool)
        {
            for (int tip = 0; tip < tools.size(); ++tip)
            {
                prepare();
                callPick(tip);
            }
            for (int tip = 0; tip < tools.size(); ++tip)
            {
                gridSet("D", r.destinationGrid, r.destination, v("DestinationIndex"));
                callPlace(tip);
            }
        }
        else if (r.kind == Kind::Kit || r.kind == Kind::Assembly || r.kind == Kind::Batch)
        {
            const int rows = r.kind == Kind::Batch ? 1 : r.jobs.size();
            if (r.kind == Kind::Batch)
                set("DestinationIndex", "0");
            for (int j = 0; j < rows; ++j)
            {
                const auto& job = r.jobs[j];
                set("Class", QString::number(job.type));
                line("FOR " + v("Component") + " = 1 TO " + QString::number(job.quantity));
                prepare();
                if (r.kind == Kind::Batch)
                    gridSet("D", r.destinationGrid, r.destination, v("DestinationIndex"));
                else
                    poseSet("D", job.destination);
                callPick(0);
                callPlace(0);
                line("ENDFOR");
            }
            if (r.kind != Kind::Assembly && !r.outputReady.isEmpty())
            {
                line("IF " + v("DryRun") + " == 0 AND " + v("Cycle") + " < " +
                     QString::number(r.cycles));
                wait(r.outputReady, "Remove completed container", "0");
                wait(r.outputReady, "Load empty container");
                line("ENDIF");
            }
        }
        else
        {
            prepare();
            if (targetGrid)
                gridSet("D", r.destinationGrid, r.destination, v("DestinationIndex"));
            if (r.kind == Kind::Sort || r.kind == Kind::Trace)
            {
                set("Routed", "0");
                if (r.kind == Kind::Trace)
                {
                    line("IF " + v("DryRun") + " == 0");
                    if (r.barcodeVariable.isEmpty())
                        assertion(v("Part.CodeValid") + " == 1", "Claimed object has no decoded QR code");
                    else
                        assertion(gvar(r.barcodeUidVariable) + " == " + v("Part.UID"),
                                  "Code result does not match claimed object UID");
                    set("Code", r.barcodeVariable.isEmpty() ? v("Part.Code") : gvar(r.barcodeVariable));
                    line("ELSE");
                    set("Code", quote(r.jobs[0].code));
                    line("ENDIF");
                }
                for (const auto& job : r.jobs)
                {
                    line("IF " + (r.kind == Kind::Trace
                                      ? v("Code") + " == " + quote(job.code)
                                      : v("Part.Type") + " == " + QString::number(job.type)));
                    poseSet("D", job.destination);
                    set("Routed", "1");
                    line("ENDIF");
                }
                assertion(v("Routed") + " == 1", "No destination configured for this class/code");
                if (r.kind == Kind::Trace)
                    line("M98 PlogMessage(" + v("Code") + ")");
            }
            if (r.kind == Kind::Inspect)
            {
                line("IF " + v("DryRun") + " == 0");
                assertion(v("Part.Count") + " == 1",
                          "Use an isolated inspection ROI with one object");
                assertion(v("Part.Verdict") + " == \"OK\" OR " + v("Part.Verdict") + " == \"NG\"",
                          "Enable OK/NG inspection in Object Detector");
                line("ENDIF");
                line("IF " + v("Part.Pass") + " == 1");
                poseSet("D", r.jobs[0].destination);
                line("ELSE");
                poseSet("D", r.jobs[1].destination);
                line("ENDIF");
            }
            if (r.kind == Kind::Machine)
            {
                line("IF " + v("DryRun") + " == 0");
                wait(r.machineReady, "Machine not ready");
                wait(r.machineDone, "Clear previous machine Done", "0");
                line("ENDIF");
            }
            callPick(0);
            callPlace(0);
            if (r.kind == Kind::Machine)
            {
                set("State", "4");
                line("IF " + v("DryRun") + " == 0");
                line("M98 Psend(" + r.machineDevice + ", " + quote(r.machineCommand) + ", " +
                     v("MachineReply") + ", " + QString::number(r.timeoutMs) + ")");
                wait(r.machineDone, "Machine process timeout");
                line("ENDIF");
                poseSet("S", r.destination);
                poseSet("D", r.jobs[0].destination);
                callPick(0);
                callPlace(0);
            }
            if (r.kind == Kind::MultiCamera)
            {
                line("IF " + v("DryRun") + " == 0");
                line("M98 PvisionWait(" + quote(r.verifyCamera) + ", " + v("Verification") + ", " +
                     QString::number(r.timeoutMs) + ")");
                assertion(v("Verification.Pass") + " == 1 AND " + v("Verification.Count") + " == 1",
                          "Post-place inspection failed");
                line("ENDIF");
            }
        }
        line(r.movingPockets ? "ENDWHILE" : "ENDFOR");
        if (r.indexedBoxes) {
            set("BoxesCompleted", v("BoxesCompleted") + " + 1");
            set("State", "7");
            line("IF " + v("DryRun") + " == 0");
            // Place function has confirmed release and retracted before exchange.
            beltCommand(r.boxConveyor, r.boxSpeed);
            stableBox(false);
            beltCommand(r.boxConveyor, 0);
            line("ENDIF");
            line("ENDFOR");
            line("IF " + v("DryRun") + " == 0");
            beltCommand(r.cakeConveyor, 0);
            line("ENDIF");
        }
        set("State", "5");
        if (plannedPick) {
            line("IF " + v("DryRun") + " == 0");
            line("M98 PresourceUnlock("+gripperResource+")");
            line("ENDIF");
        }
        log("Recipe complete");
        if (!r.dryRun)
            code += "; @calibration-source " + Calibration::digest(code) + "\n";
        const auto analysis = GScriptAnalyzer::analyze(code);
        for (const auto& diagnostic : analysis.diagnostics)
            if (diagnostic.severity == GScriptDiagnostic::Error)
                build.errors << "Generated line " + QString::number(diagnostic.line) + ": " +
                                    diagnostic.message;
        build.programs.append(
            {r.name + " · robot" + QString::number(worker.robot), code, worker.robot});
    }
    return build;
}
} // namespace Automation
