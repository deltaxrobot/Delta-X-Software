#include "GScriptCloudPoint.h"

#include "CloudPointMapper.h"
#include "UnityTool.h"
#include "VariableManager.h"

#include <QDateTime>
#include <QDir>
#include <QStandardPaths>

namespace
{

enum Part
{
    X,
    Y,
    Z,
    Confidence,
    Error
};

QString mappingKey(const QString& project, const QString& name = QStringLiteral("CloudMapping"))
{
    return VariableManager::scopedKey(project, name);
}

} // namespace

GScriptCloudPoint::GScriptCloudPoint() = default;
GScriptCloudPoint::~GScriptCloudPoint() = default;

CloudPointMapper* GScriptCloudPoint::mapper(const QString& project)
{
    if (!m_mapper)
        m_mapper = std::make_unique<CloudPointMapper>();
    if (m_project != project)
    {
        m_mapper->clearMapping();
        m_project = project;
        const QString variableName = mappingKey(project);
        if (VariableManager::instance().containsFullKey(variableName + QStringLiteral("_mapping")))
            m_mapper->importFromVariableManager(variableName);
    }
    return m_mapper.get();
}

void GScriptCloudPoint::save(const QString& project)
{
    m_mapper->exportToVariableManager(mappingKey(project));
}

float GScriptCloudPoint::transform(const QString& project, const QStringList& values, int supplied,
                                   int part)
{
    const QVector3D image(values[0].toFloat(), values[1].toFloat(), values[2].toFloat());
    const auto method =
        static_cast<CloudPointMapper::InterpolationMethod>(supplied > 3 ? values[3].toInt() : 1);
    const CloudPointMapper::MappingResult result =
        mapper(project)->transformImageToReal(image, method);
    switch (part)
    {
        case Confidence:
            return result.isValid ? result.confidence : 0.0f;
        case Error:
            return result.isValid ? result.estimatedError : 999.0f;
        default:
            return result.isValid ? result.transformedPoint[part] : NULL_NUMBER;
    }
}

// `part` 0 to 2: image X to Z; 3 to 5: real X to Z; then confidence and error.
float GScriptCloudPoint::point(const QString& project, int index, int part)
{
    CloudPointMapper* map = mapper(project);
    if (index < 0 || index >= map->getPointCount())
        return part == 6 ? 0.0f : part == 7 ? 999.0f : NULL_NUMBER;
    const CloudPointMapper::CalibrationPoint& calibration = map->getCalibrationPoint(index);
    if (part < 3)
        return calibration.imageCoord[part];
    if (part < 6)
        return calibration.realCoord[part - 3];
    return part == 6 ? calibration.confidence : calibration.error;
}

float GScriptCloudPoint::evaluate(const QString& project, const QString& name,
                                  const QStringList& values, int supplied)
{
    if (name == "cloudpointaddcalibration")
    {
        const int index = mapper(project)->addCalibrationPoint(
            QVector3D(values[0].toFloat(), values[1].toFloat(), values[2].toFloat()),
            QVector3D(values[3].toFloat(), values[4].toFloat(), values[5].toFloat()),
            supplied > 6 ? values[6].toFloat() : 1.0f, supplied > 7 ? values[7] : QString(""));
        if (index >= 0)
            save(project);
        return static_cast<float>(index);
    }
    if (name == "cloudpointtransformx")
        return transform(project, values, supplied, X);
    if (name == "cloudpointtransformy")
        return transform(project, values, supplied, Y);
    if (name == "cloudpointtransformz")
        return transform(project, values, supplied, Z);
    if (name == "cloudpointgetconfidence")
        return transform(project, values, supplied, Confidence);
    if (name == "cloudpointgeterror")
        return transform(project, values, supplied, Error);
    if (name == "cloudpointgetcount")
        return static_cast<float>(mapper(project)->getPointCount());
    if (name == "cloudpointisvalid")
        return mapper(project)->getMappingStats().isValid ? 1.0f : 0.0f;
    if (name == "cloudpointclear")
    {
        mapper(project)->clearMapping();
        return 1.0f;
    }
    if (name == "cloudpointbuildgrid")
    {
        const bool built =
            mapper(project)->buildMappingGrid(supplied > 0 ? values[0].toFloat() : 10.0f);
        if (built)
            save(project);
        return built ? 1.0f : 0.0f;
    }
    if (name == "cloudpointvalidate")
        return mapper(project)
            ->validateMapping(supplied > 0 ? values[0].toFloat() : 0.2f)
            .averageError;
    if (name == "cloudpointsave")
    {
        QString file = supplied > 0 ? values[0] : QString();
        if (file.isEmpty())
        {
            const QString folder =
                QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
            QDir().mkpath(folder + "/CloudPointMappings");
            file = folder + "/CloudPointMappings/mapping_" +
                   QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".json";
        }
        return mapper(project)->saveToFile(file) ? 1.0f : 0.0f;
    }
    if (name == "cloudpointload")
    {
        const QString file = supplied > 0 ? values[0] : QString();
        if (file.isEmpty())
            return 0.0f;
        const bool loaded = mapper(project)->loadFromFile(file);
        if (loaded)
            save(project);
        return loaded ? 1.0f : 0.0f;
    }
    if (name == "cloudpointexport" || name == "cloudpointimport")
    {
        QString variable = supplied > 0 ? values[0] : QStringLiteral("CloudMapping");
        if (variable.isEmpty())
            variable = QStringLiteral("CloudMapping");
        CloudPointMapper* map = mapper(project);
        const bool done = name == "cloudpointexport"
                              ? map->exportToVariableManager(mappingKey(project, variable))
                              : map->importFromVariableManager(mappingKey(project, variable));
        return done ? 1.0f : 0.0f;
    }
    if (name == "cloudpointremove")
    {
        const bool removed = mapper(project)->removeCalibrationPoint(values[0].toInt());
        if (removed)
            save(project);
        return removed ? 1.0f : 0.0f;
    }
    if (name == "cloudpointupdate")
    {
        const bool updated = mapper(project)->updateCalibrationPoint(
            values[0].toInt(),
            QVector3D(values[1].toFloat(), values[2].toFloat(), values[3].toFloat()),
            QVector3D(values[4].toFloat(), values[5].toFloat(), values[6].toFloat()),
            supplied > 7 ? values[7].toFloat() : 1.0f);
        if (updated)
            save(project);
        return updated ? 1.0f : 0.0f;
    }
    static const QStringList pointParts = {
        "cloudpointgetimagex",          "cloudpointgetimagey",    "cloudpointgetimagez",
        "cloudpointgetrealx",           "cloudpointgetrealy",     "cloudpointgetrealz",
        "cloudpointgetpointconfidence", "cloudpointgetpointerror"};
    const int part = pointParts.indexOf(name);
    if (part >= 0)
        return point(project, values[0].toInt(), part);
    return NULL_NUMBER;
}
