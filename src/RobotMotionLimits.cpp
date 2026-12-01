#include "RobotWindow.h"
#include "DeviceCommandBroker.h"
#include "CellSupervisor.h"
#include "RunJournal.h"
#include "VariableManager.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include <QJsonArray>

void RobotWindow::RestoreRobotMotionLimits()
{
    QStringList issues;
    for (int i = 0; i < DeviceManager::MaxDevicesPerType; ++i) {
        const QString device = QStringLiteral("robot%1").arg(i);
        const auto saved = VariableManager::instance().getVarScoped(ProjectName, device + ".MotionLimits");
        if (!saved.isValid()) continue;
        QString error;
        if (saved.metaType().id() != QMetaType::QVariantMap ||
            !m_deviceCommandBroker->setRobotMotionLimits(device, QJsonObject::fromVariantMap(saved.toMap()), &error)) {
            if (error.isEmpty()) error = tr("Profile must be a typed object");
            m_deviceCommandBroker->blockRobotMotionLimits(device, error);
            issues.append(tr("%1: %2").arg(device, error));
        }
    }
    if (!issues.isEmpty()) m_cellSupervisor->ReportFault(tr("Invalid motion limits: %1").arg(issues.join("; ")));
}

void RobotWindow::ShowRobotMotionLimits()
{
    const QString device = selectedDeviceName(DeviceManager::ROBOT);
    const auto current = m_deviceCommandBroker->robotMotionLimits(device);
    QDialog dialog(this);
    dialog.setObjectName("robotMotionLimitsDialog");
    dialog.setWindowTitle(tr("Motion limits · %1").arg(device));
    dialog.setMinimumWidth(420);
    auto* root = new QVBoxLayout(&dialog);
    auto* header = new QHBoxLayout;
    auto* enabled = new QCheckBox(tr("Enabled"), &dialog);
    enabled->setObjectName("motionLimitsEnabled");
    enabled->setChecked(current.value("enabled").toBool());
    enabled->setToolTip(tr("Checks commanded endpoints in absolute coordinates. X/Y/Z use mm; W/U/V are joint angles in degrees. Enter measured limits for this robot. This does not calculate reachability, collisions or braking paths. Homing remains controlled by firmware. Arcs, relative moves, velocity jogging and driver SYNC are blocked while enabled."));
    auto* axes = new QSpinBox(&dialog);
    axes->setRange(3, 6);
    axes->setValue(current.value("axes").toInt(3));
    header->addWidget(enabled); header->addStretch(); header->addWidget(new QLabel(tr("Axes"), &dialog)); header->addWidget(axes);
    root->addLayout(header);
    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("Axis")), 0, 0);
    grid->addWidget(new QLabel(tr("Minimum")), 0, 1);
    grid->addWidget(new QLabel(tr("Maximum")), 0, 2);
    const QString names = "XYZWUV";
    QList<QDoubleSpinBox*> mins, maxs;
    const auto lo = current["min"].toArray(), hi = current["max"].toArray();
    for (int i = 0; i < 6; ++i) {
        auto* low = new QDoubleSpinBox(&dialog); auto* high = new QDoubleSpinBox(&dialog);
        for (auto* field : {low, high}) {
            field->setRange(-1000000, 1000000); field->setDecimals(3);
            field->setSuffix(i < 3 ? tr(" mm") : tr(" °"));
        }
        low->setObjectName("motionMin" + QString(names[i]));
        high->setObjectName("motionMax" + QString(names[i]));
        low->setValue(i < lo.size() ? lo[i].toDouble() : 0);
        high->setValue(i < hi.size() ? hi[i].toDouble() : 0);
        mins.append(low); maxs.append(high);
        grid->addWidget(new QLabel(QString(names[i]), &dialog), i + 1, 0);
        grid->addWidget(low, i + 1, 1); grid->addWidget(high, i + 1, 2);
    }
    auto update = [=] {
        for (int i = 0; i < 6; ++i) { mins[i]->setEnabled(enabled->isChecked() && i < axes->value()); maxs[i]->setEnabled(enabled->isChecked() && i < axes->value()); }
    };
    connect(axes, &QSpinBox::valueChanged, &dialog, update);
    connect(enabled, &QCheckBox::toggled, &dialog, update); update();
    root->addLayout(grid);
    auto* status = new QLabel(&dialog); status->setWordWrap(true); status->setTextFormat(Qt::PlainText);
    status->setText(m_deviceCommandBroker->robotMotionLimitsError(device)); root->addWidget(status);
    auto* actions = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, &dialog);
    auto* absolute = actions->addButton(tr("G90"), QDialogButtonBox::ActionRole);
    absolute->setToolTip(tr("Confirm absolute coordinate mode with the robot. Apply limits first; wait for Ok before moving. Homing, reconnecting and stopping require a new confirmation. Mouse Control and generated automation programs send G90 automatically."));
    connect(absolute, &QPushButton::clicked, &dialog, [=] {
        if (m_deviceCommandBroker->Submit("manual/limits", device, "G90", DeviceCommandBroker::Origin::Manual, true, 3000)) status->setText(tr("Waiting for robot…"));
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandRejected, &dialog,
            [=](const QString& owner, const QString&, const QString&, const QString& reason) { if (owner == "manual/limits") status->setText(reason); });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, &dialog,
            [=](const QString& owner, const QString&, const QString& response, quint64) {
        if (owner == "manual/limits") status->setText(m_deviceCommandBroker->absoluteModeConfirmed(device) ? tr("Absolute mode confirmed") : response);
    });
    connect(actions->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dialog, [=] {
        QJsonArray low, high;
        for (int i = 0; i < axes->value(); ++i) { low.append(mins[i]->value()); high.append(maxs[i]->value()); }
        const QJsonObject profile{{"enabled", enabled->isChecked()}, {"axes", axes->value()}, {"min", low}, {"max", high}};
        QString error;
        if (!m_deviceCommandBroker->setRobotMotionLimits(device, profile, &error)) { status->setText(error); return; }
        VariableManager::instance().updateTypedVarScoped(ProjectName, device + ".MotionLimits", profile.toVariantMap());
        VariableManager::instance().saveToQSettings();
        RunJournal::append(ProjectName, "robot.limits", {{"robot", device}, {"profile", profile}});
        status->setText(enabled->isChecked() ? tr("Saved · confirm G90 before moving") : tr("Saved · limits disabled"));
    });
    connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(actions);
    dialog.exec();
}
