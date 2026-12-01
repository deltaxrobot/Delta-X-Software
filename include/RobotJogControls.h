#pragma once

#include <QChar>
#include <functional>

class QAbstractButton;
namespace Ui { class RobotWindow; }

namespace RobotJogControls {
// Wire the form to host callbacks without depending on a device connection.
using Move = std::function<void(QChar axis, float signedDistance)>;
void bind(Ui::RobotWindow& ui, std::function<float()> readStep,
          std::function<void(float)> writeStep, Move stepMove, Move holdMove);
void displayStep(Ui::RobotWindow& ui, float step);
bool isPreset(const Ui::RobotWindow& ui, const QAbstractButton* button);
}
