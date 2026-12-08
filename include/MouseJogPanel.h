#pragma once

#include "MouseReach.h"
#include "MouseWorkspaceMap.h"
#include <QPointF>
#include <QVector3D>
#include <QWidget>
#include <functional>
#include <optional>

class DeviceCommandBroker;
class MouseJogController;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QToolButton;

// Mouse control on a top-view map of the reach.
// Follow: hold the left button and the robot follows the pointer; release to stop.
// Place: set a target (snapped to taught points or a grid), then Go.
class MouseJogPanel final : public QWidget
{
public:
    enum class Mode { Follow, Place };

    explicit MouseJogPanel(DeviceCommandBroker* broker, QWidget* parent = nullptr);
    ~MouseJogPanel() override;
    void setRobot(const QString& device, bool available, const QString& hint = {});
    void setRobotModel(const QString& model);
    // Taught points to draw and snap to, in G-code coordinates. Read when the panel is shown.
    void setPointSource(std::function<QVector<MousePoint>()> source);
    void setMode(Mode mode);
    Mode mode() const { return m_mode; }
    std::optional<QVector3D> placeTarget() const;
    // Starts the move to the Place target. Returns false when there is nothing to go to.
    bool go();
    void stop();

protected:
    bool eventFilter(QObject* object, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    enum class State { Idle, Preparing, Following, Moving, Stopping };
    enum class Action { Map, Z, Go };
    MouseReach reach() const;
    void press(QPointF millimetres);
    void drag(QPointF millimetres);
    void release();
    void wheel(double notches);
    void zPress(double z);
    void zDrag(double z);
    void doubleClick(QPointF millimetres);
    void begin(Action action);
    void place(QPointF millimetres);
    void setPlaceZ(double z);
    void launch();
    void aim();
    void finish();
    void refresh();
    void refreshPoints();
    void requestPosition();
    void probeReply(const QString& reply);
    void probeDone();
    void loadSettings();
    void saveSettings();

    DeviceCommandBroker* m_broker;
    MouseJogController* m_session = nullptr;
    MouseWorkspaceMap* m_map;
    QLabel* m_position;
    QLabel* m_reachLabel;
    QLabel* m_status;
    QToolButton* m_followButton;
    QToolButton* m_placeButton;
    QLabel* m_targetLabel;
    QPushButton* m_goButton;
    QDoubleSpinBox* m_speed;
    QCheckBox* m_wheel;
    QToolButton* m_settingsButton;
    QWidget* m_settings;
    QDoubleSpinBox* m_floor;
    QDoubleSpinBox* m_zStep;
    QDoubleSpinBox* m_grid;
    QComboBox* m_rotation;
    QWidget* m_customReach;
    QDoubleSpinBox* m_radius;
    QDoubleSpinBox* m_zMin;
    QDoubleSpinBox* m_zMax;

    std::function<QVector<MousePoint>()> m_pointSource;
    QVector<MousePoint> m_points;
    std::optional<QVector3D> m_known;
    std::optional<QVector3D> m_place;
    QString m_placeName;
    QVector3D m_offset;
    QVector3D m_anchor;
    QPointF m_pointer;
    double m_zDelta = 0;
    double m_zAim = 0;
    quint64 m_probe = 0;
    bool m_probeRaw = false;
    bool m_clamped = false;
    QString m_device, m_model, m_hint, m_error;
    Mode m_mode = Mode::Follow;
    State m_state = State::Idle;
    Action m_action = Action::Map;
    bool m_available = false;
    bool m_loading = false;
};
