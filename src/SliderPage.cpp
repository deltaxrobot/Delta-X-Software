#include "SliderPage.h"

#include "ui_SliderPage.h"

SliderPage::SliderPage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::SliderPage>())
{
    ui->setupUi(tab);
    connect(ui->leSlidingSpeed, &QLineEdit::returnPressed, this,
            [this] { emit speedEntered(ui->leSlidingSpeed->text()); });
    connect(ui->leSlidingPosition, &QLineEdit::returnPressed, this,
            [this] { emit positionEntered(ui->leSlidingPosition->text()); });
}

SliderPage::~SliderPage() = default;
