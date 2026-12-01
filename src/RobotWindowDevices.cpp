#include "UiTheme.h"
#include "CellRecovery.h"
#include "MultiCameraVisionWorkspace.h"
// Devices UI adapter. Worker and domain ownership stays in dedicated services.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include "SoftwareManager.h"
#include "ModernDialog.h"
#include "MouseJogDialog.h"
#include "SettingsManager.h"
#include "UnityTool.h"
#include <cmath>

QString RobotWindow::promptSerialPortPath(const QString& dialogTitle, const QString& defaultPath)
{
    QStringList items;
    for (const QSerialPortInfo& portInfo : QSerialPortInfo::availablePorts())
    {
        // Listing ports must not open/reset each controller merely to show a picker.
        items << portInfo.systemLocation() + " - " + portInfo.description();
    }

    const QString customOption = tr("Enter custom device path...");
    items << customOption;

    bool ok = false;
    QString item = QInputDialog::getItem(
        nullptr,
        dialogTitle,
        tr("Serial Ports:"),
        items,
        0,
        false,
        &ok,
        Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint
    );

    if (!ok || item.isEmpty())
        return QString();

    if (item == customOption)
    {
        bool ok2 = false;
        const QString path = QInputDialog::getText(
            nullptr,
            tr("Custom Serial Device"),
            tr("Device path:"),
            QLineEdit::Normal,
            defaultPath,
            &ok2,
            Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint
        ).trimmed();
        return ok2 ? path : QString();
    }

    const int separatorIndex = item.indexOf(" - ");
    return separatorIndex > -1 ? item.left(separatorIndex) : item.trimmed();
}

void RobotWindow::updateRobotConnectionControl()
{
    const bool pending = m_robotConnectionTimers.contains(ui->cbSelectedRobot->currentText());
    const bool cancelling = m_robotConnectionCancelling.contains(ui->cbSelectedRobot->currentText());
    const QString text = cancelling ? "Cancelling…" : (pending ? "Cancel" : (m_selectedRobotConnected ? "Disconnect" : "Connect"));
    const bool changed = ui->pbConnectRobot->text() != text;
    const QSignalBlocker blocker(ui->pbConnectRobot);
    ui->pbConnectRobot->setEnabled(!cancelling);
    if (changed) ui->pbConnectRobot->setIcon(QIcon(m_selectedRobotConnected ? ":/icon/connected.png" : ":/icon/disconnected.png"));
    ui->pbConnectRobot->setText(text);
    const auto message = pending || m_selectedRobotConnected ? QString() :
        m_robotConnectionMessages.value(ui->cbSelectedRobot->currentText());
    ui->pbConnectRobot->setToolTip(pending ? tr("Cancel this connection attempt") :
        m_selectedRobotConnected ? tr("Disconnect this robot") :
        message.isEmpty() ? tr("Connect this robot") : message);
    if (auto* label = ui->tRobot->findChild<QLabel*>("robotConnectionMessage")) {
        label->setText(message);
        label->setVisible(!message.isEmpty());
    }
}

void RobotWindow::finishRobotConnection(const QString& device, const QString& message)
{
    m_robotConnectionCancelling.remove(device);
    if (auto* timer = m_robotConnectionTimers.take(device)) {
        timer->stop();
        timer->deleteLater();
    }
    if (message.isEmpty()) m_robotConnectionMessages.remove(device);
    else m_robotConnectionMessages.insert(device, message);
    if (device == ui->cbSelectedRobot->currentText()) updateRobotConnectionControl();
    if (!message.isEmpty()) {
        SoftwareLog(device + ": " + message);
        statusBar()->showMessage(message, 10000);
    }
}

void RobotWindow::beginRobotConnection(const QString& device, const QString& address)
{
    if (qApp->property("deltaTraining").toBool() || DeviceManagerInstance->simulation()) {
        finishRobotConnection(device, "Training uses simulated devices. Restart without --training to connect hardware.");
        return;
    }
    if (m_robotConnectionTimers.contains(device)) return;
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(6000);
    m_robotConnectionTimers.insert(device, timer);
    connect(timer, &QTimer::timeout, this, [this, device] {
        emit ChangeDeviceState(device, false, "");
        const auto message = tr("Connection timed out. Check power, cable and serial port, then retry.");
        finishStartupConnection(device, message);
        finishRobotConnection(device, message);
    });
    updateRobotConnectionControl();
    timer->start();
    emit ChangeDeviceState(device, true, address);
}

void RobotWindow::ConnectRobot()
{
    if (DeviceManagerInstance->simulation() && DeviceManagerInstance->simulation()->customScene()) {
        emit ChangeDeviceState(ui->cbSelectedRobot->currentText(), !m_selectedRobotConnected, "Simulation");
        return;
    }
    const QString device = ui->cbSelectedRobot->currentText();
    if (m_robotConnectionTimers.contains(device)) {
        if (m_robotConnectionCancelling.contains(device)) return;
        m_robotConnectionCancelling.insert(device);
        updateRobotConnectionControl();
        emit ChangeDeviceState(device, false, "");
        statusBar()->showMessage("Cancelling connection…", 6000);
        return;
    }
    if (m_selectedRobotConnected) {
        emit ChangeDeviceState(device, false, "");
        return;
    }
    if (qApp->property("deltaTraining").toBool() || DeviceManagerInstance->simulation() ||
        ui->tbAutoScanRobot->isChecked()) {
        beginRobotConnection(device, "auto");
        return;
    }
    try {
        bool ok = false;
        const QString connectionType = QInputDialog::getItem(this, tr("Connection"), tr("Type:"),
            {"Serial", "Socket", "Orange Pi"}, 0, false, &ok);
        if (!ok || connectionType.isEmpty()) return;
        if (connectionType == "Socket" || connectionType == "Orange Pi") {
            const bool remoteSerial = connectionType == "Orange Pi";
            const QString address = QInputDialog::getText(this, tr("Socket Address"), tr("IP:PORT"),
                QLineEdit::Normal, remoteSerial ? "192.168.50.69:8855" : "127.0.0.1:8855", &ok).trimmed();
            if (ok && !address.isEmpty()) beginRobotConnection(device, remoteSerial ? "serial+tcp://" + address : address);
            return;
        }
        const QString port = promptSerialPortPath(tr("Serial Connection"));
        if (port.isEmpty()) return;
        const QString baud = QInputDialog::getText(this, tr("Select Baudrate"), tr("Baudrate:"),
            QLineEdit::Normal, "115200", &ok);
        if (!ok) return;
        bool valid = false;
        const int rate = baud.toInt(&valid);
        if (!valid || rate <= 0 || rate > 12000000) {
            finishRobotConnection(device, "Invalid serial baudrate");
            return;
        }
        VariableManager::instance().updateVarScoped(ProjectName, device + ".COM.Baudrate", rate);
        beginRobotConnection(device, port);
    } catch (const std::exception& e) {
        finishRobotConnection(device, tr("Connection failed: %1").arg(e.what()));
    } catch (...) {
        finishRobotConnection(device, "Connection failed");
    }
}

QString RobotWindow::selectedStartupDevice() const
{
    auto* page = ui->twDevices->currentWidget();
    if (!page) return {};
    for (auto* selector : {ui->cbSelectedRobot, ui->cbSelectedConveyor, ui->cbSelectedEncoder,
                           ui->cbSelectedSlider, ui->cbSelectedDevice}) {
        if (page->isAncestorOf(selector) && selector->currentText() != "+")
            return selector->currentText();
    }
    return {};
}

QString RobotWindow::startupAddress(const QString& device) const
{
    auto& variables = VariableManager::instance();
    const auto address = variables.getVarScoped(ProjectName, device + ".COM.Address",
        variables.getVarScoped(ProjectName, device + ".COM.Name")).toString().trimmed();
    if (address.isEmpty() || address.compare("NONE", Qt::CaseInsensitive) == 0 ||
        address.compare("auto", Qt::CaseInsensitive) == 0 || address == "Simulation")
        return {};
    return address;
}

void RobotWindow::initStartupConnectionControl()
{
    m_connectOnStartup = new QCheckBox(tr("Connect on startup"), ui->DeviceTabManagerWidget);
    m_connectOnStartup->setObjectName("deviceConnectOnStartup");
    ui->GeometryTabManagerLayout->insertWidget(0, m_connectOnStartup, 0, Qt::AlignLeft);
    connect(ui->twDevices, &QTabWidget::currentChanged, this, &RobotWindow::refreshStartupConnectionControl);
    for (auto* selector : {ui->cbSelectedRobot, ui->cbSelectedConveyor, ui->cbSelectedEncoder,
                           ui->cbSelectedSlider, ui->cbSelectedDevice})
        connect(selector, qOverload<int>(&QComboBox::currentIndexChanged),
                this, &RobotWindow::refreshStartupConnectionControl);
    connect(m_connectOnStartup, &QCheckBox::toggled, this, [this](bool enabled) {
        const auto device = selectedStartupDevice();
        if (device.isEmpty()) return;
        auto& variables = VariableManager::instance();
        variables.updateTypedVarScoped(ProjectName, device + ".COM.ConnectOnStartup", enabled);
        variables.scheduleSave();
        refreshStartupConnectionControl();
    });
    refreshStartupConnectionControl();
}

void RobotWindow::refreshStartupConnectionControl()
{
    if (!m_connectOnStartup) return;
    const auto device = selectedStartupDevice();
    m_connectOnStartup->setVisible(!device.isEmpty() && !DeviceManagerInstance->simulation() &&
                                       !qApp->property("deltaTraining").toBool());
    const QSignalBlocker block(m_connectOnStartup);
    m_connectOnStartup->setChecked(VariableManager::instance()
        .getVarScoped(ProjectName, device + ".COM.ConnectOnStartup", false).toBool());
    const auto address = device.isEmpty() ? QString() : startupAddress(device);
    const bool pending = m_startupConnecting.contains(device);
    m_connectOnStartup->setText(pending ? tr("Connecting…") : tr("Connect on startup"));
    m_connectOnStartup->setEnabled(!pending);
    const auto error = m_startupConnectionErrors.value(device);
    m_connectOnStartup->setToolTip(!error.isEmpty() ? error :
        address.isEmpty() ? tr("Connect this device once to save its address.") :
        tr("Open %1 using its saved connection when the app starts.").arg(device));
}

void RobotWindow::restoreStartupConnections()
{
    if (m_shutdownStarted || qApp->property("deltaTraining").toBool() ||
        qApp->property("deltaDeploymentCheck").toBool() ||
        DeviceManagerInstance->simulation() || !m_recovery->snapshot()["ownsCell"].toBool())
        return;

    auto& variables = VariableManager::instance();
    for (const QString& kind : {QStringLiteral("robot"), QStringLiteral("conveyor"),
                                 QStringLiteral("encoder"), QStringLiteral("slider"), QStringLiteral("device")}) {
        for (int id = 0; id < DeviceManager::MaxDevicesPerType; ++id) {
            const QString device = kind + QString::number(id);
            if (!variables.getVarScoped(ProjectName, device + ".COM.ConnectOnStartup", false).toBool() ||
                variables.getVarScoped(ProjectName, device + ".Connected", false).toBool() ||
                m_startupConnecting.contains(device) || m_robotConnectionTimers.contains(device))
                continue;
            const auto address = startupAddress(device);
            m_startupConnecting.insert(device);
            if (address.isEmpty()) {
                finishStartupConnection(device, tr("Connect this device once to save its address."));
                continue;
            }
            if (kind == "robot")
                beginRobotConnection(device, address);
            else
                emit ChangeDeviceState(device, true, address);
        }
    }
    refreshStartupConnectionControl();
    if (m_multiCameraVision) m_multiCameraVision->startConfiguredCameras();
}

void RobotWindow::finishStartupConnection(const QString& device, const QString& error)
{
    if (!m_startupConnecting.remove(device)) return;
    if (error.isEmpty()) {
        m_startupConnectionErrors.remove(device);
    } else {
        m_startupConnectionErrors.insert(device, error);
        SoftwareLog(tr("%1 startup connection: %2").arg(device, error));
        statusBar()->showMessage(tr("%1: %2").arg(device, error), 10000);
    }
    refreshStartupConnectionControl();
}

void RobotWindow::ChangeSelectedRobot(int id)
{
    if (ui->cbSelectedRobot->currentText() == "+")
    {
        QStandardItemModel *model = qobject_cast<QStandardItemModel*>(ui->cbSelectedRobot->model());
        QStandardItem *item = model->item(id);
        item->setText(QString("robot") + QString::number(id));

        RobotPara robotPara;
        RobotParameters.append(robotPara);

        ui->cbSelectedRobot->addItem("+");
    }

    QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                              Qt::QueuedConnection,
                              Q_ARG(int, DeviceManager::ROBOT), Q_ARG(int, id));
    RbID = id;
    if (isRobotParametersValid()) {
        const float step = RobotParameters[RbID].Step;
        for (auto* button : ui->jogStepGroup->buttons()) {
            if (button->text().toFloat() == step) {
                button->setChecked(true);
                break;
            }
        }
    }
    m_selectedRobotConnected = false;
    updateRobotConnectionControl();
    updateHomeAvailability();

    QMetaObject::invokeMethod(DeviceManagerInstance, "RequestDeviceInfo", Qt::QueuedConnection, Q_ARG(int, DeviceManager::ROBOT));

    // Load robot settings for the newly selected robot
    LoadRobotSettings();
}

void RobotWindow::ChangeRobotDOF(int id)
{
    // DOF is a host-side presentation setting. In Delta X 3 firmware,
    // M60/M61/M62 modify W/U/gripper calibration and persist it. Those
    // commands must never be emitted when the displayed axis count changes.
    if (!isLoadingSettings)
    {
        int currentRobotId = ui->cbSelectedRobot->currentIndex();
        QString robotPrefix = ProjectName + ".robot" + QString::number(currentRobotId);
        VariableManager::instance().updateVar(robotPrefix + ".DOF", id);
    }
}

void RobotWindow::ChangeRobotModel(int id)
{
    QMetaObject::invokeMethod(DeviceManagerInstance, "SetRobotModel",
                              Qt::QueuedConnection,
                              Q_ARG(int, ui->cbSelectedRobot->currentIndex()),
                              Q_ARG(QString, ui->cbRobotModel->currentText()));

    if (id == 0 || id == 1)
    {
        ui->gbX1->setVisible(true);
        ui->gbOutputXS->setVisible(false);
        ui->gbInputXS->setVisible(false);
        ui->gbOutputX3->setVisible(false);
        ui->gbInputX3->setVisible(false);
    }
    else if (id == 2)
    {
        ui->gbX1->setVisible(false);
        ui->gbOutputXS->setVisible(false);
        ui->gbInputXS->setVisible(false);
        ui->gbOutputX3->setVisible(true);
        ui->gbInputX3->setVisible(true);
    }
    else if (id == 3 || ui->cbRobotModel->currentText().startsWith("Delta X S"))
    {
        ui->gbX1->setVisible(false);
        ui->gbOutputXS->setVisible(true);
        ui->gbInputXS->setVisible(true);
        ui->gbOutputX3->setVisible(false);
        ui->gbInputX3->setVisible(false);
    }

    // Save robot model setting to VariableManager (only if not loading)
    if (!isLoadingSettings)
    {
        int currentRobotId = ui->cbSelectedRobot->currentIndex();
        QString robotPrefix = ProjectName + ".robot" + QString::number(currentRobotId);
        VariableManager::instance().updateVar(robotPrefix + ".Model", id);
    }
}


void RobotWindow::UpdatePositionControl(RobotPara robotPara)
{
    RobotParameters[RbID] = robotPara;
}

void RobotWindow::ReceiveHomePosition(float x, float y, float z, float w, float u, float v)
{
    RobotParameters[RbID].X = RobotParameters[RbID].XHome = x;
    RobotParameters[RbID].Y = RobotParameters[RbID].YHome = y;
    RobotParameters[RbID].Z = RobotParameters[RbID].ZHome = z;
    RobotParameters[RbID].W = RobotParameters[RbID].WHome = w;
    RobotParameters[RbID].U = RobotParameters[RbID].UHome = u;
    RobotParameters[RbID].V = RobotParameters[RbID].VHome = v;

//    UpdateVariables(QString("X=%1;Y=%2;Z=%3;W=%4;U=%5;V=%6").arg(x).arg(y).arg(z).arg(w).arg(u).arg(v));
}

void RobotWindow::UpdateVelocity()
{
    QString value = ui->leVelocity->text();
    RobotParameters[RbID].Set("F", value.toFloat());
    UpdateVariable("F", value);
    emit Send(DeviceManager::ROBOT, QString("G01 F") + value);
}

void RobotWindow::UpdateAccel()
{
    QString value = ui->leAccel->text();
    RobotParameters[RbID].Set("A", value.toFloat());
    UpdateVariable("A", value);
    emit Send(DeviceManager::ROBOT, QString("M204 A") + ui->leAccel->text());
}

void RobotWindow::UpdateStartSpeed()
{
    QString value = ui->leStartSpeed->text();
    RobotParameters[RbID].Set("S", value.toFloat());
    UpdateVariable("S", value);
    emit Send(DeviceManager::ROBOT, QString("M205 S") + ui->leStartSpeed->text());
}

void RobotWindow::UpdateEndSpeed()
{
    QString value = ui->leEndSpeed->text();
    RobotParameters[RbID].Set("E", value.toFloat());
    UpdateVariable("E", value);
    emit Send(DeviceManager::ROBOT, QString("G01 E") + ui->leEndSpeed->text());
}

void RobotWindow::UpdateJerk()
{
    QString value = ui->leJerk->text();
    RobotParameters[RbID].Set("J", value.toFloat());
    UpdateVariable("J", value);
    emit Send(DeviceManager::ROBOT, QString("G01 J") + ui->leJerk->text());
}

void RobotWindow::AdjustGripperAngle(int angle)
{
    emit Send(DeviceManager::ROBOT, QString("M360 E1"));
    emit Send(DeviceManager::ROBOT, QString("M03 S") + QString::number(angle * 5));

	ui->lbGripperValue->setText(QString::number(angle * 5));
}

void RobotWindow::Grip()
{
    emit Send(DeviceManager::ROBOT, QString("M360 E1"));
	if (ui->pbGrip->text() == "Grip")
	{
		ui->pbGrip->setText("Release");
        emit Send(DeviceManager::ROBOT, QString("M03 S") + ui->leGripperMax->text());

		ui->hsGripperAngle->blockSignals(true);
		ui->hsGripperAngle->setValue(ui->leGripperMax->text().toInt() / 5);
		ui->hsGripperAngle->blockSignals(false);

		ui->lbGripperValue->setText(ui->leGripperMax->text());
	}
	else
	{
		ui->pbGrip->setText("Grip");
        emit Send(DeviceManager::ROBOT, QString("M03 S") + ui->leGripperMin->text());

		ui->hsGripperAngle->blockSignals(true);
		int vl = ui->leGripperMin->text().toInt() / 5;
		ui->hsGripperAngle->setValue(vl);
		ui->hsGripperAngle->blockSignals(false);

		ui->lbGripperValue->setText(ui->leGripperMin->text());

    }
}

void RobotWindow::MoveRobot(QString gcode)
{
    if (gcode.toUpper() == "G28")
    {
        return;
    }

    QString prefixS = "X Y Z W U V F A S E J";
    QStringList prefixs = prefixS.split(' ');

    foreach(QString prefix, prefixs)
    {
        QString value = GetValueInGcode(prefix, gcode);

        if (value != "")
        {
            UpdateVariable(prefix, value);
            RobotParameters[RbID].Set(prefix, value.toFloat());
        }
    }
}

void RobotWindow::MoveRobot(QString axis, float step)
{
    float value = RobotParameters[RbID].Get(axis) + step;
    RobotParameters[RbID].Set(axis, value);

    UpdateVariable(axis, QString::number(value));

    emit Send(DeviceManager::ROBOT, QString("G01 ") + axis + QString::number(value));
}

void RobotWindow::MoveRobotFollowObject(float x, float y, float angle)
{
//    emit Send(DeviceManager::ROBOT, QString("G01 X%1 Y%2 W%3").arg(x).arg(y).arg(angle));
    RobotParameters[RbID].X = x;
    RobotParameters[RbID].Y = y;

    UpdateVariable("X", QString::number(x));
    UpdateVariable("Y", QString::number(y));
    emit Send(DeviceManager::ROBOT, QString("G01 X%1 Y%2").arg(x).arg(y));
}


void RobotWindow::UpdateRobotPositionToUI()
{
    // Use safe access to RobotParameters
    if (!isRobotParametersValid()) {
        return; // Skip update if not ready
    }

    RobotPara currentParams = getSafeRobotParameters();

    DisablePositionUpdatingEvents();

    if (!ui->leX->hasFocus())
    {
        ui->leX->setText(QString::number(currentParams.X));
    }
    if (!ui->leY->hasFocus())
    {
        ui->leY->setText(QString::number(currentParams.Y));
    }
    if (!ui->leZ->hasFocus())
    {
        ui->leZ->setText(QString::number(currentParams.Z));
    }
    if (!ui->leW->hasFocus())
    {
        ui->leW->setText(QString::number(currentParams.W));
    }
    if (!ui->leU->hasFocus())
    {
        ui->leU->setText(QString::number(currentParams.U));
    }
    if (!ui->leV->hasFocus())
    {
        ui->leV->setText(QString::number(currentParams.V));
    }
    if (!ui->leVelocity->hasFocus())
    {
        ui->leVelocity->setText(QString::number(currentParams.F));
    }
    if (!ui->leAccel->hasFocus())
    {
        ui->leAccel->setText(QString::number(currentParams.A));
    }
    if (!ui->leJerk->hasFocus())
    {
        ui->leJerk->setText(QString::number(currentParams.J));
    }
    if (!ui->leStartSpeed->hasFocus())
    {
        ui->leStartSpeed->setText(QString::number(currentParams.S));
    }
    if (!ui->leEndSpeed->hasFocus())
    {
        ui->leEndSpeed->setText(QString::number(currentParams.E));
    }

    EnablePositionUpdatingEvents();
}

void RobotWindow::SetPump(bool value)
{
    emit Send(DeviceManager::ROBOT, QString("M360 E0"));
	if (value == true)
	{
        emit Send(DeviceManager::ROBOT, QString("M03"));
	}
	else
	{
        emit Send(DeviceManager::ROBOT, QString("M05"));
	}
}

void RobotWindow::SetLaser(bool value)
{
    emit Send(DeviceManager::ROBOT, QString("M360 E3"));
	if (value == true)
	{
        emit Send(DeviceManager::ROBOT, QString("M03"));
	}
	else
	{
        emit Send(DeviceManager::ROBOT, QString("M05"));
	}
}

void RobotWindow::Home()
{
    emit Send(DeviceManager::ROBOT, "G28");

//	ui->leX->setText(QString::number(Delta2DVisualizer->XHome));
//	ui->leY->setText(QString::number(Delta2DVisualizer->YHome));
//	ui->leZ->setText(QString::number(Delta2DVisualizer->ZHome));
//	ui->leW->setText(QString::number(Delta2DVisualizer->WHome));

//	Delta2DVisualizer->X = Delta2DVisualizer->XHome;
//	Delta2DVisualizer->Y = Delta2DVisualizer->YHome;
//	Delta2DVisualizer->Z = Delta2DVisualizer->ZHome;
//	Delta2DVisualizer->W = Delta2DVisualizer->WHome;

//	Delta2DVisualizer->ChangeXY(0, 0);
//    ui->vsZAdjsution->setValue(0);
}

void RobotWindow::SetOnOffOutput(bool result)
{
    QString widgetName = sender()->objectName();
    if (widgetName.indexOf("D") > -1 || widgetName.indexOf("R") > -1)
    {
        // R1, R2, ... D1, D2, ... checkbox

        QString outputName = widgetName.mid(2);
        if (outputName.indexOf("Dx") > -1)
        {
            outputName = ui->leDx->text();
        }
        if (outputName.indexOf("Rx") > -1)
        {
            outputName = ui->leRx->text();
        }

        if (result == true)
        {
            sendGcode("M03", outputName, "");
        }
        else
        {
            sendGcode("M05", outputName, "");
        }
    }
}

void RobotWindow::SetOutputX3(bool state)
{
    QString widgetName = sender()->objectName();
    if (widgetName.indexOf("X3D") > -1)
    {
        QString outputName = widgetName.mid(4);

        if (state == true)
        {
            sendGcode("M03", outputName, "");
        }
        else
        {
            sendGcode("M05", outputName, "");
        }
    }
}

void RobotWindow::SetValueOutput()
{
    // lePxValue, leSxValue, leP0Value, leS0Value, ...
    QLineEdit* leValue = qobject_cast<QLineEdit*>(sender());
    QString valueName = "W" + leValue->text();
    QString outputName = leValue->objectName().mid(2, leValue->objectName().indexOf("Value") - 2);

    sendGcode("M03", outputName, valueName);
}

void RobotWindow::RequestValueInput()
{
    // pbReadI0, pbReadI1, ... pbReadIx
    QString inputName = sender()->objectName().mid(6);
    QString inputID = inputName.mid(1);
    QCheckBox* cbInputType = (QCheckBox*)getObjectByName(sender()->parent(), QString("cbToggle") + inputID);
    QLineEdit* leDelay = (QLineEdit*)getObjectByName(sender()->parent(), QString("leA") + inputID + "Delay");
    QLineEdit* leInputName = (QLineEdit*)getObjectByName(sender()->parent(), QString("leAx"));

    if (inputName.indexOf("I") > - 1)
    {
        leInputName = (QLineEdit*)getObjectByName(sender()->parent(), QString("leIx"));
    }

    if (inputID == "x" && leInputName != NULL)
    {
        inputName = leInputName->text();
    }

    if (inputName.indexOf("I") > -1)
    {
        if (cbInputType->isChecked() == true)
        {
            emit Send(DeviceManager::ROBOT, "M08 " + inputName);
        }
        else
        {
            emit Send(DeviceManager::ROBOT, "M07 " + inputName);
        }
    }
    else
    {
        if (leDelay->text() == "")
        {
            emit Send(DeviceManager::ROBOT, "M08 " + inputName);
        }
        else
        {
            emit Send(DeviceManager::ROBOT, "M08 " + inputName + " W" + leDelay->text());
        }
    }

}

void RobotWindow::GetInputX3()
{
    QString inputName = sender()->objectName().mid(6, 2);
    QString inputID = inputName.mid(1);
    QCheckBox* cbInputType = (QCheckBox*)getObjectByName(sender()->parent(), QString("cbToggle") + inputID + QString("X3"));
    QLineEdit* leDelay = (QLineEdit*)getObjectByName(sender()->parent(), QString("leA") + inputID + "Delay" + QString("X3"));
    QLineEdit* leInputName;

    if (inputName.indexOf("I") > -1)
    {
        if (cbInputType->isChecked() == true)
        {
            emit Send(DeviceManager::ROBOT, "M08 " + inputName);
        }
        else
        {
            emit Send(DeviceManager::ROBOT, "M07 " + inputName);
        }
    }
    else
    {
        if (leDelay->text() == "")
        {
            emit Send(DeviceManager::ROBOT, "M08 " + inputName);
        }
        else
        {
            emit Send(DeviceManager::ROBOT, "M08 " + inputName + " W" + leDelay->text());
        }
    }
}

void RobotWindow::GetValueInput(QString response)
{
    response = response.replace("\n", "");
    response = response.replace("\r", "");

    // Ix Vy, Ax Vy, ...
    QString value = response.mid(response.indexOf("V") + 1);

    QString pinName = response.mid(1, response.indexOf(" V"));
    QString pin = response.mid(0, response.indexOf(" V"));
    UpdateVariable(pin, value);
    // lbI1Vlaue, lbIxValue, lbA0Value, lbAxValue
    QLabel* lbValue;

    if (response.indexOf("I") > - 1)
    {
        if (pinName.toInt() > 5)
        {
            lbValue = lbInputValues->at(6);
        }
        else
        {
            lbValue = lbInputValues->at(pinName.toInt());
        }
    }

    if (response.indexOf("A") > - 1)
    {
        if (pinName.toInt() > 1)
        {
            lbValue = lbInputValues->at(9);
        }

        else
        {
            lbValue = lbInputValues->at(pinName.toInt() + 7);
        }
    }

    lbValue->setText(value);
}

void RobotWindow::UpdateVariable(QString key, QVariant value)
{
    // Use optimized version
    updateVariableOptimized(key, value);
}

void RobotWindow::UpdateVariables(QString cmd)
{
    if (cmd.isEmpty())
        return;

    QStringList vars = cmd.split(';');
    QHash<QString, QVariant> batchUpdates;

    foreach(QString var, vars)
    {
        var = var.replace(" ", "");
        QStringList paras = var.split('=');
        if (paras.count() < 2)
            continue; // Skip invalid entries instead of returning

        batchUpdates[paras.at(0)] = paras.at(1);
    }

    // Batch update all variables at once
    if (!batchUpdates.isEmpty())
        updateVariablesOptimized(batchUpdates);
}

void RobotWindow::RespondVariableValue(QIODevice *s, QString name)
{
    QString value = VariableManager::instance().getVarScoped(ProjectName, name).toString() + '\n';

    s->write(value.toStdString().c_str(), value.size());
}

void RobotWindow::UpdateGcodeValueToDeviceUI(QString deviceName, QString gcode)
{
    if (deviceName == "Robot")
    {
        MoveRobot(gcode);
    }

    if (deviceName == "Conveyor")
    {
    }

    if (deviceName == "Slider")
    {
    }

    if (deviceName == "ExternalMCU")
    {
    }
}

void RobotWindow::ChangeConveyorType(int index)
{
    QString prefix = getSelectedDevicePrefix("Conveyor");
    updateVariableOptimized(prefix + "ConveyorType", index);

    ui->fConveyorX->setHidden(true);
    ui->fConveyorXHub->setHidden(true);
    ui->fConveyorCustom->setHidden(true);

    ui->leConveyorXAbsolutePosition->setEnabled(false);
//    ui->lbConveyorAbsolutePosition->setEnabled(false);
    ui->lbUnitOfConveyorMoving2->setEnabled(false);
    ui->pbMoveConveyorPosition->setEnabled(false);

    ui->leConveyorXPosition->setEnabled(false);
//    ui->lbConveyorPosition->setEnabled(false);
    ui->lbUnitOfConveyorMoving->setEnabled(false);
    ui->pbMoveConveyorByDistance->setEnabled(false);

    if (index == 0)
    {
        ui->fConveyorX->setHidden(false);

        ui->leConveyorXPosition->setEnabled(true);
//        ui->lbConveyorPosition->setEnabled(true);
        ui->lbUnitOfConveyorMoving->setEnabled(true);
        ui->pbMoveConveyorByDistance->setEnabled(true);
    }
    else if (index == 1)
    {
        ui->fConveyorX->setHidden(false);

        ui->leConveyorXAbsolutePosition->setEnabled(true);
//        ui->lbConveyorAbsolutePosition->setEnabled(true);
        ui->lbUnitOfConveyorMoving2->setEnabled(true);
        ui->pbMoveConveyorPosition->setEnabled(true);
    }
    else if (index == 2)
    {
        ui->fConveyorXHub->setHidden(false);
    }
    else
    {
        ui->fConveyorCustom->setHidden(false);
    }
}

void RobotWindow::ChangeSelectedConveyor(int id)
{
    if (ui->cbSelectedConveyor->currentText() == "+")
    {
        QStandardItemModel *model = qobject_cast<QStandardItemModel*>(ui->cbSelectedConveyor->model());
        QStandardItem *item = model->item(id);
        item->setText(QString::number(id));

        ui->cbSelectedConveyor->addItem("+");
    }

    QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                              Qt::QueuedConnection,
                              Q_ARG(int, DeviceManager::CONVEYOR), Q_ARG(int, id));

    QMetaObject::invokeMethod(DeviceManagerInstance, "RequestDeviceInfo", Qt::QueuedConnection, Q_ARG(int, DeviceManager::CONVEYOR));
}

void RobotWindow::ConnectEncoder()
{
    if (m_startupConnecting.contains(ui->cbSelectedEncoder->currentText())) return;
    if (DeviceManagerInstance->simulation() && DeviceManagerInstance->simulation()->customScene()) {
        emit ChangeDeviceState(ui->cbSelectedEncoder->currentText(), ui->pbConnectEncoder->text()=="Connect", "Simulation");
        return;
    }
    if (ui->pbConnectEncoder->text() != "Connect")
    {
        emit ChangeDeviceState(ui->cbSelectedEncoder->currentText(), false, "");
        return;
    }

    // Choose connection type for Encoder
    {
        QStringList connectionItems; connectionItems << "Serial" << "Socket";
        bool ok = false;
        QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok);
        if (!ok || connectionType.isEmpty()) return;
        if (connectionType == "Socket")
        {
            bool ok2 = false;
            QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "127.0.0.1:8857", &ok2);
            if (ok2 && !address.isEmpty())
            {
                emit ChangeDeviceState(ui->cbSelectedEncoder->currentText(), true, address);
            }
            return;
        }
    }

    const QString comName = promptSerialPortPath(tr("Serial Connection"));
    if (!comName.isEmpty())
    {
        bool ok2; Q_UNUSED(ok2);
        QString baudrate = QInputDialog::getText(nullptr, tr("Select Baudrate"), tr("Baudrate:"), QLineEdit::Normal, "115200", &ok2);
        bool validRate = false;
        const int selectedRate = baudrate.toInt(&validRate);
        if (!ok2 || !validRate || selectedRate <= 0 || selectedRate > 12000000) return;
        VariableManager::instance().updateVarScoped(ProjectName, ui->cbSelectedEncoder->currentText() + ".COM.Baudrate", selectedRate);
        emit ChangeDeviceState(ui->cbSelectedEncoder->currentText(), true, comName);
    }
}

void RobotWindow::ReadEncoder()
{
    int id = ui->cbSelectedEncoder->currentText().toInt();
    if (ui->cbEncoderType->currentText() == "Sub Encoder")
    {
        QString cmd = QString("M422 C%1").arg(id + 1);
        emit Send(DeviceManager::CONVEYOR, cmd);
    }
    if (ui->cbEncoderType->currentText() == "X Encoder")
    {
        emit Send(DeviceManager::ENCODER, "M317");
    }
    if (ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        QMetaObject::invokeMethod(TrackingManagerInstance->Trackings[id], "GetVirtualEncoderPosition", Qt::QueuedConnection);
    }
}

void RobotWindow::SetEncoderAutoRead()
{
    QString prefix = getSelectedDevicePrefix("Encoder");
    updateVariableOptimized(prefix + "Interval", ui->leEncoderInterval->text());

    int interval = ui->leEncoderInterval->text().toInt();
    int id = ui->cbSelectedEncoder->currentText().toInt();

    if (ui->cbEncoderType->currentText() == "Sub Encoder")
    {
        QString cmd = QString("M421 C%1:%2").arg(id + 1).arg(interval);
        emit Send(DeviceManager::CONVEYOR, cmd);
    }
    if (ui->cbEncoderType->currentText() == "X Encoder")
    {
        if (interval < 0)
            interval = 0;
        emit Send(DeviceManager::ENCODER, QString("M317 T%1").arg(interval));

        if (interval == 0)
            emit Send(DeviceManager::ENCODER, QString("M317").arg(interval));
    }
    if (ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        if (interval < 100 && interval > 0)
        {
            interval = 100;
            ui->leEncoderInterval->setText(QString::number(interval));
        }

        if (!TrackingManagerInstance || id < 0 ||
            id >= TrackingManagerInstance->Trackings.size())
            return;
        Tracking* tracking = TrackingManagerInstance->Trackings.at(id);
        if (interval > 0) {
            QMetaObject::invokeMethod(tracking, "StartVirtualEncoder", Qt::QueuedConnection,
                                      Q_ARG(int, interval));
        } else {
            QMetaObject::invokeMethod(tracking, "StopVirtualEncoder", Qt::QueuedConnection);
        }
    }
}

void RobotWindow::ResetEncoderPosition()
{
    QString interval = ui->leEncoderInterval->text();
    int selectedEncoderID = ui->cbSelectedEncoder->currentIndex();

    if (ui->cbEncoderType->currentText() == "Sub Encoder")
    {
        QString name = ui->cbSelectedEncoder->currentText();

        QString cmd = QString("M423 C%1").arg(name);
        emit Send(DeviceManager::CONVEYOR, cmd);
    }
    if (ui->cbEncoderType->currentText() == "X Encoder")
    {
        emit Send(DeviceManager::ENCODER, "M316 0");
//        ui->pbSetEncoderInterval->clicked(true);
    }
    if (ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        if (TrackingManagerInstance && selectedEncoderID >= 0 &&
            selectedEncoderID < TrackingManagerInstance->Trackings.size()) {
            QMetaObject::invokeMethod(
                TrackingManagerInstance->Trackings.at(selectedEncoderID),
                "ResetVirtualEncoder", Qt::QueuedConnection);
        }
    }
}

void RobotWindow::SetEncoderVelocity()
{
    QString prefix = ProjectName + "." + ui->cbSelectedEncoder->currentText() + ".";
    UpdateVariable(prefix + "EstimatedSpeed", ui->leEncoderVelocity->text().toDouble());
    int selectedEncoderID = ui->cbSelectedEncoder->currentIndex();

    if (TrackingManagerInstance && selectedEncoderID >= 0 &&
        selectedEncoderID < TrackingManagerInstance->Trackings.size()) {
        QMetaObject::invokeMethod(
            TrackingManagerInstance->Trackings.at(selectedEncoderID),
            "SetVirtualEncoderVelocity", Qt::QueuedConnection,
            Q_ARG(float, ui->leEncoderVelocity->text().toFloat()));
    }
}

void RobotWindow::CalibrateEncoder()
{
    if (ui->cbSelectedEncoder->currentText() == QStringLiteral("+")) {
        QMessageBox::warning(this, tr("Encoder calibration"), tr("Select an encoder first."));
        return;
    }
    if (ui->cbEncoderType->currentText() == QStringLiteral("Virtual Encoder")) {
        QMessageBox::information(this, tr("Encoder calibration"),
                                 tr("Virtual Encoder already uses millimetres. Set its velocity directly."));
        return;
    }

    const int id = getIDfromName(ui->cbSelectedEncoder->currentText());
    const QString prefix = QStringLiteral("encoder%1.Calibration.").arg(id);
    const float latestRaw = m_encoderLastRawPositions.value(id, ui->leEncoderCurrentPosition->text().toFloat());

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Calibrate %1").arg(ui->cbSelectedEncoder->currentText()));
    dialog.setMinimumWidth(500);
    QVBoxLayout* root = new QVBoxLayout(&dialog);
    QLabel* instructions = new QLabel(
        tr("1. Stop the conveyor and capture Start. 2. Move it a precisely measured distance. "
           "3. Capture End. The sign is controlled by Reverse direction."), &dialog);
    instructions->setWordWrap(true);
    root->addWidget(instructions);

    QFormLayout* form = new QFormLayout;
    auto rawRow = [&dialog, latestRaw](const QString& buttonText, QDoubleSpinBox*& editor,
                                       QPushButton*& captureButton) {
        QWidget* row = new QWidget(&dialog);
        QHBoxLayout* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        editor = new QDoubleSpinBox(row);
        editor->setRange(-1000000000.0, 1000000000.0);
        editor->setDecimals(4);
        editor->setValue(latestRaw);
        editor->setKeyboardTracking(false);
        captureButton = new QPushButton(buttonText, row);
        layout->addWidget(editor, 1);
        layout->addWidget(captureButton);
        return row;
    };
    QDoubleSpinBox* rawStart = nullptr;
    QDoubleSpinBox* rawEnd = nullptr;
    QPushButton* captureStart = nullptr;
    QPushButton* captureEnd = nullptr;
    form->addRow(tr("Raw start"), rawRow(tr("Use current"), rawStart, captureStart));
    form->addRow(tr("Raw end"), rawRow(tr("Use current"), rawEnd, captureEnd));

    QDoubleSpinBox* measuredDistance = new QDoubleSpinBox(&dialog);
    measuredDistance->setRange(0.001, 1000000.0);
    measuredDistance->setDecimals(4);
    measuredDistance->setValue(100.0);
    measuredDistance->setSuffix(tr(" mm"));
    measuredDistance->setKeyboardTracking(false);
    QCheckBox* reverse = new QCheckBox(tr("Reverse direction (raw increase means negative travel)"), &dialog);
    QLabel* preview = new QLabel(&dialog);
    preview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("Measured travel"), measuredDistance);
    form->addRow(QString(), reverse);
    form->addRow(tr("Calculated scale"), preview);
    root->addLayout(form);

    const bool currentValid = VariableManager::instance()
                                  .getVarScoped(ProjectName, prefix + QStringLiteral("IsValid"), false).toBool();
    QLabel* currentStatus = new QLabel(
        currentValid
            ? tr("Current profile: VALID, scale %1 mm/raw-unit")
                  .arg(VariableManager::instance()
                           .getVarScoped(ProjectName, prefix + QStringLiteral("Scale"), 1.0).toDouble(),
                       0, 'g', 10)
            : tr("Current profile: NOT CALIBRATED"),
        &dialog);
    UiTheme::setStatusRole(currentStatus, currentValid
        ? QStringLiteral("success") : QStringLiteral("warning"));
    root->addWidget(currentStatus);

    auto updatePreview = [rawStart, rawEnd, measuredDistance, reverse, preview]() {
        const double rawDelta = rawEnd->value() - rawStart->value();
        if (qAbs(rawDelta) <= 1.0e-9) {
            preview->setText(QObject::tr("Capture two different readings"));
            UiTheme::setStatusRole(preview, QStringLiteral("danger"));
            return;
        }
        const double signedDistance = measuredDistance->value() * (reverse->isChecked() ? -1.0 : 1.0);
        preview->setText(QObject::tr("%1 mm/raw-unit").arg(signedDistance / rawDelta, 0, 'g', 10));
        UiTheme::setStatusRole(preview, QStringLiteral("success"));
    };
    connect(captureStart, &QPushButton::clicked, this, [this, id, rawStart, updatePreview]() {
        rawStart->setValue(m_encoderLastRawPositions.value(id, rawStart->value()));
        updatePreview();
    });
    connect(captureEnd, &QPushButton::clicked, this, [this, id, rawEnd, updatePreview]() {
        rawEnd->setValue(m_encoderLastRawPositions.value(id, rawEnd->value()));
        updatePreview();
    });
    connect(rawStart, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dialog, updatePreview);
    connect(rawEnd, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dialog, updatePreview);
    connect(measuredDistance, QOverload<double>::of(&QDoubleSpinBox::valueChanged), &dialog, updatePreview);
    connect(reverse, &QCheckBox::toggled, &dialog, updatePreview);
    updatePreview();

    QDialogButtonBox* buttons = new QDialogButtonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const double rawDelta = rawEnd->value() - rawStart->value();
    if (qAbs(rawDelta) <= 1.0e-9) {
        QMessageBox::warning(this, tr("Encoder calibration"), tr("Start and end readings must be different."));
        return;
    }
    const double signedDistance = measuredDistance->value() * (reverse->isChecked() ? -1.0 : 1.0);
    const double scale = signedDistance / rawDelta;
    if (!qIsFinite(scale) || qFuzzyIsNull(scale)) {
        QMessageBox::warning(this, tr("Encoder calibration"), tr("Calculated scale is invalid."));
        return;
    }

    QHash<QString, QVariant> values;
    values.insert(prefix + QStringLiteral("SchemaVersion"), 1);
    values.insert(prefix + QStringLiteral("IsValid"), true);
    values.insert(prefix + QStringLiteral("Scale"), scale);
    values.insert(prefix + QStringLiteral("RawReference"), rawStart->value());
    values.insert(prefix + QStringLiteral("WorldReference"), 0.0);
    values.insert(prefix + QStringLiteral("RawDelta"), rawDelta);
    values.insert(prefix + QStringLiteral("MeasuredDistanceMm"), signedDistance);
    values.insert(prefix + QStringLiteral("EncoderType"), ui->cbEncoderType->currentText());
    values.insert(prefix + QStringLiteral("UpdatedAt"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    VariableManager::instance().updateBatchScoped(ProjectName, values);
    QMetaObject::invokeMethod(TrackingManagerInstance, "ReloadEncoderCalibration",
                              Qt::QueuedConnection, Q_ARG(int, id));
    statusBar()->showMessage(
        tr("%1 calibrated: %2 mm/raw-unit").arg(ui->cbSelectedEncoder->currentText())
            .arg(scale, 0, 'g', 10), 7000);
    SoftwareLog(tr("Encoder %1 calibration saved (scale=%2 mm/raw-unit)").arg(id).arg(scale, 0, 'g', 10));
}

float RobotWindow::applyEncoderCalibration(int id, float rawValue) const
{
    const QString prefix = QStringLiteral("encoder%1.Calibration.").arg(id);
    if (!VariableManager::instance()
             .getVarScoped(ProjectName, prefix + QStringLiteral("IsValid"), false).toBool())
        return rawValue;
    const double scale = VariableManager::instance()
                             .getVarScoped(ProjectName, prefix + QStringLiteral("Scale"), 1.0).toDouble();
    const double rawReference = VariableManager::instance()
                                    .getVarScoped(ProjectName, prefix + QStringLiteral("RawReference"), 0.0).toDouble();
    const double worldReference = VariableManager::instance()
                                      .getVarScoped(ProjectName, prefix + QStringLiteral("WorldReference"), 0.0).toDouble();
    const double calibrated = (rawValue - rawReference) * scale + worldReference;
    return qIsFinite(calibrated) ? static_cast<float>(calibrated) : rawValue;
}

void RobotWindow::OnEncoderPositionReceived(int id, float rawValue)
{
    m_encoderLastRawPositions.insert(id, rawValue);
    const float calibrated = applyEncoderCalibration(id, rawValue);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    double velocity = 0.0;
    if (m_encoderLastSampleEpochMs.contains(id)) {
        const qint64 elapsedMs = nowMs - m_encoderLastSampleEpochMs.value(id);
        if (elapsedMs > 0)
            velocity = (calibrated - m_encoderLastCalibratedPositions.value(id, calibrated))
                       * 1000.0 / static_cast<double>(elapsedMs);
    }
    m_encoderLastSampleEpochMs.insert(id, nowMs);
    m_encoderLastCalibratedPositions.insert(id, calibrated);

    const QString prefix = QString("Encoder.%1.").arg(id);
    QHash<QString, QVariant> encoderState;
    encoderState.insert(prefix + QStringLiteral("RawPosition"), rawValue);
    encoderState.insert(prefix + QStringLiteral("Position"), calibrated);
    encoderState.insert(prefix + QStringLiteral("Velocity"), qIsFinite(velocity) ? velocity : 0.0);
    encoderState.insert(prefix + QStringLiteral("LastUpdateAt"),
                        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    encoderState.insert(prefix + QStringLiteral("Fresh"), true);
    VariableManager::instance().updateBatchScoped(
        ProjectName, encoderState, VariableManager::Persistence::Runtime);

    if (ui->cbSelectedEncoder->currentText() == QStringLiteral("+") ||
        getIDfromName(ui->cbSelectedEncoder->currentText()) != id)
        return;
    ui->leEncoderCurrentPosition->setText(QString::number(calibrated, 'f', 4));
    if (ui->cbEncoderType->currentText() != "Virtual Encoder")
        CalculateEncoderVelocity(id, calibrated);
}

void RobotWindow::CalculateEncoderVelocity(int id, float value)
{
    Q_UNUSED(id)
    if (!encoderUpdateTimer.isValid()) {
        encoderLastValue = value;
        encoderUpdateTimer.start();
        return;
    }
    const qint64 elapsed = encoderUpdateTimer.restart();
    if (elapsed <= 0)
        return;
    const float velocity = (value - encoderLastValue) * 1000.0f / elapsed;
    encoderLastValue = value;
    if (qIsFinite(velocity))
        ui->leEncoderVelocity->setText(QString::number(velocity, 'f', 3));
}

void RobotWindow::UpdatePointPositionOnConveyor(QLineEdit *x, QLineEdit *y, float angle, float distance)
{
    QPointF point3;

    point3.setX(x->text().toFloat());
    point3.setY(y->text().toFloat());


    QLineF line;
    line.setP1(point3);
    line.setAngle(angle);

    if (distance == 0)
        return;

    line.setLength(distance);

    if (point3 == QPointF(0, 0))
    {
        float cosa = qCos(qDegreesToRadians(360 - angle));
        float sina = qSin(qDegreesToRadians(360 - angle));

        line.setP2(QPointF(distance * cosa, distance * sina));
    }

    float p2X = ((float)((int)(line.p2().x() * 100))) / 100;
    float p2Y = ((float)((int)(line.p2().y() * 100))) / 100;

    x->setText(QString::number(p2X));
    y->setText(QString::number(p2Y));
}

void RobotWindow::UpdateCursorPosition(float x, float y)
{
//	ui->lbXCursor->setText(QString::number(x));
//	ui->lbYCursor->setText(QString::number(y));
}

void RobotWindow::ConnectConveyor()
{
    if (m_startupConnecting.contains(ui->cbSelectedConveyor->currentText())) return;
    if (DeviceManagerInstance->simulation() && DeviceManagerInstance->simulation()->customScene()) {
        emit ChangeDeviceState(ui->cbSelectedConveyor->currentText(), ui->pbConveyorConnect->text()=="Connect", "Simulation");
        return;
    }
    if (ui->pbConveyorConnect->text() != "Connect")
    {
        emit ChangeDeviceState(ui->cbSelectedConveyor->currentText(), false, "");
        return;
    }

    // Choose connection type for Conveyor
    {
        QStringList connectionItems; connectionItems << "Serial" << "Socket";
        bool ok=false; QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok);
        if (!ok || connectionType.isEmpty()) return;
        if (connectionType == "Socket") {
            bool ok2=false; QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "127.0.0.1:8856", &ok2);
            if (ok2 && !address.isEmpty()) {
                emit ChangeDeviceState(ui->cbSelectedConveyor->currentText(), true, address);
            }
            return;
        }
    }

    const QString comName = promptSerialPortPath(tr("Serial Connection"));
    if (!comName.isEmpty())
    {
        bool ok2; Q_UNUSED(ok2);
        QString baudrate = QInputDialog::getText(nullptr, tr("Select Baudrate"), tr("Baudrate:"), QLineEdit::Normal, "115200", &ok2);
        bool validRate = false;
        const int selectedRate = baudrate.toInt(&validRate);
        if (!ok2 || !validRate || selectedRate <= 0 || selectedRate > 12000000) return;
        VariableManager::instance().updateVarScoped(ProjectName, ui->cbSelectedConveyor->currentText() + ".COM.Baudrate", selectedRate);
        emit ChangeDeviceState(ui->cbSelectedConveyor->currentText(), true, comName);
    }
}

void RobotWindow::SetConveyorMode(int mode)
{
    QString prefix = ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".";
    UpdateVariable(prefix + "ConveyorMode", mode);

    if (ui->cbConveyorType->currentText().contains("Desktop Conveyor"))
    {
        if (mode > 0)
            mode = 1;
        emit Send(DeviceManager::CONVEYOR, QString("M310 ") + QString::number(mode));
    }
    else
        emit Send(DeviceManager::CONVEYOR, QString("M310 ") + QString::number(3 - mode));
}

void RobotWindow::SetConveyorMovingMode(int mode)
{
    if (ui->cbConveyorType->currentText() == "Desktop Conveyor")
    {
        if (mode == 0)
        {
            ui->leConveyorXPosition->setEnabled(false);
        }
        else
        {
            ui->leConveyorXPosition->setEnabled(true);
        }
    }
    else if (ui->cbConveyorType->currentText() == "Conveyor Hub X")
    {
        mode = (mode == 0)?1:0;

        QComboBox *cb = qobject_cast<QComboBox *>(sender());
        if (cb == ui->cbSubConveyor1Mode)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M400 C1:") + QString::number(mode));
        }
        if (cb == ui->cbSubConveyor2Mode)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M400 C2:") + QString::number(mode));
        }
        if (cb == ui->cbSubConveyor3Mode)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M400 C3:") + QString::number(mode));
        }
    }
}

void RobotWindow::SetConveyorSpeed()
{
    QString prefix = ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".";
    UpdateVariable(prefix + "ConveyorSpeed", ui->leConveyorXSpeed->text());

    if (ui->cbLinkToConveyorX->isChecked() == true && ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        ui->leEncoderVelocity->setText(ui->leConveyorXSpeed->text());
        ui->pbSetEncoderVelocity->click();
    }

    if (ui->cbConveyorType->currentText() == "Desktop Conveyor")
    {
        if (ui->cbConveyorMode->currentIndex() == 1)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M311 ") + ui->leConveyorXSpeed->text());
        }
        else if (ui->cbConveyorMode->currentIndex() == 2)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M313 ") + ui->leConveyorXSpeed->text());
        }
    }
    else if (ui->cbConveyorType->currentText() == "X Conveyor")
    {
        if (ui->cbConveyorMode->currentIndex() == 1)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M311 ") + ui->leConveyorXSpeed->text());
        }
        else if (ui->cbConveyorMode->currentIndex() == 2)
        {
            emit Send(DeviceManager::CONVEYOR, QString("M313 ") + ui->leConveyorXSpeed->text());
        }
    }
    else if (ui->cbConveyorType->currentText() == "Conveyor Hub X")
    {
        QLineEdit *le = qobject_cast<QLineEdit *>(sender());

        if (le == ui->leSubConveyor1Speed)
        {
            QString speed = ui->leSubConveyor1Speed->text();

            if (ui->cbSubConveyor1Mode->currentText() == "Continuous")
            {

                emit Send(DeviceManager::CONVEYOR, QString("M401 C1:") + speed);
            }
            else
            {
                emit Send(DeviceManager::CONVEYOR, QString("M402 C1:") + speed);
            }

        }
        if (le == ui->leSubConveyor2Speed)
        {
            QString speed = ui->leSubConveyor2Speed->text();

            if (ui->cbSubConveyor2Mode->currentText() == "Continuous")
            {

                emit Send(DeviceManager::CONVEYOR, QString("M401 C2:") + speed);
            }
            else
            {
                emit Send(DeviceManager::CONVEYOR, QString("M402 C2:") + speed);
            }

        }
        if (le == ui->leSubConveyor3Speed)
        {
            QString speed = ui->leSubConveyor3Speed->text();

            if (ui->cbSubConveyor3Mode->currentText() == "Continuous")
            {

                emit Send(DeviceManager::CONVEYOR, QString("M401 C3:") + speed);
            }
            else
            {
                emit Send(DeviceManager::CONVEYOR, QString("M402 C3:") + speed);
            }

        }

    }
}

void RobotWindow::StopConveyor()
{
    ui->leConveyorXSpeed->setText("0");
    SetConveyorSpeed();
}

void RobotWindow::ForwardConveyor()
{
    float speed = ui->leConveyorXSpeed->text().toFloat();
    if (speed == 0)
    {
        speed = 50;
    }

    speed = abs(speed);
    ui->leConveyorXSpeed->setText(QString::number(speed));

    SetConveyorSpeed();
}

void RobotWindow::BackwardConveyor()
{
    float speed = ui->leConveyorXSpeed->text().toFloat();
    if (speed == 0)
    {
        ui->leConveyorXSpeed->setText("50");
        speed = 50;
    }

    speed = abs(speed) * -1;

    ui->leConveyorXSpeed->setText(QString::number(speed));
    SetConveyorSpeed();
}

void RobotWindow::SetConveyorPosition()
{
    QString prefix = ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".";
    UpdateVariable(prefix + "ConveyorPosition", ui->leConveyorXPosition->text());

    if (ui->cbLinkToConveyorX->isChecked() == true && ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        float moving = ui->leConveyorXPosition->text().toFloat();
        float currentPos = ui->leEncoderCurrentPosition->text().toFloat() + moving;
        ui->leEncoderCurrentPosition->setText(QString::number(currentPos));

        if (TrackingManagerInstance && !TrackingManagerInstance->Trackings.isEmpty()) {
            QMetaObject::invokeMethod(
                TrackingManagerInstance->Trackings.at(0),
                "SetVirtualEncoderPosition", Qt::QueuedConnection,
                Q_ARG(float, currentPos));
        }
    }

    if (ui->cbConveyorType->currentText() == "Desktop Conveyor")
    {
        emit Send(DeviceManager::CONVEYOR, QString("M312 ") + ui->leConveyorXPosition->text());
    }
    else if (ui->cbConveyorType->currentText() == "Conveyor Hub X")
    {
        QLineEdit *le = qobject_cast<QLineEdit *>(sender());

        if (le == ui->leSubConveyor1Position)
        {
            QString position = ui->leSubConveyor1Position->text();
            emit Send(DeviceManager::CONVEYOR, QString("M403 C1:") + position);
        }
        if (le == ui->leSubConveyor2Position)
        {
            QString position = ui->leSubConveyor2Position->text();
            emit Send(DeviceManager::CONVEYOR, QString("M403 C2:") + position);
        }
        if (le == ui->leSubConveyor3Position)
        {
            QString position = ui->leSubConveyor3Position->text();
            emit Send(DeviceManager::CONVEYOR, QString("M403 C3:") + position);
        }
    }
}

void RobotWindow::SetConveyorAbsolutePosition()
{
    QString prefix = ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".";
    UpdateVariable(prefix + "ConveyorAbsolutePosition", ui->leConveyorXAbsolutePosition->text());

    if (ui->cbConveyorType->currentText() == "X Conveyor")
    {
        emit Send(DeviceManager::CONVEYOR, QString("M312 ") + ui->leConveyorXAbsolutePosition->text());
    }
}

void RobotWindow::TriggedCustomConveyor()
{
    QObject *senderObj = sender(); // L?y d?i tu?ng k�ch ho?t

    if (qobject_cast<QPushButton*>(senderObj) == ui->pbStartCustomConveyor1 || qobject_cast<QLineEdit*>(senderObj) == ui->pbStartCustomConveyor1Command)
    {
        submitManualDeviceCommand(ui->pbStartCustomConveyor1Command->text(),
                                  QStringLiteral("manual/custom-conveyor"));

    }
    else if (qobject_cast<QPushButton*>(senderObj) == ui->pbStartCustomConveyor2 || qobject_cast<QLineEdit*>(senderObj) == ui->pbStartCustomConveyor2Command)
    {
        submitManualDeviceCommand(ui->pbStartCustomConveyor2Command->text(),
                                  QStringLiteral("manual/custom-conveyor"));
    }
    else if (qobject_cast<QPushButton*>(senderObj) == ui->pbStartCustomConveyor3 || qobject_cast<QLineEdit*>(senderObj) == ui->pbStartCustomConveyor3Command)
    {
        submitManualDeviceCommand(ui->pbStartCustomConveyor3Command->text(),
                                  QStringLiteral("manual/custom-conveyor"));
    }
    if (qobject_cast<QPushButton*>(senderObj) == ui->pbStopCustomConveyor1 || qobject_cast<QLineEdit*>(senderObj) == ui->pbStopCustomConveyor1Command)
    {
        submitManualDeviceCommand(ui->pbStopCustomConveyor1Command->text(),
                                  QStringLiteral("manual/custom-conveyor"));

    } else if (qobject_cast<QPushButton*>(senderObj) == ui->pbStopCustomConveyor2 || qobject_cast<QLineEdit*>(senderObj) == ui->pbStopCustomConveyor2Command)
    {
        submitManualDeviceCommand(ui->pbStopCustomConveyor2Command->text(),
                                  QStringLiteral("manual/custom-conveyor"));
    } else if (qobject_cast<QPushButton*>(senderObj) == ui->pbStopCustomConveyor3 || qobject_cast<QLineEdit*>(senderObj) == ui->pbStopCustomConveyor3Command)
    {
        submitManualDeviceCommand(ui->pbStopCustomConveyor3Command->text(),
                                  QStringLiteral("manual/custom-conveyor"));
    }
}

void RobotWindow::ProcessShortcutKey()
{

}

void RobotWindow::ChangeEncoderType(int index)
{
    QString prefix = ProjectName + "." + ui->cbSelectedEncoder->currentText() + ".";
    UpdateVariable(prefix + "EncoderType", index);

    ui->pbConnectEncoder->setHidden(true);
    ui->pbSetEncoderVelocity->setHidden(true);
    ui->cbLinkToConveyorX->setHidden(true);
    ui->cbConveyorLinkToEncoder->setHidden(true);
    int selectedEncoderID = ui->cbSelectedEncoder->currentIndex();
    if (!TrackingManagerInstance || selectedEncoderID < 0 ||
        selectedEncoderID >= TrackingManagerInstance->Trackings.size())
        return;
    Tracking* tracking = TrackingManagerInstance->Trackings.at(selectedEncoderID);
    if (ui->cbEncoderType->currentText() == "X Encoder")
    {
        ui->cbLinkToConveyorX->setHidden(false);
        ui->cbConveyorLinkToEncoder->setHidden(false);
        ui->pbConnectEncoder->setHidden(false);
        ui->pbSetEncoderVelocity->setHidden(true);

        QMetaObject::invokeMethod(tracking, "SetEncoderSourceType", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("X Encoder")));
    }
    else if (ui->cbEncoderType->currentText() == "Sub Encoder")
    {
        ui->pbConnectEncoder->setHidden(false);
        ui->pbSetEncoderVelocity->setHidden(true);
        QMetaObject::invokeMethod(tracking, "SetEncoderSourceType", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("Sub Encoder")));
    }
    else if (ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        QMetaObject::invokeMethod(tracking, "SetEncoderSourceType", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("Virtual Encoder")));
        ui->cbLinkToConveyorX->setHidden(false);
        ui->cbConveyorLinkToEncoder->setHidden(false);
        ui->pbSetEncoderVelocity->setHidden(false);
    }
}

void RobotWindow::ChangeConveyorLinkToEncoder(int state)
{
    QString prefix = ProjectName + "." + ui->cbSelectedEncoder->currentText() + ".";
    UpdateVariable(prefix + "ConveyorLinkToEncoder", state);

    if(state == Qt::Checked)
    {
        int conid = getIDfromName(ui->cbConveyorLinkToEncoder->currentText());
        int enid = getIDfromName(ui->cbSelectedEncoder->currentText());

        QMetaObject::invokeMethod(DeviceManagerInstance,
                                  "SetEncoderLinkedConveyor", Qt::QueuedConnection,
                                  Q_ARG(int, enid), Q_ARG(int, conid));
        ui->pbConnectEncoder->setHidden(true);
    } else
    {
        int enid = getIDfromName(ui->cbSelectedEncoder->currentText());

        QMetaObject::invokeMethod(DeviceManagerInstance,
                                  "SetEncoderLinkedConveyor", Qt::QueuedConnection,
                                  Q_ARG(int, enid), Q_ARG(int, -1));
        ui->pbConnectEncoder->setHidden(false);
    }
}

/*!
After software send image to external script. AI will detect objects and send info back to software
 */


void RobotWindow::StartScheduledEncoder()
{
    if (ui->pbStartScheduledEncoder->text() == "Start")
    {
        scheduledStartEncoderValue = ui->leEncoderCurrentPosition->text().toFloat();
        isScheduledEncoder = true;
        ui->pbStartScheduledEncoder->setText("Stop");
    }
    else
    {
        isScheduledEncoder = false;
        ui->pbStartScheduledEncoder->setText("Start");
    }

}

void RobotWindow::ConnectSliding()
{
    if (m_startupConnecting.contains(ui->cbSelectedSlider->currentText())) return;
    if (ui->pbSlidingConnect->text() != "Connect")
    {
        emit ChangeDeviceState(ui->cbSelectedSlider->currentText(), false, "");
        return;
    }

    // Choose connection type for Slider
    {
        QStringList connectionItems; connectionItems << "Serial" << "Socket";
        bool ok=false; QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok);
        if (!ok || connectionType.isEmpty()) return;
        if (connectionType == "Socket") {
            bool ok2=false; QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "127.0.0.1:8858", &ok2);
            if (ok2 && !address.isEmpty()) {
                emit ChangeDeviceState(ui->cbSelectedSlider->currentText(), true, address);
            }
            return;
        }
    }

    const QString comName = promptSerialPortPath(tr("Serial Connection"));
    if (!comName.isEmpty())
    {
        bool ok2; Q_UNUSED(ok2);
        QString baudrate = QInputDialog::getText(nullptr, tr("Select Baudrate"), tr("Baudrate:"), QLineEdit::Normal, "115200", &ok2);
        bool validRate = false;
        const int selectedRate = baudrate.toInt(&validRate);
        if (!ok2 || !validRate || selectedRate <= 0 || selectedRate > 12000000) return;
        VariableManager::instance().updateVarScoped(ProjectName, ui->cbSelectedSlider->currentText() + ".COM.Baudrate", selectedRate);
        emit ChangeDeviceState(ui->cbSelectedSlider->currentText(), true, comName);
    }
}

void RobotWindow::GoHomeSliding()
{
    emit Send(DeviceManager::SLIDER, "M320");
}

void RobotWindow::DisableSliding()
{
    emit Send(DeviceManager::SLIDER, "M323");
}

void RobotWindow::SetSlidingSpeed()
{
    emit Send(DeviceManager::SLIDER, QString("M321 ") + ui->leSlidingSpeed->text());
}

void RobotWindow::SetSlidingPosition()
{
    emit Send(DeviceManager::SLIDER, QString("M322 ") + ui->leSlidingPosition->text());
}

void RobotWindow::ConnectExternalMCU()
{
    if (m_startupConnecting.contains(ui->cbSelectedDevice->currentText())) return;
    if (ui->pbExternalControllerConnect->text() != "Connect")
    {
        emit ChangeDeviceState(ui->cbSelectedDevice->currentText(), false, "");
        return;
    }

    // Ask for connection type (COM or WIFI)
    QStringList connectionItems;
    connectionItems << "Serial" << "Socket";
    bool ok = false;
    QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok);
    if (!ok || connectionType.isEmpty()) return;

    if (connectionType == "Socket")
    {
        bool ok2 = false;
        QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "127.0.0.1:8859", &ok2);
        if (ok2 && !address.isEmpty())
        {
            emit ChangeDeviceState(ui->cbSelectedDevice->currentText(), true, address);
        }
        return;
    }

    const QString comName = promptSerialPortPath(tr("Serial Connection"));
    if (!comName.isEmpty())
    {
        bool ok2;
        QString baudrate = QInputDialog::getText(nullptr, tr("Select Baudrate"), tr("Baudrate:"), QLineEdit::Normal, "115200", &ok2);
        if (ok2 && !baudrate.isEmpty())
        {
            bool validRate = false;
        const int selectedRate = baudrate.toInt(&validRate);
        if (!ok2 || !validRate || selectedRate <= 0 || selectedRate > 12000000) return;
        VariableManager::instance().updateVarScoped(ProjectName, ui->cbSelectedDevice->currentText() + ".COM.Baudrate", selectedRate);
        emit ChangeDeviceState(ui->cbSelectedDevice->currentText(), true, comName);
        }
    }

}

void RobotWindow::TransmitTextToExternalMCU()
{
    emit Send(DeviceManager::DEVICE, ui->leTransmitToMCU->text());
	ui->leTransmitToMCU->setText("");
}

void RobotWindow::DisplayTextFromExternalMCU(QString text)
{
    QString lastText = ui->teReceiveFromMCU->toPlainText();
    if (lastText.split('\n').count() > 50)
        lastText = "";

    if (text[text.length() - 1] != '\n')
        text += '\n';

    ui->teReceiveFromMCU->setText(lastText + text);
    ui->teReceiveFromMCU->moveCursor(QTextCursor::End);
}

void RobotWindow::TerminalTransmit()
{
    QString msg = ui->leTerminal->text();

    if (SentCommands.count() > 500)
        SentCommands.clear();

    SentCommands.append(msg);

    QString target = ui->cbDeviceSender->currentText();

    if (target == "Software")
    {
        submitManualDeviceCommand(msg, QStringLiteral("manual/terminal"));
    }

    if (target == "Robot")
    {
        emit Send(DeviceManager::ROBOT, msg);
    }

    if (target == "Conveyor")
    {
        emit Send(DeviceManager::CONVEYOR, msg);
    }

    if (target == "Slider")
    {
        emit Send(DeviceManager::SLIDER, msg);
    }

    if (target == "External MCU")
    {
        emit Send(DeviceManager::DEVICE, msg);
    }

    if (target == "Encoder")
    {
        emit Send(DeviceManager::ENCODER, msg);
    }

	ui->leTerminal->setText("");
}
