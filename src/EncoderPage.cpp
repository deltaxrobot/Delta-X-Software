#include "EncoderPage.h"

#include "ui_EncoderPage.h"

#include <QtMath>

EncoderPage::EncoderPage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::EncoderPage>())
{
    ui->setupUi(tab);
}

EncoderPage::~EncoderPage() = default;

void EncoderPage::showTypeControls()
{
    const QString type = ui->cbEncoderType->currentText();
    const bool standalone = type == "X Encoder";
    const bool virtualEncoder = type == "Virtual Encoder";
    ui->pbConnectEncoder->setVisible(standalone);
    ui->pbSetEncoderVelocity->setVisible(virtualEncoder);
    ui->cbLinkToConveyorX->setVisible(standalone || virtualEncoder);
    ui->cbConveyorLinkToEncoder->setVisible(!type.isEmpty());
}

QString EncoderPage::linkedConveyor() const
{
    if (ui->cbEncoderType->currentText() != "X Encoder" || !ui->cbLinkToConveyorX->isChecked())
        return {};
    return ui->cbConveyorLinkToEncoder->currentText();
}

void EncoderPage::showMeasuredVelocity(float position)
{
    if (!m_velocityClock.isValid()) {
        m_lastPosition = position;
        m_velocityClock.start();
        return;
    }
    const qint64 elapsed = m_velocityClock.restart();
    if (elapsed <= 0)
        return;
    const float velocity = (position - m_lastPosition) * 1000.0f / elapsed;
    m_lastPosition = position;
    if (qIsFinite(velocity))
        ui->leEncoderVelocity->setText(QString::number(velocity, 'f', 3));
}
