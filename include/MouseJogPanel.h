#pragma once

#include <QTimer>
#include <QWidget>

class DeviceCommandBroker;
class MouseJogController;
class RelativeMouseCapture;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

class MouseJogPanel final : public QWidget
{
public:
    explicit MouseJogPanel(DeviceCommandBroker* broker, QWidget* parent = nullptr,
                           RelativeMouseCapture* capture = nullptr);
    ~MouseJogPanel() override;
    void setRobot(const QString& device, bool available, const QString& hint = {});
    void stop();

protected:
    bool eventFilter(QObject* object, QEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    enum class State { Idle, Preparing, Following, Stopping };
    void start();
    void finish();
    void updatePad();
    void flush();
    void clearInput();

    DeviceCommandBroker* m_broker;
    MouseJogController* m_session = nullptr;
    RelativeMouseCapture* m_capture;
    QPushButton* m_pad;
    QLabel* m_status;
    QCheckBox* m_wheel;
    QCheckBox* m_raw;
    QComboBox* m_gain;
    QDoubleSpinBox* m_speed;
    QDoubleSpinBox* m_zStep;
    QTimer m_flush, m_rawWatch;
    QPointF m_last, m_delta;
    double m_scroll = 0;
    QString m_device, m_hint, m_error;
    State m_state = State::Idle;
    bool m_available = false;
    bool m_rawSeen = false;
};
