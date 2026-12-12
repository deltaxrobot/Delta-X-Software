#include "ProgramCodePage.h"

#include "ui_ProgramCodePage.h"

#include <QDir>
#include <QFile>
#include <QFileSystemModel>

ProgramCodePage::ProgramCodePage(QWidget* tab) : QObject(tab), ui(std::make_unique<Ui::ProgramCodePage>())
{
    ui->setupUi(tab);
    ui->teDebug->document()->setMaximumBlockCount(201);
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

bool ProgramCodePage::createProgramFile(const QString& name, QString& error)
{
    error.clear();
    const QString fileName = name.trimmed();
    if (fileName.isEmpty() || fileName == "." || fileName == ".." || fileName.contains('/') ||
        fileName.contains('\\') || fileName.contains(':') || fileName.contains(QChar::Null))
    {
        error = tr("Enter a file name without a path.");
        return false;
    }

    QString folder = ui->leGcodeExplorer->text();
    if (auto* model = explorerModel())
    {
        const auto index = ui->tvGcodeExplorer->currentIndex();
        if (index.isValid() && index.parent() == ui->tvGcodeExplorer->rootIndex())
        {
            const QFileInfo selected = model->fileInfo(index);
            folder = selected.isDir() ? selected.absoluteFilePath() : selected.absolutePath();
        }
    }
    if (folder.isEmpty() || !QFileInfo(folder).isDir())
    {
        error = tr("Choose an existing folder.");
        return false;
    }

    QFile file(QDir(folder).filePath(fileName));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Text))
    {
        error = file.exists() ? tr("%1 already exists. Choose another name.").arg(fileName)
                              : tr("Cannot create %1. %2").arg(fileName, file.errorString());
        return false;
    }
    const QByteArray initialProgram("G28\n");
    if (file.write(initialProgram) != initialProgram.size() || !file.flush())
    {
        error = tr("Cannot write %1. %2").arg(fileName, file.errorString());
        file.remove();
        return false;
    }
    return true;
}

void ProgramCodePage::appendTerminalText(const QString& text)
{
    constexpr qsizetype characterLimit = 64 * 1024;
    const auto* document = ui->teDebug->document();
    if (document->blockCount() > 200 || document->characterCount() - 1 + text.size() > characterLimit)
        ui->teDebug->clear();
    auto tail = QStringView(text).right(qMin(text.size(), characterLimit));
    if (!tail.isEmpty() && tail.front().isLowSurrogate())
        tail = tail.sliced(1);
    ui->teDebug->moveCursor(QTextCursor::End);
    ui->teDebug->insertPlainText(tail.toString());
    ui->teDebug->moveCursor(QTextCursor::End);
}
