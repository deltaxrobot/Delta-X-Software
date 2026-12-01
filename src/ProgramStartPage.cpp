#include "ProgramStartPage.h"
#include "UiTheme.h"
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
    auto* open = new QPushButton(tr("Open program"), this);
    UiTheme::setControlRole(open, QStringLiteral("primary"));
    actions->addWidget(open);
    auto* example = new QPushButton(tr("Try an example"), this);
    example->setToolTip(tr("Open a software-only example in the editor"));
    actions->addWidget(example);
    actions->addStretch();
    layout->addLayout(actions);
    auto* blank = new QPushButton(tr("New program"), this);
    UiTheme::setControlRole(blank, QStringLiteral("quiet"));
    layout->addWidget(blank, 0, Qt::AlignHCenter);
    layout->addStretch();
    connect(open, &QPushButton::clicked, this, &ProgramStartPage::openRequested);
    connect(example, &QPushButton::clicked, this, &ProgramStartPage::exampleRequested);
    connect(blank, &QPushButton::clicked, this, &ProgramStartPage::blankRequested);
}

static QString fileKey(const QString& project)
{
    return QStringLiteral("ProgramEditor/LastFile/") + project;
}

QString ProgramStartPage::lastFile(const QString& project)
{
    const QFileInfo file(QSettings().value(fileKey(project)).toString());
    return file.isFile() && file.isReadable() ? file.absoluteFilePath() : QString();
}

void ProgramStartPage::rememberFile(const QString& project, const QString& path)
{
    if (QFileInfo(path).isFile())
        QSettings().setValue(fileKey(project), QFileInfo(path).absoluteFilePath());
}

QString ProgramStartPage::exampleSource()
{
    return QStringLiteral("; First program: count parts without moving a device.\n"
                          "#Example.Parts = 3\n"
                          "#Example.Total = #Example.Parts * 2\n"
                          "M98 Passert(#Example.Total == 6, \"Expected six parts\")\n");
}
