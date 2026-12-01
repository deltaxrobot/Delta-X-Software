#pragma once
#include "MultiCameraVision.h"
#include <QWidget>
#include <memory>
class CameraSetupPanel final : public QWidget
{
    Q_OBJECT
  public:
    explicit CameraSetupPanel(QWidget* parent = nullptr);
    ~CameraSetupPanel() override;
    void setCameras(const QVector<MultiVision::Config>& configs, const QString& selectedId);
    void setFrame(const MultiVision::Result& result);
    void setState(const QString& id, const QString& state, bool running);
    void showIssue(const QString& message);
    void configCommitted(const MultiVision::Config& config);
    void setStartOnStartup(const QString& id, bool enabled);
    void enableRobotPositionRead();
    void completeRobotPositionRead(quint64 request, const QString& robot, QPointF xy,
                                   const QString& error = {});
  signals:
    void cameraSelected(const QString& id);
    void applyRequested(const MultiVision::Config& config);
    void runRequested(const QString& id);
    void backRequested();
    void legacyRequested();
    void robotPositionRequested(quint64 request, const QString& target);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
