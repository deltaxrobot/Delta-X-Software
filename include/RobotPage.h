#pragma once

#include "Parameter.h"

#include <QObject>
#include <memory>

namespace Ui
{
class RobotPage;
}

// The Robot device page: connection, jogging, position, end effector and
// setup controls. It sets its form up on the tab RobotWindow gives it, so the
// widgets keep their names and place. The page sends nothing itself:
// RobotWindow turns its controls into commands for DeviceCommandBroker.
class RobotPage : public QObject
{
    Q_OBJECT
  public:
    explicit RobotPage(QWidget* tab);
    ~RobotPage() override;

    // Shows the robot's position and motion parameters in their fields. A
    // field the operator is typing in keeps its text. The fields send nothing
    // while they are written.
    void showMotion(const RobotPara& robot);

    const std::unique_ptr<Ui::RobotPage> ui;
};
