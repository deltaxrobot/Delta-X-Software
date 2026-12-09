#include "RobotPage.h"

#include "ui_RobotPage.h"

#include <QLineEdit>

RobotPage::RobotPage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::RobotPage>())
{
    ui->setupUi(tab);
}

RobotPage::~RobotPage() = default;

void RobotPage::showMotion(const RobotPara& robot)
{
    const QList<QLineEdit*> quiet{ui->leX, ui->leY, ui->leZ, ui->leW, ui->leU, ui->leV,
                                  ui->leVelocity, ui->leAccel, ui->leStartSpeed, ui->leEndSpeed};
    for (auto* field : quiet)
        field->blockSignals(true);
    const QList<QPair<QLineEdit*, float>> fields{
        {ui->leX, robot.X},          {ui->leY, robot.Y},         {ui->leZ, robot.Z},
        {ui->leW, robot.W},          {ui->leU, robot.U},         {ui->leV, robot.V},
        {ui->leVelocity, robot.F},   {ui->leAccel, robot.A},     {ui->leJerk, robot.J},
        {ui->leStartSpeed, robot.S}, {ui->leEndSpeed, robot.E}};
    for (const auto& [field, value] : fields)
        if (!field->hasFocus())
            field->setText(QString::number(value));
    for (auto* field : quiet)
        field->blockSignals(false);
}
