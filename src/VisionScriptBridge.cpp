#include "VisionScriptBridge.h"
#include "WorkPlane.h"
#include "ConveyorFrame.h"
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
constexpr int webcamMaxAgeMs = 150;
void planeFields(QVariantMap& result, const QJsonObject& mapping) {
    double z,nx,ny,nz;
    const bool valid=WorkPlane::pose(mapping,{result.value("X").toDouble(),result.value("Y").toDouble()},z,nx,ny,nz);
    result["PlaneValid"]=int(valid);
    if(valid) { result["Z"]=z; result["NormalX"]=nx; result["NormalY"]=ny; result["NormalZ"]=nz; }
}
void objectFields(QVariantMap& result, const MultiVision::Object& object)
{
    result["Angle"] = object.worldAngle;
    result["AngleValid"] = int(object.worldAngleValid);
    result["AngleAxial"] = int(object.angleAxial);
    result["PixelAngle"] = object.pixelAngle;
    if(object.pickupPixelValid){result["PixelX"]=object.pickupPixel.x();result["PixelY"]=object.pickupPixel.y();}
    result["PixelAngleValid"] = int(object.pixelAngleValid);
    result["AreaPx"] = object.areaPx;
    result["Code"] = object.code;
    result["CodeValid"] = int(!object.code.isEmpty());
}
}
qint64 VisionScriptBridge::now()
{
    QElapsedTimer clock;
    clock.start();
    return clock.msecsSinceReference();
}
VisionScriptBridge::VisionScriptBridge(QObject* parent) : QObject(parent)
{
    timer.setInterval(25);
    connect(&timer, &QTimer::timeout, this, &VisionScriptBridge::poll);
    timer.start();
}
QVariantMap VisionScriptBridge::emptyResult()
{
    return {{"Ready", 0},
            {"Found", 0},
            {"CameraId", ""},
            {"FrameId", ""},
            {"Revision", ""},
            {"AgeMs", -1},
            {"Count", 0}, {"TrackCount",0}, {"QueueCount",0}, {"QueueFault",""},
            {"Pass", 0},
            {"Verdict", "Off"},
            {"State", "Stopped"},
            {"Reason", "No result"},
            {"CountReady", 0},
            {"CountEpoch", ""},
            {"Crossed", 0},
            {"Forward", 0},
            {"Reverse", 0},
            {"Token", ""},
            {"UID", ""},
            {"Label", ""},
            {"Algorithm", ""},
            {"Type", -1},
            {"Confidence", 0.},
            {"WorldValid", 0},
            {"AngleValid", 0}, {"Angle", 0.}, {"AngleAxial", 1},
            {"ConveyorAngle",0.}, {"ConveyorAngleValid",0}, {"ConveyorAngleAxial",1},
            {"PixelAngleValid", 0}, {"PixelAngle", 0.},
            {"AreaPx", 0.}, {"CodeValid", 0}, {"Code", ""},
            {"Compensated", 0}, {"ObservationAgeMs",-1}, {"ExtrapolatedMm",0.},
            {"MotionSource","Stationary"}, {"ContactMs",-1.}, {"ContactX",0.},
            {"ContactY",0.}, {"ContactZ",0.},
            {"VelocityX", 0.},
            {"VelocityY", 0.}, {"VelocityZ", 0.},
            {"Z", 0.}, {"PlaneValid", 0}, {"NormalX", 0.}, {"NormalY", 0.}, {"NormalZ", 1.},
            {"EncoderAgeMs", -1},
            {"EncoderAtCapture", 0.},
            {"X", 0.},
            {"Y", 0.},
            {"PixelX", 0.},
            {"PixelY", 0.},
            {"WidthPx", 0.},
            {"HeightPx", 0.},
            {"CoordinateTarget", ""}};
}
QString VisionScriptBridge::readTemplate(const QString& camera)
{
    return QString("; Object Detector camera: %1\n"
                   "; Start the camera, then wait for a new processed frame. No robot motion.\n"
                   "#VisionCamera = \"%1\"\n"
                   "M98 PvisionStart(#VisionCamera)\n"
                   "LABEL VISION_LOOP\n"
                   "M98 PvisionWait(#VisionCamera, #Vision, 5000)\n"
                   "M98 PlogMessage(#Vision.Count)\n"
                   "M98 Pdelay(100)\n"
                   "JUMP VISION_LOOP\n")
        .arg(camera);
}
void VisionScriptBridge::quarantine(Camera& c)
{
    for (auto it = c.leases.cbegin(); it != c.leases.cend(); ++it)
    {
        c.consumed.insert(it->uid);
        recordCycle(c, it.key(), it.value(), "quarantined");
    }
    c.leases.clear();
}
void VisionScriptBridge::recordCycle(const Camera& c, const QString& token,
                                    const Lease& lease, const QString& phase)
{
    QJsonObject event{{"phase", phase}, {"camera", c.config.id}, {"owner", lease.owner},
                     {"token", token}, {"uid", QString::number(lease.uid)},
                     {"frame", lease.snapshot.value("FrameId").toString()},
                     {"revision", QString::number(c.revision)},
                     {"robot", lease.pickOptions.value("robot").toString()},
                     {"x", lease.snapshot.value("X").toDouble()},
                     {"y", lease.snapshot.value("Y").toDouble()},
                     {"algorithm", lease.snapshot.value("Algorithm").toString()}};
    if (lease.route.directedW) {
        event["conveyorAngle"] = lease.snapshot.value("Angle").toDouble();
        event["pickW"] = lease.route.w;
    }
    emit cycleEvent(event);
}
QVariantMap VisionScriptBridge::cameraStatus(const QString& id) const
{
    auto it = cameras.constFind(id);
    return it == cameras.cend() ? emptyResult() : snapshot(it.value());
}
QVariantMap VisionScriptBridge::webcamBeltStatus(const QString& camera) const
{
    const auto entry = cameras.constFind(camera);
    if (entry == cameras.cend() || !entry->config.beltMarkers)
        return {{"State", "Off"}, {"Ready", false}};
    const int id = entry->config.beltTrackingId();
    if (id < 0 || !entry->config.canReadBeltMarkers())
        return {{"State", "Requires a named USB webcam and matching conveyor mapping"}, {"Ready", false},
                {"Tracking", id}};
    const auto belt = webcamBelts.constFind(id);
    if (belt == webcamBelts.cend() || belt->camera != camera)
        return {{"State", "Conveyor assigned to multiple webcams"}, {"Ready", false}, {"Tracking", id}};
    const auto& samples = encoders[id];
    const bool ready = belt->capturedMs > 0 && now() - belt->capturedMs <= webcamMaxAgeMs && samples.size() >= 2;
    return {{"State", ready ? QString("Live") : belt->state}, {"Tracking", id},
            {"Ready", ready}, {"TravelMm", belt->position - belt->displayOrigin},
            {"SpeedMmS", ready ? encoderVelocity(id, samples) : 0.}};
}
QJsonObject VisionScriptBridge::webcamTrackingBindings() const
{
    QJsonObject bindings;
    for (auto it = webcamBelts.cbegin(); it != webcamBelts.cend(); ++it)
        bindings[QString::number(it.key())] = it->camera;
    return bindings;
}
void VisionScriptBridge::zeroWebcamDisplay(const QString& camera)
{
    const auto entry = cameras.constFind(camera);
    if (entry == cameras.cend()) return;
    const auto belt = webcamBelts.find(entry->config.beltTrackingId());
    if (belt != webcamBelts.end() && belt->camera == camera)
        belt->displayOrigin = belt->position;
}
QJsonArray VisionScriptBridge::readiness() const
{
    QJsonArray status;
    auto ids = cameras.keys();
    std::sort(ids.begin(), ids.end());
    for (const auto& id : ids)
    {
        const auto& c = cameras[id];
        const auto result = snapshot(c);
        status.append(QJsonObject{{"id", id}, {"name", c.config.name},
                                  {"ready", result.value("Ready").toBool()},
                                  {"state", c.state}, {"reason", result.value("Reason").toString()},
                                  {"ageMs", result.value("AgeMs").toLongLong()},
                                  {"mapped", !c.config.geometry.value("mapping").toObject().isEmpty()},
                                  {"tracking", c.config.tracking}});
    }
    return status;
}
void VisionScriptBridge::configure(const MultiVision::Config& config, quint64 revision)
{
    auto& c = cameras[config.id];
    const int oldWebcam = c.config.beltTrackingId();
    const int newWebcam = config.beltTrackingId();
    const bool changedRevision = c.revision != revision;
    const bool changedMeasurement = c.config.source != config.source ||
        c.config.cameraDeviceId != config.cameraDeviceId || c.config.geometry != config.geometry ||
        c.config.beltLaneY != config.beltLaneY || c.config.beltLaneWidth != config.beltLaneWidth;
    if (c.revision != revision) {
        if(c.shared) c.queueFault="Camera calibration changed; clear the belt and reset the shared queue";
        quarantine(c);
        for(auto& bindings:frames) bindings.remove(config.id);
    }
    c.config = config;
    c.revision = revision;
    if (c.result.revision != revision)
        c.state = "Configuring";
    if (oldWebcam != newWebcam) {
        syncWebcamBinding(oldWebcam);
        syncWebcamBinding(newWebcam);
    } else if (changedRevision && newWebcam >= 0 && webcamBelts.value(newWebcam).camera == config.id) {
        breakWebcamObservation(newWebcam, "Waiting for markers");
        if (changedMeasurement) {
            auto& belt = webcamBelts[newWebcam];
            belt.position = belt.displayOrigin = 0;
        }
    }
}
void VisionScriptBridge::state(const QString& id, const QString& state)
{
    if (!cameras.contains(id))
        return;
    auto& c = cameras[id];
    c.state = state;
    if (state != "Live") {
        const int tracking = c.config.beltTrackingId();
        if (tracking >= 0 && webcamBelts.value(tracking).camera == id)
            breakWebcamObservation(tracking, state);
        if(c.shared && !c.queue.isEmpty()) c.queueFault="Camera interrupted; clear the belt and reset the shared queue";
        quarantine(c);
    }
    poll();
}
void VisionScriptBridge::remove(const QString& id)
{
    int tracking = -1;
    if (cameras.contains(id)) {
        tracking = cameras[id].config.beltTrackingId();
        quarantine(cameras[id]);
    }
    cameras.remove(id);
    syncWebcamBinding(tracking);
    for (auto& bindings : motions)
        bindings.remove(id);
    for (auto& cache : reads)
        cache.remove(id);
    for(auto& bindings:frames) bindings.remove(id);
    poll();
}
void VisionScriptBridge::update(const MultiVision::Result& result)
{
    if (!cameras.contains(result.cameraId))
        return;
    auto& c = cameras[result.cameraId];
    if (result.revision != c.revision)
        return;
    c.result = result;
    c.state = result.review ? "Review" : "Live";
    const int tracking = c.config.beltTrackingId();
    if (tracking >= 0 && c.config.canReadBeltMarkers() && webcamBelts.value(tracking).camera == result.cameraId)
        observeWebcamBelt(tracking, result);
    if (result.review || !result.errors.isEmpty()) {
        if(c.shared) c.queueFault="Camera result unavailable; clear the belt and reset the shared queue";
        quarantine(c);
    }
    if(c.shared) updateQueue(c);
    QSet<quint64> present;
    for (const auto& object : result.tracks)
        present.insert(object.uid);
    for (const auto& lease : c.leases)
        present.insert(lease.uid);
    for(auto it=c.queue.cbegin();it!=c.queue.cend();++it) present.insert(it.key());
    c.consumed.intersect(present);
    poll();
}
QVariantMap VisionScriptBridge::snapshot(const Camera& c) const
{
    auto result = emptyResult();
    const auto& r = c.result;
    const qint64 age = r.capturedMs > 0 ? now() - r.capturedMs : -1;
    const bool detectorEnabled = c.config.detectorEnabled();
    const bool ready = c.state == "Live" && !r.review && r.revision == c.revision && age >= 0 &&
                       age <= 1000 && !r.image.isNull() && r.errors.isEmpty() &&
                       r.verdict != "Error" && detectorEnabled;
    result["Ready"] = int(ready);
    result["CameraId"] = c.config.id;
    result["FrameId"] = QString::number(r.frameId);
    result["Revision"] = QString::number(c.revision);
    result["AgeMs"] = age;
    result["State"] = c.state;
    result["Reason"] = ready                 ? QString()
                       : !r.errors.isEmpty() ? r.errors.join("; ")
                       : c.state != "Live"   ? c.state
                       : !detectorEnabled    ? "Enable a detector on this camera"
                                             : "No fresh detection (maximum age 1000 ms)";
    result["Count"] = ready ? r.detections.size() : 0;
    result["TrackCount"] = ready ? r.tracks.size() : 0;
    int pending=0;for(auto it=c.queue.cbegin();it!=c.queue.cend();++it) if(!c.consumed.contains(it.key())) ++pending;
    result["QueueCount"] = pending;
    result["QueueFault"] = c.queueFault;
    result["Pass"] = int(ready && r.verdict == "OK");
    result["Verdict"] = ready ? r.verdict : "Off";
    result["CountReady"] = int(ready && r.countingState == "Counting");
    result["CountEpoch"] = r.countEpoch;
    result["Crossed"] = qulonglong(r.forwardCount + r.reverseCount);
    result["Forward"] = qulonglong(r.forwardCount);
    result["Reverse"] = qulonglong(r.reverseCount);
    result["CoordinateTarget"] = r.coordinateTarget;
    return result;
}
QJsonArray VisionScriptBridge::pocketReadiness() const {
    QJsonArray result;for(auto i=pockets.cbegin();i!=pockets.cend();++i){auto s=QJsonObject::fromVariantMap(i->status());s["name"]=i.key();s["tracking"]=i->tracking;result.append(s);}return result;
}
void VisionScriptBridge::abortPocketOwner(QString owner) {
    for(auto& p:pockets)if(p.frames.contains(owner))p.invalidate("Pocket worker aborted; clear boxes and register phase");
}
void VisionScriptBridge::stopPockets() {
    for(auto& p:pockets)p.invalidate("Cell stopped; clear boxes and register phase");
}
void VisionScriptBridge::cancelOwner(QString owner)
{
    for(auto& pocket:pockets) pocket.cancel(owner);
    reads.remove(owner);
    motions.remove(owner);
    routes.remove(owner);
    frames.remove(owner);
    for (auto& c : cameras)
        for (auto it = c.leases.begin(); it != c.leases.end();)
            if (it->owner == owner)
            {
                c.consumed.insert(it->uid);
                recordCycle(c, it.key(), it.value(), "abandoned");
                it = c.leases.erase(it);
            }
            else
                ++it;
    waits.erase(
        std::remove_if(waits.begin(), waits.end(), [&](const Wait& w) { return w.owner == owner; }),
        waits.end());
}
void VisionScriptBridge::request(quint64 id, QString owner, QString action, QString camera,
                                 QVariantMap args)
{
    poll();
    const auto fail = [&](const QString& error) { emit replied(id, owner, emptyResult(), error); };
    if(action.startsWith("pocket")) {
        if(!QRegularExpression("^[A-Za-z_][A-Za-z0-9_]{0,95}$").match(camera).hasMatch()) {fail("Invalid pocket planner name");return;}
        QString error;auto result=emptyResult();
        if(action=="pocketclear") {
            if(pockets.contains(camera) && (!pockets[camera].frames.isEmpty() || !pockets[camera].leases.isEmpty())) {fail("Stop all pocket workers before clearing phase");return;}
            pockets.remove(camera);emit replied(id,owner,result,{});return;
        }
        if(action=="pocketsetup") {
            const int tracking=args["trackingId"].toInt();
            if(webcamBelts.contains(tracking)) {fail("Webcam belt tracking is for input pickup, not output pocket phase");return;}
            if(!encoders.contains(tracking)) {fail("Bind the output tracking ID to its encoder first");return;}
            for(auto it=pockets.cbegin();it!=pockets.cend();++it)if(it.key()!=camera && it->tracking==tracking) {fail("This output encoder already has a pocket planner; stop and clear its phase before changing recipes");return;}
            if(!pockets.contains(camera) && pockets.size()>=32) {fail("Pocket planner limit reached (32)");return;}
            const bool existing=pockets.contains(camera);
            error=pockets[camera].setup(args);
            if(!error.isEmpty() && !existing)pockets.remove(camera);
            if(error.isEmpty()) {
                auto& p=pockets[camera];
                for(const auto& sample:encoders[tracking]) p.sample(sample.position,sample.time);
                requestEncoder(tracking);result=p.status();
            }
        } else if(!pockets.contains(camera)) error="Configure the pocket planner first";
        else {
            auto& p=pockets[camera];
            if(action=="pocketarm") error=p.arm(now());
            else if(action=="pocketframe") error=p.frame(owner,args["robot"].toString(),QJsonObject::fromVariantMap(args["transform"].toMap()));
            else if(action=="pocketclaim") result=p.claim(owner,args,now(),error);
            else if(action=="pocketrefresh") result=p.refresh(owner,args["token"].toString(),now(),error);
            else if(action=="pocketcomplete" || action=="pocketrelease") {
                const auto lease=p.leases.value(args["token"].toString());
                error=p.finish(owner,args["token"].toString(),action=="pocketcomplete",now());
                result["UID"]=QString::number(lease.index);
            }
            else if(action!="pocketstatus") error="Unknown pocket command";
            if(action!="pocketclaim" && action!="pocketrefresh") {const auto uid=result.value("UID");result=p.status();if(uid.isValid())result["UID"]=uid;}
        }
        if(error.isEmpty() && ((action=="pocketclaim" && result["Found"].toBool()) || action=="pocketcomplete" || action=="pocketrelease" || action=="pocketarm")) {
            emit cycleEvent({{"phase",action},{"planner",camera},{"owner",owner},{"epoch",pockets[camera].epoch},{"slot",result["UID"].toString()},
                {"token",args.value("token",result.value("Token")).toString()},{"tracking",pockets[camera].tracking},{"encoder",pockets[camera].position}});
        }
        emit replied(id,owner,result,error);return;
    }
    if (!cameras.contains(camera))
    {
        fail("Unknown Object Detector camera ID: " + camera);
        return;
    }
    auto& c = cameras[camera];
    if(action=="visionrobotframe") {
        for(const auto& lease:c.leases) if(lease.owner==owner) { fail("Finish the claim before changing the robot frame"); return; }
        const QString robot=args["robot"].toString();
        const auto transform=QJsonObject::fromVariantMap(args["transform"].toMap());
        if(!QRegularExpression("^robot[0-9]+$").match(robot).hasMatch() || !ConveyorFrame::valid(transform)) {
            fail("A rigid conveyor-to-robot frame with an accessible +Z normal is required"); return;
        }
        frames[owner][camera]={robot,transform};
        emit replied(id,owner,snapshot(c),{});return;
    }
    if(action=="visionqueuereset") {
        if(!c.leases.isEmpty()) { fail("Finish all shared claims before resetting the queue"); return; }
        for(auto it=motions.cbegin();it!=motions.cend();++it)
            if(it.key()!=owner && it.value().contains(camera)) {fail("Stop the other conveyor workers before resetting the queue");return;}
        if(!snapshot(c)["Ready"].toBool() || !c.result.tracks.isEmpty() || !c.result.detections.isEmpty()) {
            fail("Clear the conveyor, then obtain an empty live camera frame before resetting the queue"); return;
        }
        c.queue.clear();c.aliases.clear();c.consumed.clear();c.queueFault.clear();c.queuedFrame=c.result.frameId;
        c.shared=false;c.queueMotion=Motion{};
        for(auto& bindings:frames) bindings.remove(camera);
        emit replied(id,owner,snapshot(c),{});return;
    }
    if (action == "visionroute") {
        const auto robot = args["robot"].toString();
        const auto binding = frames.value(owner).value(camera);
        if (!c.shared || binding.robot != robot || !motions.value(owner).contains(camera)) {
            fail("Bind the conveyor queue and robot frame first"); return;
        }
        for (const auto& lease : c.leases)
            if (lease.owner == owner) { fail("Finish the current pick before rebinding"); return; }
        for (const auto& field : {"Hover","TravelFeed","ContactFeed","W","offsetX","offsetY","offsetZ","Rotate"})
            if (!std::isfinite(args[field].toDouble())) { fail("Invalid pick route parameter"); return; }
        if (args["Hover"].toDouble() <= 0 || args["TravelFeed"].toDouble() <= 0 ||
            args["ContactFeed"].toDouble() <= 0 || (args["Rotate"] != 0 && args["Rotate"] != 1)) {
            fail("Invalid approach height, feed or rotation flag"); return;
        }
        routes[owner][camera] = {robot, args["Hover"].toDouble(), args["TravelFeed"].toDouble(),
            args["ContactFeed"].toDouble(), args["W"].toDouble(),
            {args["offsetX"].toFloat(), args["offsetY"].toFloat(), args["offsetZ"].toFloat()},args["Rotate"].toBool()};
        emit replied(id,owner,{},{});return;
    }
    const bool profileBinding=action=="visionprofile";
    QVariantMap profile;
    PickRoute profileRoute;
    Motion profileMotion;
    RobotFrame profileFrame;
    if(profileBinding) {
        const auto robot=args["robot"].toString();
        QString error;
        if(pickProfile) profile=pickProfile(camera,robot,error);
        if(profile.isEmpty()){fail(error.isEmpty()?"Save a calibrated upstream pick setup first":error);return;}
        for(const auto& lease:c.leases) if(lease.owner==owner){fail("Finish the current pick before rebinding");return;}
        profileFrame={robot,profile["frame"].toJsonObject()};
        const QPointF d(profile["dx"].toDouble(),profile["dy"].toDouble());
        const auto length=std::hypot(d.x(),d.y());
        if(!ConveyorFrame::valid(profileFrame.transform) || !std::isfinite(length) || length<1e-6 ||
           !encoders.contains(profile["tracking"].toInt())) {fail("Invalid conveyor frame or tracking binding");return;}
        profileMotion={profile["tracking"].toInt(),d/length,profile["lag"].toDouble(),0};
        profileRoute={robot,profile["Hover"].toDouble(),profile["TravelFeed"].toDouble(),
            profile["ContactFeed"].toDouble(),profile["W"].toDouble(),
            {profile["offsetX"].toFloat(),profile["offsetY"].toFloat(),profile["offsetZ"].toFloat()},profile["Rotate"].toBool()};
        profileRoute.directedW = profile.value("DirectedW").toBool();
        profileRoute.angleScale = profile.value("AngleScale",1).toDouble();
        profileRoute.angleOffset = profile.value("AngleOffset",0).toDouble();
        args=profile;
    }
    if(action=="visionqueue" || profileBinding) {
        const auto motion=profileBinding ? profileMotion : motions.value(owner).value(camera);
        const double travel=args.value("travelMm").toDouble(), merge=args.value("mergeMm").toDouble();
        const int age=args.value("maxAgeMs").toInt();
        const auto map=c.config.geometry["mapping"].toObject();
        double a,b,z;
        if(motion.tracking<0 || map["target"].toString()!="conveyor"+QString::number(motion.tracking) ||
           !WorkPlane::read(map,a,b,z) || std::abs(a)+std::abs(b)+std::abs(z)>1e-8 || std::abs(motion.directionZ)>1e-8) {
            fail("Bind a calibrated encoder and camera in the same conveyor XY frame first");return;
        }
        if(!std::isfinite(travel)||travel<10||travel>100000||!std::isfinite(merge)||merge<.1||merge>50||age<1000||age>600000) {
            fail("Invalid shared queue travel, age or identity tolerance");return;
        }
        auto same=[&](const Motion& m) {return m.tracking==motion.tracking && m.direction==motion.direction && m.directionZ==motion.directionZ && m.latencyMs==motion.latencyMs;};
        for(const auto& bindings:motions) if(bindings.contains(camera) && !same(bindings[camera])) {
            fail("All workers sharing a camera must use the same encoder, direction and delay");return;
        }
        if(c.shared && (!same(c.queueMotion)||c.queueTravel!=travel||c.queueMerge!=merge||c.queueAge!=age)) {
            fail("Shared queue settings are in use; stop workers, clear the belt and use visionQueueReset to change them");return;
        }
        if(profileBinding){
            frames[owner][camera]=profileFrame;motions[owner][camera]=profileMotion;routes[owner][camera]=profileRoute;
            requestEncoder(motion.tracking);
        }
        c.shared=true;c.queueMotion=motion;c.queueTravel=travel;c.queueMerge=merge;c.queueAge=age;
        updateQueue(c);
        emit replied(id,owner,profileBinding?profile:snapshot(c),{});return;
    }
    if (action == "visionconveyor")
    {
        for (const auto& lease : c.leases)
            if (lease.owner == owner)
            {
                fail("Finish the current claim before changing conveyor mode");
                return;
            }
        const int tracking = args.value("trackingId", -1).toInt();
        const double dz=args.value("directionZ",0).toDouble();
        const QPointF direction(args.value("directionX").toDouble(),
                                args.value("directionY").toDouble());
        if (tracking >= 0 &&
            (!encoders.contains(tracking) || !std::isfinite(direction.x()) ||
             !std::isfinite(direction.y()) || !std::isfinite(dz) || !std::isfinite(std::hypot(std::hypot(direction.x(), direction.y()),dz)) || std::hypot(std::hypot(direction.x(), direction.y()),dz) < .000001))
        {
            fail("Choose an available tracking encoder and a nonzero direction in robot "
                 "coordinates");
            return;
        }
        const double latency=args.value("latencyMs",0).toDouble();
        if(!std::isfinite(latency)||latency<0||latency>1000){fail("Camera latency must be 0–1000 ms");return;}
        const double length=qMax(.000001,std::hypot(std::hypot(direction.x(),direction.y()),dz));
        double a,b,height;
        const auto mapping=c.config.geometry.value("mapping").toObject();
        if (webcamBelts.contains(tracking) &&
            (mapping["target"].toString() != "conveyor" + QString::number(tracking) ||
             direction.x() <= 0 || std::hypot(direction.y(), dz) / length > 1e-6)) {
            fail("Webcam belt tracking requires the matching conveyor frame and direction +X.");
            return;
        }
        if(mapping.contains("plane") && !WorkPlane::read(mapping,a,b,height)) { fail("Invalid camera working plane; recalibrate XYZ"); return; }
        if(tracking>=0 && (std::abs(dz)>1e-8 || mapping.contains("plane"))) {
            if(!WorkPlane::read(mapping,a,b,height) || std::abs(dz-a*direction.x()-b*direction.y())/length > .001) {
                fail("Encoder travel must lie on the calibrated camera plane"); return;
            }
        }
        const Motion motion{tracking,direction/length,latency,dz/length};
        if(c.shared && (motion.tracking!=c.queueMotion.tracking || motion.direction!=c.queueMotion.direction ||
                       motion.directionZ!=c.queueMotion.directionZ || motion.latencyMs!=c.queueMotion.latencyMs)) {
            fail("Conveyor binding conflicts with the active shared queue");return;
        }
        motions[owner][camera] = motion;
        if (tracking >= 0)
            requestEncoder(tracking);
        emit replied(id, owner, snapshot(c), {});
        return;
    }
    if (action == "visionrefresh" || action == "visionmove")
    {
        const auto token = args.value("token").toString();
        const auto lease = c.leases.constFind(token);
        if (lease == c.leases.constEnd() || lease->owner != owner)
        {
            fail("Pick token is expired, invalidated or belongs to another script");
            return;
        }
        auto output = lease->snapshot;
        if (!snapshot(c).value("Ready").toBool())
        {
            fail("Camera is not ready to refresh a pick");
            return;
        }
        if (lease->motion.tracking >= 0)
        {
            auto captured = lease->captured;
            auto anchor = lease->encoderAnchor;
            const auto observation = c.queue.constFind(lease->uid);
            if (c.shared && observation != c.queue.cend() && observation->captured > captured) {
                output["X"] = observation->object.worldCenter.x();
                output["Y"] = observation->object.worldCenter.y();
                objectFields(output, observation->object);
                planeFields(output, c.config.geometry["mapping"].toObject());
                captured = observation->captured;
                anchor = observation->anchor;
            }
            if (!pickPose(output, lease->motion, captured, anchor, true))
            {
                // A motion request can reach the GUI just before the queued tracking sample.
                // Wait for a fresh sample once and rerun all lease, camera and timing checks.
                if (action == "visionmove" && !args.value("sampleRequested").toBool()) {
                    args["sampleRequested"] = true;
                    requestEncoder(lease->motion.tracking);
                    QTimer::singleShot(100, this, [this,id,owner,action,camera,args] {
                        request(id, owner, action, camera, args);
                    });
                    return;
                }
                fail("Fresh encoder samples are required to refresh this conveyor pick");
                return;
            }
        }
        else
        {
            const auto object = std::find_if(
                c.result.tracks.cbegin(), c.result.tracks.cend(), [&](const auto& o)
                { return o.uid == lease->uid && o.confirmed && !o.missed && o.worldValid; });
            if (object == c.result.tracks.cend())
            {
                fail("Claimed object is no longer observed");
                return;
            }
            output["X"] = object->worldCenter.x();
            output["Y"] = object->worldCenter.y();
            objectFields(output, *object);
            planeFields(output, c.config.geometry.value("mapping").toObject());
        }
        if(c.shared && !c.queueFault.isEmpty()) { fail(c.queueFault);return; }
        if(c.shared && c.consumed.contains(lease->uid)) { fail("Shared object exceeded its travel or age limit");return; }
        if(!lease->frame.transform.isEmpty()) ConveyorFrame::apply(output,lease->frame.transform,lease->frame.robot);
        if (!inPickZone(output, lease->pickOptions))
        {
            fail("Claimed object has left the robot pick zone");
            return;
        }
        if(action=="visionmove"){
            const auto stage=args.value("stage").toString().toLower();
            if(lease->route.robot.isEmpty() || !motionState || (stage!="approach" && stage!="contact")) {
                fail("Bind the pick profile and select approach or contact");return;
            }
            const auto plannedAt=now();
            if(!planPick(output,lease->route,lease->pickOptions,motionState(lease->route.robot),stage=="contact")){
                fail("The planned contact is outside the pick window or unreachable");return;
            }
            if (plannedAt + qCeil(output["ContactMs"].toDouble()) >= lease->deadline) {
                fail("Pick lease expires before contact"); return;
            }
            output["MoveRobot"]=lease->route.robot;
            output["PlannedAtMs"]=plannedAt;
        }
        output["AgeMs"] = now() - c.result.capturedMs;
        emit replied(id, owner, output, {});
        return;
    }
    if (action == "visionstart" || action == "visionstop")
    {
        emit controlRequested(camera, action == "visionstart");
        emit replied(id, owner, snapshot(c), {});
        return;
    }
    if (action == "visionread")
    {
        const auto result = snapshot(c);
        remember(owner, camera, result);
        emit replied(id, owner, result, {});
        return;
    }
    if (action == "visionobject")
    {
        auto output = emptyResult();
        const auto cache = reads.value(owner).value(camera);
        if (!cache.fields.value("Ready").toBool() || cache.revision != c.revision ||
            !snapshot(c).value("Ready").toBool() || now() - cache.capturedMs > 1000)
        {
            output["Reason"] = "Read a fresh snapshot with PvisionRead or PvisionWait first";
            emit replied(id, owner, output, {});
            return;
        }
        output = cache.fields;
        output["AgeMs"] = now() - cache.capturedMs;
        const int index = args.value("index", -1).toInt();
        if (index >= 0 && index < cache.objects.size())
        {
            const auto& o = cache.objects[index];
            output["Found"] = 1;
            output["UID"] = QString::number(o.uid);
            output["Type"] = o.classId;
            output["Label"] = o.label;
            output["Algorithm"] = o.algorithm;
            output["Confidence"] = o.confidence;
            output["WorldValid"] = int(o.worldValid);
            output["X"] = o.worldValid ? o.worldCenter.x() : 0.;
            output["Y"] = o.worldValid ? o.worldCenter.y() : 0.;
            output["PixelX"] = o.box.center().x();
            output["PixelY"] = o.box.center().y();
            output["WidthPx"] = o.box.width();
            output["HeightPx"] = o.box.height();
            objectFields(output, o);
            if (o.worldValid)
                planeFields(output, c.config.geometry.value("mapping").toObject());
        }
        else
            output["Reason"] = "Object index is outside this snapshot";
        emit replied(id, owner, output, {});
        return;
    }
    if (action == "visionwait")
    {
        if (c.state == "Stopped" || c.state == "Review")
        {
            fail("Start/resume this camera before PvisionWait.");
            return;
        }
        if (waits.size() >= 64)
        {
            fail("Too many pending camera waits.");
            return;
        }
        waits.append({id, c.result.frameId, c.revision, owner, camera, now(),
                      now() + qBound(1, args.value("timeoutMs", 5000).toInt(), 120000)});
        return;
    }
    if (action == "visionrelease" || action == "visioncomplete")
    {
        const auto token = args.value("token").toString();
        const auto lease = c.leases.constFind(token);
        if (lease == c.leases.constEnd() || lease->owner != owner)
        {
            fail("Object claim is expired, invalidated or owned by another script run.");
            return;
        }
        recordCycle(c, token, lease.value(), action == "visioncomplete" ? "completed" : "released");
        if (action == "visioncomplete")
            c.consumed.insert(lease->uid);
        c.leases.remove(token);
        emit replied(id, owner, snapshot(c), {});
        return;
    }
    if (action != "visionclaim" && action != "visionpick")
    {
        fail("Unsupported Object Detector command.");
        return;
    }
    auto output = snapshot(c);
    if (!output.value("Ready").toBool())
    {
        emit replied(id, owner, output, {});
        return;
    }
    if (!c.config.tracking)
    {
        fail("Enable Track objects before claiming an object.");
        return;
    }
    for (const auto& lease : c.leases)
        if (lease.owner == owner)
        {
            fail("Complete or release the existing camera claim first.");
            return;
        }
    const auto algorithm = args.value("algorithm", "Blob").toString();
    if (!QStringList{"Blob", "Circle", "Template", "YOLO", "QR", "External"}.contains(algorithm))
    {
        fail("Choose Blob, Circle, Template, YOLO, QR or External.");
        return;
    }
    if (!c.config.detectorEnabled(algorithm))
    {
        output["Reason"] = "Enable " + algorithm + " on this camera before claiming";
        emit replied(id, owner, output, {});
        return;
    }
    if(c.shared && !c.queueFault.isEmpty()) { fail(c.queueFault);return; }
    const auto robotFrame=frames.value(owner).value(camera);
    const bool sharedPick=c.shared && action=="visionpick";
    if(c.shared && action=="visionclaim") { fail("Use visionPick with a calibrated robot frame for a shared conveyor");return; }
    if(sharedPick && (robotFrame.robot!=args["robot"].toString() || !ConveyorFrame::valid(robotFrame.transform))) {
        fail("Bind this worker's calibrated conveyor-to-robot frame before picking");return;
    }
    if (action == "visionpick" && !sharedPick &&
        (!QRegularExpression("^robot[0-9]+$").match(args.value("robot").toString()).hasMatch() ||
         c.result.coordinateTarget != args.value("robot").toString()))
    {
        fail("Camera coordinates must be calibrated in the selected robot frame");
        return;
    }
    const auto motion = motions.value(owner).value(camera);
    if(sharedPick && (!motions.value(owner).contains(camera) || motion.tracking!=c.queueMotion.tracking)) {
        fail("Bind this worker to the shared conveyor encoder before picking");return;
    }
    const PickRoute route=action=="visionpick"?routes.value(owner).value(camera):PickRoute{};
    FirmwareMotion::State start;
    if(!route.robot.isEmpty()){
        if(route.robot!=args["robot"].toString() || !motionState){fail("Pick profile robot mismatch");return;}
        start=motionState(route.robot);
        if(!start.absolute || start.model==FirmwareMotion::Model::Unknown){fail("Read the connected robot position and select G90 before planning");return;}
        args["leadMs"]=0;
    }
    const int classId = args.value("classId", -1).toInt();
    auto candidates = c.result.tracks;
    if(sharedPick) {
        candidates.clear();
        for(const auto& item:c.queue) candidates.append(item.object);
    }
    if (motion.tracking >= 0) {
        // Prefer the downstream candidate so an older cake is not starved by arrivals.
        std::stable_sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) {
            const double pa=QPointF::dotProduct(a.worldCenter,motion.direction)-(sharedPick?c.queue.value(a.uid).anchor:0);
            const double pb=QPointF::dotProduct(b.worldCenter,motion.direction)-(sharedPick?c.queue.value(b.uid).anchor:0);
            return pa==pb ? a.uid<b.uid : pa>pb;
        });
    }
    bool rejectedRoute = false;
    for (const auto& object : candidates)
    {
        if (!object.uid || !object.confirmed || object.missed || !object.worldValid ||
            object.algorithm != algorithm || (classId >= 0 && object.classId != classId) ||
            c.consumed.contains(object.uid) ||
            (args.value("anglePolicy",0).toInt()>0 && !object.worldAngleValid) ||
            (args.value("anglePolicy",0).toInt()==2 && object.angleAxial))
            continue;
        bool claimed = false;
        for (const auto& lease : c.leases)
            if (lease.uid == object.uid)
                claimed = true;
        if (claimed)
            continue;
        const auto queued=c.queue.value(object.uid);
        if(sharedPick && now()-queued.firstCaptured>c.queueAge) continue;
        const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        output["Found"] = 1;
        output["Token"] = token;
        output["UID"] = QString::number(object.uid);
        output["Label"] = object.label;
        output["Algorithm"] = object.algorithm;
        output["Type"] = object.classId;
        output["Confidence"] = object.confidence;
        output["WorldValid"] = 1;
        output["X"] = object.worldCenter.x();
        output["Y"] = object.worldCenter.y();
        output["PixelX"] = object.box.center().x();
        output["PixelY"] = object.box.center().y();
        output["WidthPx"] = object.box.width();
        output["HeightPx"] = object.box.height();
        objectFields(output, object);
        planeFields(output,c.config.geometry.value("mapping").toObject());
        const auto anchorSnapshot = output;
        const qint64 captured=sharedPick?queued.captured:c.result.capturedMs;
        if (!pickPose(output, motion, captured, queued.anchor, sharedPick))
        {
            output["Found"] = 0;
            output["Token"] = "";
            output["Reason"] = "Waiting for fresh encoder samples near camera capture";
            emit replied(id, owner, output, {});
            return;
        }
        if(sharedPick) ConveyorFrame::apply(output,robotFrame.transform,robotFrame.robot);
        if (action == "visionpick" && !inPickZone(output, args))
            continue;
        auto pickRoute = route;
        if (route.directedW) {
            if (!output.value("ConveyorAngleValid").toBool() || output.value("ConveyorAngleAxial").toBool()) continue;
            const double measured = output.value("ConveyorAngle").toDouble();
            pickRoute.w = std::round(std::remainder(route.angleScale * measured + route.angleOffset, 360.));
            output["PickW"] = pickRoute.w;
        }
        if(!route.robot.isEmpty() && !planPick(output,pickRoute,args,start,false)) { rejectedRoute=true; continue; }
        output.remove("MoveCommand");
        Lease lease{owner, object.uid,
                    now() + qBound(100, args.value("leaseMs", 5000).toInt(), 30000),
                    anchorSnapshot};
        lease.pickOptions = action == "visionpick" ? args : QVariantMap();
        lease.pickOptions.remove("leadMs");
        lease.motion = motion;
        lease.route = pickRoute;
        lease.captured = captured;
        if(sharedPick) lease.frame=robotFrame;
        lease.encoderAnchor = output.value("EncoderAtCapture").toDouble();
        c.leases.insert(token, lease);
        recordCycle(c, token, lease, "claimed");
        emit replied(id, owner, output, {});
        return;
    }
    output["Found"] = 0;
    output["Token"] = "";
    output["Reason"] = rejectedRoute ? "No reachable approach and contact inside the pick window" :
        "No unclaimed, confirmed object with valid mm coordinates matches this filter";
    emit replied(id, owner, output, {});
}
void VisionScriptBridge::poll()
{
    const auto time = now();
    for (auto it = webcamBelts.begin(); it != webcamBelts.end(); ++it)
        if (it->capturedMs && time - it->capturedMs > webcamMaxAgeMs)
            breakWebcamObservation(it.key(), "Camera data expired");
    if (time - lastEncoderRequest >= 50)
    {
        lastEncoderRequest = time;
        QSet<int> active;
        for (const auto& bindings : motions)
            for (const auto& motion : bindings)
                if (motion.tracking >= 0)
                    active.insert(motion.tracking);
        for(const auto& c:cameras) if(c.shared) active.insert(c.queueMotion.tracking);
        for(const auto& p:pockets) if(p.tracking>=0) active.insert(p.tracking);
        for (int tracking : active)
            requestEncoder(tracking);
    }
    for(auto& p:pockets) p.poll(time);
    for (auto& c : cameras) {
        if(c.shared) updateQueue(c);
        for (auto it = c.leases.begin(); it != c.leases.end();)
            if (it->deadline <= time)
            {
                c.consumed.insert(it->uid);
                recordCycle(c, it.key(), it.value(), "expired");
                it = c.leases.erase(it);
            }
            else
                ++it;
    }
    // Remove pending entries before replying; a reply can cause another request.
    const auto pending = waits;
    waits.clear();
    for (const auto& w : pending)
    {
        QString error;
        QVariantMap result;
        if (!cameras.contains(w.camera))
            error = "Camera removed while waiting";
        else
        {
            const auto& c = cameras[w.camera];
            result = snapshot(c);
            if (c.revision != w.revision)
                error = "Camera changed while waiting; request a new frame";
            else if (c.state == "Review" || c.state == "Stopped" || !c.result.errors.isEmpty())
                error = "Camera is not available for live detection";
            else if (result.value("Ready").toBool() && c.result.frameId > w.afterFrame &&
                     c.result.capturedMs >= w.requestedAt)
            {
                remember(w.owner, w.camera, result);
                emit replied(w.id, w.owner, result, {});
                continue;
            }
        }
        if (error.isEmpty() && time >= w.deadline)
            error = "Timed out waiting for a new Object Detector frame";
        if (!error.isEmpty())
            emit replied(w.id, w.owner, emptyResult(), error);
        else
            waits.append(w);
    }
}

void VisionScriptBridge::remember(const QString& owner, const QString& id,
                                  const QVariantMap& fields)
{
    if (!fields.value("Ready").toBool())
    {
        reads[owner].remove(id);
        return;
    }
    const auto& c = cameras[id];
    reads[owner][id] = {fields, c.result.detections, c.result.capturedMs, c.revision};
}

void VisionScriptBridge::setEncoderEstimated(int id, bool estimated)
{
    if (webcamBelts.contains(id)) return;
    if(estimated) estimatedEncoders.insert(id); else estimatedEncoders.remove(id);
}
void VisionScriptBridge::registerEncoder(int id)
{
    if (!encoders.contains(id))
        encoders.insert(id, {});
}
void VisionScriptBridge::syncWebcamBinding(int id)
{
    if (id < 0) return;
    QString owner;
    int count = 0;
    for (const auto& camera : cameras)
        if (camera.config.beltTrackingId() == id) {
            owner = camera.config.id;
            ++count;
        }
    if (count == 0) {
        if (webcamBelts.remove(id))
            clearEncoder(id, "Webcam belt source changed");
        return;
    }
    if (count > 1) owner.clear();
    if (webcamBelts.contains(id) && webcamBelts.value(id).camera == owner)
        return;
    registerEncoder(id);
    estimatedEncoders.remove(id);
    clearEncoder(id, "Webcam belt source changed");
    auto& belt = webcamBelts[id];
    belt = {};
    belt.camera = owner;
    belt.state = "Waiting for markers";
}
void VisionScriptBridge::breakWebcamObservation(int id, const QString& reason)
{
    auto& belt = webcamBelts[id];
    if (belt.capturedMs)
        clearEncoder(id, "Webcam belt tracking interrupted");
    belt.capturedMs = 0;
    belt.marks.clear();
    belt.state = reason;
}
void VisionScriptBridge::observeWebcamBelt(int id, const MultiVision::Result& result)
{
    auto& belt = webcamBelts[id];
    if (result.review || result.beltMarks.isEmpty()) {
        breakWebcamObservation(id, result.review ? "Review" : "No belt marker");
        return;
    }
    if (result.capturedMs <= belt.capturedMs || result.capturedMs > now())
        return;
    QHash<QString, QPointF> marks;
    for (const auto& mark : result.beltMarks) {
        if (marks.contains(mark.code) || !std::isfinite(mark.beltMm.x()) || !std::isfinite(mark.beltMm.y())) {
            breakWebcamObservation(id, "Invalid or duplicate belt marker");
            return;
        }
        marks.insert(mark.code, mark.beltMm);
    }
    if (belt.capturedMs && result.capturedMs - belt.capturedMs > webcamMaxAgeMs)
        breakWebcamObservation(id, "Camera data expired");
    if (belt.capturedMs) {
        double minimum = std::numeric_limits<double>::infinity(), maximum = -minimum, total = 0;
        int matches = 0;
        for (auto mark = marks.cbegin(); mark != marks.cend(); ++mark) {
            const auto previous = belt.marks.constFind(mark.key());
            if (previous == belt.marks.cend()) continue;
            const auto delta = mark.value() - previous.value();
            if (std::abs(delta.y()) > 3.) {
                breakWebcamObservation(id, "Marker moved across the belt");
                return;
            }
            minimum = std::min(minimum, delta.x());
            maximum = std::max(maximum, delta.x());
            total += delta.x();
            ++matches;
        }
        if (!matches)
            breakWebcamObservation(id, "Marker handoff without overlap");
        else if (maximum - minimum > 2.) {
            breakWebcamObservation(id, "Markers disagree on travel");
            return;
        } else {
            belt.position += total / matches;
        }
    }
    belt.marks = std::move(marks);
    belt.capturedMs = result.capturedMs;
    belt.state = "Confirming marker";
    appendEncoderSample(id, belt.position, belt.capturedMs);
}
void VisionScriptBridge::encoderSample(int id, double position, qint64 time)
{
    if (webcamBelts.contains(id)) return;
    appendEncoderSample(id, position, time);
}
void VisionScriptBridge::requestEncoder(int id)
{
    if (!webcamBelts.contains(id))
        emit encoderRequested(id);
}
void VisionScriptBridge::appendEncoderSample(int id, double position, qint64 time)
{
    if (!encoders.contains(id) || !std::isfinite(position) || time <= 0 || time > now())
        return;
    auto& samples = encoders[id];
    if (!samples.isEmpty() && time <= samples.last().time)
        return;
    if(!samples.isEmpty() && time-samples.last().time>500) for(auto& camera:cameras)
        if(camera.shared && camera.queueMotion.tracking==id && !camera.queue.isEmpty()) {
            camera.queueFault="Encoder sample gap; clear the belt and reset the shared queue";quarantine(camera);
        }
    for(auto& p:pockets) if(p.tracking==id) p.sample(position,time);
    samples.append({time, position});
    while (samples.size() > 256 || (!samples.isEmpty() && time - samples.first().time > 5000))
        samples.removeFirst();
}
double VisionScriptBridge::encoderVelocity(int id, const QVector<Sample>& samples) const
{
    const auto& last = samples.last();
    int from = samples.size() - 2;
    if (webcamBelts.contains(id)) {
        while (from > 0 && last.time - samples[from].time < 125)
            --from;
        if (std::abs(last.position - samples[from].position) < 0.25)
            return 0;
    }
    return (last.position - samples[from].position) * 1000. / (last.time - samples[from].time);
}
bool VisionScriptBridge::encoderPose(const Motion& motion, qint64 capture, double& atCapture,
                                     double& current, double& velocity, qint64& age) const
{
    if (webcamBelts.contains(motion.tracking) && (motion.direction.x() < .999999 ||
        std::abs(motion.direction.y()) > 1e-6 || std::abs(motion.directionZ) > 1e-6))
        return false;
    const auto samples = encoders.value(motion.tracking);
    if (samples.size() < 2)
        return false;
    const auto last = samples.last(), previous = samples[samples.size() - 2];
    age = now() - last.time;
    if (age < 0 || age > 150 || last.time - previous.time > 250)
        return false;
    velocity = encoderVelocity(motion.tracking, samples);
    current = last.position + velocity * age / 1000.;
    if (!std::isfinite(current) || !std::isfinite(velocity)) return false;
    if (!capture)
        return true;
    // The newest camera frame may arrive between encoder polls. Limit extrapolation
    // to one poll interval plus scheduling allowance; never extrapolate old history.
    if (capture >= last.time && capture - last.time <= 75 && capture <= now())
    {
        atCapture = last.position + velocity * (capture - last.time) / 1000.;
        return true;
    }
    for (int i = 1; i < samples.size(); ++i)
    {
        const auto a = samples[i - 1], b = samples[i];
        if (a.time <= capture && capture <= b.time && b.time - a.time <= 250)
        {
            atCapture = a.position +
                        (b.position - a.position) * double(capture - a.time) / (b.time - a.time);
            return true;
        }
    }
    return false;
}
bool VisionScriptBridge::pickPose(QVariantMap& output, const Motion& motion, qint64 captured,
                                  double anchor, bool anchored) const
{
    if (motion.tracking < 0)
        return true;
    double current = 0, velocity = 0;
    qint64 age = 0;
    if (!encoderPose(motion, anchored ? 0 : captured-qRound64(motion.latencyMs), anchor, current, velocity, age))
        return false;
    output["ObservationAgeMs"] = now()-captured+qRound64(motion.latencyMs);
    output["MotionSource"] = webcamBelts.contains(motion.tracking) ? "Webcam" :
                             estimatedEncoders.contains(motion.tracking) ? "EstimatedSpeed" : "Encoder";
    output["ExtrapolatedMm"] = std::abs(current-anchor);
    output["X"] = output.value("X").toDouble() + motion.direction.x() * (current - anchor);
    output["Y"] = output.value("Y").toDouble() + motion.direction.y() * (current - anchor);
    output["VelocityX"] = motion.direction.x() * velocity;
    output["VelocityY"] = motion.direction.y() * velocity;
    if(output.value("PlaneValid").toBool()) output["Z"] = output.value("Z").toDouble() + motion.directionZ * (current-anchor);
    output["VelocityZ"] = motion.directionZ * velocity;
    output["Compensated"] = 1;
    output["EncoderAgeMs"] = age;
    output["EncoderAtCapture"] = anchor;
    return true;
}
bool VisionScriptBridge::planPick(QVariantMap& object, const PickRoute& route,
                                  const QVariantMap& zone, const FirmwareMotion::State& state,
                                  bool contactOnly) const
{
    if (!state.absolute || state.model==FirmwareMotion::Model::Unknown ||
        !object.value("PlaneValid").toBool() || !object.value("Compensated").toBool()) return false;
    auto vector = [&](const QString& prefix) {
        return QVector3D(object.value(prefix+"X").toFloat(),object.value(prefix+"Y").toFloat(),
                         object.value(prefix+"Z").toFloat());
    };
    auto inWindow = [&](const QVector3D& p) {
        return p.x()>=zone.value("minX").toDouble() && p.x()<=zone.value("maxX").toDouble() &&
               p.y()>=zone.value("minY").toDouble() && p.y()<=zone.value("maxY").toDouble();
    };
    const auto part=vector(""), velocity=vector("Velocity"), normal=vector("Normal");
    if (!inWindow(part) || velocity.lengthSquared()<1e-8 || normal.lengthSquared()<0.99) return false;
    FirmwareMotion::Pose start=state.pose, hover, contact;
    auto rates=state.rates;
    const double w=route.rotate ? route.w : start.w;
    double elapsed=0;
    if(!contactOnly){
        rates.f=route.travelFeed;
        FirmwareMotion::Plan path;
        if(!FirmwareMotion::intercept(state.model,start,{part+normal*route.hover-route.offset,w},velocity,rates,hover,path)) return false;
        elapsed=path.seconds;
        start=hover;
    }
    rates.f=route.contactFeed;
    FirmwareMotion::Plan path;
    if(!FirmwareMotion::intercept(state.model,start,{part+velocity*elapsed-route.offset,w},velocity,rates,contact,path) ||
       !inWindow(contact.xyz+route.offset)) return false;
    const auto tcp=contact.xyz+route.offset;
    object["ContactX"]=tcp.x();object["ContactY"]=tcp.y();object["ContactZ"]=tcp.z();
    object["ContactMs"]=1000*(elapsed+path.seconds);
    const auto endpoint=contactOnly?contact:hover;
    QString command=QString("G01 X%1 Y%2 Z%3").arg(endpoint.xyz.x(),0,'f',5)
        .arg(endpoint.xyz.y(),0,'f',5).arg(endpoint.xyz.z(),0,'f',5);
    if(route.rotate)command+=" W"+QString::number(endpoint.w,'f',4);
    object["MoveCommand"]=command+" F"+QString::number(contactOnly?route.contactFeed:route.travelFeed,'f',3);
    return true;
}

bool VisionScriptBridge::inPickZone(const QVariantMap& output, const QVariantMap& options) const
{
    if (options.isEmpty())
        return true;
    const double x = output.value("X").toDouble(), y = output.value("Y").toDouble();
    const double lead=options.value("leadMs",0).toDouble()/1000.;
    const double aheadX=x+output.value("VelocityX").toDouble()*lead,aheadY=y+output.value("VelocityY").toDouble()*lead;
    return std::isfinite(lead) && lead>=0 && lead<=30 && std::isfinite(aheadX) && std::isfinite(aheadY) &&
           aheadX>=options.value("minX").toDouble() && aheadX<=options.value("maxX").toDouble() &&
           aheadY>=options.value("minY").toDouble() && aheadY<=options.value("maxY").toDouble() &&
           std::isfinite(x) && std::isfinite(y) && x >= options.value("minX").toDouble() &&
           x <= options.value("maxX").toDouble() && y >= options.value("minY").toDouble() &&
           y <= options.value("maxY").toDouble();
}

void VisionScriptBridge::invalidateEncoder(int id)
{
    if (webcamBelts.contains(id)) return;
    clearEncoder(id, "Encoder interrupted");
}

void VisionScriptBridge::clearEncoder(int id, const QString& reason)
{
    for(auto& p:pockets) if(p.tracking==id) p.invalidate("Output encoder disconnected; clear boxes and register phase");
    if (encoders.contains(id))
        encoders[id].clear();
    for (auto& camera : cameras) {
        if(camera.shared && camera.queueMotion.tracking==id) {
            camera.queueFault=reason + "; clear the belt and reset the shared queue";
        }
        for (auto it = camera.leases.begin(); it != camera.leases.end();)
            if (it->motion.tracking == id)
            {
                camera.consumed.insert(it->uid);
                recordCycle(camera, it.key(), it.value(), "quarantined");
                it = camera.leases.erase(it);
            }
            else
                ++it;
    }
}


void VisionScriptBridge::updateQueue(Camera& c)
{
    if(!c.shared || !c.queueFault.isEmpty()) return;
    double atCapture=0,current=0,velocity=0; qint64 age=0;
    if(!encoderPose(c.queueMotion,0,atCapture,current,velocity,age)) {
        // A transient lack of samples prevents picks. Explicit encoder disconnect
        // invalidates the queue; expired samples never extrapolate a pick.
        return;
    }
    QSet<quint64> visible;
    for(const auto& o:c.result.tracks) visible.insert(c.aliases.value(o.uid,o.uid));
    for(auto it=c.queue.begin();it!=c.queue.end();) {
        const bool expired=now()-it->firstCaptured>c.queueAge || std::abs(current-it->firstAnchor)>c.queueTravel;
        bool leased=false;for(const auto& lease:c.leases) if(lease.uid==it.key()) leased=true;
        if(expired) c.consumed.insert(it.key());
        if(expired && !leased && !visible.contains(it.key())) {
            const auto uid=it.key();it=c.queue.erase(it);c.consumed.remove(uid);
            for(auto a=c.aliases.begin();a!=c.aliases.end();) if(a.value()==uid)a=c.aliases.erase(a);else ++a;
        } else ++it;
    }
    if(!snapshot(c)["Ready"].toBool() || c.result.frameId==c.queuedFrame) return;
    if(!encoderPose(c.queueMotion,c.result.capturedMs-qRound64(c.queueMotion.latencyMs),atCapture,current,velocity,age)) return;
    c.queuedFrame=c.result.frameId;
    for(const auto& o:c.result.tracks) {
        if(!o.uid || !o.confirmed || o.missed || !o.worldValid) continue;
        const auto imageSize = c.result.image.size();
        if (!o.box.isEmpty() && !imageSize.isEmpty() && !QRectF(QPointF(0,0), imageSize).adjusted(1,1,-1,-1).contains(o.box)) continue;
        quint64 uid=c.aliases.value(o.uid,o.uid);
        if(!c.queue.contains(uid)) {
            QVector<quint64> matches;
            for(auto it=c.queue.cbegin();it!=c.queue.cend();++it) {
                if(it->object.algorithm!=o.algorithm || it->object.classId!=o.classId) continue;
                const auto predicted=it->object.worldCenter+c.queueMotion.direction*(atCapture-it->anchor);
                if(std::hypot(predicted.x()-o.worldCenter.x(),predicted.y()-o.worldCenter.y())<=c.queueMerge)
                    matches.append(it.key());
            }
            if(matches.size()>1) {
                c.queueFault="Ambiguous object identity; clear the belt and reset the shared queue";quarantine(c);return;
            }
            if(matches.size()==1) uid=matches.first();
            else {
                if(c.queue.size()>=2048) { c.queueFault="Shared queue capacity reached; clear the belt and reset the queue";quarantine(c);return; }
                c.queue.insert(uid,{o,c.result.capturedMs,c.result.capturedMs,atCapture,atCapture});
            }
        }
        if(c.aliases.size()>=8192 && !c.aliases.contains(o.uid)) {
            c.queueFault="Too many visual identity changes; clear the belt and reset the queue";quarantine(c);return;
        }
        c.aliases[o.uid]=uid;
        auto& item=c.queue[uid]; item.object=o;item.object.uid=uid;item.captured=c.result.capturedMs;item.anchor=atCapture;
    }
}
