#include "MultiCameraVision.h"
#include "OrangePiCameraClient.h"
#include "VisionGeometry.h"
#include "VisionObjectTracker.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QLineF>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <limits>
#include <opencv2/dnn.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <stdexcept>

namespace MultiVision
{
QString variablePrefix(const QString& cameraId)
{
    // Reversible escaping prevents alias collisions (a-b and a_b stay distinct).
    QString key = cameraId;
    key.replace("_", "_u");
    key.replace("-", "_h");
    return "visionOutput.c_" + key;
}
bool Config::canReadBeltMarkers() const
{
    if (!beltMarkers || source != "USB camera" || cameraDeviceId.isEmpty() ||
        external.value("enabled").toBool())
        return false;
    const auto target = geometry.value("mapping").toObject().value("target").toString();
    return target == "conveyor" + QString::number(beltTracking);
}
bool Config::hasStartupSource() const
{
    if (source == "USB camera") return !cameraDeviceId.isEmpty();
    return !address.isEmpty() &&
        (source == "Stream URL" || source == "Orange Pi" || source == "Image / video");
}
QString Config::sourceIssue(bool allowLegacyWebcam) const
{
    if (source == "USB camera" && cameraDeviceId.isEmpty() && !allowLegacyWebcam)
        return "Choose a named webcam.";
    if (source == "Image / video" && !QFileInfo(address).isFile())
        return "Choose an existing image or video file.";
    if (source == "Orange Pi" && !OrangePiCameraClient::validEndpoint(QUrl(address)))
        return "Enter an HTTP(S) Orange Pi address.";
    if (source == "Stream URL") {
        const QUrl url(address);
        if (!url.isValid() || url.host().isEmpty() ||
            !QStringList{"http", "https", "rtsp", "rtsps"}.contains(url.scheme()))
            return "Enter an RTSP or HTTP(S) stream address.";
    }
    return {};
}
bool Config::detectorEnabled(const QString& algorithm) const
{
    if (external.value("enabled").toBool())
        return algorithm.isEmpty() || algorithm == "External";
    const bool hasTemplate = templates && std::any_of(patterns.cbegin(), patterns.cend(),
                                                      [](const Template& item) { return item.enabled; });
    return ((algorithm.isEmpty() || algorithm == "Blob") && blobs) ||
           ((algorithm.isEmpty() || algorithm == "Circle") && circles) ||
           ((algorithm.isEmpty() || algorithm == "Template") && hasTemplate) ||
           ((algorithm.isEmpty() || algorithm == "YOLO") && yolo) ||
           ((algorithm.isEmpty() || algorithm == "QR") && qr);
}
QString Config::classFilterText() const
{
    if (!invalidClassFilter.isEmpty())
        return invalidClassFilter;
    QStringList ids;
    for (const auto id : classes)
        ids.append(QString::number(id));
    return ids.join(", ");
}
void Config::setClassFilterText(const QString& text)
{
    classes.clear();
    invalidClassFilter.clear();
    const auto value = text.trimmed();
    if (value.isEmpty() || value.compare("all", Qt::CaseInsensitive) == 0)
        return;
    for (const auto& token : value.split(',')) {
        bool ok = false;
        const int id = token.trimmed().toInt(&ok);
        if (!ok || id < 0 || id >= 1000) {
            classes.clear();
            invalidClassFilter = value;
            return;
        }
        if (!classes.contains(id))
            classes.append(id);
    }
}
QJsonObject Config::toJson() const
{
    QJsonArray patternsJson, labelsJson, classesJson;
    for (const auto& p : patterns)
        patternsJson.append(
            QJsonObject{{"name", p.name}, {"path", p.path}, {"enabled", p.enabled}});
    for (const auto& label : labels)
        labelsJson.append(label);
    for (int cls : classes)
        classesJson.append(cls);
    QJsonObject json{{"id", id},
            {"name", name},
            {"geometry", geometry},
            {"segmentation", segmentation},
            {"inspection", inspection},
            {"counting", counting},
            {"external", external},
            {"loopVideo", loopVideo},
            {"startOnStartup", startOnStartup},
            {"source", source},
            {"address", address},
            {"cameraDeviceId", cameraDeviceId}, {"cameraIndex", cameraIndex},
            {"fps", fps},
            {"blobs", blobs},
            {"circles", circles},
            {"templates", templates},
            {"yolo", yolo},
            {"qr", qr},
            {"orientation", orientation},
            {"threshold", threshold},
            {"invert", invert},
            {"minArea", minArea},
            {"maxArea", maxArea},
            {"confidence", confidence},
            {"model", modelPath},
            {"labels", labelsJson},
            {"classes", classesJson},
            {"inputSize", inputSize},
            {"patterns", patternsJson},
            {"tracking", tracking},
            {"predictMotion", predictMotion},
            {"confirmFrames", confirmFrames},
            {"matchDistance", matchDistance},
            {"maxMisses", maxMisses}};
    if (!invalidClassFilter.isEmpty())
        json["invalidClassFilter"] = invalidClassFilter;
    if (beltMarkers) {
        json["beltMarkers"] = true;
        json["beltTracking"] = beltTracking;
        json["beltLaneY"] = beltLaneY;
        json["beltLaneWidth"] = beltLaneWidth;
    }
    return json;
}
Config Config::fromJson(const QJsonObject& j)
{
    Config c;
    c.geometry = j["geometry"].toObject();
    c.segmentation = j["segmentation"].toObject();
    c.inspection = j["inspection"].toObject();
    c.counting = j["counting"].toObject();
    c.external = j["external"].toObject();
    if(!c.external.isEmpty()) {
        c.external["mode"]=c.external["mode"].toString()=="own"?"own":"app";
        c.external["timeoutMs"]=qBound(100,c.external["timeoutMs"].toInt(1000),1000);
    }
    c.loopVideo = j["loopVideo"].toBool();
    c.startOnStartup = j["startOnStartup"].toBool();
    c.beltMarkers = j["beltMarkers"].toBool();
    c.beltTracking = qBound(0, j["beltTracking"].toInt(), 31);
    c.beltLaneY = qBound(-10000., j["beltLaneY"].toDouble(), 10000.);
    c.beltLaneWidth = qBound(1., j["beltLaneWidth"].toDouble(40), 10000.);
    c.id = j["id"].toString();
    c.name = j["name"].toString();
    c.source = j["source"].toString("Current camera");
    c.address = j["address"].toString();
    c.cameraDeviceId = j["cameraDeviceId"].toString();
    c.cameraIndex = qMax(0, j["cameraIndex"].toInt());
    c.fps = qBound(1, j["fps"].toInt(15), 30);
    c.blobs = j["blobs"].toBool();
    c.circles = j["circles"].toBool();
    c.templates = j["templates"].toBool();
    c.yolo = j["yolo"].toBool();
    c.qr = j["qr"].toBool();
    c.orientation = j["orientation"].toBool();
    c.threshold = qBound(0, j["threshold"].toInt(128), 255);
    c.invert = j["invert"].toBool();
    c.minArea = qBound(1, j["minArea"].toInt(100), 100000000);
    c.maxArea = qMax(c.minArea, qMin(100000000, j["maxArea"].toInt(100000)));
    c.confidence = qBound(0.01, j["confidence"].toDouble(0.6), 1.0);
    c.modelPath = j["model"].toString();
    for (const auto& label : j["labels"].toArray())
        c.labels.append(label.toString());
    for (const auto& cls : j["classes"].toArray())
        if (cls.toInt(-1) >= 0 && cls.toInt() < 1000)
            c.classes.append(cls.toInt());
        else
            c.invalidClassFilter = "Invalid saved class list";
    if (j.contains("classes") && !j["classes"].isArray())
        c.invalidClassFilter = "Invalid saved class list";
    if (!j["invalidClassFilter"].toString().isEmpty())
        c.invalidClassFilter = j["invalidClassFilter"].toString();
    if (!c.invalidClassFilter.isEmpty())
        c.classes.clear();
    c.inputSize = qBound(32, j["inputSize"].toInt(640), 1280);
    c.inputSize = (c.inputSize / 32) * 32;
    for (const auto& value : j["patterns"].toArray())
    {
        const auto p = value.toObject();
        c.patterns.append({p["name"].toString(), p["path"].toString(), p["enabled"].toBool(true)});
    }
    c.tracking = j["tracking"].toBool(true);
    c.predictMotion = j["predictMotion"].toBool(true);
    c.confirmFrames = qBound(1, j["confirmFrames"].toInt(2), 30);
    c.matchDistance = qBound(1.0, j["matchDistance"].toDouble(60), 1000.0);
    c.maxMisses = qBound(0, j["maxMisses"].toInt(5), 60);
    return c;
}
struct Engine::Impl
{
    Config config;
    cv::dnn::Net net;
    cv::QRCodeDetector qrDetector;
    QString loadedModel, modelError;
    QHash<QString, cv::Mat> patternCache;
    ObjectTracker tracker;
};
Engine::Engine() : d(std::make_unique<Impl>()) {}
Engine::~Engine() = default;
void Engine::resetTracks()
{
    d->tracker.resetTracks();
}
void Engine::resetCounts()
{
    d->tracker.resetCounts();
}
void Engine::configure(const Config& config)
{
    auto previous = d->config.toJson();
    auto next = config.toJson();
    // Sparse saved configurations and the UI's explicit defaults describe the same
    // detector. Materializing defaults while editing Inspect must not reset a count run.
    const QJsonObject segmentationDefaults{{"angleDirection", "Axis"}, {"pickPoint", "Centre"}, {"mode", "Manual"},
                                           {"morphology", "None"},
                                           {"block", 21},
                                           {"offset", 5},
                                           {"hMin", 0},
                                           {"hMax", 179},
                                           {"sMin", 0},
                                           {"sMax", 255},
                                           {"vMin", 0},
                                           {"vMax", 255},
                                           {"blur", 1},
                                           {"kernel", 3},
                                           {"iterations", 1},
                                           {"circleMinRadius", 3},
                                           {"circleMaxRadius", 0},
                                           {"circleDistance", 20},
                                           {"circleEdges", 100},
                                           {"circleVotes", 30}};
    const QJsonObject countingDefaults{
        {"enabled", false},    {"axis", "Vertical"},  {"position", .5}, {"band", 3},
        {"direction", "Both"}, {"algorithm", "Blob"}, {"label", ""}};
    for (auto value : {&previous, &next})
        for (const auto& key : {QString("segmentation"), QString("counting")})
        {
            auto settings = value->value(key).toObject();
            const auto defaults = key == "segmentation" ? segmentationDefaults : countingDefaults;
            for (auto it = defaults.begin(); it != defaults.end(); ++it)
                if (!settings.contains(it.key()))
                    settings.insert(it.key(), it.value());
            value->insert(key, settings);
        }
    for(auto value:{&previous,&next}) {
        auto external=value->value("external").toObject();
        if(!external["enabled"].toBool())value->remove("external");
        else {
            for(const auto& key:{"program","arguments","appSource"})external.remove(key);
            external["mode"]=external["mode"].toString("app");external["timeoutMs"]=external["timeoutMs"].toInt(1000);
            value->insert("external",external);
        }
    }
    // Renaming a camera or adjusting acquisition rate must not change object identity.
    for (const auto& key :
         {"name", "source", "address", "cameraIndex", "fps", "inspection", "loopVideo", "startOnStartup"})
    {
        previous.remove(key);
        next.remove(key);
    }
    if (previous != next)
        resetCounts();
    if (d->config.modelPath != config.modelPath || !d->modelError.isEmpty())
    {
        d->net = cv::dnn::Net();
        d->loadedModel.clear();
        d->modelError.clear();
    }
    if (d->config.toJson()["patterns"] != config.toJson()["patterns"])
        d->patternCache.clear();
    d->config = config;
}
QVector<Object> Engine::decodeYolo(const cv::Mat& raw, QSize original, int size, double confidence,
                                   const QStringList& labels, const QList<int>& classes,
                                   QString* error)
{
    QVector<Object> result;
    if (error)
        error->clear();
    if (size <= 0 || original.isEmpty() || raw.type() != CV_32F || raw.dims != 3 ||
        raw.size[0] != 1 || raw.size[1] < 5 || raw.size[1] > 1004 || raw.size[2] <= raw.size[1])
    {
        if (error)
            *error = QStringLiteral("Use a YOLOv8/11 detection ONNX model, batch 1, nms=False (raw "
                                    "[1,4+classes,anchors]).");
        return result;
    }
    if (std::any_of(classes.cbegin(), classes.cend(), [&](int cls) {
            return cls < 0 || cls >= raw.size[1] - 4;
        })) {
        if (error)
            *error = QStringLiteral("YOLO class filter contains an ID outside the model's classes (0–%1).")
                         .arg(raw.size[1] - 5);
        return result;
    }
    cv::Mat contiguous = raw.isContinuous() ? raw : raw.clone();
    cv::Mat channels(raw.size[1], raw.size[2], CV_32F, contiguous.data), rows;
    cv::transpose(channels, rows);
    const double scale = qMin(double(size) / original.width(), double(size) / original.height());
    const int resizedW = qRound(original.width() * scale),
              resizedH = qRound(original.height() * scale);
    const double padX = (size - resizedW) / 2, padY = (size - resizedH) / 2;
    std::vector<cv::Rect> boxes;
    std::vector<float> scores;
    std::vector<int> ids;
    for (int i = 0; i < rows.rows; ++i)
    {
        const float* v = rows.ptr<float>(i);
        int cls = -1;
        float score = 0;
        for (int c = 4; c < rows.cols; ++c)
            if (std::isfinite(v[c]) && v[c] > score)
            {
                score = v[c];
                cls = c - 4;
            }
        if (cls < 0 || score < confidence || score > 1 ||
            (!classes.isEmpty() && !classes.contains(cls)))
            continue;
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]) ||
            !std::isfinite(v[3]) || v[2] <= 0 || v[3] <= 0 || std::abs(v[0]) > 4 * size ||
            std::abs(v[1]) > 4 * size || v[2] > 4 * size || v[3] > 4 * size)
            continue;
        cv::Rect box(qRound((v[0] - v[2] / 2 - padX) / scale),
                     qRound((v[1] - v[3] / 2 - padY) / scale), qRound(v[2] / scale),
                     qRound(v[3] / scale));
        box &= cv::Rect(0, 0, original.width(), original.height());
        if (box.empty())
            continue;
        boxes.push_back(box);
        scores.push_back(score);
        ids.push_back(cls);
    }
    // Class-aware NMS: overlapping objects of different classes remain distinct.
    for (int cls : QSet<int>(ids.begin(), ids.end()))
    {
        std::vector<cv::Rect> group;
        std::vector<float> groupScores;
        std::vector<int> originalIds, kept;
        for (size_t i = 0; i < ids.size(); ++i)
            if (ids[i] == cls)
            {
                group.push_back(boxes[i]);
                groupScores.push_back(scores[i]);
                originalIds.push_back(int(i));
            }
        cv::dnn::NMSBoxes(group, groupScores, float(confidence), 0.45f, kept, 1, 300);
        for (int index : kept)
        {
            const int i = originalIds[index];
            const auto& b = boxes[i];
            result.append({QRectF(b.x, b.y, b.width, b.height),
                           cls < labels.size() && !labels[cls].isEmpty()
                               ? labels[cls] : QStringLiteral("class %1").arg(cls),
                           QStringLiteral("YOLO"), cls, scores[i]});
        }
    }
    std::sort(result.begin(), result.end(),
              [](const Object& a, const Object& b) { return a.confidence > b.confidence; });
    if (result.size() > 300)
        result.resize(300);
    return result;
}
cv::Mat Engine::prepareImage(const cv::Mat& image,const QJsonObject& geometry)
{
    if(image.empty() || image.depth()!=CV_8U)throw std::runtime_error("Unsupported camera image");
    cv::Mat bgr;
    if(image.channels()==1)cv::cvtColor(image,bgr,cv::COLOR_GRAY2BGR);
    else if(image.channels()==4)cv::cvtColor(image,bgr,cv::COLOR_BGRA2BGR);
    else if(image.channels()==3)bgr=image;
    else throw std::runtime_error("Unsupported camera image");
    return VisionGeometry::transform(bgr,geometry);
}
Result Engine::process(const cv::Mat& sourceImage, quint64 frameId, qint64 capturedMs, bool review,
                       const QVector<Object>* externalObjects, bool processedImage)
{
    Result out;
    out.cameraId = d->config.id;
    out.frameId = frameId;
    out.capturedMs = capturedMs;
    out.review = review;
    QElapsedTimer timer;
    timer.start();
    const cv::Mat& input = sourceImage;
    if (input.empty() || input.depth() != CV_8U ||
        (input.channels() != 1 && input.channels() != 3 && input.channels() != 4))
    {
        out.errors.append(QStringLiteral("Unsupported camera image"));
        resetTracks();
        d->tracker.update(d->config, out, QSize(input.cols, input.rows), false);
        return out;
    }
    const auto& c = d->config;
    cv::Mat bgr, gray;
    if (input.channels() == 1)
    {
        gray = input;
        cv::cvtColor(input, bgr, cv::COLOR_GRAY2BGR);
    }
    else if (input.channels() == 4)
    {
        cv::cvtColor(input, bgr, cv::COLOR_BGRA2BGR);
        cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    }
    else
    {
        bgr = input;
        cv::cvtColor(input, gray, cv::COLOR_BGR2GRAY);
    }
    cv::Mat rawRgb;
    cv::cvtColor(bgr, rawRgb, cv::COLOR_BGR2RGB);
    out.rawImage =
        QImage(rawRgb.data, rawRgb.cols, rawRgb.rows, int(rawRgb.step), QImage::Format_RGB888)
            .copy();
    try
    {
        if(!processedImage)bgr = VisionGeometry::transform(bgr, c.geometry);
        cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    }
    catch (const std::exception& e)
    {
        out.image = out.rawImage;
        out.errors.append(QString::fromUtf8(e.what()));
        resetTracks();
        if (c.inspection.value("enabled").toBool())
            out.verdict = "Error";
        d->tracker.update(c, out, QSize(input.cols, input.rows), false);
        return out;
    }
    out.coordinateTarget = c.geometry.value("mapping").toObject()["target"].toString();
    if (!c.geometry.value("mapping").toObject().isEmpty())
    {
        QPointF probe;
        if (!VisionGeometry::mapPoint(c.geometry.value("mapping").toObject(),
                                      QSize(bgr.cols, bgr.rows),
                                      QPointF(bgr.cols / 2., bgr.rows / 2.), &probe))
            out.errors.append("Mapping does not match this image. Recalculate coordinates.");
    }
    if(externalObjects) {
        for(const auto& object:*externalObjects)if(object.confidence>=c.confidence)out.detections.append(object);
    }
    if(c.external.value("enabled").toBool() && !externalObjects)out.errors.append("Waiting for external detector");
    try
    {
        if (!c.external.value("enabled").toBool() && c.blobs)
        {
            cv::Mat binary;
            const auto& settings = c.segmentation;
            const int blur = qBound(1, settings.value("blur").toInt(1), 31) | 1;
            cv::Mat smooth;
            if (blur > 1)
                cv::GaussianBlur(gray, smooth, {blur, blur}, 0);
            else
                smooth = gray;
            const auto mode = settings.value("mode").toString("Manual");
            const int kind = c.invert ? cv::THRESH_BINARY_INV : cv::THRESH_BINARY;
            if (mode == "HSV")
            {
                cv::Mat hsv, color;
                if (blur > 1)
                    cv::GaussianBlur(bgr, color, {blur, blur}, 0);
                else
                    color = bgr;
                cv::cvtColor(color, hsv, cv::COLOR_BGR2HSV);
                int h0 = qBound(0, settings.value("hMin").toInt(0), 179),
                    h1 = qBound(0, settings.value("hMax").toInt(179), 179);
                int s0 = qBound(0, settings.value("sMin").toInt(0), 255),
                    s1 = qBound(s0, settings.value("sMax").toInt(255), 255);
                int v0 = qBound(0, settings.value("vMin").toInt(0), 255),
                    v1 = qBound(v0, settings.value("vMax").toInt(255), 255);
                if (h0 <= h1)
                    cv::inRange(hsv, cv::Scalar(h0, s0, v0), cv::Scalar(h1, s1, v1), binary);
                else
                {
                    cv::Mat other;
                    cv::inRange(hsv, cv::Scalar(h0, s0, v0), cv::Scalar(179, s1, v1), binary);
                    cv::inRange(hsv, cv::Scalar(0, s0, v0), cv::Scalar(h1, s1, v1), other);
                    cv::bitwise_or(binary, other, binary);
                }
                if (c.invert)
                    cv::bitwise_not(binary, binary);
            }
            else if (mode == "Adaptive")
                cv::adaptiveThreshold(smooth, binary, 255, cv::ADAPTIVE_THRESH_GAUSSIAN_C, kind,
                                      qBound(3, settings.value("block").toInt(21), 101) | 1,
                                      qBound(-50., settings.value("offset").toDouble(5), 50.));
            else
                cv::threshold(smooth, binary, c.threshold, 255,
                              kind | (mode == "Otsu" ? cv::THRESH_OTSU : 0));
            const auto operation = settings.value("morphology").toString("None");
            const int kernel = qBound(1, settings.value("kernel").toInt(3), 31) | 1,
                      iterations = qBound(1, settings.value("iterations").toInt(1), 5);
            auto element = cv::getStructuringElement(cv::MORPH_ELLIPSE, {kernel, kernel});
            if (operation == "Open" || operation == "Open + Close")
                cv::morphologyEx(binary, binary, cv::MORPH_OPEN, element, {-1, -1}, iterations);
            if (operation == "Close" || operation == "Open + Close")
                cv::morphologyEx(binary, binary, cv::MORPH_CLOSE, element, {-1, -1}, iterations);
            out.maskImage = QImage(binary.data, binary.cols, binary.rows, int(binary.step),
                                   QImage::Format_Grayscale8)
                                .copy();
            std::vector<std::vector<cv::Point>> contours;
            cv::findContours(binary, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
            for (const auto& contour : contours)
            {
                const double area = cv::contourArea(contour);
                if (area < c.minArea || area > c.maxArea)
                    continue;
                const auto r = cv::boundingRect(contour);
                Object object{QRectF(r.x, r.y, r.width, r.height), "blob", "Blob", 0, 1};
                object.areaPx = area;
                if (c.orientation && contour.size() >= 3)
                {
                    const auto rotated = cv::minAreaRect(contour);
                    const double longSide = qMax(rotated.size.width, rotated.size.height);
                    const double shortSide = qMin(rotated.size.width, rotated.size.height);
                    // A nearly round/square part has no reliable principal axis.
                    if (shortSide > 0 && longSide / shortSide >= 1.2)
                    {
                        double degrees = rotated.angle +
                            (rotated.size.width < rotated.size.height ? 90. : 0.);
                        object.pixelAngle = std::remainder(degrees, 180.);
                        object.pixelAngleValid = true;
                        if(c.segmentation.value("angleDirection").toString()=="Wide end") {
                            const double rad=degrees*CV_PI/180,dx=std::cos(rad),dy=std::sin(rad);
                            double lo=1e100,hi=-1e100;
                            for(const auto& p:contour) {double d=p.x*dx+p.y*dy;lo=qMin(lo,d);hi=qMax(hi,d);}
                            std::vector<cv::Point> local;for(const auto& p:contour)local.push_back(p-r.tl());
                            // Bound work for malformed or very large masks; the angle stays invalid.
                            object.pixelAngleValid=false;
                            if(r.area()<=2000000 && hi-lo>1) {
                                cv::Mat shape=cv::Mat::zeros(r.size(),CV_8UC1);cv::fillPoly(shape,std::vector<std::vector<cv::Point>>{local},255);
                                qint64 lowArea=0,highArea=0;QPointF lowSum,highSum;
                                for(int y=0;y<shape.rows;++y)for(int x=0;x<shape.cols;++x)if(shape.at<uchar>(y,x)) {
                                    const double fraction=((x+r.x)*dx+(y+r.y)*dy-lo)/(hi-lo);
                                    if(fraction<.4){++lowArea;lowSum+=QPointF(x+r.x,y+r.y);}else if(fraction>.6){++highArea;highSum+=QPointF(x+r.x,y+r.y);}
                                }
                                if(qMin(lowArea,highArea)>0 && double(qMax(lowArea,highArea))/qMin(lowArea,highArea)>=1.35) {
                                    object.pixelAngle=std::remainder(degrees+(lowArea>highArea?180.:0.),360.);
                                    object.pixelAngleValid=true;object.angleAxial=false;
                                    if(c.segmentation.value("pickPoint").toString()=="Wide end") {
                                        object.pickupPixel=lowArea>highArea?lowSum/lowArea:highSum/highArea;object.pickupPixelValid=true;
                                    }
                                }
                            }
                        }
                    }
                }
                out.detections.append(object);
                if (out.detections.size() >= 300)
                    break;
            }
        }
        if (!c.external.value("enabled").toBool() && c.circles)
        {
            cv::Mat smooth;
            cv::GaussianBlur(gray, smooth, {9, 9}, 2);
            std::vector<cv::Vec3f> circles;
            const auto& settings = c.segmentation;
            const int minimum = qBound(1, settings.value("circleMinRadius").toInt(3), 4096);
            int maximum = qBound(0, settings.value("circleMaxRadius").toInt(0), 4096);
            if (maximum == 0)
                maximum = qMin(gray.cols, gray.rows) / 2;
            maximum = qMax(minimum, maximum);
            cv::HoughCircles(smooth, circles, cv::HOUGH_GRADIENT, 1,
                             qBound(1, settings.value("circleDistance").toInt(20), 4096),
                             qBound(1, settings.value("circleEdges").toInt(100), 1000),
                             qBound(1, settings.value("circleVotes").toInt(30), 1000), minimum,
                             maximum);
            for (const auto& v : circles)
            {
                const double area = CV_PI * v[2] * v[2];
                if (area < c.minArea || area > c.maxArea)
                    continue;
                QRectF r(v[0] - v[2], v[1] - v[2], 2 * v[2], 2 * v[2]);
                out.detections.append(
                    {r.intersected(QRectF(0, 0, gray.cols, gray.rows)), "circle", "Circle", 0, 1});
                if (out.detections.size() >= 300)
                    break;
            }
        }
    }
    catch (const cv::Exception& e)
    {
        out.errors.append(QString::fromUtf8(e.what()));
    }
    if (!c.external.value("enabled").toBool() && c.templates)
        for (int index = 0; index < c.patterns.size() && out.detections.size() < 300; ++index)
        {
            const auto& pattern = c.patterns[index];
            if (!pattern.enabled)
                continue;
            try
            {
                if (!d->patternCache.contains(pattern.path))
                {
                    QFile file(pattern.path);
                    cv::Mat patch;
                    if (file.open(QIODevice::ReadOnly))
                    {
                        const auto bytes = file.readAll();
                        patch = cv::imdecode(std::vector<uchar>(bytes.begin(), bytes.end()),
                                             cv::IMREAD_GRAYSCALE);
                    }
                    d->patternCache.insert(pattern.path, patch);
                }
                const auto patch = d->patternCache.value(pattern.path);
                if (patch.empty() || patch.cols > gray.cols || patch.rows > gray.rows)
                {
                    out.errors.append(
                        QStringLiteral("Template unavailable or larger than frame: %1")
                            .arg(pattern.name));
                    continue;
                }
                cv::Mat match;
                cv::matchTemplate(gray, patch, match, cv::TM_SQDIFF_NORMED);
                for (int n = 0; n < 100 && out.detections.size() < 300; ++n)
                {
                    double best;
                    cv::Point loc;
                    cv::minMaxLoc(match, &best, nullptr, &loc);
                    if (!std::isfinite(best) || 1 - best < c.confidence)
                        break;
                    out.detections.append({QRectF(loc.x, loc.y, patch.cols, patch.rows),
                                           pattern.name, "Template", index, 1 - best});
                    cv::Rect exclusion(loc.x - patch.cols + 1, loc.y - patch.rows + 1,
                                       2 * patch.cols - 1, 2 * patch.rows - 1);
                    exclusion &= cv::Rect(0, 0, match.cols, match.rows);
                    match(exclusion).setTo(1);
                }
            }
            catch (const cv::Exception& e)
            {
                out.errors.append(QString::fromUtf8(e.what()));
            }
        }
    if (!c.external.value("enabled").toBool() && c.yolo && !c.invalidClassFilter.isEmpty())
        out.errors.append("YOLO Classes: enter All or comma-separated class IDs, such as 0, 2.");
    else if (!c.external.value("enabled").toBool() && c.yolo)
    {
        try
        {
            if (d->loadedModel != c.modelPath || (d->net.empty() && d->modelError.isEmpty()))
            {
                d->loadedModel = c.modelPath;
                if (c.modelPath.isEmpty())
                    throw std::runtime_error("Choose a YOLO ONNX model");
                d->net = cv::dnn::readNetFromONNX(c.modelPath.toStdString());
                d->net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
                d->net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
            }
            if (!d->modelError.isEmpty())
                out.errors.append(d->modelError);
            else
            {
                const double scale =
                    qMin(double(c.inputSize) / bgr.cols, double(c.inputSize) / bgr.rows);
                cv::Mat resized,
                    letterbox(c.inputSize, c.inputSize, CV_8UC3, cv::Scalar(114, 114, 114));
                cv::resize(bgr, resized, {qRound(bgr.cols * scale), qRound(bgr.rows * scale)});
                const int x = (c.inputSize - resized.cols) / 2,
                          y = (c.inputSize - resized.rows) / 2;
                resized.copyTo(letterbox(cv::Rect(x, y, resized.cols, resized.rows)));
                d->net.setInput(
                    cv::dnn::blobFromImage(letterbox, 1 / 255.0, {}, cv::Scalar(), true, false));
                QString error;
                const auto output = d->net.forward();
                out.detections += decodeYolo(output, {bgr.cols, bgr.rows}, c.inputSize,
                                             c.confidence, c.labels, c.classes, &error);
                if (!error.isEmpty())
                    out.errors.append(error);
            }
        }
        catch (const std::exception& e)
        {
            d->net = cv::dnn::Net();
            d->modelError = QString::fromUtf8(e.what());
            out.errors.append(d->modelError);
        }
    }
    const QSize processedSize(gray.cols, gray.rows);
    const auto geometryMap = c.geometry.value("mapping").toObject();
    const bool beltTracking = c.canReadBeltMarkers() && VisionGeometry::mappingMatchesImage(geometryMap, processedSize);
    const double laneLow = c.beltLaneY - c.beltLaneWidth / 2;
    const double laneHigh = c.beltLaneY + c.beltLaneWidth / 2;
    if (!c.external.value("enabled").toBool() && (c.qr || beltTracking))
    {
        try
        {
            std::vector<std::string> codes;
            cv::Mat corners;
            d->qrDetector.detectAndDecodeMulti(gray, codes, corners);
            if (!corners.empty() && corners.type() == CV_32FC2 &&
                corners.total() == codes.size() * 4)
            {
                const auto* points = corners.ptr<cv::Point2f>();
                for (size_t i = 0; i < codes.size(); ++i)
                {
                    // An undecodable quadrangle cannot be routed as a decoded object.
                    if (codes[i].empty() || codes[i].size() > 4096)
                        continue;
                    std::vector<cv::Point2f> polygon(points + i * 4, points + i * 4 + 4);
                    const auto r = cv::boundingRect(polygon);
                    Object object{QRectF(r.x, r.y, r.width, r.height), "QR", "QR", 0, 1};
                    object.code = QString::fromUtf8(codes[i].data(), int(codes[i].size()));
                    if (c.beltMarkers && object.code.startsWith("BELT-")) {
                        const auto pixel = [](cv::Point2f p) { return QPointF(p.x, p.y); };
                        QPointF centre, mapped;
                        const QSize size(gray.cols, gray.rows);
                        const QRectF usable(QPointF(2, 2), QSizeF(size.width() - 4, size.height() - 4));
                        if (beltTracking && usable.contains(object.box) &&
                            QLineF(pixel(polygon[0]), pixel(polygon[2])).intersects(
                                QLineF(pixel(polygon[1]), pixel(polygon[3])), &centre) == QLineF::BoundedIntersection &&
                            VisionGeometry::mapPoint(geometryMap, size, centre, &mapped) &&
                            mapped.y() >= laneLow && mapped.y() <= laneHigh)
                            out.beltMarks.append({object.code, mapped, object.box});
                        continue;
                    }
                    if (!c.qr || out.detections.size() >= 300)
                        continue;
                    object.areaPx = std::abs(cv::contourArea(polygon));
                    if (c.orientation)
                    {
                        const auto edge = polygon[1] - polygon[0];
                        object.pixelAngleValid = cv::norm(edge) > 1.;
                        object.pixelAngle = std::atan2(edge.y, edge.x) * 180. / CV_PI;
                        object.angleAxial = false;
                    }
                    out.detections.append(object);
                }
            }
        }
        catch (const cv::Exception& e)
        {
            out.errors.append(QString::fromUtf8(e.what()));
        }
    }
    if (!c.external.value("enabled").toBool() && c.templates && !c.detectorEnabled("Template"))
        out.errors.append(c.patterns.isEmpty() ? "Add a template image or select a region in the preview"
                                              : "Enable at least one template image");
    if (out.detections.size() > 300)
    {
        std::stable_sort(out.detections.begin(), out.detections.end(),
                         [](const Object& a, const Object& b)
                         { return a.confidence > b.confidence; });
        out.detections.resize(300);
    }
    if (beltTracking)
        out.detections.erase(std::remove_if(out.detections.begin(), out.detections.end(),
            [&](const Object& object) {
                double low = std::numeric_limits<double>::infinity(), high = -low;
                for (const auto& corner : {object.box.topLeft(), object.box.topRight(),
                                           object.box.bottomLeft(), object.box.bottomRight()}) {
                    QPointF world;
                    if (VisionGeometry::mapPoint(geometryMap, processedSize, corner, &world)) {
                        low = std::min(low, world.y());
                        high = std::max(high, world.y());
                    }
                }
                return low <= laneHigh && high >= laneLow;
            }), out.detections.end());
    for (auto& object : out.detections)
    {
        const auto mapping = c.geometry.value("mapping").toObject();
        const QSize size(bgr.cols, bgr.rows);
        const auto anchor=object.pickupPixelValid?object.pickupPixel:object.box.center();
        object.worldValid = VisionGeometry::mapPoint(mapping, size, anchor,
                                                     &object.worldCenter);
        if(object.algorithm=="Blob" && c.segmentation.value("pickPoint").toString()=="Wide end" && !object.pickupPixelValid)object.worldValid=false;
        if (object.worldValid && object.pixelAngleValid)
        {
            // Map an axis near the object through the actual homography; a pixel
            // angle is not a robot-frame angle, particularly after reflection.
            const double radians = object.pixelAngle * CV_PI / 180.;
            const QPointF delta(std::cos(radians), std::sin(radians));
            QPointF a, b;
            if (VisionGeometry::mapPoint(mapping, size, anchor - delta, &a) &&
                VisionGeometry::mapPoint(mapping, size, anchor + delta, &b) &&
                QLineF(a, b).length() > .000001)
            {
                object.worldAngle = std::remainder(
                    std::atan2(b.y() - a.y(), b.x() - a.x()) * 180. / CV_PI,
                    object.angleAxial ? 180. : 360.);
                object.worldAngleValid = true;
            }
        }
    }
    d->tracker.update(c, out, QSize(bgr.cols, bgr.rows), !review);
    if (c.inspection.value("enabled").toBool())
    {
        const auto label = c.inspection.value("label").toString().trimmed();
        const auto algorithm = c.inspection.value("algorithm").toString();
        const bool requireWorld = c.inspection.value("requireWorld").toBool();
        const auto mapping = c.geometry.value("mapping").toObject();
        QString issue;
        if (!c.detectorEnabled(algorithm))
            issue = "Inspection requires an enabled detector.";
        else if (requireWorld && !VisionGeometry::mappingMatchesImage(mapping, {bgr.cols, bgr.rows}))
            issue = "Inspection requires coordinate calibration for this image size.";
        for (const auto& object : out.detections)
        {
            if ((!label.isEmpty() && object.label.compare(label, Qt::CaseInsensitive) != 0) ||
                (!algorithm.isEmpty() && object.algorithm != algorithm))
                continue;
            ++out.inspectionCount;
            if (requireWorld && !object.worldValid && issue.isEmpty())
                issue = "A matching object has no valid mm coordinates.";
        }
        if (!issue.isEmpty())
            out.errors.append(issue);
        const bool valid = out.errors.isEmpty();
        const int minimum = qBound(0, c.inspection.value("minCount").toInt(1), 300),
                  maximum = qBound(minimum, c.inspection.value("maxCount").toInt(1), 300);
        out.verdict = !valid                                                             ? "Error"
                      : out.inspectionCount >= minimum && out.inspectionCount <= maximum ? "OK"
                                                                                         : "NG";
    }
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    out.image = QImage(rgb.data, rgb.cols, rgb.rows, int(rgb.step), QImage::Format_RGB888).copy();
    out.processingMs = timer.nsecsElapsed() / 1000000.0;
    return out;
}
} // namespace MultiVision
