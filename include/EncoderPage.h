#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <memory>

namespace Ui
{
class EncoderPage;
}

// The Encoder device page: connection, encoder type, position readout and
// calibration. It sets its form up on the tab RobotWindow gives it, so the
// widgets keep their names and place. The page only shows things; every
// command goes through RobotWindow and DeviceCommandBroker.
class EncoderPage : public QObject
{
    Q_OBJECT
  public:
    explicit EncoderPage(QWidget* tab);
    ~EncoderPage() override;

    // Shows the controls that fit the selected encoder type: Connect only for
    // an X Encoder, the velocity button only for a virtual encoder, and the
    // conveyor link for both of those.
    void showTypeControls();

    // The conveyor whose connection an X Encoder linked to an X Conveyor
    // uses, or empty. The two share one controller board, so Connect on this
    // page opens that conveyor's connection, which carries both command sets.
    QString linkedConveyor() const;

    // Shows the velocity measured from this position and the one before it,
    // in units per second. The first position only starts the measurement.
    void showMeasuredVelocity(float position);

    const std::unique_ptr<Ui::EncoderPage> ui;

  private:
    QElapsedTimer m_velocityClock;
    float m_lastPosition = 0;
};
