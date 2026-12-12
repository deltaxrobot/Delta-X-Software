#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <memory>

namespace Ui
{
class ExternalDevicePage;
}

// The External device page: a serial or socket terminal for a controller
// such as an MCU. It sets its form up on the tab RobotWindow gives it, so
// the widgets keep their place.
class ExternalDevicePage : public QObject
{
    Q_OBJECT
  public:
    explicit ExternalDevicePage(QWidget* tab);
    ~ExternalDevicePage() override;

    const std::unique_ptr<Ui::ExternalDevicePage> ui;
    void appendReceivedSample(const QString& text);

  public slots:
    // Adds text received from the device. The view is cleared once it holds
    // more than 50 lines.
    void appendReceived(QString text);

  signals:
    // Return was pressed in the transmit field. The field is cleared after
    // the signal has been handled.
    void textEntered(const QString& text);

  private:
    QElapsedTimer m_lastSample;
};
