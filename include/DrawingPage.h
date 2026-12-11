#pragma once

#include <QString>
#include <QWidget>
#include <functional>

class DrawingExporter;
class DrawingWidget;
class QTextEdit;

// The Drawing workspace. It creates the drawing controls, lets
// DrawingExporter lay them out and connects the canvas tools. The object
// names are kept: saved drawing parameters and the automation API use them.
class DrawingPage : public QWidget
{
    Q_OBJECT
  public:
    // robotPoint returns the current robot position as "X, Y, Z"; the A, B
    // and C buttons copy it into the drawing plane points.
    DrawingPage(DrawingExporter* exporter, QTextEdit* editor, std::function<QString()> robotPoint,
                QWidget* parent = nullptr);

    DrawingWidget* canvas() const
    {
        return m_canvas;
    }

  private:
    DrawingWidget* m_canvas = nullptr;
};
