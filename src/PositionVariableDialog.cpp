#include "PositionVariableDialog.h"

#include "PositionVariable.h"

#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <utility>

PositionVariableDialog::PositionVariableDialog(const QString& lastName,
                                               CurrentPosition currentPosition, Lookup lookup,
                                               QWidget* parent)
    : QDialog(parent), m_currentPosition(std::move(currentPosition)), m_lookup(std::move(lookup))
{
    setWindowTitle(tr("Position Variable"));
    setModal(true);
    setWindowModality(Qt::ApplicationModal);
    auto* root = new QVBoxLayout(this);

    m_name = new QLineEdit(this);
    m_name->setObjectName(QStringLiteral("positionName"));
    m_name->setPlaceholderText(QStringLiteral("#PickPoint"));
    m_name->setText(lastName);
    root->addWidget(m_name);

    auto* coordinates = new QGridLayout;
    int row = 0;
    for (QDoubleSpinBox** spin : {&m_x, &m_y, &m_z})
    {
        const QString axis = QString(QLatin1Char("XYZ"[row]));
        *spin = new QDoubleSpinBox(this);
        (*spin)->setObjectName(QStringLiteral("position") + axis);
        (*spin)->setDecimals(3);
        (*spin)->setRange(-10000.0, 10000.0);
        (*spin)->setSingleStep(1.0);
        coordinates->addWidget(new QLabel(axis, this), row, 0);
        coordinates->addWidget(*spin, row, 1);
        ++row;
    }
    root->addLayout(coordinates);

    auto* buttons = new QHBoxLayout;
    auto* useCurrentButton = new QPushButton(tr("Use Current"), this);
    useCurrentButton->setObjectName(QStringLiteral("positionUseCurrent"));
    auto* loadButton = new QPushButton(tr("Load"), this);
    loadButton->setObjectName(QStringLiteral("positionLoad"));
    auto* saveButton = new QPushButton(tr("Save"), this);
    saveButton->setObjectName(QStringLiteral("positionSave"));
    auto* cancelButton = new QPushButton(tr("Cancel"), this);
    buttons->addWidget(useCurrentButton);
    buttons->addWidget(loadButton);
    buttons->addStretch();
    buttons->addWidget(saveButton);
    buttons->addWidget(cancelButton);
    root->addLayout(buttons);

    connect(useCurrentButton, &QPushButton::clicked, this, &PositionVariableDialog::useCurrent);
    connect(loadButton, &QPushButton::clicked, this, &PositionVariableDialog::load);
    connect(saveButton, &QPushButton::clicked, this, &PositionVariableDialog::save);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
}

QString PositionVariableDialog::name() const
{
    return PositionVariable::normalizedName(m_name->text());
}

QVector3D PositionVariableDialog::position() const
{
    return QVector3D(m_x->value(), m_y->value(), m_z->value());
}

void PositionVariableDialog::useCurrent()
{
    const std::optional<QVector3D> current = m_currentPosition ? m_currentPosition() : std::nullopt;
    if (!current)
    {
        QMessageBox::warning(this, tr("Robot Position"), tr("Robot position is not available yet."));
        return;
    }
    m_x->setValue(current->x());
    m_y->setValue(current->y());
    m_z->setValue(current->z());
}

void PositionVariableDialog::load()
{
    const QString variable = name();
    if (variable.isEmpty())
    {
        QMessageBox::warning(this, tr("Position Variable"), tr("Please enter a variable name."));
        return;
    }
    QVector3D point;
    if (!m_lookup || !PositionVariable::toVector(m_lookup(variable), &point))
    {
        QMessageBox::warning(this, tr("Position Variable"),
                             tr("Variable \"%1\" is missing or is not a 3D position.").arg(variable));
        return;
    }
    m_x->setValue(point.x());
    m_y->setValue(point.y());
    m_z->setValue(point.z());
}

void PositionVariableDialog::save()
{
    if (name().isEmpty())
    {
        QMessageBox::warning(this, tr("Position Variable"), tr("Please enter a variable name."));
        return;
    }
    accept();
}
