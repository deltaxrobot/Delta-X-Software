#pragma once

#include <QChar>
#include <functional>

class QAbstractButton;
class QWidget;
namespace Ui { class RobotPage; }

namespace RobotJogControls {
// Wire the form to host callbacks without depending on a device connection.
using Move = std::function<void(QChar axis, float signedDistance)>;
void bind(Ui::RobotPage& ui, QWidget* tab, std::function<float()> readStep,
          std::function<void(float)> writeStep, Move stepMove, Move holdMove);
void displayStep(Ui::RobotPage& ui, float step);
bool isPreset(const Ui::RobotPage& ui, const QAbstractButton* button);
}
