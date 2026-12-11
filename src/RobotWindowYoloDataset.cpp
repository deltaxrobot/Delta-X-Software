#include "RobotWindow.h"
#include "YoloDatasetDialog.h"
#include "ConveyorCaptureSelector.h"
#include "YoloTrainingKit.h"
#include "ui_RobotWindow.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"

#include <QDesktopServices>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrentRun>
#include <functional>
#include <memory>
#include <utility>

namespace {
void exportTrainingKit(QWidget* owner, const QString& dataset)
{
    const QString destination = QFileDialog::getExistingDirectory(owner,
        QObject::tr("Choose where to create the training kit"), QFileInfo(dataset).absolutePath());
    if (destination.isEmpty())
        return;

    QProgressDialog progress(QObject::tr("Copying reviewed images and training tools…"),
                             QObject::tr("Cancel"), 0, 0, owner);
    progress.setWindowTitle(QObject::tr("Export training kit"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    std::atomic_bool cancelled{false};
    QFutureWatcher<YoloTrainingKit::Result> watcher;
    QEventLoop wait;
    QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&] { cancelled = true; });
    QObject::connect(&watcher, &QFutureWatcherBase::finished, &wait, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&] {
        return YoloTrainingKit::exportTo(dataset, destination, cancelled);
    }));
    progress.show();
    if (!watcher.isFinished())
        wait.exec();
    progress.hide();

    const auto result = watcher.result();
    if (!result.error.isEmpty()) {
        QMessageBox::warning(owner, QObject::tr("Export training kit"), result.error);
    } else if (!result.directory.isEmpty()) {
        QMessageBox done(QMessageBox::Information, QObject::tr("Training kit ready"),
            QObject::tr("%1 reviewed images exported. %2 unreviewed images skipped.\n\n"
                        "Copy this folder to the training computer and open README.md.\n%3")
                .arg(result.reviewed).arg(result.unreviewed).arg(QDir::toNativeSeparators(result.directory)),
            QMessageBox::Close, owner);
        auto* open = done.addButton(QObject::tr("Show folder"), QMessageBox::ActionRole);
        done.exec();
        if (done.clickedButton() == open)
            QDesktopServices::openUrl(QUrl::fromLocalFile(result.directory));
    }
}

// One capture or analysis at a time. Replies carry camera request IDs; a generation
// retires work already in flight when the operator stops or replaces the reference.
class DatasetAcquisition : public QObject
{
public:
    DatasetAcquisition(YoloDatasetDialog& dialog, Camera& camera, ImagePipelineController& pipeline,
                       std::function<bool()> available, std::function<quint64()> nextId)
        : dialog(dialog), camera(camera), pipeline(pipeline), available(std::move(available)),
          nextId(std::move(nextId))
    {
        tick.setSingleShot(true);
        tick.setTimerType(Qt::PreciseTimer);
        deadline.setSingleShot(true);
        connect(&tick, &QTimer::timeout, this, [this] { request(false); });
        connect(&deadline, &QTimer::timeout, this, [this] {
            receiveFailure(tr("No image received. Check the camera and try again."));
        });
        connect(&dialog, &YoloDatasetDialog::captureRequested, this, [this] { request(true); });
        connect(&dialog, &YoloDatasetDialog::conveyorViewToggled, this, [this](bool open) {
            stop();
            if (open) {
                mode = Inspect;
                interval = 180;
                tick.start(0);
            }
        });
        connect(&dialog, &YoloDatasetDialog::conveyorReferenceRequested, this, [this] {
            stop();
            selector = std::make_shared<ConveyorCaptureSelector>();
            referenceSamples = 0;
            referenceRevision = this->pipeline.revision();
            mode = Learn;
            previewClock.invalidate();
            interval = 125;
            tick.start(0);
        });
        connect(&dialog, &YoloDatasetDialog::conveyorStarted, this, [this](int fps) {
            if (referenceSamples != sampleCount || referenceRevision != this->pipeline.revision()) {
                failConveyor(tr("The camera settings changed. Learn the empty belt again."));
                return;
            }
            ++generation;
            mode = Collect;
            newPass = true;
            previewClock.invalidate();
            interval = qRound(1000.0 / qBound(1, fps, 60));
            tick.start(0);
        });
        connect(&dialog, &YoloDatasetDialog::conveyorStopped, this, [this] { stop(); });
        connect(&dialog, &YoloDatasetDialog::conveyorFrameStored, this, [this] { schedule(); });
        connect(&dialog, &QDialog::finished, this, [this] { manualQueued = false; stop(); });
        connect(&camera, &Camera::CaptureFailed, this, [this](int target, quint64 id, const QString& why) {
            if (target == VisionFrame::CalibrationSnapshot && pending && id == pending)
                receiveFailure(why);
        });
        connect(&pipeline, &ImagePipelineController::calibrationImageFailed, this,
                [this](quint64 id, const QString& why) { if (pending && id == pending) receiveFailure(why); });
        connect(&pipeline, &ImagePipelineController::calibrationImageReady, this,
                [this](quint64 id, const QPixmap& frame) {
            if (!pending || id != pending)
                return;
            pending = 0;
            deadline.stop();
            if (manualRequest) {
                if (this->available()) this->dialog.acceptCapture(frame.toImage());
                else this->dialog.captureFailed(tr("Camera source changed."));
                schedule();
            } else if (sentGeneration != generation || mode == Idle) {
                schedule();
            } else if (!validSource()) {
                failConveyor(tr("The camera source or image settings changed. Learn the empty belt again."));
            } else if (mode == Inspect) {
                this->dialog.updateConveyorPreview(frame.toImage(), -1);
                schedule();
            } else {
                analyze(frame.toImage());
            }
        });
    }

private:
    enum Mode { Idle, Inspect, Learn, Collect };
    static constexpr int sampleCount = 8;
    struct Observation {
        ConveyorCaptureSelector::Result result;
        QString error;
    };

    bool validSource() const { return available() && (mode == Inspect || referenceRevision == pipeline.revision()); }

    void stop()
    {
        ++generation;
        tick.stop();
        mode = Idle;
    }

    void failConveyor(const QString& reason)
    {
        stop();
        referenceSamples = 0;
        dialog.conveyorCaptureFailed(reason);
    }

    void request(bool manual)
    {
        if (!manual && mode == Idle) return;
        if (pending || analyzing) {
            if (manual) manualQueued = true;
            return; // Drain the old request before issuing another to the camera.
        }
        if (manual ? !available() : !validSource()) {
            const QString reason = tr("Check the selected camera and image settings before capturing.");
            if (manual) dialog.captureFailed(reason);
            else failConveyor(reason);
            return;
        }
        manualRequest = manual;
        sentGeneration = generation;
        pending = nextId();
        started.start();
        deadline.start(6500);
        QMetaObject::invokeMethod(&camera, [device = &camera, id = pending] {
            device->CaptureCalibration(id);
        }, Qt::QueuedConnection);
    }

    void receiveFailure(const QString& reason)
    {
        pending = 0;
        deadline.stop();
        if (manualRequest) dialog.captureFailed(reason);
        else if (sentGeneration == generation && mode != Idle) failConveyor(reason);
        schedule();
    }

    void schedule()
    {
        if (pending || analyzing || dialog.isConveyorWritePending()) return;
        if (std::exchange(manualQueued, false)) {
            request(true);
        } else if (mode != Idle) {
            tick.start(int(qMax<qint64>(0, interval - started.elapsed())));
        }
    }

    void analyze(const QImage& image)
    {
        analyzing = true;
        auto* watcher = new QFutureWatcher<Observation>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, image, token = generation] {
            const auto observation = watcher->result();
            watcher->deleteLater();
            analyzing = false;
            if (generation != token || mode == Idle) {
                schedule();
                return;
            }
            if (!observation.error.isEmpty() || observation.result.geometryChanged || !validSource()) {
                failConveyor(observation.error.isEmpty()
                    ? tr("Image geometry changed. Learn the empty belt again.") : observation.error);
                return;
            }
            if (!previewClock.isValid() || previewClock.elapsed() >= 150) {
                dialog.updateConveyorPreview(image, mode == Learn ? -1 : observation.result.visibleObjects);
                previewClock.start();
            }
            if (mode == Learn && ++referenceSamples == sampleCount) {
                mode = Idle;
                dialog.conveyorReferenceReady(image);
            } else if (mode == Collect && !observation.result.selected.isNull()) {
                dialog.acceptConveyorFrame(observation.result.selected);
            } else if (mode == Collect && observation.result.similarSkipped) {
                dialog.conveyorSimilarViewSkipped();
            }
            schedule();
        });
        const bool firstPassFrame = std::exchange(newPass, false);
        watcher->setFuture(QtConcurrent::run([engine = selector, image, stage = mode,
                                             first = referenceSamples == 0, firstPassFrame,
                                             skipSimilar = dialog.skipSimilarConveyorViews()] {
            Observation observation;
            try {
                if (stage == Learn) {
                    if (!(first ? engine->setEmptyReference(image) : engine->addEmptyReferenceSample(image)))
                        observation.error = tr("Could not learn this image. Keep the belt empty and try again.");
                } else {
                    if (firstPassFrame) {
                        engine->clearTracks();
                        engine->setSkipSimilarViews(skipSimilar);
                    }
                    observation.result = engine->observe(image);
                }
            } catch (const std::exception& exc) {
                observation.error = tr("Frame analysis failed. %1").arg(QString::fromUtf8(exc.what()));
            }
            return observation;
        }));
    }

    YoloDatasetDialog& dialog;
    Camera& camera;
    ImagePipelineController& pipeline;
    const std::function<bool()> available;
    const std::function<quint64()> nextId;
    std::shared_ptr<ConveyorCaptureSelector> selector;
    QTimer tick, deadline;
    QElapsedTimer started, previewClock;
    quint64 generation = 0, sentGeneration = 0, pending = 0, referenceRevision = 0;
    Mode mode = Idle;
    int referenceSamples = 0, interval = 125;
    bool newPass = false, analyzing = false, manualRequest = false, manualQueued = false;
};

}

void RobotWindow::openYoloDataset(bool collect)
{
    const QString job = m_visionPage->ui->cbSelectedDetecting->currentText();
    const QString settingsKey = "YoloDataset/" + ProjectName + "/" + job;
    QString path = QSettings().value(settingsKey).toString();
    if (path.isEmpty() || !QDir(path).exists())
        path = QFileDialog::getExistingDirectory(this, tr("Choose an empty folder or an existing dataset"),
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    while (!path.isEmpty())
        path = editYoloDatasetAt(path, collect);
}

QString RobotWindow::editYoloDatasetAt(const QString& path, bool collect)
{
    const QString job = m_visionPage->ui->cbSelectedDetecting->currentText();
    YoloDatasetDialog dialog(path, this);
    if (!dialog.isReady()) {
        if (QMessageBox::warning(this, tr("Open dataset"), dialog.errorString(),
                                 QMessageBox::Open | QMessageBox::Cancel) == QMessageBox::Open)
            return QFileDialog::getExistingDirectory(this, tr("Choose a dataset folder"), QFileInfo(path).absolutePath());
        return {};
    }
    QSettings().setValue("YoloDataset/" + ProjectName + "/" + job, path);
    const auto epoch = m_cameraInputEpoch;
    const auto available = [&] {
        return m_imagePipelineController && cameraEditsAllowed() && !m_detectorTracking &&
            epoch == m_cameraInputEpoch && job == m_visionPage->ui->cbSelectedDetecting->currentText() &&
            m_visionPage->ui->cbDetectingAlgorithm->currentText() == "YOLO" && !m_detectorBackend.isEmpty() &&
            m_detectorBackend != "Offline";
    };
    const bool resume = CameraTimer.isActive() && available();
    if (resume)
        StartContinuousCapture(false);
    std::unique_ptr<DatasetAcquisition> acquisition;
    if (CameraInstance && m_imagePipelineController) {
        acquisition = std::make_unique<DatasetAcquisition>(dialog, *CameraInstance, *m_imagePipelineController,
                                                           available, &RobotWindow::nextVisionSnapshotRequest);
    } else {
        auto offline = [&dialog] { dialog.conveyorCaptureFailed(QObject::tr("Select a camera in Vision to collect images.")); };
        connect(&dialog, &YoloDatasetDialog::conveyorViewToggled, &dialog, [offline](bool open) { if (open) offline(); });
        connect(&dialog, &YoloDatasetDialog::conveyorReferenceRequested, &dialog, offline);
        connect(&dialog, &YoloDatasetDialog::captureRequested, &dialog, [&dialog] {
            dialog.captureFailed(QObject::tr("Select a camera in Vision to capture an image."));
        });
    }
    connect(&dialog, &YoloDatasetDialog::exportRequested, &dialog,
            [&](const QString& directory) { exportTrainingKit(&dialog, directory); });
    if (collect) dialog.showCollection();
    else dialog.showGallery();
    dialog.exec();
    if (resume && available())
        StartContinuousCapture(true);
    return dialog.nextDirectory();
}
