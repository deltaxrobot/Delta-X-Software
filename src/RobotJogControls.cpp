#include "RobotJogControls.h"
#include "ui_RobotWindow.h"

#include <QApplication>
#include <QAbstractSpinBox>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>
#include <array>
#include <algorithm>

namespace {
constexpr float holdStep = 1.0f;
constexpr int holdDelayMs = 300;

// One physical gesture owns all six directions until release or cancellation.
class JogGesture final : public QObject
{
public:
    JogGesture(Ui::RobotWindow& ui, RobotJogControls::Move step, RobotJogControls::Move hold)
        : QObject(ui.tRobot), stepMove(std::move(step)), holdMove(std::move(hold)),
          directions{{ui.tbStepXMinus, ui.tbStepXPlus, ui.tbStepYMinus,
                      ui.tbStepYPlus, ui.tbStepZMinus, ui.tbStepZPlus}}
    {
        for (auto* button : directions)
            button->setShortcut({}); // Handle real key press/release instead of Qt's animated shortcut click.
        threshold.setSingleShot(true);
        threshold.setTimerType(Qt::PreciseTimer);
        connect(&threshold, &QTimer::timeout, this, [this] {
            if (active) {
                holding = true;
                holdMove(axis, sign * holdStep);
            }
        });
        connect(ui.cbSelectedRobot, &QComboBox::currentIndexChanged, this, [this] { finish(false); });
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) finish(false);
        });
        connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget*) {
            if (active && key) finish(false);
        });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { finish(false); });
        qApp->installEventFilter(this);
    }

    bool busy() const { return active != nullptr; }

private:
    void start(int index, int keyCode)
    {
        if (active) return;
        active = directions[index];
        axis = QLatin1Char("XYZ"[index / 2]);
        sign = index % 2 ? 1.f : -1.f;
        key = keyCode;
        active->setDown(true);
        elapsed.start();
        threshold.start(holdDelayMs);
    }
    void finish(bool released)
    {
        if (!active) return;
        threshold.stop();
        active->setDown(false);
        active.clear();
        const bool wasHolding = holding;
        holding = false;
        if (wasHolding) holdMove(axis, 0.f);
        else if (released && elapsed.elapsed() < holdDelayMs) stepMove(axis, sign);
    }
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        const auto type = event->type();
        if (active && ((obj == active && (type == QEvent::Hide || type == QEvent::FocusOut || (!key && type == QEvent::Leave) ||
                        type == QEvent::UngrabMouse || (type == QEvent::EnabledChange && !active->isEnabled()))) ||
                       (obj == active->window() && type == QEvent::WindowDeactivate)))
            finish(false);

        if (type == QEvent::KeyRelease && active && key) {
            auto* k = static_cast<QKeyEvent*>(event);
            if (k->key() == key) {
                if (!k->isAutoRepeat()) finish(true);
                return true;
            }
        }
        // The window sees every release before the button does; only a release
        // delivered to another widget ends the gesture without a step.
        if (type == QEvent::MouseButtonRelease && active && !key && obj != active &&
            obj->isWidgetType() && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton)
            finish(false);
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick &&
            type != QEvent::MouseMove && type != QEvent::MouseButtonRelease &&
            type != QEvent::ShortcutOverride && type != QEvent::KeyPress) return false;
        if (type == QEvent::ShortcutOverride || type == QEvent::KeyPress) {
            auto* target = qobject_cast<QWidget*>(obj);
            if (!target || !directions.front()->isVisible() || target->window() != directions.front()->window())
                return false;
            // Shortcuts belong to the visible manual controls. Leave the editor and inputs their keys.
            auto* focus = QApplication::focusWidget();
            if (!static_cast<QWidget*>(parent())->isAncestorOf(focus) || qobject_cast<QLineEdit*>(focus)
                || qobject_cast<QComboBox*>(focus) || qobject_cast<QAbstractSpinBox*>(focus)) return false;
            auto* k = static_cast<QKeyEvent*>(event);
            static const std::array<int, 6> arrows{{Qt::Key_Left, Qt::Key_Right, Qt::Key_Down,
                                                    Qt::Key_Up, Qt::Key_PageDown, Qt::Key_PageUp}};
            static const std::array<int, 6> letters{{Qt::Key_A, Qt::Key_D, Qt::Key_S,
                                                     Qt::Key_W, Qt::Key_F, Qt::Key_R}};
            int index = -1;
            if (k->key() == Qt::Key_Space && !k->modifiers()) {
                auto it = std::find(directions.begin(), directions.end(), target);
                if (it != directions.end()) index = int(it - directions.begin());
            } else if (!k->modifiers() || k->modifiers() == Qt::ShiftModifier) {
                const auto& keys = k->modifiers() ? letters : arrows;
                auto it = std::find(keys.begin(), keys.end(), k->key());
                if (it != keys.end()) index = int(it - keys.begin());
            }
            if (index < 0 || !directions[index]->isEnabled()) return false;
            event->accept();
            if (type == QEvent::KeyPress && !k->isAutoRepeat()) start(index, k->key());
            return true;
        }
        const auto it = std::find(directions.begin(), directions.end(), obj);
        if (it == directions.end()) return false;
        const int index = int(it - directions.begin());
        auto* button = *it;
        if (!button->isEnabled()) return false;
        if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) {
            if (static_cast<QMouseEvent*>(event)->button() != Qt::LeftButton) return false;
            start(index, 0);
            return true;
        }
        if (type == QEvent::MouseMove && active == button && !key) {
            if (!button->rect().contains(static_cast<QMouseEvent*>(event)->position().toPoint())) finish(false);
            return true;
        }
        if (type == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            if (active == button && !key)
                finish(button->rect().contains(static_cast<QMouseEvent*>(event)->position().toPoint()));
            return true;
        }
        return false;
    }
    RobotJogControls::Move stepMove, holdMove;
    std::array<QToolButton*, 6> directions;
    QPointer<QToolButton> active;
    QTimer threshold;
    QElapsedTimer elapsed;
    QChar axis;
    float sign = 0;
    int key = 0;
    bool holding = false;
};

struct Preset { QRadioButton* button; float step; };

std::array<Preset, 7> presets(const Ui::RobotWindow& ui)
{
    return {{{ui.rb01, 0.1f}, {ui.rb05, 0.5f}, {ui.rb10, 1.0f}, {ui.rb50, 5.0f},
             {ui.rb100, 10.0f}, {ui.rb500, 50.0f}, {ui.rb1000, 100.0f}}};
}
}

bool RobotJogControls::isPreset(const Ui::RobotWindow& ui, const QAbstractButton* button)
{
    for (auto preset : presets(ui))
        if (preset.button == button) return true;
    return false;
}

void RobotJogControls::displayStep(Ui::RobotWindow& ui, float step)
{
    for (auto preset : presets(ui)) {
        if (preset.step == step) {
            const QSignalBlocker blocker(preset.button);
            preset.button->setChecked(true);
            return;
        }
    }
    // The external control can set a custom step with no matching preset.
    for (auto preset : presets(ui)) {
        if (!preset.button->isChecked()) continue;
        const QSignalBlocker blocker(preset.button);
        const bool exclusive = preset.button->autoExclusive();
        preset.button->setAutoExclusive(false);
        preset.button->setChecked(false);
        preset.button->setAutoExclusive(exclusive);
    }
}

void RobotJogControls::bind(Ui::RobotWindow& ui, std::function<float()> readStep,
                            std::function<void(float)> writeStep, Move stepMove, Move holdMove)
{
    for (auto preset : presets(ui)) {
        QObject::connect(preset.button, &QAbstractButton::toggled, ui.tRobot,
                         [writeStep, preset](bool checked) { if (checked) writeStep(preset.step); });
    }
    struct Axis { char name; QToolButton* minus; QToolButton* plus; };
    const Axis stepAxes[] = {
        {'X', ui.tbStepXMinus, ui.tbStepXPlus}, {'Y', ui.tbStepYMinus, ui.tbStepYPlus},
        {'Z', ui.tbStepZMinus, ui.tbStepZPlus}, {'W', ui.pbSubRoll, ui.pbPlusRoll},
        {'U', ui.pbSubYaw, ui.pbPlusYaw}, {'V', ui.pbSubPitch, ui.pbPlusPitch},
    };
    const auto step = [&ui, readStep, stepMove](QChar axis, float sign) {
        const float distance = readStep();
        displayStep(ui, distance);
        stepMove(axis, sign * distance);
    };
    auto* gesture = new JogGesture(ui, step, std::move(holdMove));
    // Native shortcuts, accessibility actions and programmatic clicks are discrete steps.
    for (const auto& axis : stepAxes) {
        const QChar name = QLatin1Char(axis.name);
        QObject::connect(axis.minus, &QAbstractButton::clicked, ui.tRobot, [gesture, step, name] { if (!gesture->busy()) step(name, -1.f); });
        QObject::connect(axis.plus, &QAbstractButton::clicked, ui.tRobot, [gesture, step, name] { if (!gesture->busy()) step(name, 1.f); });
    }
}
