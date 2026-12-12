#include "ExternalDevicePage.h"

#include "ui_ExternalDevicePage.h"

ExternalDevicePage::ExternalDevicePage(QWidget* tab)
    : QObject(tab), ui(std::make_unique<Ui::ExternalDevicePage>())
{
    ui->setupUi(tab);
    connect(ui->leTransmitToMCU, &QLineEdit::returnPressed, this,
            [this]
            {
                emit textEntered(ui->leTransmitToMCU->text());
                ui->leTransmitToMCU->setText("");
            });
}

ExternalDevicePage::~ExternalDevicePage() = default;

void ExternalDevicePage::appendReceivedSample(const QString& text)
{
    if (text.isEmpty() || (m_lastSample.isValid() && m_lastSample.elapsed() < 500))
        return;
    m_lastSample.start();
    appendReceived(text);
}

void ExternalDevicePage::appendReceived(QString text)
{
    if (text.isEmpty())
        return;
    QString lastText = ui->teReceiveFromMCU->toPlainText();
    if (lastText.split('\n').count() > 50)
        lastText = "";

    if (text[text.length() - 1] != '\n')
        text += '\n';

    ui->teReceiveFromMCU->setText(lastText + text);
    ui->teReceiveFromMCU->moveCursor(QTextCursor::End);
}
