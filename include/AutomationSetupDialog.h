#pragma once
#include "AutomationRecipe.h"
#include <QDialog>
#include <QImage>
#include <QJsonArray>
#include <functional>
#include <memory>

class AutomationSetupDialog final : public QDialog
{
    Q_OBJECT
  public:
    // Camera entries: id, name, target, mapped, tracking, algorithms[], inspection; no device
    // access.
    explicit AutomationSetupDialog(const QString& project, const QJsonArray& cameras,
                                   const QStringList& variables, QWidget* parent = nullptr);
    ~AutomationSetupDialog() override;
    Automation::Recipe recipe() const;
    Automation::Build result() const;
    void openConveyorPick();
    void setRecipe(const Automation::Recipe& recipe);
    void setCalibrationServices(std::function<QJsonObject()> context,
                                std::function<QJsonObject()> measurements,
                                std::function<bool(const QJsonObject&, QString*)> applyHardware,
                                std::function<QImage(const QString&)> cameraFrame = {});

signals:
    void composeRequested(Automation::Recipe recipe);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
