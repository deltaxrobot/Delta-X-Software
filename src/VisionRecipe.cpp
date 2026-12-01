#include "VisionRecipe.h"
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>
namespace
{
constexpr qint64 maxBytes = 32 * 1024 * 1024;
QImage decode(const QByteArray& bytes)
{
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto size = reader.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() > 16000000)
        return {};
    return reader.read();
}
bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}
QJsonObject detector(const MultiVision::Config& c)
{
    auto j = c.toJson();
    for (const auto& key :
         {"id", "name", "source", "address", "cameraIndex", "cameraDeviceId", "fps", "geometry",
          "loopVideo", "startOnStartup", "external", "invalidClassFilter",
          "beltMarkers", "beltTracking", "beltLaneY", "beltLaneWidth"})
        j.remove(key);
    return j;
}
} // namespace
namespace VisionRecipe
{
bool save(const QString& path, const MultiVision::Config& config, QString* error)
{
    if (error)
        error->clear();
    if (!config.invalidClassFilter.isEmpty())
        return fail(error, "Fix the YOLO class filter before saving the recipe.");
    auto settings = detector(config);
    QJsonArray templates;
    qint64 totalEncoded = 0, totalPixels = 0;
    if (config.patterns.size() > 100)
        return fail(error, "Too many templates (maximum 100).");
    for (const auto& p : config.patterns)
    {
        QFile input(p.path);
        if (!input.open(QIODevice::ReadOnly) || input.size() > maxBytes)
            return fail(error, "Cannot read template: " + p.name);
        auto image = decode(input.readAll());
        if (image.isNull())
            return fail(error, "Invalid template: " + p.name);
        totalPixels += qint64(image.width()) * image.height();
        if (totalPixels > 32000000)
            return fail(error, "Recipe images exceed 32 megapixels in total.");
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        totalEncoded += png.size() * 4 / 3 + 4;
        if (totalEncoded > maxBytes)
            return fail(error, "Recipe exceeds 32 MB. Use smaller templates.");
        templates.append(QJsonObject{{"name", p.name},
                                     {"enabled", p.enabled},
                                     {"png", QString::fromLatin1(png.toBase64())}});
    }
    settings.remove("patterns");
    const auto bytes = QJsonDocument(QJsonObject{{"format", "DeltaX.DetectorRecipe"},
                                                 {"version", 1},
                                                 {"detector", settings},
                                                 {"templates", templates}})
                           .toJson();
    if (bytes.size() > maxBytes)
        return fail(error, "Recipe exceeds 32 MB. Use smaller template images.");
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() ||
        !output.commit())
        return fail(error, "Could not save recipe.");
    return true;
}
bool load(const QString& path, const MultiVision::Config& camera, const QString& assetDirectory,
          MultiVision::Config* result, QString* error)
{
    if (error)
        error->clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxBytes)
        return fail(error, "Cannot read recipe (maximum 32 MB).");
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
    const auto root = doc.object();
    if (parse.error != QJsonParseError::NoError ||
        root.value("format") != "DeltaX.DetectorRecipe" || root.value("version").toInt() != 1 ||
        !root.value("detector").isObject() || !root.value("templates").isArray())
        return fail(error, "Not a supported Delta X detector recipe.");
    const auto templates = root.value("templates").toArray();
    if (templates.size() > 100)
        return fail(error, "Too many templates (maximum 100).");
    QList<QImage> images;
    qint64 decodedPixels = 0;
    for (const auto& value : templates)
    {
        auto image =
            decode(QByteArray::fromBase64(value.toObject().value("png").toString().toLatin1()));
        if (image.isNull())
            return fail(error, "Recipe contains an invalid template.");
        decodedPixels += qint64(image.width()) * image.height();
        if (decodedPixels > 32000000)
            return fail(error, "Recipe images exceed 32 megapixels in total.");
        images.append(image);
    }
    auto settings = root.value("detector").toObject();
    auto base = camera.toJson();
    const auto keys = detector(MultiVision::Config()).keys();
    for (const auto& key : keys)
        if (settings.contains(key))
            base[key] = settings.value(key);
    if (settings.contains("classes"))
        base.remove("invalidClassFilter");
    auto next = MultiVision::Config::fromJson(base);
    if (!next.invalidClassFilter.isEmpty())
        return fail(error, "Recipe contains an invalid YOLO class filter.");
    next.patterns.clear();
    if (!next.modelPath.isEmpty() && QFileInfo(next.modelPath).isRelative())
        next.modelPath = QFileInfo(path).dir().absoluteFilePath(next.modelPath);
    if (!images.isEmpty() && !QDir().mkpath(assetDirectory))
        return fail(error, "Cannot create the template folder.");
    QStringList created;
    for (int i = 0; i < images.size(); ++i)
    {
        const QString output =
            QDir(assetDirectory)
                .filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + ".png");
        if (!images[i].save(output))
        {
            for (const auto& cleanup : created)
                QFile::remove(cleanup);
            return fail(error, "Could not import template images.");
        }
        created.append(output);
        const auto p = templates[i].toObject();
        next.patterns.append(
            {p.value("name").toString("Template"), output, p.value("enabled").toBool(true)});
    }
    *result = next;
    return true;
}
} // namespace VisionRecipe
