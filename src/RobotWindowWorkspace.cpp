#include "AutomationSetupDialog.h"
#include "AutomationWorkflowDialog.h"
#include "FeederTrayDialog.h"
// Workspace UI adapter. Worker and domain ownership stays in dedicated services.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include "PluginManager.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionCameraSession.h"
#include "UnityTool.h"

void RobotWindow::LoadSettings()
{
    LoadRobotSettings();
    LoadExternalDeviceSettings();
    LoadObjectDetectorSetting();
    DeltaDrawingExporter->restoreParameters(
        VariableManager::instance().getVarScoped(ProjectName, "Drawing.Parameters").toMap());
//    LoadPluginSetting(setting);
}

void RobotWindow::LoadRobotSettings()
{
    // Set flag to prevent saving while loading
    isLoadingSettings = true;

    // Load robot model and DOF settings for the currently selected robot
    int currentRobotId = ui->cbSelectedRobot->currentIndex();
    QString robotPrefix = ProjectName + ".robot" + QString::number(currentRobotId);

    // Load robot model
    int savedModelIndex = VariableManager::instance().getVar(robotPrefix + ".Model", 0).toInt();
    if (savedModelIndex >= 0 && savedModelIndex < ui->cbRobotModel->count())
    {
        const QSignalBlocker blocker(ui->cbRobotModel);
        ui->cbRobotModel->setCurrentIndex(savedModelIndex);
        // Apply model changes without saving again
        ChangeRobotModel(savedModelIndex);
    }

    // Load robot DOF
    int savedDOFIndex = VariableManager::instance().getVar(robotPrefix + ".DOF", 0).toInt();
    if (savedDOFIndex >= 0 && savedDOFIndex < ui->cbRobotDOF->count())
    {
        const QSignalBlocker blocker(ui->cbRobotDOF);
        ui->cbRobotDOF->setCurrentIndex(savedDOFIndex);
    }

    // Reset flag after loading
    isLoadingSettings = false;
    isCameraLoaded = false;
}




void RobotWindow::LoadExternalDeviceSettings()
{
    //---- Conveyor -----
    QString prefix = ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".";

    ui->cbConveyorType->setCurrentIndex(VariableManager::instance().getVar(prefix + "ConveyorType").toInt());
    ui->cbConveyorMode->setCurrentIndex(VariableManager::instance().getVar(prefix + "ConveyorMode").toInt());
    ui->leConveyorXSpeed->setText(VariableManager::instance().getVar(prefix + "ConveyorSpeed").toString());
    ui->leConveyorXPosition->setText(VariableManager::instance().getVar(prefix + "ConveyorPosition").toString());
    ui->leConveyorXAbsolutePosition->setText(VariableManager::instance().getVar(prefix + "ConveyorAbsolutePosition").toString());

    //---- Encoder -----

    prefix = ProjectName + "." + ui->cbSelectedEncoder->currentText() + ".";

    ui->cbEncoderType->setCurrentIndex(VariableManager::instance().getVar(prefix + "EncoderType").toInt());
    Qt::CheckState checkState = static_cast<Qt::CheckState>(VariableManager::instance().getVar(prefix + "ConveyorLinkToEncoder").toInt());
    ui->cbLinkToConveyorX->setCheckState(checkState);
    ui->leEncoderInterval->setText(VariableManager::instance().getVar(prefix + "Interval").toString());
    auto& variables = VariableManager::instance();
    ui->leEncoderVelocity->setText(variables.getVar(prefix + "EstimatedSpeed", variables.getVar(prefix + "Velocity")).toString());

}



void RobotWindow::LoadObjectDetectorSetting()
{
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";

    ui->gvImageViewer->LoadSetting(prefix);

    //------------

    if (VariableManager::instance().getVar(prefix + "WarpEnable", false).toBool() == true)
    {
        ui->pbWarpTool->setChecked(true);
    }
    else
    {
        ui->pbWarpTool->setChecked(false);
    }

    if (VariableManager::instance().getVar(prefix + "CropEnable", false).toBool() == true)
    {
        ui->pbCropTool->setChecked(true);
    }
    else
    {
        ui->pbCropTool->setChecked(false);
    }

    EditImage(ui->pbWarpTool->isChecked(), ui->pbCropTool->isChecked());

//    QString imageSource = VariableManager::instance().getVar(prefix + "ImageSource", ui->cbSourceForImageProvider->currentText()).toString();
    QString imageSource = VariableManager::instance().getVar(prefix + "ImageSource", "source").toString();

    int index = ui->cbSourceForImageProvider->findText(imageSource);
    if (index < 0 ||
        (imageSource == QStringLiteral("Industrial Camera") &&
         !industrialCameraBackendAvailable)) {
        index = ui->cbSourceForImageProvider->findText(QStringLiteral("Webcam"));
        imageSource = QStringLiteral("Webcam");
        UpdateVariable(prefix + QStringLiteral("ImageSource"), imageSource);
    }
    ui->cbSourceForImageProvider->setCurrentIndex(index);

    ui->leCaptureInterval->setText(VariableManager::instance().getVar(prefix + "WebcamInterval", ui->leCaptureInterval->text()).toString());

    ui->leImageWidth->setText(VariableManager::instance().getVar(prefix + "ResizeWidth", ui->leImageWidth->text()).toString());
    ui->leImageHeight->setText(VariableManager::instance().getVar(prefix + "ResizeHeight", ui->leImageHeight->text()).toString());

    emit GotResizePara(cv::Size(ui->leImageWidth->text().toInt(), ui->leImageHeight->text().toInt()));

    bool IsCameraOpen = VariableManager::instance().getVar(prefix + "IsOpen", false).toBool();
    int cameraID = VariableManager::instance().getVar(prefix + "CameraID", 0).toInt();

//    if (IsCameraOpen == true)
//    {
//        if (imageSource == "Industrial Camera")
//        {
//            DeltaXPlugin* camera = industrialCameraPlugin;
//            QTimer::singleShot(2000, [camera, cameraID]() {
//                emit camera->RequestConnect(cameraID);
//            });
//        }
//        else if (imageSource == "Webcam")
//        {
//            QMetaObject::invokeMethod(CameraInstance, "OpenCamera", Qt::QueuedConnection, Q_ARG(int, cameraID));
//        }
//    }



//    Object& obj = ImageProcessingInstance->GetNode("GetObjectsNode")->GetInputObject();

//    obj.Width.Image = setting->value("ObjectWidth", obj.Width.Image).toFloat();
//    obj.Length.Image = setting->value("ObjectLength", obj.Length.Image).toFloat();

//    obj.Width.Real = setting->value("RealObjectWidth", ui->leWRec->text()).toFloat();
//    obj.Length.Real = setting->value("RealObjectLength", ui->leLRec->text()).toFloat();


//    obj.RangeWidth.Max.Image = setting->value("ImageMaxObjectWidth", ui->leMaxWRec->text()).toFloat();
//    obj.RangeWidth.Min.Image = setting->value("ImageMinObjectWidth", ui->leMinWRec->text()).toFloat();
//    obj.RangeLength.Max.Image = setting->value("ImageMaxObjectLength", ui->leMaxLRec->text()).toFloat();
//    obj.RangeLength.Min.Image = setting->value("ImageMinObjectLength", ui->leMinLRec->text()).toFloat();

//    ui->leWRec->setText(QString::number(obj.Width.Real));
//    ui->leLRec->setText(QString::number(obj.Length.Real));


//    obj.RangeWidth.Max.Real = setting->value("MaxObjectWidth", ui->leMaxWRec->text()).toFloat();
//    obj.RangeWidth.Min.Real = setting->value("MinObjectWidth", ui->leMinWRec->text()).toFloat();
//    obj.RangeLength.Max.Real = setting->value("MaxObjectLength", ui->leMaxLRec->text()).toFloat();
//    obj.RangeLength.Min.Real = setting->value("MinObjectLength", ui->leMinLRec->text()).toFloat();

//    ui->leMinWRec->setText(QString::number(obj.RangeWidth.Min.Real));
//    ui->leMaxWRec->setText(QString::number(obj.RangeWidth.Max.Real));
//    ui->leMinLRec->setText(QString::number(obj.RangeLength.Min.Real));
//    ui->leMaxLRec->setText(QString::number(obj.RangeLength.Max.Real));

//    emit GotOjectFilterInfo(obj);

//    ui->leObjectOverlay->setText(setting->value("TrackingError", ui->leObjectOverlay->text()).toString());


    ui->cbDetectingAlgorithm->setCurrentText(VariableManager::instance().getVar(prefix + "DetectAlgorithm", ui->cbDetectingAlgorithm->currentText()).toString());

    ui->lePythonUrl->setText(
        VariableManager::instance()
            .getVar(prefix + QStringLiteral("ExternalVision.Script"),
                    QStringLiteral("script-example/receive_image_json.py"))
            .toString());

    // Load model path setting (for future UI field)
    // QString savedModelPath = setting->value("ExternalScript/ModelPath", "").toString();
    // if (!savedModelPath.isEmpty()) {
    //     qDebug() << "Loaded model path from settings:" << savedModelPath;
    // }
    ui->cbImageSource->setCurrentText(VariableManager::instance().getVar(prefix + "ImageSource", ui->cbImageSource->currentText()).toString());

    // Push thresholds from UI to current tracking instance
    if (TrackingManagerInstance)
    {
        int idx = ui->cbSelectedTracking->currentIndex();
        if (idx >= 0 && idx < TrackingManagerInstance->Trackings.count())
        {
            QMetaObject::invokeMethod(
                TrackingManagerInstance->Trackings.at(idx),
                "SetAssociationThresholds", Qt::QueuedConnection,
                Q_ARG(float, ui->leIoUThreshold->text().toFloat()),
                Q_ARG(float, ui->leDistanceThreshold->text().toFloat()));
        }
    }

//    ui->leEdgeThreshold->setText(setting->value("EdgeThreshold", ui->leEdgeThreshold->text()).toString());
//    ui->leCenterThreshold->setText(setting->value("CenterThreshold", ui->leCenterThreshold->text()).toString());
//    ui->leMinRadius->setText(setting->value("MinRadius", ui->leMinRadius->text()).toString());
//    ui->leMaxRadius->setText(setting->value("MaxRadius", ui->leMaxRadius->text()).toString());

//    ParameterPanel->RequestValue();

//    setting->endGroup();
}

void RobotWindow::LoadDrawingSetting(QSettings *setting)
{
    if (setting && DeltaDrawingExporter) DeltaDrawingExporter->LoadSettings(setting);
}

void RobotWindow::LoadPluginSetting(QSettings *setting)
{
    if (!setting || !m_pluginManager) {
        qWarning() << "Cannot load plugin settings: null parameters";
        return;
    }
    m_pluginManager->loadSettings(*setting, ProjectName);
}

QJsonArray RobotWindow::programSnapshot() const
{
    QJsonArray programs;
    const int selected = ui->cbProgramThreadID->currentIndex();
    for (int i = 0; i < GcodeScripts.size(); ++i) {
        programs.append(QJsonObject{{"name", ui->cbProgramThreadID->itemText(i)},
            {"source", i == selected ? ui->pteGcodeArea->toPlainText() : GcodeScripts.at(i)->GetGcodeScript()},
            {"path", GcodeScripts.at(i)->GetProgramPath()}});
    }
    return programs;
}

void RobotWindow::restorePrograms(const QJsonArray& programs)
{
    if (programs.isEmpty() || programs.size() > 64) return;
    QSignalBlocker blocker(ui->cbProgramThreadID);
    for (int i = 0; i < programs.size(); ++i) {
        const auto program = programs.at(i).toObject();
        if (i >= GcodeScripts.size()) {
            AddScriptThread();
            ui->cbProgramThreadID->insertItem(ui->cbProgramThreadID->count() - 1, "program" + QString::number(i));
        }
        GcodeScripts.at(i)->SetGcodeScript(program["source"].toString());
        GcodeScripts.at(i)->SetProgramPath(program["path"].toString());
        ui->cbProgramThreadID->setItemText(i, program["name"].toString("program" + QString::number(i)));
    }
    ui->cbProgramThreadID->setCurrentIndex(0);
    LoadScriptThread();
}

void RobotWindow::saveWorkspace()
{
    // Capture edits synchronously: a parent window closing need not emit the
    // child dialog's finished signal, and its debounce timer may still be pending.
    if(auto* setup=findChild<AutomationSetupDialog*>())
        VariableManager::instance().setAutomationDraft(ProjectName,setup->recipe().toJson());
    else if(auto* guide=findChild<FeederTrayDialog*>())
        VariableManager::instance().setAutomationDraft(ProjectName,guide->recipe().toJson());
    if(auto* composer=findChild<AutomationWorkflowDialog*>())composer->persistDraft();
    if (m_multiCameraVision) m_multiCameraVision->saveConfiguration();
    VariableManager::instance().updateVarScoped(ProjectName, "Programs.Sources", programSnapshot().toVariantList());
}

void RobotWindow::SaveSettings(QSettings *setting)
{
    SaveGeneralSettings(setting);
    SaveJoggingSettings(setting);
    Save2DSettings(setting);
    Save3DSettings(setting);
    SaveExternalDeviceSettings(setting);
    SaveTerminalSettings(setting);
    SaveGcodeEditorSettings(setting);
    SaveObjectDetectorSetting(setting);
    SaveDrawingSetting(setting);
    SavePluginSetting(setting);
}

void RobotWindow::SaveGeneralSettings(QSettings *setting)
{
    for (int i = 0; i < DeviceManagerInstance->Robots.count(); i++)
    {
        setting->setValue("ComName", DeviceManagerInstance->Robots.at(i)->GetSerialPortName());
        setting->setValue("DefaultBaudrate", DeviceManagerInstance->Robots.at(i)->GetSerialPortBaudrate());
        setting->setValue("RobotModel", ui->cbRobotModel->currentText());
        setting->setValue("RobotState", DeviceManagerInstance->Robots.at(i)->IsOpen());
    }

}

void RobotWindow::SaveJoggingSettings(QSettings *setting)
{
    setting->beginGroup("Jogging");
    setting->endGroup();
}

void RobotWindow::Save2DSettings(QSettings *setting)
{
    setting->beginGroup("Jogging");
    setting->endGroup();
}

void RobotWindow::Save3DSettings(QSettings *setting)
{
    setting->beginGroup("3D");

    setting->endGroup();
}

void RobotWindow::SaveExternalDeviceSettings(QSettings *setting)
{

}

void RobotWindow::SaveTerminalSettings(QSettings *setting)
{
    setting->beginGroup("Terminal");

    setting->endGroup();
}

void RobotWindow::SaveGcodeEditorSettings(QSettings *setting)
{
    setting->beginGroup("GcodeEditor");


    setting->endGroup();
}

void RobotWindow::SaveObjectDetectorSetting(QSettings *setting)
{
    setting->beginGroup("ObjectDetector");



    setting->setValue("WarpEnable", ui->pbWarpTool->isChecked());
//    setting->setValue("DisplayOutput", ui->cbImageOutput->currentText());


//----------
    setting->setValue("ImageSource", ui->cbSourceForImageProvider->currentText());

    setting->setValue("WebcamInterval", ui->leCaptureInterval->text());

    setting->setValue("ResizeWidth", ui->leImageWidth->text());
    setting->setValue("ResizeHeight", ui->leImageHeight->text());

    Object obj = ImageProcessingInstance->GetNode("GetObjectsNode")->GetInputObject();

    setting->setValue("ObjectWidth", obj.Width.Image);
    setting->setValue("ObjectLength", obj.Length.Image);

    setting->setValue("ImageMinObjectWidth", obj.RangeWidth.Min.Image);
    setting->setValue("ImageMaxObjectWidth", obj.RangeWidth.Max.Image);
    setting->setValue("ImageMinObjectLength", obj.RangeLength.Min.Image);
    setting->setValue("ImageMaxObjectLength", obj.RangeLength.Max.Image);

    setting->setValue("RealObjectWidth", ui->leWRec->text());
    setting->setValue("RealObjectLength", ui->leLRec->text());


    setting->setValue("MinObjectWidth", ui->leMinWRec->text());
    setting->setValue("MaxObjectWidth", ui->leMaxWRec->text());
    setting->setValue("MinObjectLength", ui->leMinLRec->text());
    setting->setValue("MaxObjectLength", ui->leMaxLRec->text());

    setting->setValue("IoUThreshold", ui->leIoUThreshold->text());
    setting->setValue("DistanceThreshold", ui->leDistanceThreshold->text());

    setting->setValue("Algorithm", ui->cbDetectingAlgorithm->currentText());

    setting->setValue("ExternalScriptUrl", ui->lePythonUrl->text());

    // Save model path setting
    QString currentModelPath = getModelPath();
    if (!currentModelPath.isEmpty()) {
        setting->setValue("ExternalScript/ModelPath", currentModelPath);
    }
    setting->setValue("TransmissionImageSource", ui->cbImageSource->currentText());

    setting->setValue("EdgeThreshold", ui->leEdgeThreshold->text());
    setting->setValue("CenterThreshold", ui->leCenterThreshold->text());
    setting->setValue("MinRadius", ui->leMinRadius->text());
    setting->setValue("MaxRadius", ui->leMaxRadius->text());

//----------

    setting->beginGroup("ImageViewer");
    ui->gvImageViewer->SaveSetting(setting);
    setting->endGroup();

    setting->endGroup();
}

void RobotWindow::SaveDrawingSetting(QSettings *setting)
{
    if (setting && DeltaDrawingExporter) DeltaDrawingExporter->SaveSettings(setting);
}

void RobotWindow::SavePluginSetting(QSettings *setting)
{
    if (!setting || !m_pluginManager) {
        qWarning() << "Cannot save plugin settings: null parameters";
        return;
    }
    m_pluginManager->saveSettings(*setting, ProjectName);
}
