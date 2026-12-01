#pragma once
#include <QObject>
#include <QString>
class CloudPointMapper;
// Calibration/storage integration is a runtime service, not expression syntax.
class GScriptCloudPointService final : public QObject {
public:
    explicit GScriptCloudPointService(QObject* parent = nullptr);
    void setScope(const QString& scope) { ProjectName = scope; }
    float cloudPointAddCalibration(float imageX, float imageY, float imageZ, float realX, float realY, float realZ, float confidence = 1.0f, QString label = "");
    float cloudPointTransformX(float imageX, float imageY, float imageZ, int method = 1);
    float cloudPointTransformY(float imageX, float imageY, float imageZ, int method = 1);
    float cloudPointTransformZ(float imageX, float imageY, float imageZ, int method = 1);
    float cloudPointGetConfidence(float imageX, float imageY, float imageZ, int method = 1);
    float cloudPointGetError(float imageX, float imageY, float imageZ, int method = 1);
    QString cloudPointGetStats();
    float cloudPointGetCount();
    float cloudPointIsValid();
    float cloudPointClear();
    float cloudPointBuildGrid(float resolution = 10.0f);
    float cloudPointValidate(float validationRatio = 0.2f);
    float cloudPointSave(QString filename);
    float cloudPointLoad(QString filename);
    float cloudPointExport(QString variableName);
    float cloudPointImport(QString variableName);
    float cloudPointRemove(int index);
    float cloudPointUpdate(int index, float imageX, float imageY, float imageZ, float realX, float realY, float realZ, float confidence = 1.0f);
    float cloudPointGetImageX(int index);
    float cloudPointGetImageY(int index);
    float cloudPointGetImageZ(int index);
    float cloudPointGetRealX(int index);
    float cloudPointGetRealY(int index);
    float cloudPointGetRealZ(int index);
    float cloudPointGetPointConfidence(int index);
    float cloudPointGetPointError(int index);
    QString cloudPointGetLabel(int index);
private:
    CloudPointMapper* getCloudPointMapper();
    QString ProjectName, m_mapperProject;
    CloudPointMapper* m_mapper;
};
