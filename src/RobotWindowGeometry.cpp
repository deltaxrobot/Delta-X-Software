#include "RobotWindow.h"
#include "FrameTransformEditor.h"
#include "ui_RobotWindow.h"
#include "GeometryPage.h"
#include "ui_GeometryPage.h"

#include <QButtonGroup>
#include <QFormLayout>
#include <QHeaderView>
#include <QLineF>
#include <QScrollArea>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextBrowser>
#include <array>
#include <cmath>

namespace {
bool validName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,47}$"));
    return pattern.match(name).hasMatch();
}

void addSavedName(QListWidget* list, const QString& name)
{
    if (list->findItems(name, Qt::MatchExactly).isEmpty()) list->addItem(name);
}
}

bool RobotWindow::saveGeometryVariable(const QString& category, const QString& name,
                                       const QVariant& value, const QVariantMap& details)
{
    if (!validName(name) || !value.isValid()) {
        statusBar()->showMessage(tr("Enter a name using letters, digits or underscores."), 4500);
        return false;
    }
    const auto key = QStringLiteral("Geometry.%1.%2").arg(category, name);
    auto& variables = VariableManager::instance();
    const auto previous = variables.getVarScoped(ProjectName, key);
    const auto metaKey = key + ".Frames";
    const bool changed = previous != value || (!details.isEmpty() &&
        variables.getVarScoped(ProjectName, metaKey).toMap() != details);
    if (previous.isValid() && changed &&
        QMessageBox::question(this, tr("Replace variable?"), tr("Replace %1?").arg(key),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return false;
    if (details.isEmpty()) variables.updateVarScoped(ProjectName, key, value);
    else variables.updateBatchScoped(ProjectName, {{key, value}, {metaKey, details}});
    variables.scheduleSave();
    statusBar()->showMessage(tr("Saved %1 as a project variable.").arg(key), 4500);
    return true;
}

void RobotWindow::buildGeometryPages()
{
    auto* shell = new QHBoxLayout;
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(9);
    m_geometryPage->ui->verticalLayout_14->removeWidget(m_geometryPage->ui->saPointTool);
    m_geometryPage->ui->saPointTool->hide();
    m_geometryPage->ui->verticalLayout_14->setContentsMargins(8, 8, 8, 8);
    m_geometryPage->ui->verticalLayout_14->addLayout(shell, 1);
    auto* nav = new QWidget(ui->tPointTool);
    nav->setObjectName(QStringLiteral("geometryNavigation"));
    auto* rail = new QVBoxLayout(nav);
    rail->setContentsMargins(0, 0, 0, 0);
    rail->setSpacing(5);
    shell->addWidget(nav);
    m_geometryPages = new QStackedWidget(ui->tPointTool);
    m_geometryPages->setObjectName(QStringLiteral("geometryPages"));
    shell->addWidget(m_geometryPages, 1);
    auto* choices = new QButtonGroup(nav);
    choices->setExclusive(true);
    const QStringList labels{tr("Points"), tr("Vectors"), tr("Transforms"), tr("Apply & Verify"), tr("Interpolation")};
    for (int i = 0; i < labels.size(); ++i) {
        auto* button = new QPushButton(labels[i], nav);
        button->setCheckable(true);
        button->setMinimumWidth(128);
        button->setMinimumHeight(33);
        button->setObjectName(QStringLiteral("geometryTool%1").arg(i));
        choices->addButton(button, i);
        rail->addWidget(button);
    }
    rail->addStretch();
    auto* help = new QPushButton(tr("Help"), nav);
    rail->addWidget(help);
    connect(help, &QPushButton::clicked, this, [this] {
        QFile document(QStringLiteral(":/docs/point-tool-calibration.md"));
        if (!document.open(QIODevice::ReadOnly)) return;
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Geometry Guide"));
        dialog.resize(740, 610);
        auto* layout = new QVBoxLayout(&dialog);
        auto* body = new QTextBrowser(&dialog);
        body->setMarkdown(QString::fromUtf8(document.readAll()));
        layout->addWidget(body);
        dialog.exec();
    });

    const auto section = [](QGroupBox* group, bool stretch = false) {
        auto* scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        auto* content = new QWidget(scroll);
        auto* column = new QVBoxLayout(content);
        column->setContentsMargins(0, 0, 0, 0);
        group->setChecked(true); // Some legacy Designer forms are toggled by the outer group.
        group->setCheckable(false);
        column->addWidget(group, stretch ? 1 : 0);
        if (!stretch) column->addStretch();
        group->show();
        scroll->setWidget(content);
        return scroll;
    };

    setupGeometryPointList();
    m_geometryPage->ui->gbCameraObject_2->setTitle(tr("Point Lists"));
    m_geometryPage->ui->gbCameraCalibration_3->setTitle(tr("Vector from Two Points"));
    m_geometryPage->ui->gbCameraObject_4->setTitle(tr("Apply a Saved Transform"));
    m_geometryPage->ui->gbCloudPointMapping->setTitle(tr("Interpolated Multi-Point Mapping"));
    m_geometryPage->ui->gbCameraCalibration_2->setTitle(tr("2-Point Numeric Transform"));
    m_geometryPages->addWidget(section(m_geometryPage->ui->gbCameraObject_2, true));
    m_geometryPages->addWidget(section(m_geometryPage->ui->gbCameraCalibration_3));

    auto* editor = new FrameTransformEditor;
    auto* scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(editor);
    m_geometryPages->addWidget(scroll);
    connect(editor, &FrameTransformEditor::saveRequested, this,
            [this](const QString& name, const QTransform& transform, const QVariantMap& details) {
        if (saveGeometryVariable("Transforms", name, QVariant::fromValue(transform), details))
            m_geometryPage->ui->leTestMatrixName->setText("Geometry.Transforms." + name);
    });
    m_geometryPages->addWidget(section(m_geometryPage->ui->gbCameraObject_4));
    m_geometryPages->addWidget(section(m_geometryPage->ui->gbCloudPointMapping));
    connect(m_geometryPages, &QStackedWidget::currentChanged, this, [choices](int index) {
        if (auto* button = choices->button(index)) button->setChecked(true);
    });
    for (int i = 0; i < labels.size(); ++i)
        connect(choices->button(i), &QAbstractButton::clicked, this, [this, i] { m_geometryPages->setCurrentIndex(i); });
    m_geometryPages->setCurrentIndex(2);

    m_geometryPage->ui->leVectorName->setText(QStringLiteral("TravelVector"));
    m_geometryPage->ui->pbAddVector->setText(tr("Save as variable"));
    m_geometryPage->ui->pbAddVector->setEnabled(false);
    for (auto* field : {m_geometryPage->ui->leVectorPoint1X, m_geometryPage->ui->leVectorPoint1Y, m_geometryPage->ui->leVectorPoint1Z,
                        m_geometryPage->ui->leVectorPoint2X, m_geometryPage->ui->leVectorPoint2Y, m_geometryPage->ui->leVectorPoint2Z, m_geometryPage->ui->leVectorValue})
        connect(field, &QLineEdit::textChanged, this, [this] { m_geometryPage->ui->pbAddVector->setEnabled(false); });
    connect(m_geometryPage->ui->pbAddVector, &QPushButton::clicked, this, [this] {
        const auto name = m_geometryPage->ui->leVectorName->text().trimmed();
        if (m_pointToolController && saveGeometryVariable("Vectors", name,
                QVariant::fromValue(m_pointToolController->vectorDraft())))
            addSavedName(m_geometryPage->ui->lwVectorList, QStringLiteral("Geometry.Vectors.") + name);
    });

    auto* form = qobject_cast<QBoxLayout*>(m_geometryPage->ui->gbCameraObject_4->layout());
    if (form) {
        auto* frames = new QLabel;
        frames->setTextFormat(Qt::PlainText);
        form->insertWidget(0, frames);
        const auto refreshFrames = [this, frames] {
            const auto info = VariableManager::instance().getVarScoped(ProjectName,
                m_geometryPage->ui->leTestMatrixName->text().trimmed() + ".Frames").toMap();
            frames->setText(info.isEmpty() ? QString() : tr("Source: %1 (%2)   Target: %3 (%4)")
                .arg(info.value("source").toString(), info.value("sourceUnit").toString(),
                     info.value("target").toString(), info.value("targetUnit").toString()));
        };
        connect(m_geometryPage->ui->leTestMatrixName, &QLineEdit::textChanged, this, refreshFrames);
        connect(m_geometryPages, &QStackedWidget::currentChanged, this, refreshFrames);
        auto* check = new QHBoxLayout;
        auto* measuredX = new QLineEdit(m_geometryPage->ui->gbCameraObject_4);
        auto* measuredY = new QLineEdit(m_geometryPage->ui->gbCameraObject_4);
        measuredX->setPlaceholderText(tr("Measured target X"));
        measuredY->setPlaceholderText(tr("Measured target Y"));
        measuredX->setAccessibleName(measuredX->placeholderText());
        measuredY->setAccessibleName(measuredY->placeholderText());
        auto* error = new QLabel(m_geometryPage->ui->gbCameraObject_4);
        check->addWidget(measuredX);
        check->addWidget(measuredY);
        check->addWidget(error, 1);
        form->addLayout(check);
        const auto refresh = [this, measuredX, measuredY, error] {
            bool ax, ay, bx, by;
            const QPointF mapped(m_geometryPage->ui->leTargetTestPointX->text().toDouble(&ax), m_geometryPage->ui->leTargetTestPointY->text().toDouble(&ay));
            const QPointF measured(measuredX->text().toDouble(&bx), measuredY->text().toDouble(&by));
            error->setText(ax && ay && bx && by && std::isfinite(measured.x()) && std::isfinite(measured.y())
                ? tr("XY error: %1").arg(QLineF(mapped, measured).length(), 0, 'g', 8) : QString());
        };
        for (auto* field : {measuredX, measuredY, m_geometryPage->ui->leTargetTestPointX, m_geometryPage->ui->leTargetTestPointY})
            connect(field, &QLineEdit::textChanged, this, refresh);
        m_geometryPage->ui->leTargetTestPointX->setReadOnly(true);
        m_geometryPage->ui->leTargetTestPointY->setReadOnly(true);
        for (auto* input : {m_geometryPage->ui->leTestMatrixName, m_geometryPage->ui->leTestPointX, m_geometryPage->ui->leTestPointY})
            connect(input, &QLineEdit::textChanged, this, [this] {
                m_geometryPage->ui->leTargetTestPointX->clear();
                m_geometryPage->ui->leTargetTestPointY->clear();
            });
    }
}

void RobotWindow::setupGeometryPointList()
{
    auto* group = m_geometryPage->ui->gbCameraObject_2;
    auto* root = qobject_cast<QBoxLayout*>(group->layout());
    if (!root) return;
    auto* controls = new QWidget(group);
    auto* grid = new QGridLayout(controls);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->addWidget(new QLabel(tr("List name"), controls), 0, 0);
    grid->addWidget(m_geometryPage->ui->leObjectListName, 0, 1, 1, 3);
    m_geometryPage->ui->leObjectListName->setText(QStringLiteral("Points"));
    const std::array<QLineEdit*, 3> fields{m_geometryPage->ui->leObjectX, m_geometryPage->ui->leObjectY, m_geometryPage->ui->leObjectZ};
    const QStringList axes{tr("X (mm)"), tr("Y (mm)"), tr("Z (mm)")};
    for (int i = 0; i < 3; ++i) {
        fields[i]->setPlaceholderText(axes[i]);
        fields[i]->setAccessibleName(axes[i]);
        grid->addWidget(fields[i], 1, i + 1);
    }
    auto* usePosition = new QPushButton(tr("Use robot position"), controls);
    auto* update = new QPushButton(tr("Update selected"), controls);
    grid->addWidget(usePosition, 2, 0, 1, 2);
    grid->addWidget(update, 2, 2);
    grid->addWidget(m_geometryPage->ui->pbAddVariablePoint, 2, 3);
    m_geometryPage->ui->pbAddVariablePoint->setText(tr("Append point"));
    m_geometryPage->ui->pbAddVariablePoint->setMinimumWidth(0);
    // Only the replacement controls and table remain visible in this group.
    for (int i = 0; i < root->count(); ++i)
        if (auto* child = root->itemAt(i)->widget()) child->hide();
    root->addWidget(controls);
    auto* table = new QTableWidget(0, 4, group);
    table->setObjectName(QStringLiteral("geometryPointList"));
    table->setHorizontalHeaderLabels({tr("Point"), axes[0], axes[1], axes[2]});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    root->addWidget(table, 1);
    const auto prefix = [this] { return QStringLiteral("Geometry.Points.") + m_geometryPage->ui->leObjectListName->text().trimmed(); };
    const auto refresh = [this, table, update, prefix] {
        const auto name = m_geometryPage->ui->leObjectListName->text().trimmed();
        const auto values = validName(name)
            ? VariableManager::instance().readGroupScoped(ProjectName, prefix()) : QHash<QString,QVariant>();
        const int count = qBound(0, values.value("Count").toInt(), 1000);
        table->clearSelection();
        table->setRowCount(count);
        for (int row = 0; row < count; ++row) {
            table->setItem(row, 0, new QTableWidgetItem(QString::number(row + 1)));
            int col = 1;
            for (const auto* axis : {"X", "Y", "Z"})
                table->setItem(row, col++, new QTableWidgetItem(values.value(QString::number(row) + '.' + axis).toString()));
        }
        m_geometryPage->ui->pbAddVariablePoint->setEnabled(validName(name) && count < 1000);
        update->setEnabled(false);
    };
    connect(m_geometryPage->ui->leObjectListName, &QLineEdit::textChanged, this, refresh);
    connect(table, &QTableWidget::itemSelectionChanged, this, [table, update, fields] {
        const bool selected = !table->selectedItems().isEmpty();
        update->setEnabled(selected);
        if (selected)
            for (int i = 0; i < 3; ++i)
                fields[i]->setText(table->item(table->currentRow(), i + 1)->text());
    });
    connect(usePosition, &QPushButton::clicked, this, [this, fields] {
        if (m_pointToolController) m_pointToolController->setCurrentRobotPosition(fields[0], fields[1], fields[2]);
    });
    const auto write = [this, table, fields, prefix, refresh](bool append) {
        if (!validName(m_geometryPage->ui->leObjectListName->text().trimmed())) return;
        const int count = table->rowCount();
        if (append ? count >= 1000 : table->selectedItems().isEmpty()) return;
        const int row = append ? count : table->currentRow();
        const auto key = prefix() + '.' + QString::number(row) + '.';
        QHash<QString, QVariant> values;
        for (int i = 0; i < 3; ++i) {
            bool ok = false;
            const double number = fields[i]->text().toDouble(&ok);
            if (!ok || !std::isfinite(number)) {
                statusBar()->showMessage(tr("Enter a finite number for all three axes."), 4500);
                fields[i]->setFocus();
                return;
            }
            values.insert(key + QLatin1Char("XYZ"[i]), number);
        }
        if (append) values.insert(prefix() + ".Count", count + 1);
        auto& vars = VariableManager::instance();
        vars.updateBatchScoped(ProjectName, values);
        vars.scheduleSave();
        refresh();
        table->selectRow(row);
    };
    connect(m_geometryPage->ui->pbAddVariablePoint, &QPushButton::clicked, this, [write] { write(true); });
    connect(update, &QPushButton::clicked, this, [write] { write(false); });
    refresh();
}
