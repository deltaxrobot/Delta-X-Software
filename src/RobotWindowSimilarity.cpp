#include "RobotWindow.h"

#include "CellCalibration.h"
#include "ImagePipelineController.h"
#include "TwoPointCalibrationDialog.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"
#include <QtMath>

quint64 RobotWindow::nextVisionSnapshotRequest()
{
    static quint64 sequence = 0; // All snapshot dialogs are created on the GUI thread.
    return ++sequence;
}

void RobotWindow::openTwoPointCalibration()
{
    const auto key = sceneVisionKey();
    const auto epoch = m_cameraInputEpoch;
    const auto inputAvailable = [this, key, epoch] {
        return !key.isEmpty() && key == sceneVisionKey() && epoch == m_cameraInputEpoch &&
               !m_detectorBackend.isEmpty() && m_detectorBackend != QStringLiteral("Offline") &&
               cameraEditsAllowed() && !m_detectorTracking;
    };
    if (!inputAvailable()) {
        statusBar()->showMessage(tr("Select an available detector source and stop tracking before calibrating."), 6000);
        return;
    }

    auto& vars = VariableManager::instance();
    TwoPointCalibrationDialog dialog(m_detectorCamera->currentText(),
        vars.getVarScoped(ProjectName, key + ".SimilarityFlipY", true).toBool(), this);
    UiTheme::polishWidgetTree(&dialog);
    const bool resumePreview = CameraTimer.isActive();
    if (resumePreview)
        StartContinuousCapture(false);

    // Requests are local to the calibration channel. A late phone/industrial
    // reply must never be accepted as a newer image or by a later dialog.
    quint64 request = 0;
    quint64 snapshotRevision = 0;
    QTimer timeout(&dialog);
    timeout.setSingleShot(true);
    timeout.setInterval(6500);
    const auto captureError = [&](const QString& reason) {
        request = 0;
        timeout.stop();
        dialog.setCaptureError(reason);
    };
    const auto capture = [&] {
        if (!inputAvailable()) {
            dialog.setCaptureAvailable(false);
            return;
        }
        request = nextVisionSnapshotRequest();
        dialog.beginCapture();
        timeout.start();
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, id = request] {
            camera->CaptureCalibration(id);
        }, Qt::QueuedConnection);
    };
    connect(&dialog, &TwoPointCalibrationDialog::captureRequested, &dialog, capture);
    connect(&timeout, &QTimer::timeout, &dialog, [&] {
        captureError(tr("No image received. Check the selected source and try again."));
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, &dialog, [&] {
        dialog.setCaptureAvailable(inputAvailable());
    });
    connect(CameraInstance, &Camera::CaptureFailed, &dialog, [&](int target, quint64 id, const QString& reason) {
        if (target == VisionFrame::CalibrationSnapshot && request && id == request)
            captureError(reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, &dialog,
            [&](quint64 id, const QString& reason) {
        if (request && id == request)
            captureError(reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, &dialog,
            [&](quint64 id, const QPixmap& frame) {
        if (!request || id != request)
            return;
        if (!inputAvailable()) {
            captureError(tr("Camera input changed. Close and reopen calibration."));
            dialog.setCaptureAvailable(false);
            return;
        }
        request = 0;
        timeout.stop();
        snapshotRevision = m_imagePipelineController->revision();
        dialog.setFrame(frame);
    });
    capture();

    const auto choice = dialog.exec();
    if (choice == QDialog::Accepted) {
        const auto& result = dialog.solution();
        const auto size = dialog.frameSize();
        const bool unchanged = inputAvailable() && snapshotRevision == m_imagePipelineController->revision();
        if (!unchanged || !result.isValid || CellCalibration::footprint(result.transform, size, false).isEmpty()) {
            statusBar()->showMessage(tr("Mapping not applied. Reopen calibration and check the points and detector input."), 7500);
        } else {
            m_sceneImageSize = size;
            if (storeSceneVision(result.transform, false, tr("2-point similarity"),
                                 SceneMappingKind::Similarity, dialog.flipImageY()) &&
                m_imagePipelineController->setProjectiveMapping(result.transform, false, size)) {
                m_currentMappingTransform = result.transform;
                m_currentMappingMatrix = result.matrix;
                const auto prefix = ui->cbSelectedDetecting->currentText() + ".Calibration.Mapping.";
                vars.updateBatchScoped(ProjectName, {
                    {"MappingTransform", QVariant::fromValue(result.transform)},
                    {"MappingMatrix", QVariant::fromValue(result.matrix)},
                    {prefix + "IsValid", true}, {prefix + "Method", QStringLiteral("Two-point similarity")},
                    {prefix + "PointCount", 2}, {prefix + "Scale", result.scale},
                    {prefix + "RotationDegrees", qRadiansToDegrees(result.rotationRadians)},
                    {prefix + "RmsError", result.rmsError}, {prefix + "MaxError", result.maxError},
                    {prefix + "UpdatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}});
                vars.scheduleSave();
                statusBar()->showMessage(tr("2-point mapping saved for this detector and source."), 7500);
            }
        }
    }
    if (resumePreview && inputAvailable())
        StartContinuousCapture(true);
}
