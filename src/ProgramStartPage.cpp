#include "ProgramStartPage.h"
#include "UiTheme.h"
#include "VariableManager.h"
#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

ProgramStartPage::ProgramStartPage(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("programStartPage"));
    auto* layout = new QVBoxLayout(this);
    layout->addStretch();
    auto* title = new QLabel(tr("Program"), this);
    auto font = title->font();
    font.setBold(true);
    font.setPointSizeF(qMax(14.0, font.pointSizeF() + 3));
    title->setFont(font);
    layout->addWidget(title, 0, Qt::AlignHCenter);
    auto* actions = new QHBoxLayout;
    actions->addStretch();
    auto* blank = new QPushButton(tr("New program"), this);
    blank->setObjectName(QStringLiteral("programStartNew"));
    UiTheme::setControlRole(blank, QStringLiteral("primary"));
    actions->addWidget(blank);
    auto* open = new QPushButton(tr("Open program"), this);
    actions->addWidget(open);
    auto* example = new QPushButton(tr("Try an example"), this);
    example->setToolTip(tr("Open a software-only example in the editor"));
    actions->addStretch();
    layout->addLayout(actions);
    UiTheme::setControlRole(example, QStringLiteral("quiet"));
    layout->addWidget(example, 0, Qt::AlignHCenter);
    layout->addStretch();
    connect(open, &QPushButton::clicked, this, &ProgramStartPage::openRequested);
    connect(example, &QPushButton::clicked, this, &ProgramStartPage::exampleRequested);
    connect(blank, &QPushButton::clicked, this, &ProgramStartPage::blankRequested);
}

static QString fileKey(int worker)
{
    return QStringLiteral("Program.Workers.%1.Path").arg(worker);
}

QMap<int, QString> ProgramStartPage::savedFiles(const QString& project)
{
    const auto& vars = VariableManager::instance();
    const auto prefix = VariableManager::scopedKey(project, "Program.Workers");
    QMap<int, QString> files;
    for (const auto& key : vars.keys(prefix, false)) {
        const auto parts = key.mid(prefix.size() + 1).split('.');
        bool numeric = false;
        const int worker = parts.value(0).toInt(&numeric);
        if (numeric && worker >= 0 && parts.size() == 2 && parts[1] == "Path")
            files.insert(worker, vars.getVar(key).toString());
    }
    if (!files.contains(0)) {
        const auto legacy = QSettings().value(QStringLiteral("ProgramEditor/LastFile/") + project).toString();
        if (!legacy.isEmpty())
            files.insert(0, legacy);
    }
    return files;
}

void ProgramStartPage::rememberFile(const QString& project, const QString& path, int worker)
{
    const QFileInfo file(path);
    if (!file.isFile())
        return;
    VariableManager::instance().updateVarScoped(project, fileKey(worker), file.absoluteFilePath());
    VariableManager::instance().scheduleSave();
}

QString ProgramStartPage::exampleSource()
{
    return QStringLiteral("; First program: count parts without moving a device.\n"
                          "#Example.Parts = 3\n"
                          "#Example.Total = #Example.Parts * 2\n"
                          "assert(#Example.Total == 6, \"Expected six parts\")\n");
}
