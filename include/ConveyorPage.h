#pragma once

#include <QObject>
#include <memory>

namespace Ui
{
class ConveyorPage;
}

// The Conveyor device page: connection, conveyor type, mode, speed and
// position controls. It sets its form up on the tab RobotWindow gives it, so
// the widgets keep their names and place. The page sends nothing itself:
// RobotWindow turns its requests into commands for DeviceCommandBroker.
class ConveyorPage : public QObject
{
    Q_OBJECT
  public:
    explicit ConveyorPage(QWidget* tab);
    ~ConveyorPage() override;

    // Prepares the speed field for a jog. A speed of 0 becomes 50, and the
    // sign follows the direction: forward when positive, backward when
    // negative. Returns false, and leaves the field alone, when the field does
    // not hold a finite number.
    bool setJogSpeed(int direction);

    // Names the modes the conveyor type offers, a ConveyorProtocol::Profile.
    // The local mode is the Desktop Conveyor's speed knob, but on the X
    // Conveyor (M310 3) its input pins and the encoder buttons drive the belt.
    // The Desktop Conveyor has no Output Control.
    void showModesOf(int profile);

    const std::unique_ptr<Ui::ConveyorPage> ui;

  signals:
    // A custom start or stop command was asked for: its button was clicked or
    // Return was pressed in its field. Carries the text of that field.
    void customCommandRequested(const QString& command);
};
