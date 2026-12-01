#pragma once
#include "AutomationRecipe.h"
#include <QWidget>
#include <QImage>
#include <functional>
#include <memory>
class AutomationCalibrationPanel final : public QWidget
{
  public:
    using Read = std::function<Automation::Recipe()>;
    using Write = std::function<bool(Automation::Recipe, const QJsonObject&, QString*)>;
    AutomationCalibrationPanel(Read, Write, std::function<QJsonObject()> capture,
                               QWidget* parent = nullptr);
    ~AutomationCalibrationPanel() override;
    void refresh();
    void selectFirstPending();
    void setCameraFrameProvider(std::function<QImage(const QString&)> provider);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
