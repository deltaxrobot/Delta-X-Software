#pragma once

#include <QObject>
#include <memory>

namespace Ui
{
class SliderPage;
}

// The Slider device page. It sets its form up on the tab RobotWindow gives
// it, so the widgets keep their place, and reports the fields the operator
// confirms. RobotWindow turns them into slider commands.
class SliderPage : public QObject
{
    Q_OBJECT
  public:
    explicit SliderPage(QWidget* tab);
    ~SliderPage() override;

    const std::unique_ptr<Ui::SliderPage> ui;

  signals:
    // Return was pressed in the speed or the position field.
    void speedEntered(const QString& text);
    void positionEntered(const QString& text);
};
