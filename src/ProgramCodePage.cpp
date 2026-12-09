#include "ProgramCodePage.h"

#include "ui_ProgramCodePage.h"

#include <QFileSystemModel>

ProgramCodePage::ProgramCodePage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::ProgramCodePage>())
{
    ui->setupUi(tab);
}

ProgramCodePage::~ProgramCodePage() = default;

QFileSystemModel* ProgramCodePage::explorerModel() const
{
    return qobject_cast<QFileSystemModel*>(ui->tvGcodeExplorer->model());
}

void ProgramCodePage::showFolder(const QString& path)
{
    auto* model = explorerModel();
    if (!model)
        return;
    ui->leGcodeExplorer->setText(path);
    ui->tvGcodeExplorer->setRootIndex(model->index(path));
}

void ProgramCodePage::showParentFolder()
{
    auto* model = explorerModel();
    if (!model)
        return;
    const QModelIndex parent = ui->tvGcodeExplorer->rootIndex().parent();
    if (!parent.isValid())
        return;
    ui->leGcodeExplorer->setText(model->filePath(parent));
    ui->tvGcodeExplorer->setRootIndex(parent);
}

void ProgramCodePage::refreshFolder()
{
    if (auto* model = explorerModel())
        ui->tvGcodeExplorer->setRootIndex(model->index(ui->leGcodeExplorer->text()));
}

void ProgramCodePage::appendTerminalText(const QString& text)
{
    if (ui->teDebug->document()->blockCount() > 200)
        ui->teDebug->setText(QString());
    ui->teDebug->moveCursor(QTextCursor::End);
    ui->teDebug->insertPlainText(text);
    ui->teDebug->moveCursor(QTextCursor::End);
}
