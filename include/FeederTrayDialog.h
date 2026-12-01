#pragma once
#include "AutomationRecipe.h"
#include <QDialog>
#include <memory>
class RobotWindow;
class FeederTrayDialog final : public QDialog
{
    Q_OBJECT
  public:
    explicit FeederTrayDialog(RobotWindow* cell);
    ~FeederTrayDialog() override;
    Automation::Recipe recipe() const;
    void resumeSetup();
    void showRunStep();
    bool calibrateSimulation(QString* error = nullptr);
    bool createProgram(QString* error = nullptr);
    bool runProgram(QString* error = nullptr);
    bool resetSimulation(bool confirmRecovery = false, QString* error = nullptr);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
