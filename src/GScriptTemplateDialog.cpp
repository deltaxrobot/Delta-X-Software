#include "GScriptTemplateDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

GScriptTemplateDialog::GScriptTemplateDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("New G-Script from template"));
    setMinimumWidth(520);
    auto* root = new QVBoxLayout(this);
    m_explanation = new QLabel(this);
    m_explanation->setObjectName(QStringLiteral("templateExplanation"));
    m_explanation->setWordWrap(true);
    root->addWidget(m_explanation);

    m_form = new QFormLayout;
    m_role = new QComboBox(this);
    m_role->setObjectName(QStringLiteral("templateRole"));
    m_role->addItems(
        {tr("Vision / tracking worker"), tr("Robot pick worker"), tr("Tabletop color sorting")});
    m_trackingId = new QSpinBox(this);
    m_trackingId->setObjectName(QStringLiteral("templateTrackingId"));
    m_trackingId->setRange(0, 999);
    m_loopDelay = new QSpinBox(this);
    m_loopDelay->setObjectName(QStringLiteral("templateLoopDelay"));
    m_loopDelay->setRange(0, 60000);
    m_loopDelay->setValue(10);
    m_loopDelay->setSuffix(tr(" ms"));
    m_robotId = new QSpinBox(this);
    m_robotId->setObjectName(QStringLiteral("templateRobotId"));
    m_robotId->setRange(0, 999);
    m_typeFilter = new QSpinBox(this);
    m_typeFilter->setObjectName(QStringLiteral("templateTypeFilter"));
    m_typeFilter->setRange(-1, 999999);
    m_typeFilter->setSpecialValueText(tr("Any type"));
    m_typeFilter->setValue(-1);
    m_minX = new QDoubleSpinBox(this);
    m_maxX = new QDoubleSpinBox(this);
    m_minY = new QDoubleSpinBox(this);
    m_maxY = new QDoubleSpinBox(this);
    for (QDoubleSpinBox* spin : {m_minX, m_maxX, m_minY, m_maxY})
    {
        spin->setRange(-1000000.0, 1000000.0);
        spin->setDecimals(3);
        spin->setSuffix(tr(" mm"));
    }
    m_minX->setObjectName(QStringLiteral("templateMinX"));
    m_maxX->setObjectName(QStringLiteral("templateMaxX"));
    m_minY->setObjectName(QStringLiteral("templateMinY"));
    m_maxY->setObjectName(QStringLiteral("templateMaxY"));
    m_minX->setValue(-180.0);
    m_maxX->setValue(180.0);
    m_minY->setValue(300.0);
    m_maxY->setValue(450.0);
    m_vacuumFeedback = new QCheckBox(tr("Require vacuum confirmation"), this);
    m_vacuumFeedback->setObjectName(QStringLiteral("templateVacuumFeedback"));
    m_vacuumVariable = new QLineEdit(QStringLiteral("Vacuum.R0.OK"), this);
    m_vacuumVariable->setObjectName(QStringLiteral("templateVacuumVariable"));

    m_form->addRow(tr("Template"), m_role);
    m_form->addRow(tr("Tracking ID"), m_trackingId);
    m_form->addRow(tr("Vision loop delay"), m_loopDelay);
    m_form->addRow(tr("Robot ID"), m_robotId);
    m_form->addRow(tr("Object type"), m_typeFilter);
    m_form->addRow(tr("Claim min X"), m_minX);
    m_form->addRow(tr("Claim max X"), m_maxX);
    m_form->addRow(tr("Claim min Y"), m_minY);
    m_form->addRow(tr("Claim max Y"), m_maxY);
    m_form->addRow(QString(), m_vacuumFeedback);
    m_form->addRow(tr("Vacuum variable"), m_vacuumVariable);
    root->addLayout(m_form);

    connect(m_role, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateFields(); });
    connect(m_vacuumFeedback, &QCheckBox::toggled, this, [this](bool) { updateFields(); });
    connect(m_robotId, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int id) { m_vacuumVariable->setText(QString("Vacuum.R%1.OK").arg(id)); });
    updateFields();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Generate"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

GScriptTemplateDialog::Template GScriptTemplateDialog::chosenTemplate() const
{
    return static_cast<Template>(m_role->currentIndex());
}

GScriptRobotTemplateOptions GScriptTemplateDialog::robotOptions() const
{
    GScriptRobotTemplateOptions options;
    options.trackingId = m_trackingId->value();
    options.robotId = m_robotId->value();
    options.typeFilter = m_typeFilter->value();
    options.minX = m_minX->value();
    options.maxX = m_maxX->value();
    options.minY = m_minY->value();
    options.maxY = m_maxY->value();
    options.useVacuumFeedback = m_vacuumFeedback->isChecked();
    options.vacuumVariable = m_vacuumVariable->text();
    return options;
}

QString GScriptTemplateDialog::program(const QString& detector, QString* error) const
{
    switch (chosenTemplate())
    {
    case Template::Vision:
        return GScriptEditorSupport::visionTemplate(m_trackingId->value(), m_loopDelay->value());
    case Template::RobotPick:
        return GScriptEditorSupport::robotTemplate(robotOptions());
    case Template::Tabletop:
        break;
    }
    QFile sample(QStringLiteral(":/script-example/robot-workshop/04-table-color-sort.gcode"));
    if (!sample.open(QIODevice::ReadOnly))
    {
        if (error)
            *error = tr("The tabletop example is not available.");
        return {};
    }
    QString generated = QString::fromUtf8(sample.readAll());
    generated.replace(QStringLiteral("\"detect0\""), QStringLiteral("\"%1\"").arg(detector));
    return generated;
}

void GScriptTemplateDialog::updateFields()
{
    const bool robotWorker = chosenTemplate() == Template::RobotPick;
    const bool tabletop = chosenTemplate() == Template::Tabletop;
    const QList<QWidget*> robotFields = {m_robotId, m_typeFilter, m_minX,           m_maxX,
                                         m_minY,    m_maxY,       m_vacuumFeedback, m_vacuumVariable};
    QList<QWidget*> fields = robotFields;
    fields << m_trackingId << m_loopDelay;
    // The tabletop example has no settings here: it starts in camera-only mode.
    for (QWidget* field : fields)
    {
        field->setVisible(!tabletop);
        if (QWidget* label = m_form->labelForField(field))
            label->setVisible(!tabletop);
    }
    m_explanation->setText(
        tabletop ? tr("Starts in camera-only mode. Set up Detector Tools and verify calibrated XY "
                      "before enabling motion.")
                 : tr("Generate a safe starting point. Calibration variables, zones, poses and "
                      "limits must still be verified on the real cell."));
    m_loopDelay->setEnabled(!robotWorker);
    for (QWidget* field : robotFields)
        field->setEnabled(robotWorker);
    m_vacuumVariable->setEnabled(robotWorker && m_vacuumFeedback->isChecked());
}
