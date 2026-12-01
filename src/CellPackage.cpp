#include "CellPackage.h"
#include "VariableManager.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <functional>

namespace
{
constexpr qint64 maxFile = 256 * 1024 * 1024;
constexpr qint64 maxAssets = 128 * 1024 * 1024;
QString hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}
QString digest(const QJsonObject& payload)
{
    return hash(QJsonDocument(payload).toJson(QJsonDocument::Compact));
}
QString cameraAsset(const QString& path, QJsonObject& assets, qint64& total, QString* error)
{
    if (path.isEmpty())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxAssets)
    {
        fail(error, "Cannot package camera asset: " + path);
        return {};
    }
    const auto bytes = file.readAll();
    if (bytes.size() != file.size())
    {
        fail(error, "Could not read camera asset");
        return {};
    }
    QString suffix = QFileInfo(path).suffix().toLower();
    if (!QRegularExpression("^[a-z0-9]{1,12}$").match(suffix).hasMatch())
        suffix = "bin";
    const QString id = hash(bytes) + '.' + suffix;
    if (!assets.contains(id))
    {
        total += bytes.size();
        if (total > maxAssets)
        {
            fail(error, "Cell camera assets exceed 128 MiB");
            return {};
        }
        assets[id] =
            QJsonObject{{"sha256", hash(bytes)}, {"data", QString::fromLatin1(bytes.toBase64())}};
    }
    return "cell-asset:" + id;
}
bool validPrograms(const QJsonArray& programs)
{
    if (programs.size() > 64)
        return false;
    qint64 total = 0;
    for (const auto& item : programs)
    {
        const auto p = item.toObject();
        if (!item.isObject() || !p["source"].isString() || !p["name"].isString())
            return false;
        total += p["source"].toString().toUtf8().size();
    }
    return total <= 8 * 1024 * 1024;
}
// Only recognized file fields are materialized; paths in other configuration fields stay data.
bool mapCameraAssets(QJsonArray& cameras, const std::function<QString(const QString&)>& map)
{
    for (int i = 0; i < cameras.size(); ++i)
    {
        auto camera = cameras.at(i).toObject();
        const QString model = camera["model"].toString();
        if (!model.isEmpty())
        {
            const auto mapped = map(model);
            if (mapped.isEmpty())
                return false;
            camera["model"] = mapped;
        }
        auto patterns = camera["patterns"].toArray();
        for (int j = 0; j < patterns.size(); ++j)
        {
            auto pattern = patterns.at(j).toObject();
            const QString path = pattern["path"].toString();
            if (!path.isEmpty())
            {
                const auto mapped = map(path);
                if (mapped.isEmpty())
                    return false;
                pattern["path"] = mapped;
            }
            patterns[j] = pattern;
        }
        camera["patterns"] = patterns;
        if (camera["source"] == "Image / video" && !camera["address"].toString().isEmpty())
        {
            const auto mapped = map(camera["address"].toString());
            if (mapped.isEmpty())
                return false;
            camera["address"] = mapped;
        }
        cameras[i] = camera;
    }
    return true;
}
} // namespace
namespace CellPackage
{
bool save(const QString& path, const QString& scope, const QString& name,
          const QJsonArray& programs, const QJsonObject& automation, QString* error)
{
    if (error)
        error->clear();
    if (!validPrograms(programs))
        return fail(error, "Cell programs exceed supported limits");
    QString encodingError;
    auto variables = VariableManager::instance().exportPortableScope(scope, &encodingError);
    if (!encodingError.isEmpty())
        return fail(error, encodingError);
    variables.remove("Vision.Cameras");
    variables.remove("Programs.Sources");
    variables.remove("Automation.Draft");
    const auto cameraDocument = QJsonDocument::fromJson(
        VariableManager::instance().getVarScoped(scope, "Vision.Cameras").toString().toUtf8());
    auto cameras = cameraDocument.array();
    if (cameras.size() > 16)
        return fail(error, "Cell supports at most 16 cameras");
    QJsonObject assets;
    qint64 total = 0;
    if (!mapCameraAssets(cameras, [&](const QString& asset)
                         { return cameraAsset(asset, assets, total, error); }))
        return false;
    QJsonArray portablePrograms;
    for (const auto& item : programs)
    {
        auto p = item.toObject();
        p.remove("path");
        portablePrograms.append(p);
    }
    QJsonObject payload{{"name", name},
                        {"sourceScope", scope},
                        {"variables", variables},
                        {"cameras", cameras},
                        {"programs", portablePrograms},
                        {"automation", automation},
                        {"assets", assets},
                        {"createdAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    const auto bytes = QJsonDocument(QJsonObject{{"format", "DeltaX.Cell"},
                                                 {"schema", 1},
                                                 {"sha256", digest(payload)},
                                                 {"payload", payload}})
                           .toJson(QJsonDocument::Compact);
    if (bytes.size() > maxFile)
        return fail(error, "Cell package exceeds 256 MiB");
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() ||
        !output.commit())
        return fail(error, "Could not save cell package: " + output.errorString());
    return true;
}
bool read(const QString& path, Contents* result, QString* error)
{
    if (error)
        error->clear();
    QFile input(path);
    if (!result || !input.open(QIODevice::ReadOnly) || input.size() > maxFile)
        return fail(error, "Cannot read cell package (maximum 256 MiB)");
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(input.readAll(), &parse);
    const auto root = document.object();
    if (parse.error != QJsonParseError::NoError || root["format"] != "DeltaX.Cell" ||
        root["schema"] != 1 || !root["payload"].isObject())
        return fail(error, "Not a supported Delta X cell package");
    const auto payload = root["payload"].toObject();
    if (root["sha256"].toString() != digest(payload))
        return fail(error, "Cell package checksum mismatch");
    Contents next;
    if (!payload["variables"].isObject() || !payload["programs"].isArray() ||
        !payload["cameras"].isArray() || !payload["assets"].isObject() ||
        !payload["automation"].isObject())
        return fail(error, "Incomplete cell package");
    if (!VariableManager::decodePortableScope(payload["variables"].toObject(), &next.variables,
                                              error))
        return false;
    next.name = payload["name"].toString();
    next.sourceScope = payload["sourceScope"].toString();
    next.programs = payload["programs"].toArray();
    next.cameras = payload["cameras"].toArray();
    next.automation = payload["automation"].toObject();
    if (!validPrograms(next.programs) || next.cameras.size() > 16)
        return fail(error, "Unsupported cell size");
    const auto assets = payload["assets"].toObject();
    qint64 total = 0;
    if (assets.size() > 1024)
        return fail(error, "Too many cell assets");
    for (auto it = assets.begin(); it != assets.end(); ++it)
    {
        if (!QRegularExpression("^[a-f0-9]{64}\\.[a-z0-9]{1,12}$").match(it.key()).hasMatch() ||
            !it.value().isObject())
            return fail(error, "Invalid cell asset name");
        const auto asset = it.value().toObject();
        const auto bytes = QByteArray::fromBase64Encoding(asset["data"].toString().toLatin1(),
                                                          QByteArray::AbortOnBase64DecodingErrors);
        if (!bytes || hash(bytes.decoded) != asset["sha256"].toString() ||
            it.key().section('.', 0, 0) != hash(bytes.decoded))
            return fail(error, "Cell asset checksum mismatch");
        total += bytes.decoded.size();
        if (total > maxAssets)
            return fail(error, "Cell assets exceed 128 MiB");
        next.assets.insert(it.key(), bytes.decoded);
    }
    auto checked = next.cameras;
    if (!mapCameraAssets(checked,
                         [&](const QString& ref)
                         {
                             if (!ref.startsWith("cell-asset:") ||
                                 !next.assets.contains(ref.mid(11)))
                                 return QString();
                             return ref;
                         }))
        return fail(error, "Cell camera refers to a missing asset");
    *result = next;
    return true;
}
bool install(const Contents& contents, const QString& scope, const QString& assetDirectory,
             QString* error)
{
    if (error)
        error->clear();
    auto& variables = VariableManager::instance();
    if (!QRegularExpression("^cell_[a-f0-9]{32}$").match(scope).hasMatch() ||
        variables.containsSubKey(scope) || QFileInfo::exists(assetDirectory))
        return fail(error, "Import requires a new cell scope and asset folder");
    if (!QDir().mkpath(assetDirectory))
        return fail(error, "Cannot create cell asset folder");
    auto rollback = [&] { QDir(assetDirectory).removeRecursively(); };
    for (auto it = contents.assets.begin(); it != contents.assets.end(); ++it)
    {
        if (!QRegularExpression("^[a-f0-9]{64}\\.[a-z0-9]{1,12}$").match(it.key()).hasMatch() ||
            hash(it.value()) != it.key().section('.', 0, 0))
        {
            rollback();
            return fail(error, "Invalid cell asset");
        }
        QSaveFile file(QDir(assetDirectory).filePath(it.key()));
        if (!file.open(QIODevice::WriteOnly) || file.write(it.value()) != it.value().size() ||
            !file.commit())
        {
            rollback();
            return fail(error, "Could not install cell assets");
        }
    }
    auto cameras = contents.cameras;
    if (!mapCameraAssets(cameras,
                         [&](const QString& ref)
                         {
                             if (!ref.startsWith("cell-asset:") ||
                                 !contents.assets.contains(ref.mid(11)))
                                 return QString();
                             return QDir(assetDirectory).absoluteFilePath(ref.mid(11));
                         }))
    {
        rollback();
        return fail(error, "Missing camera asset");
    }
    auto data = contents.variables;
    if (data.value("Simulation.Enabled").toBool()) {
        for (int i=0;i<cameras.size();++i) {
            auto camera=cameras[i].toObject();
            if(camera["source"]=="Simulation" && camera["address"]==contents.sourceScope) {
                camera["address"]=scope;cameras[i]=camera;
            }
        }
    }
    for (auto it = data.begin(); it != data.end(); ++it) {
        if (it.key().endsWith(".COM.State"))
            it.value() = "close";
        else if (it.key().endsWith(".COM.ConnectOnStartup"))
            it.value() = false;
    }
    for (int i = 0; i < cameras.size(); ++i) {
        auto camera = cameras[i].toObject();
        camera.remove("startOnStartup");
        cameras[i] = camera;
    }
    data["DisplayName"] = contents.name;
    data["Vision.Cameras"] =
        QString::fromUtf8(QJsonDocument(cameras).toJson(QJsonDocument::Compact));
    QJsonArray programs;
    for (const auto& item : contents.programs)
    {
        auto program = item.toObject();
        program["path"] = "";
        const QString source = program["source"].toString();
        if (source.contains("; @calibration ") ||
            (source.contains("; Automation recipe ") && source.contains(".DryRun = 0")))
            program["source"] = "; Imported cell: regenerate live automation after calibration review.\n" + source;
        programs.append(program);
    }
    data["Programs.Sources"] = programs.toVariantList();
    data["Cell.ImportedFrom"] = contents.sourceScope;
    variables.updateTypedBatchScoped(scope, data);
    auto recipe = contents.automation;
    recipe["dryRun"] = true;
    recipe["commissioned"] = false;
    variables.setAutomationDraft(scope,recipe);
    if(!variables.saveNow(error)) { variables.removeVarScoped(scope);rollback();return false; }
    return true;
}
} // namespace CellPackage
