#pragma once

class QTabWidget;
class QWidget;
namespace Ui { class RobotPage; }

// Presentation only: reuses the existing controls and their command bindings.
// Safe to exercise with a generated form and no device/controller objects.
namespace RobotPanelLayout {
// tab is the widget the form was set up on; devices is the tab widget that
// holds it, sized to its current page.
void setup(Ui::RobotPage& ui, QWidget* tab, QTabWidget* devices);
}
