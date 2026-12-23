#pragma once

#include <QObject>
#include <memory>

namespace VisionWorkflow { struct State; }

class Object;
class QRectF;

namespace Ui
{
class VisionPage;
}

// Settings of the circle detector, read from the Vision page.
struct CircleDetectionParameters
{
    int edgeThreshold = 100;
    int centerThreshold = 30;
    int minRadius = 10;
    int maxRadius = 60;
};

// The Vision page form: image source, detector settings, image viewer,
// calibration, tracking and object list. It sets its form up on the tab
// RobotWindow gives it, so the widgets keep their names and place.
// RobotWindowDetectorWorkspace rearranges these widgets into the step
// workspace at run time. Most of the page logic still lives in RobotWindow.
class VisionPage : public QObject
{
    Q_OBJECT
  public:
    explicit VisionPage(QWidget* tab);
    ~VisionPage() override;

    // Reads the circle detector fields. A field that is empty or out of range
    // falls back to the default, and the largest radius is kept above the
    // smallest one.
    CircleDetectionParameters circleParameters() const;

    // Shows the size of a rectangle drawn on the image and returns the size
    // filter it gives: the drawn length and width times the minimum and
    // maximum factors of the page.
    Object objectFilterFromImageRect(const QRectF& rect);

    // Shows the image size and the zoom of the image viewer.
    void showImageInfo();

    void triggerToolbarAction(const VisionWorkflow::State& state);

    const std::unique_ptr<Ui::VisionPage> ui;

  signals:
    void selectSourceRequested();
    void setupStepRequested(int step, const QString& reason);
    void trackingRequested(bool start);
};
