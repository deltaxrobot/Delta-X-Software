#include "RobotWindow.h"
#include "DetectorToolsDialog.h"
#include "ui_RobotWindow.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"

#include <algorithm>
#include <limits>

void RobotWindow::refreshDetectorToolProfile()
{
    const auto tools = DetectorTools::load(VariableManager::instance()
        .getVarScoped(ProjectName, m_visionPage->ui->cbSelectedDetecting->currentText() + ".VisionTools"));
    m_visionPartCount = int(std::count_if(tools.cbegin(), tools.cend(),
                                          [](const DetectorTools::Tool& tool) { return tool.enabled; }));
    if (m_imagePipelineController)
        m_imagePipelineController->configureTools(tools, VariableManager::instance().getVarScoped(
            ProjectName, m_visionPage->ui->cbSelectedDetecting->currentText() + ".PickRoi").toRectF());
    updateVisionState();
}

void RobotWindow::openDetectorTools()
{
    const auto profile = m_visionPage->ui->cbSelectedDetecting->currentText();
    const auto source = sceneVisionKey();
    const auto epoch = m_cameraInputEpoch;
    const auto available = [this, profile, source, epoch] {
        return !source.isEmpty() && source == sceneVisionKey() && epoch == m_cameraInputEpoch &&
            profile == m_visionPage->ui->cbSelectedDetecting->currentText() && cameraEditsAllowed() &&
            !m_detectorTracking && !m_detectorBackend.isEmpty() && m_detectorBackend != "Offline" &&
            m_visionPage->ui->cbDetectingAlgorithm->currentText() == QLatin1String(DetectorTools::Mode);
    };
    if (!m_imagePipelineController || !available()) return;
    const bool resume = CameraTimer.isActive();
    if (resume) StartContinuousCapture(false);

    const auto key = profile + ".VisionTools";
    auto& vars = VariableManager::instance();
    auto draft = DetectorTools::load(vars.getVarScoped(ProjectName, key));
    int nextId = qMax(1, vars.getVarScoped(ProjectName, key + "NextId", 1).toInt());
    for (const auto& tool : draft)
        nextId = qMax(nextId, tool.id < std::numeric_limits<int>::max() ? tool.id + 1 : tool.id);

    DetectorToolsDialog::Host host;
    host.available = available;
    host.pickRoiPixels = [this](const QRectF& bounds) {
        return m_imagePipelineController->pickRoiPixels(bounds);
    };
    host.captureImage = [this] {
        const quint64 request = nextVisionSnapshotRequest();
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, request] {
            camera->CaptureCalibration(request);
        }, Qt::QueuedConnection);
        return request;
    };
    DetectorToolsDialog dialog(profile, draft, nextId,
                               vars.getVarScoped(ProjectName, profile + ".PickRoi").toRectF(), host, this);
    connect(CameraInstance, &Camera::CaptureFailed, &dialog,
            [&dialog](int target, quint64 id, const QString& reason) {
        if (target == VisionFrame::CalibrationSnapshot) dialog.imageFailed(id, reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, &dialog,
            &DetectorToolsDialog::imageFailed);
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, &dialog,
            &DetectorToolsDialog::imageReady);
    dialog.takeImage();
    if (dialog.exec() == QDialog::Accepted && dialog.canSave()) {
        vars.updateBatchScoped(ProjectName, {{key, DetectorTools::save(dialog.tools())},
                                             {key + "NextId", dialog.nextId()},
                                             {profile + ".PickRoi", dialog.pickRoi()}});
        vars.scheduleSave();
        refreshDetectorToolProfile();
    }
    if (resume && available()) StartContinuousCapture(true);
}
