#include "ProgrammingReference.h"
#include "GScriptSyntax.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextBrowser>
#include <QToolButton>
#include <QUrl>

ProgrammingReference::ProgrammingReference(const QVector<PluginGScriptPrimitive>& plugins, QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0,0,0,0);
    auto* bar = new QHBoxLayout;
    search = new QLineEdit(this);
    search->setPlaceholderText(tr("Search programming guide"));
    search->setClearButtonEnabled(true);
    search->setAccessibleName(search->placeholderText());
    next = new QToolButton(this);
    next->setIcon(style()->standardIcon(QStyle::SP_ArrowDown));
    next->setToolTip(tr("Next match on this page"));
    next->setAccessibleName(next->toolTip());
    bar->addWidget(search, 1);
    bar->addWidget(next);
    auto* copy = new QToolButton(this);
    copy->setIcon(QIcon(":/icon/Copy_16px.png"));
    copy->setToolTip(tr("Copy example source"));
    copy->setAccessibleName(copy->toolTip());
    bar->addWidget(copy);
    layout->addLayout(bar);
    topics = new QComboBox(this);
    topics->setAccessibleName(tr("Matching topics and examples"));
    topics->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    layout->addWidget(topics);
    reader = new QTextBrowser(this);
    reader->setOpenLinks(false);
    layout->addWidget(reader, 1);

    addFile(tr("Start here: first program and learning path"), ":/docs/programming-start.md");
    addFile(tr("Bắt đầu lập trình: từ ví dụ đến máy thật"), ":/docs/programming-start-vi.md");
    addFile(tr("Language, editor and runtime"), ":/docs/gscript-runtime.md");
    QString calls = tr("Built-in commands and installed plugins\n\n"
                       "Square brackets denote optional arguments; do not type them in a call. "
                       "The P-prefixed form follows M98. Direct calls always use parentheses.\n\n");
    for (const auto& p : GScriptSyntax::builtInPrimitives()) {
        QString direct = p.signature;
        if (direct.startsWith("M98 P")) direct.remove(0,5);
        if (!direct.contains('(')) direct += "()";
        calls += direct + '\n';
    }
    calls += tr("\nInstalled plugin commands\n");
    if (plugins.isEmpty()) calls += tr("No G-Script plugin commands registered.");
    for (const auto& p : plugins)
        calls += QString("\n%1: %2\n%3\n").arg(p.pluginId, p.signature, p.description);
    pages.append({tr("Command signatures and installed plugins"), ":/docs/command-signatures.md", calls, false});
    addFile(tr("Command families: effects, arguments and results"), ":/docs/programming-commands.md");
    addFile(tr("G-code: choose your controller and firmware"), ":/docs/programming-gcode.md");
    addFile(tr("Delta X 3 firmware 1.08: offline reference"), ":/docs/robot-firmware-delta-x-3.md");
    addFile(tr("Geometry: points, transforms and verification"), ":/docs/point-tool-calibration.md");
    addFile(tr("Vision: detection, calibration and output"), ":/docs/detector-tools.md");
    addFile(tr("Examples: command tour and run modes"), ":/docs/gscript-command-tour.md");
    addFile(tr("Commissioning checklist"), ":/docs/gscript-acceptance-checklist.md");
    addFile(tr("Block programming"), ":/docs/block-programming.md");
    addFile(tr("Multi-robot sorting"), ":/docs/multi-robot-conveyor-sorting.md");
    addFile(tr("Delta X 2: motion timing"), ":/docs/delta-x2-motion-timing.md");
    addFile(tr("Command-line execution"), ":/docs/cli.md");
    addFile(tr("Automation: MCP"), ":/docs/mcp.md");
    addFile(tr("Plugin extensions"), ":/docs/plugin-system.md");
    addFile(tr("Block editor plugin"), ":/plugin/BlockProgramming/README.md");
    addFile(tr("Industrial cameras"), ":/docs/camera-gige-usb3.md");
    addFile(tr("Phone camera"), ":/docs/phone-camera.md");
    addFile(tr("Project variables and persistence"), ":/docs/variable-manager.md");
    addFile(tr("External vision"), ":/docs/external-vision.md");
    addFile(tr("Host motion engine"), ":/docs/gcode-motion-engine.md");
    for (const QString& group : {QString("gscript-command-tour"), QString("robot-workshop")}) {
        QDir dir(":/script-example/" + group);
        for (const auto& file : dir.entryList({"*.gcode"}, QDir::Files, QDir::Name))
            addFile(tr("Example: %1 / %2").arg(group, file), dir.filePath(file));
    }

    connect(search, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(search, &QLineEdit::returnPressed, this, [this] { findNext(); });
    connect(next, &QToolButton::clicked, this, [this] { findNext(); });
    connect(copy, &QToolButton::clicked, this, [this] {
        if (current >= 0 && pages[current].path.endsWith(".gcode"))
            QApplication::clipboard()->setText(pages[current].text);
    });
    connect(reader, &QTextBrowser::textChanged, this, [this, copy] {
        copy->setVisible(current >= 0 && pages[current].path.endsWith(".gcode"));
    });
    connect(topics, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
        if (i >= 0) openPage(topics->itemData(i).toInt());
    });
    connect(reader, &QTextBrowser::anchorClicked, this, [this](const QUrl& link) {
        if (link.scheme() == "https") { QDesktopServices::openUrl(link); return; }
        if (current < 0) return;
        const auto base = QUrl("qrc" + pages[current].path);
        const auto url = base.resolved(link);
        if (url.scheme() != "qrc") return;
        const auto path = ":" + url.path();
        for (int i = 0; i < pages.size(); ++i) {
            if (pages[i].path != path) continue;
            search->clear();
            topics->setCurrentIndex(topics->findData(i));
            if (url.hasFragment()) reader->scrollToAnchor(url.fragment());
            break;
        }
    });
    filter();
}

void ProgrammingReference::addFile(const QString& title, const QString& path)
{
    QFile file(path);
    if (file.open(QIODevice::ReadOnly))
        pages.append({title, path, QString::fromUtf8(file.readAll()), path.endsWith(".md")});
}

void ProgrammingReference::filter()
{
    const auto query = search->text().trimmed();
    const QSignalBlocker guard(topics);
    topics->clear();
    for (int i = 0; i < pages.size(); ++i)
        if (pages[i].title.contains(query, Qt::CaseInsensitive) || pages[i].text.contains(query, Qt::CaseInsensitive))
            topics->addItem(pages[i].title, i);
    const int keep = topics->findData(current);
    topics->setCurrentIndex(keep >= 0 ? keep : (topics->count() ? 0 : -1));
    if (topics->count()) openPage(topics->currentData().toInt());
    else {
        current = -1;
        reader->setPlainText(tr("No matching topic or example."));
        next->setEnabled(false);
    }
}

void ProgrammingReference::openPage(int index)
{
    current = index;
    const auto& page = pages[index];
    reader->document()->setBaseUrl(QUrl("qrc" + page.path));
    if (page.markdown) reader->setMarkdown(page.text);
    else reader->setPlainText(page.text);
    reader->moveCursor(QTextCursor::Start);
    next->setEnabled(!search->text().trimmed().isEmpty());
    if (next->isEnabled()) findNext();
}

void ProgrammingReference::findNext()
{
    const auto query = search->text().trimmed();
    if (query.isEmpty() || reader->find(query)) return;
    reader->moveCursor(QTextCursor::Start);
    reader->find(query);
}
