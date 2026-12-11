#pragma once

#include <QObject>
#include <memory>

namespace Ui
{
class GeometryPage;
}

// The Geometry page form: points, vectors, transforms, cloud-point mapping
// and the tracking manager that the Vision page shows at run time. It sets
// its form up on the tab RobotWindow gives it, so the widgets keep their
// names and place. The page logic still lives in RobotWindow and
// PointToolController.
class GeometryPage : public QObject
{
    Q_OBJECT
  public:
    explicit GeometryPage(QWidget* tab);
    ~GeometryPage() override;

    const std::unique_ptr<Ui::GeometryPage> ui;
};
