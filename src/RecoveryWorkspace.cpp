#include "CellRecovery.h"
#include "CellSupervisor.h"
#include "RobotWindow.h"
#include "RunJournal.h"
#include "UiTheme.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimer>
#include <QtWidgets>

QJsonObject RobotWindow::recoveryStatus() const
{
    return m_recovery ? m_recovery->snapshot() : QJsonObject{};
}

bool RobotWindow::reconcileRecovery(qint64 revision, const QJsonObject& decisions,
                                    const QString& operatorName, const QString& note,
                                    bool archiveDamaged, QString* error)
{
    if (QThread::currentThread() != thread())
    {
        if (error)
            *error = tr("Use the cell recovery panel.");
        return false;
    }
    const auto status = customerStatus();
    if (status["runningPrograms"].toInt() || status["queueDepth"].toInt())
    {
        if (error)
            *error = tr("Stop workers and wait for pending commands before reconciliation.");
        return false;
    }
    const auto reviewed = m_recovery->snapshot()["pending"].toArray();
    if (!m_recovery->reconcile(revision, decisions, operatorName, note, archiveDamaged, error))
        return false;
    RunJournal::append(ProjectName, "recovery.reconciled",
                       {{"operator", operatorName},
                        {"revision", double(revision)},
                        {"resolved", decisions.size()}});
    for (const auto& value : reviewed)
    {
        auto record = value.toObject();
        record["operator"] = operatorName;
        record["note"] = note;
        record["outcome"] = decisions[record["id"].toString()];
        RunJournal::append(ProjectName, "recovery.object", record);
    }
    return resetCellFault(true, error);
}
void RobotWindow::showRecoveryDialog()
{
    const auto initial = recoveryStatus();
    QDialog dialog(this);
    dialog.setObjectName("cellRecoveryDialog");
    dialog.setWindowTitle(tr("Cell recovery"));
    dialog.resize(850, 520);
    auto* root = new QVBoxLayout(&dialog);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);
    auto* summary = new QLabel(
        tr("%1 interrupted objects / operations").arg(initial["pending"].toArray().size()),
        &dialog);
    summary->setToolTip(
        tr("Check actual objects, grippers, machine I/O and tray contents. Checkpoint steps record "
           "command intent and sensor/timed evidence; they cannot prove physical state after an "
           "interruption. Reconciliation allows a new run from its entry; it never replays the "
           "previous motion or skips tray slots automatically."));
    root->addWidget(summary);
    auto* table = new QTableWidget(0, 7, &dialog);
    table->setObjectName("recoveryObjects");
    table->setHorizontalHeaderLabels({tr("Worker"), tr("Robot / tool"), tr("Cycle"), tr("Step"),
                                      tr("Object"), tr("Evidence"), tr("Outcome")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    root->addWidget(table, 1);
    const auto pending = initial["pending"].toArray();
    QList<QComboBox*> outcomes;
    for (int i = 0; i < pending.size(); ++i)
    {
        const auto item = pending[i].toObject();
        table->insertRow(i);
        const QStringList fields{item["worker"].toString(),
                                 (item["robot"].toString().isEmpty() ? item["lastDevice"].toString()
                                                                     : item["robot"].toString()) +
                                     (item["tool"].isDouble()
                                          ? " / " + QString::number(item["tool"].toInt())
                                          : QString()),
                                 QString::number(item["cycle"].toInt()),
                                 item["phase"].toString(),
                                 item["uid"].toString(),
                                 item["evidence"].toString()};
        for (int column = 0; column < fields.size(); ++column)
        {
            auto* cell = new QTableWidgetItem(fields[column]);
            cell->setToolTip(
                tr("Source: %1\nLast device: %2\nLast opcode: %3\nRecorded: %4")
                    .arg(item["sourceSha256"].toString(), item["lastDevice"].toString(),
                         item["lastOpcode"].toString(), item["at"].toString()) +
                "\n" +
                tr("Resources: %1")
                    .arg(QString::fromUtf8(QJsonDocument(item["resources"].toArray())
                                               .toJson(QJsonDocument::Compact))) +
                tr("\nCommand targets: %1\nSource pose: %2\nDestination pose: %3")
                    .arg(QString::fromUtf8(QJsonDocument(item["commandTargets"].toObject())
                                               .toJson(QJsonDocument::Compact)),
                         QString::fromUtf8(QJsonDocument(item["source"].toObject())
                                               .toJson(QJsonDocument::Compact)),
                         QString::fromUtf8(QJsonDocument(item["destination"].toObject())
                                               .toJson(QJsonDocument::Compact))));
            table->setItem(i, column, cell);
        }
        auto* outcome = new QComboBox(table);
        outcome->addItem(tr("Unresolved"), QString());
        if (item["canVerifyEmptyTool"].toBool())
            outcome->addItem(tr("Tool checked empty"), "empty-tool-verified");
        outcome->addItem(tr("Removed"), "removed");
        outcome->addItem(tr("Placement verified"), "placement-verified");
        outcome->addItem(tr("Input restored"), "input-restored");
        outcome->setToolTip(
            tr("Choose what you verified physically. These outcomes are audit records; they do not "
               "change program indices or issue tool/robot commands."));
        table->setCellWidget(i, 6, outcome);
        outcomes.append(outcome);
    }
    auto* form = new QFormLayout;
    auto* operatorName = new QLineEdit(&dialog);
    operatorName->setObjectName("recoveryOperator");
    operatorName->setMaxLength(64);
    auto* note = new QLineEdit(&dialog);
    note->setObjectName("recoveryNote");
    note->setMaxLength(1000);
    note->setPlaceholderText(tr("What was checked or corrected"));
    form->addRow(tr("Operator"), operatorName);
    form->addRow(tr("Note"), note);
    root->addLayout(form);
    auto* checks = new QHBoxLayout;
    QList<QCheckBox*> verified;
    for (const auto& text :
         {tr("Grippers checked"), tr("Objects / resources checked"), tr("Machine ready")})
    {
        auto* check = new QCheckBox(text, &dialog);
        checks->addWidget(check);
        verified.append(check);
    }
    root->addLayout(checks);
    auto* archive = new QCheckBox(tr("Archive damaged checkpoint"), &dialog);
    archive->setVisible(initial["canArchiveDamaged"].toBool());
    archive->setToolTip(tr("Preserve the damaged file, then create a clean checkpoint after "
                           "checking every device and object in the cell."));
    root->addWidget(archive);
    auto* issue = new QLabel(initial["error"].toString(), &dialog);
    issue->setTextFormat(Qt::PlainText);
    issue->setWordWrap(true);
    root->addWidget(issue);
    auto* nextAction = new QLabel(&dialog);
    nextAction->setObjectName("recoveryNextAction");
    nextAction->setWordWrap(true);
    root->addWidget(nextAction);
    auto* actions = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto* manual = actions->addButton(tr("Manual recovery"), QDialogButtonBox::ActionRole);
    manual->setObjectName("recoveryManual");
    manual->setToolTip(
        tr("Open device controls with automation blocked. Move or release tools only after "
           "checking the actual machine. Return to Recovery to record the result."));
    auto* confirm = actions->addButton(tr("Confirm recovery"), QDialogButtonBox::AcceptRole);
    confirm->setObjectName("recoveryConfirm");
    UiTheme::setControlRole(confirm, "primary");
    root->addWidget(actions);
    auto validate = [=]
    {
        const auto status = customerStatus();
        const bool busy = status["runningPrograms"].toInt() || status["queueDepth"].toInt();
        const bool ownsCell = initial["ownsCell"].toBool();
        bool checked = true, outcomesRecorded = true;
        for (auto* c : verified)
            checked &= c->isChecked();
        for (auto* c : outcomes)
            outcomesRecorded &= !c->currentData().toString().isEmpty();

        QString guidance;
        if (!ownsCell)
            guidance = tr("Close this dialog and check that only one instance has the cell open.");
        else if (busy)
            guidance = tr("Wait for programs and commands to finish stopping.");
        else if (!outcomesRecorded)
            guidance = tr("Select the verified outcome for each item.");
        else if (operatorName->text().trimmed().isEmpty() || note->text().trimmed().isEmpty())
            guidance = tr("Enter the operator name and what was checked.");
        else if (!checked)
            guidance = tr("Complete the equipment checks below the table.");
        else if (initial["canArchiveDamaged"].toBool() && !archive->isChecked())
            guidance = tr("Confirm that the damaged checkpoint can be archived.");
        manual->setEnabled(ownsCell && !busy);
        nextAction->setText(guidance);
        nextAction->setVisible(!guidance.isEmpty());
        confirm->setEnabled(initial["required"].toBool() && guidance.isEmpty());
    };
    for (auto* c : verified)
        connect(c, &QCheckBox::toggled, &dialog, validate);
    for (auto* c : outcomes)
        connect(c, &QComboBox::currentIndexChanged, &dialog, validate);
    connect(archive, &QCheckBox::toggled, &dialog, validate);
    connect(operatorName, &QLineEdit::textChanged, &dialog, validate);
    connect(note, &QLineEdit::textChanged, &dialog, validate);
    auto* timer = new QTimer(&dialog);
    connect(timer, &QTimer::timeout, &dialog, validate);
    timer->start(400);
    validate();
    connect(manual, &QPushButton::clicked, &dialog,
            [=, &dialog]
            {
                if (customerStatus()["runningPrograms"].toInt() ||
                    customerStatus()["queueDepth"].toInt())
                {
                    issue->setText(tr("Stop workers and wait for commands first."));
                    return;
                }
                m_cellSupervisor->BeginRecovery();
                dialog.reject();
            });
    connect(confirm, &QPushButton::clicked, &dialog,
            [=, &dialog]
            {
                QJsonObject decisions;
                for (int i = 0; i < pending.size(); ++i)
                    decisions[pending[i].toObject()["id"].toString()] =
                        outcomes[i]->currentData().toString();
                QString error;
                if (!reconcileRecovery(qint64(initial["revision"].toDouble()), decisions,
                                       operatorName->text(), note->text(), archive->isChecked(),
                                       &error))
                {
                    issue->setText(error);
                    return;
                }
                dialog.accept();
            });
    connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}

void RobotWindow::showProductionDialog()
{
    QDialog dialog(this);
    dialog.setObjectName("cellProductionDialog");
    dialog.setWindowTitle(tr("Production"));
    dialog.resize(900, 500);
    auto* root = new QVBoxLayout(&dialog);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);
    const auto data = recoveryStatus(), totals = data["totals"].toObject();
    auto* metrics = new QHBoxLayout;
    const bool simulated=bool(DeviceManagerInstance->simulation());
    const QStringList keys{simulated?"simulationPlaced":"sensorPlaced", "timedPlaced", "processed", "interruptedRuns"};
    const QStringList titles{simulated?tr("Simulated"):tr("Sensor-confirmed"), tr("Timed"), tr("Paths"), tr("Interrupted")};
    for (int i = 0; i < keys.size(); ++i)
    {
        auto* metric = new QVBoxLayout;
        auto* label = new QLabel(QString::number(totals[keys[i]].toDouble(), 'f', 0), &dialog);
        auto font = label->font();
        font.setPointSize(22);
        font.setBold(true);
        label->setFont(font);
        label->setAlignment(Qt::AlignCenter);
        label->setToolTip(
            tr("Persistent totals from checkpoint-enabled programs. Timed evidence is a completed "
               "delay, not physical confirmation. Simulation contributes no physical production "
               "count. Manual recovery outcomes do not increment placed totals."));
        auto* caption = new QLabel(titles[i], &dialog);
        caption->setAlignment(Qt::AlignCenter);
        caption->setToolTip(label->toolTip());
        metric->addWidget(label);
        metric->addWidget(caption);
        metrics->addLayout(metric, 1);
    }
    root->addLayout(metrics);
    auto* table = new QTableWidget(0, 7, &dialog);
    table->setObjectName("productionHistory");
    table->setHorizontalHeaderLabels({tr("Time"), tr("Event"), tr("Worker"), tr("Robot / tool"),
                                      tr("Object"), tr("Evidence"), tr("Operator")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    root->addWidget(table, 1);
    const auto history = data["history"].toArray();
    auto addRow = [&](const QJsonObject& item, const QJsonObject& record, const QString& outcome)
    {
        const auto row = table->rowCount();
        table->insertRow(row);
        const QMap<QString, QString> eventNames{{"placed", tr("Placed")},
                                                {"completed", tr("Processed")},
                                                {"run.finished", tr("Finished")},
                                                {"run.interrupted", tr("Interrupted")},
                                                {"reconciled", tr("Recovered")}};
        const QStringList values{
            item["at"].toString(),
            eventNames.value(item["event"].toString(), item["event"].toString()),
            record["worker"].toString(item["worker"].toString()),
            record["robot"].toString() +
                (record.isEmpty() ? QString() : " / " + QString::number(record["tool"].toInt())),
            record["uid"].toString(),
            record["evidence"].toString(),
            item["operator"].toString()};
        for (int c = 0; c < values.size(); ++c)
        {
            auto* cell = new QTableWidgetItem(values[c]);
            cell->setToolTip(
                tr("Source: %1\n%2\n%3\nOutcome: %4")
                    .arg(record["sourceSha256"].toString(item["sourceSha256"].toString()),
                         item["reason"].toString(), item["note"].toString(), outcome));
            table->setItem(row, c, cell);
        }
    };
    for (int i = history.size() - 1; i >= 0; --i)
    {
        const auto item = history[i].toObject();
        const auto resolved = item["resolved"].toArray();
        if (item["event"] == "reconciled" && !resolved.isEmpty())
        {
            for (const auto& value : resolved)
            {
                const auto record = value.toObject();
                addRow(item, record,
                       item["decisions"].toObject()[record["id"].toString()].toString());
            }
        }
        else
            addRow(item, item["record"].toObject(), {});
    }
    table->setToolTip(tr("Most recent 128 checkpoint outcomes. Full program and camera events "
                         "remain in the rotating run journal."));
    auto* issue = new QLabel(&dialog);
    issue->setTextFormat(Qt::PlainText);
    root->addWidget(issue);
    auto* actions = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* exportButton = actions->addButton(tr("Export…"), QDialogButtonBox::ActionRole);
    exportButton->setObjectName("productionExport");
    exportButton->setToolTip(tr("Export the current checkpoint report as CSV or JSON, including "
                                "object IDs, operator notes and source checksums."));
    connect(exportButton, &QPushButton::clicked, &dialog,
            [=, &dialog]
            {
                const auto file =
                    QFileDialog::getSaveFileName(&dialog, tr("Production report"), "production.csv",
                                                 tr("CSV (*.csv);;JSON (*.json)"));
                if (file.isEmpty())
                    return;
                QString error;
                if (!m_recovery->exportReport(file, &error))
                    issue->setText(error);
                else
                    issue->setText(tr("Report saved"));
            });
    connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(actions);
    dialog.exec();
}
