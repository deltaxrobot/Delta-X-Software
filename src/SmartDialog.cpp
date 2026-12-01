#include "SmartDialog.h"

SmartDialog::SmartDialog(QWidget *parent) : QWidget(parent)
{

}

void SmartDialog::SetType(int typeId)
{
    dialogType = typeId;
}

bool SmartDialog::PopUp(QString title, QString msg)
{
    return QMessageBox::question(this, title, msg, QMessageBox::No | QMessageBox::Yes,
                                 QMessageBox::Yes) == QMessageBox::Yes;
}
