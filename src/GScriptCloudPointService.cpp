#include "GScriptCloudPointService.h"
#include "CloudPointMapper.h"
#include "VariableManager.h"
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
namespace { constexpr float NULL_NUMBER = -6789; }
GScriptCloudPointService::GScriptCloudPointService(QObject* parent)
    : QObject(parent), m_mapper(new CloudPointMapper(this)) {}
CloudPointMapper* GScriptCloudPointService::getCloudPointMapper()
{
    if (m_mapperProject != ProjectName) {
        m_mapper->clearMapping(); m_mapperProject = ProjectName;
        const QString variableName = VariableManager::scopedKey(ProjectName, "CloudMapping");
        if (VariableManager::instance().containsFullKey(variableName + "_mapping"))
            m_mapper->importFromVariableManager(variableName);
    }
    return m_mapper;
}
float GScriptCloudPointService::cloudPointAddCalibration(float imageX, float imageY, float imageZ, float realX, float realY, float realZ, float confidence, QString label)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return -1.0f;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    QVector3D realCoord(realX, realY, realZ);

    int index = mapper->addCalibrationPoint(imageCoord, realCoord, confidence, label);

    // Auto-export to variables after adding point
    if (index >= 0) {
        mapper->exportToVariableManager(
            VariableManager::scopedKey(ProjectName, QStringLiteral("CloudMapping")));
    }

    return static_cast<float>(index);
}

float GScriptCloudPointService::cloudPointTransformX(float imageX, float imageY, float imageZ, int method)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return NULL_NUMBER;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    CloudPointMapper::InterpolationMethod interpMethod = static_cast<CloudPointMapper::InterpolationMethod>(method);

    CloudPointMapper::MappingResult result = mapper->transformImageToReal(imageCoord, interpMethod);

    if (result.isValid) {
        return result.transformedPoint.x();
    }

    return NULL_NUMBER;
}

float GScriptCloudPointService::cloudPointTransformY(float imageX, float imageY, float imageZ, int method)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return NULL_NUMBER;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    CloudPointMapper::InterpolationMethod interpMethod = static_cast<CloudPointMapper::InterpolationMethod>(method);

    CloudPointMapper::MappingResult result = mapper->transformImageToReal(imageCoord, interpMethod);

    if (result.isValid) {
        return result.transformedPoint.y();
    }

    return NULL_NUMBER;
}

float GScriptCloudPointService::cloudPointTransformZ(float imageX, float imageY, float imageZ, int method)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return NULL_NUMBER;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    CloudPointMapper::InterpolationMethod interpMethod = static_cast<CloudPointMapper::InterpolationMethod>(method);

    CloudPointMapper::MappingResult result = mapper->transformImageToReal(imageCoord, interpMethod);

    if (result.isValid) {
        return result.transformedPoint.z();
    }

    return NULL_NUMBER;
}

float GScriptCloudPointService::cloudPointGetConfidence(float imageX, float imageY, float imageZ, int method)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    CloudPointMapper::InterpolationMethod interpMethod = static_cast<CloudPointMapper::InterpolationMethod>(method);

    CloudPointMapper::MappingResult result = mapper->transformImageToReal(imageCoord, interpMethod);

    if (result.isValid) {
        return result.confidence;
    }

    return 0.0f;
}

float GScriptCloudPointService::cloudPointGetError(float imageX, float imageY, float imageZ, int method)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 999.0f;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    CloudPointMapper::InterpolationMethod interpMethod = static_cast<CloudPointMapper::InterpolationMethod>(method);

    CloudPointMapper::MappingResult result = mapper->transformImageToReal(imageCoord, interpMethod);

    if (result.isValid) {
        return result.estimatedError;
    }

    return 999.0f;
}

QString GScriptCloudPointService::cloudPointGetStats()
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return "Cloud mapping not available";
    }

    CloudPointMapper::MappingStats stats = mapper->getMappingStats();

    QString statsText;
    statsText += QString("Reference pairs: %1, ").arg(stats.totalPoints);
    statsText += QString("Mean residual: %1 mm, ").arg(stats.averageError, 0, 'f', 2);
    statsText += QString("Maximum residual: %1 mm, ").arg(stats.maxError, 0, 'f', 2);
    statsText += QString("Image-area coverage: %1%, ").arg(stats.coverage, 0, 'f', 1);
    statsText += QString("Validation: %1").arg(stats.isValid ? "Passed" : "Not passed");

    return statsText;
}

float GScriptCloudPointService::cloudPointGetCount()
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    return static_cast<float>(mapper->getPointCount());
}

float GScriptCloudPointService::cloudPointIsValid()
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    CloudPointMapper::MappingStats stats = mapper->getMappingStats();
    return stats.isValid ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointClear()
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    mapper->clearMapping();
    return 1.0f;
}

float GScriptCloudPointService::cloudPointBuildGrid(float resolution)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    bool success = mapper->buildMappingGrid(resolution);

    if (success) {
        // Auto-export to variables after building grid
        mapper->exportToVariableManager(
            VariableManager::scopedKey(ProjectName, QStringLiteral("CloudMapping")));
    }

    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointValidate(float validationRatio)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 999.0f;
    }

    CloudPointMapper::MappingStats stats = mapper->validateMapping(validationRatio);
    return stats.averageError;
}

float GScriptCloudPointService::cloudPointSave(QString filename)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    if (filename.isEmpty()) {
        // Generate default filename
        QString defaultPath = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        QDir().mkpath(defaultPath + "/CloudPointMappings");
        filename = defaultPath + "/CloudPointMappings/mapping_" + QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".json";
    }

    bool success = mapper->saveToFile(filename);
    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointLoad(QString filename)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    if (filename.isEmpty()) {
        return 0.0f;
    }

    bool success = mapper->loadFromFile(filename);

    if (success) {
        // Auto-export to variables after loading
        mapper->exportToVariableManager(
            VariableManager::scopedKey(ProjectName, QStringLiteral("CloudMapping")));
    }

    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointExport(QString variableName)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    if (variableName.isEmpty()) {
        variableName = "CloudMapping";
    }

    bool success = mapper->exportToVariableManager(
        VariableManager::scopedKey(ProjectName, variableName));
    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointImport(QString variableName)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    if (variableName.isEmpty()) {
        variableName = "CloudMapping";
    }

    bool success = mapper->importFromVariableManager(
        VariableManager::scopedKey(ProjectName, variableName));
    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointRemove(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    bool success = mapper->removeCalibrationPoint(index);

    if (success) {
        // Auto-export to variables after removing point
        mapper->exportToVariableManager(
            VariableManager::scopedKey(ProjectName, QStringLiteral("CloudMapping")));
    }

    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointUpdate(int index, float imageX, float imageY, float imageZ, float realX, float realY, float realZ, float confidence)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper) {
        return 0.0f;
    }

    QVector3D imageCoord(imageX, imageY, imageZ);
    QVector3D realCoord(realX, realY, realZ);

    bool success = mapper->updateCalibrationPoint(index, imageCoord, realCoord, confidence);

    if (success) {
        // Auto-export to variables after updating point
        mapper->exportToVariableManager(
            VariableManager::scopedKey(ProjectName, QStringLiteral("CloudMapping")));
    }

    return success ? 1.0f : 0.0f;
}

float GScriptCloudPointService::cloudPointGetImageX(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return NULL_NUMBER;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.imageCoord.x();
}

float GScriptCloudPointService::cloudPointGetImageY(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return NULL_NUMBER;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.imageCoord.y();
}

float GScriptCloudPointService::cloudPointGetImageZ(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return NULL_NUMBER;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.imageCoord.z();
}

float GScriptCloudPointService::cloudPointGetRealX(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return NULL_NUMBER;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.realCoord.x();
}

float GScriptCloudPointService::cloudPointGetRealY(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return NULL_NUMBER;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.realCoord.y();
}

float GScriptCloudPointService::cloudPointGetRealZ(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return NULL_NUMBER;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.realCoord.z();
}

float GScriptCloudPointService::cloudPointGetPointConfidence(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return 0.0f;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.confidence;
}

float GScriptCloudPointService::cloudPointGetPointError(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return 999.0f;
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.error;
}

QString GScriptCloudPointService::cloudPointGetLabel(int index)
{
    CloudPointMapper* mapper = getCloudPointMapper();
    if (!mapper || index < 0 || index >= mapper->getPointCount()) {
        return "";
    }

    const CloudPointMapper::CalibrationPoint& point = mapper->getCalibrationPoint(index);
    return point.label;
}
