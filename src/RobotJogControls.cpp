#include "RobotJogControls.h"
#include "ui_RobotWindow.h"

#include <QSignalBlocker>
#include <array>

namespace {
constexpr float holdStep = 1.0f;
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
            // Rendering the temporary hold preset must not change the normal step.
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
        // Clicking the temporarily selected 1 mm radio is an explicit choice.
        QObject::connect(preset.button, &QAbstractButton::clicked, ui.tRobot,
                         [writeStep, preset](bool checked) { if (checked) writeStep(preset.step); });
    }
    struct Axis { char name; QToolButton* minus; QToolButton* plus; };
    const Axis stepAxes[] = {
        {'X', ui.tbStepXMinus, ui.tbStepXPlus}, {'Y', ui.tbStepYMinus, ui.tbStepYPlus},
        {'Z', ui.tbStepZMinus, ui.tbStepZPlus}, {'W', ui.pbSubRoll, ui.pbPlusRoll},
        {'U', ui.pbSubYaw, ui.pbPlusYaw}, {'V', ui.pbSubPitch, ui.pbPlusPitch},
    };
    for (const auto& axis : stepAxes) {
        const auto step = [&ui, readStep, stepMove, name = QLatin1Char(axis.name)](float sign) {
            const float distance = readStep();
            displayStep(ui, distance);
            stepMove(name, sign * distance);
        };
        QObject::connect(axis.minus, &QAbstractButton::clicked, ui.tRobot, [step] { step(-1.0f); });
        QObject::connect(axis.plus, &QAbstractButton::clicked, ui.tRobot, [step] { step(1.0f); });
    }
    const Axis holdAxes[] = {
        {'X', ui.tbHoldXMinus, ui.tbHoldXPlus}, {'Y', ui.tbHoldYMinus, ui.tbHoldYPlus},
        {'Z', ui.tbHoldZMinus, ui.tbHoldZPlus},
    };
    for (const auto& axis : holdAxes) {
        const QLatin1Char name(axis.name);
        const auto start = [&ui, holdMove, name](float sign) {
            displayStep(ui, holdStep);
            holdMove(name, sign * holdStep);
        };
        QObject::connect(axis.minus, &QAbstractButton::pressed, ui.tRobot, [start] { start(-1.0f); });
        QObject::connect(axis.plus, &QAbstractButton::pressed, ui.tRobot, [start] { start(1.0f); });
        for (auto* button : {axis.minus, axis.plus})
            QObject::connect(button, &QAbstractButton::released, ui.tRobot,
                             [holdMove, name] { holdMove(name, 0.0f); });
    }
}
