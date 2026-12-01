#pragma once
#include "MultiCameraVision.h"
#include "UsbCameraPicker.h"
#include "WorkerQuiescence.h"
#include <QWidget>
#include <memory>
class VisionScriptBridge;
class MultiCameraVisionWorkspace final : public QWidget
{
    Q_OBJECT
  public:
    explicit MultiCameraVisionWorkspace(const QString& project, QWidget* parent = nullptr);
    ~MultiCameraVisionWorkspace() override;
    // Safe to call directly from the existing capture thread; no UI or event queue involved.
    void inputFrame(const cv::Mat& image, qint64 capturedMs);

    QWidget* setupWidget() const;
    QWidget* deviceWidget() const;
    VisionScriptBridge* scriptBridge() const;
    void saveConfiguration();
    void startConfiguredCameras();
    QList<WorkerQuiescence::Task> shutdownTasks();
    QJsonObject calibrationContext() const;
    QImage calibrationFrame(const QString& camera) const;
    bool applyCalibrationGeometry(const QString& camera,const QJsonObject& geometry,QString* error);
    void setCameraConfiguration(const MultiVision::Config&);
    QJsonObject externalRequest(const QString& owner,const QString& action,const QJsonObject& params,QString* error);
    void cancelExternalOwner(const QString& owner);
    void setExternalAccess(const QJsonObject& access);
  signals:
    void setupRequested();
    void devicesRequested();
    void detectorRequested();
    void legacySetupRequested();
    void guideRequested();

  protected:
    void resizeEvent(QResizeEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    Q_SLOT void updateWebcamInventory(const QList<UsbCameraPicker::Device>& devices, bool known);
    struct Impl;
    std::unique_ptr<Impl> d;
};
