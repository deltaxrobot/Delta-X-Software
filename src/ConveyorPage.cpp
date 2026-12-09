#include "ConveyorPage.h"

#include "ui_ConveyorPage.h"

#include <QtMath>

ConveyorPage::ConveyorPage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::ConveyorPage>())
{
    ui->setupUi(tab);
    const QList<QPair<QPushButton*, QLineEdit*>> customCommands{
        {ui->pbStartCustomConveyor1, ui->pbStartCustomConveyor1Command},
        {ui->pbStartCustomConveyor2, ui->pbStartCustomConveyor2Command},
        {ui->pbStartCustomConveyor3, ui->pbStartCustomConveyor3Command},
        {ui->pbStopCustomConveyor1, ui->pbStopCustomConveyor1Command},
        {ui->pbStopCustomConveyor2, ui->pbStopCustomConveyor2Command},
        {ui->pbStopCustomConveyor3, ui->pbStopCustomConveyor3Command}};
    for (const auto& [button, field] : customCommands) {
        const auto request = [this, field = field] { emit customCommandRequested(field->text()); };
        connect(button, &QPushButton::clicked, this, request);
        connect(field, &QLineEdit::returnPressed, this, request);
    }
}

ConveyorPage::~ConveyorPage() = default;

bool ConveyorPage::setJogSpeed(int direction)
{
    bool valid = false;
    double speed = ui->leConveyorXSpeed->text().toDouble(&valid);
    if (!valid || !qIsFinite(speed))
        return false;
    if (speed == 0)
        speed = 50;
    ui->leConveyorXSpeed->setText(QString::number(direction < 0 ? -qAbs(speed) : qAbs(speed)));
    return true;
}
