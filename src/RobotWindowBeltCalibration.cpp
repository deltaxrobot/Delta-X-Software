#include "RobotWindow.h"
#include "ConveyorProtocol.h"

#include "CellCalibration.h"
#include "DeviceReplies.h"
#include "HomographyImageView.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"
#include "GeometryPage.h"
#include "ui_GeometryPage.h"
#include "EncoderPage.h"
#include "ui_EncoderPage.h"

#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <array>
#include <optional>

namespace
{
QString trackingKey(int target)
{
    return QStringLiteral("tracking%1.").arg(target);
}

QString vectorText(QVector3D vector)
{
    return QStringLiteral("(%1, %2, %3)")
        .arg(vector.x(), 0, 'f', 4)
        .arg(vector.y(), 0, 'f', 4)
        .arg(vector.z(), 0, 'f', 4);
}

std::optional<double> fieldValue(QLineEdit* field)
{
    bool valid = false;
    const double value = field->text().toDouble(&valid);
    return valid && qIsFinite(value) ? std::optional<double>(value) : std::nullopt;
}
}

QString RobotWindow::trackingEncoderType(const QString& encoder) const
{
    if (encoder == Tracking::cameraMotionSource())
        return encoder;
    const auto index = VariableManager::instance().getVarScoped(
        ProjectName, encoder + QStringLiteral(".EncoderType"), 0).toInt();
    return m_encoderPage->ui->cbEncoderType->itemText(index);
}

QString RobotWindow::beltEncoderRoute(const QString& encoder) const
{
    const auto& variables = VariableManager::instance();
    const QString type = trackingEncoderType(encoder);
    const bool linked = type == QStringLiteral("Sub Encoder") ||
        (type == QStringLiteral("X Encoder") &&
         variables.getVarScoped(ProjectName, encoder + ".ConveyorLinkToEncoder", 0).toInt() == Qt::Checked);
    if (!linked)
        return encoder + '/' + type;
    const QString conveyor = variables.getVarScoped(ProjectName, encoder + ".ConveyorSource", "conveyor0").toString();
    const int channel = conveyorProfile(conveyor) == ConveyorProtocol::XConveyor ? 0 :
        variables.getVarScoped(ProjectName, encoder + ".ConveyorChannel",
                               encoder.mid(7).toInt() + 1).toInt();
    return QStringLiteral("%1/%2/%3/%4").arg(encoder, type, conveyor).arg(channel);
}

double RobotWindow::trackingEncoderScale(const QString& encoder) const
{
    if (trackingEncoderType(encoder) == QStringLiteral("Virtual Encoder"))
        return 1.0;
    const auto& variables = VariableManager::instance();
    const QString key = encoder + QStringLiteral(".Calibration.");
    const double scale = variables.getVarScoped(ProjectName, key + "Scale", 1.0).toDouble();
    return variables.getVarScoped(ProjectName, key + "IsValid", false).toBool() &&
        qIsFinite(scale) && !qFuzzyIsNull(scale) ? scale : 1.0;
}

QVector3D RobotWindow::measuredBeltDirection(int target, bool* reverse) const
{
    const auto& variables = VariableManager::instance();
    const QString key = trackingKey(target);
    const QString encoder = variables.getVarScoped(ProjectName, key + "EncoderSource", "encoder0").toString();
    if (variables.getVarScoped(ProjectName, key + "Belt.Route").toString() != beltEncoderRoute(encoder))
        return {};
    const auto direction = variables.getVarScoped(ProjectName, key + "Belt.Direction").value<QVector3D>();
    const auto measured = CellCalibration::measureBelt({}, direction);
    if (reverse) {
        const int sign = variables.getVarScoped(ProjectName, key + "Belt.RawForwardSign", 1).toInt();
        *reverse = sign * trackingEncoderScale(encoder) < 0;
    }
    return measured.direction;
}

bool RobotWindow::needsBeltCalibration(int target) const
{
    return target >= 0 && !usesCameraMotion(target) &&
        VariableManager::instance().getVarScoped(ProjectName, trackingKey(target) + "CellConveyor") ==
            QStringLiteral("measured") &&
        measuredBeltDirection(target).isNull();
}

bool RobotWindow::usesCameraMotion(int target) const
{
    return target >= 0 && VariableManager::instance()
        .getVarScoped(ProjectName, trackingKey(target) + "EncoderSource").toString() ==
            Tracking::cameraMotionSource();
}

int RobotWindow::detectorCameraMotionFps(int target) const
{
    return qBound(2, VariableManager::instance()
        .getVarScoped(ProjectName, trackingKey(target) + "CameraMotion.Fps", 15).toInt(), 60);
}

void RobotWindow::refreshCameraMotionReadout()
{
    if (!m_detectorMotionReadout)
        return;
    const int target = detectorTrackingTarget();
    auto* tracking = usesCameraMotion(target) ? TrackingManagerInstance->Trackings.value(target) : nullptr;
    if (!tracking) {
        m_detectorMotionReadout->hide();
        return;
    }
    const bool active = m_detectorTracking && m_runningDetectorTrackingId == target;
    const auto data = tracking->RealtimeSnapshot();
    const QVariant lastSpeed = data.value("Belt.LastMovingSpeedMmPerSec");
    m_detectorMotionReadout->setVisible(active || lastSpeed.isValid());
    if (!active && !lastSpeed.isValid())
        return;
    const auto measuredFps = data.value("Belt.CameraFps").toDouble();
    const bool ready = active && data.value("Belt.CameraMotionReady").toBool();
    const bool moving = ready && data.value("Belt.CameraMotionMoving").toBool();
    const bool currentFrame = data.value("Belt.CameraFrameCurrent").toBool();
    const int visible = data.value("Belt.CameraVisibleObjects").toInt();
    const QVariant speed = data.value("Belt.SpeedMmPerSec");
    const bool showLastPass = lastSpeed.isValid() && (!active || !visible || (speed.isValid() && !moving));
    const int matches = data.value("Belt.MatchedObjects").toInt();
    QString label;
    QString tip;
    if (showLastPass) {
        label = tr("Last pass %1 mm/s").arg(lastSpeed.toDouble(), 0, 'f', 1);
        tip = tr("Median speed for the last pass. Vx %1, Vy %2 mm/s.")
            .arg(data.value("Belt.LastMovingVelocityX").toDouble(), 0, 'f', 1)
            .arg(data.value("Belt.LastMovingVelocityY").toDouble(), 0, 'f', 1);
    } else if (ready && speed.isValid()) {
        label = tr("%1 mm/s").arg(speed.toDouble(), 0, 'f', 0);
        tip = tr("Camera motion in calibrated XY. Vx %1, Vy %2 mm/s. Matched objects: %3.")
            .arg(data.value("Belt.VelocityX").toDouble(), 0, 'f', 1)
            .arg(data.value("Belt.VelocityY").toDouble(), 0, 'f', 1).arg(matches);
    } else if (!currentFrame) {
        label = tr("Waiting for camera");
        tip = tr("A fresh calibrated frame is required to measure motion.");
    } else if (!visible) {
        label = tr("No objects");
        tip = tr("No objects passed the detector filter in the calibrated view.");
    } else if (ready) {
        label = tr("Measuring speed…");
        tip = tr("Collecting several matched positions before showing the speed.");
    } else {
        label = tr("Matching %1").arg(visible);
        tip = tr("Waiting for consistent positions across frames. Matched objects: %1.").arg(matches);
    }
    if (active && measuredFps > 0)
        label += tr(" · %1 FPS").arg(measuredFps, 0, 'f', 1);
    m_detectorMotionReadout->setText(label);
    m_detectorMotionReadout->setToolTip(tip);
    UiTheme::setStatusRole(m_detectorMotionReadout, showLastPass ? QStringLiteral("muted")
        : ready ? QStringLiteral("success") : QStringLiteral("warning"));
}

void RobotWindow::setTrackingEncoder(int target, const QString& encoder)
{
    auto* tracking = TrackingManagerInstance ? TrackingManagerInstance->Trackings.value(target) : nullptr;
    if (!tracking || (!encoder.startsWith(QStringLiteral("encoder")) &&
                      encoder != Tracking::cameraMotionSource()))
        return;
    const QString key = trackingKey(target) + "EncoderSource";
    auto& variables = VariableManager::instance();
    const auto previous = variables.getVarScoped(ProjectName, key, "encoder0").toString();
    if (!cameraEditsAllowed() || m_detectorTracking || encoder == previous) {
        refreshBeltTrackingControls();
        return;
    }
    const QString type = trackingEncoderType(encoder);
    if (type.isEmpty())
        return;
    const float speed = variables.getVarScoped(ProjectName, encoder + ".Velocity").toFloat();
    variables.updateVarScoped(ProjectName, key, encoder);
    variables.scheduleSave();
    QMetaObject::invokeMethod(tracking, [tracking, encoder, type, speed] {
        tracking->SetEncoderName(encoder);
        tracking->SetVirtualEncoderVelocity(speed);
        tracking->SetEncoderSourceType(type);
    }, Qt::QueuedConnection);
    if (m_geometryPage->ui->cbSelectedTracking->currentIndex() == target) {
        const QSignalBlocker block(m_geometryPage->ui->cbTrackingEncoderSource);
        const int cameraIndex = m_geometryPage->ui->cbTrackingEncoderSource->findData(encoder);
        if (cameraIndex >= 0)
            m_geometryPage->ui->cbTrackingEncoderSource->setCurrentIndex(cameraIndex);
        else
            m_geometryPage->ui->cbTrackingEncoderSource->setCurrentText(encoder);
    }
    refreshSceneTracking();
}

void RobotWindow::refreshBeltTrackingControls()
{
    if (!m_beltTrackingButton)
        return;
    const int target = detectorTrackingTarget();
    const auto& variables = VariableManager::instance();
    const QString key = trackingKey(target);
    const QString encoder = variables.getVarScoped(ProjectName, key + "EncoderSource", "encoder0").toString();
    const bool editable = cameraEditsAllowed() && !m_detectorTracking;
    const bool camera = usesCameraMotion(target);
    const QSignalBlocker block(m_beltEncoder);
    m_beltEncoder->clear();
    for (int i = 0; i < m_geometryPage->ui->cbTrackingEncoderSource->count(); ++i) {
        const QString id = m_geometryPage->ui->cbTrackingEncoderSource->itemText(i);
        bool valid = false;
        const int index = id.mid(7).toInt(&valid);
        if (id.startsWith(QStringLiteral("encoder")) && valid)
            m_beltEncoder->addItem(tr("Encoder %1").arg(index + 1), id);
    }
    m_beltEncoder->addItem(tr("Camera motion"), Tracking::cameraMotionSource());
    m_beltEncoder->setCurrentIndex(target >= 0 ? m_beltEncoder->findData(encoder) : -1);
    m_beltEncoder->setEnabled(target >= 0 && editable);
    m_beltTrackingButton->setVisible(!camera);
    m_beltTrackingButton->setEnabled(target >= 0 && m_beltEncoder->currentIndex() >= 0 && editable);
    m_detectorMotionFps->setVisible(camera);
    m_detectorMotionFps->setEnabled(cameraEditsAllowed());
    if (camera) {
        const QSignalBlocker fpsBlock(m_detectorMotionFps);
        m_detectorMotionFps->setValue(detectorCameraMotionFps(target));
    }
    if (target < 0) {
        m_beltTrackingStatus->clear();
        return;
    }
    if (camera) {
        m_beltTrackingStatus->setText(tr("Direction from camera"));
        m_beltTrackingStatus->setToolTip(tr("Track objects on a calibrated conveyor plane to measure speed and direction."));
        UiTheme::setStatusRole(m_beltTrackingStatus, QStringLiteral("muted"));
    } else if (needsBeltCalibration(target)) {
        m_beltTrackingStatus->setText(tr("Recalibrate for this encoder"));
        m_beltTrackingStatus->setToolTip(tr("The saved direction was measured with another encoder or channel."));
        UiTheme::setStatusRole(m_beltTrackingStatus, QStringLiteral("warning"));
    } else if (variables.getVarScoped(ProjectName, key + "CellConveyor").toString() == QStringLiteral("measured")) {
        const auto direction = measuredBeltDirection(target);
        const double heading = qRadiansToDegrees(std::atan2(direction.y(), direction.x()));
        const QString degrees = std::hypot(direction.x(), direction.y()) < 1.e-6
            ? tr("Z axis") : tr("%1°").arg(heading, 0, 'f', 1);
        m_beltTrackingStatus->setText(tr("Measured · %1").arg(degrees));
        m_beltTrackingStatus->setToolTip(tr("Direction %1 · %2 mm/raw unit")
            .arg(vectorText(direction)).arg(qAbs(trackingEncoderScale(encoder)), 0, 'g', 8));
        UiTheme::setStatusRole(m_beltTrackingStatus, QStringLiteral("success"));
    } else {
        m_beltTrackingStatus->setText(tr("Direction from tracking settings"));
        m_beltTrackingStatus->setToolTip(tr("Use Calibrate belt to measure the direction for this list."));
        UiTheme::setStatusRole(m_beltTrackingStatus, QStringLiteral("muted"));
    }
}

void RobotWindow::openBeltCalibration(int target)
{
    if (!TrackingManagerInstance || !TrackingManagerInstance->Trackings.value(target) ||
        !cameraEditsAllowed() || m_detectorTracking) {
        statusBar()->showMessage(tr("Select a tracking list and stop tracking before calibration."), 6500);
        return;
    }

    auto& variables = VariableManager::instance();
    const QString key = trackingKey(target);
    const QString encoder = variables.getVarScoped(ProjectName, key + "EncoderSource", "encoder0").toString();
    const QString encoderType = trackingEncoderType(encoder);
    if (!encoder.startsWith(QStringLiteral("encoder")) || encoderType.isEmpty())
        return;
    const int encoderId = getIDfromName(encoder);
    const QString route = beltEncoderRoute(encoder);
    const bool virtualEncoder = encoderType == QStringLiteral("Virtual Encoder");
    const QString scaleKey = encoder + QStringLiteral(".Calibration.");
    const double savedScale = trackingEncoderScale(encoder);
    const QString visionKey = sceneVisionKey();
    const quint64 cameraEpoch = m_cameraInputEpoch;
    const quint64 mappingRevision = m_imagePipelineController->revision();
    const auto cameraAvailable = [this, target, visionKey, cameraEpoch, mappingRevision] {
        return detectorTrackingTarget() == target && detectorHasLiveInput() &&
            !visionKey.isEmpty() && visionKey == sceneVisionKey() && m_cameraInputEpoch == cameraEpoch &&
            m_imagePipelineController->hasValidMapping() &&
            m_imagePipelineController->revision() == mappingRevision;
    };

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("beltCalibrationDialog"));
    dialog.setWindowTitle(tr("Calibrate belt"));
    dialog.setMinimumWidth(550);
    auto* layout = new QVBoxLayout(&dialog);
    auto* description = new QLabel(tr("Tracking %1 · Encoder %2 · Robot 1 coordinates")
                                      .arg(target + 1).arg(encoderId + 1), &dialog);
    layout->addWidget(description);
    auto* guidance = new QLabel(tr("Mark one point on the belt. Stop at A, then move downstream and stop at B."), &dialog);
    guidance->setWordWrap(true);
    guidance->setToolTip(tr("Use the same mark each time. For a more accurate result, measure at least 100 mm apart when possible. Use camera XY for a belt that is level in the tracking frame. Enter XYZ directly to measure Z travel."));
    layout->addWidget(guidance);

    auto* calibrateScale = new QCheckBox(tr("Calibrate encoder scale"), &dialog);
    calibrateScale->setObjectName(QStringLiteral("beltCalibrateEncoderScale"));
    calibrateScale->setToolTip(tr("Use raw readings at A and B to calculate millimetres per raw unit and detect polarity. This updates this encoder for every list that uses it."));
    const bool hadScale = variables.getVarScoped(ProjectName, scaleKey + "Route").isValid();
    calibrateScale->setChecked(!virtualEncoder && hadScale &&
        !variables.getVarScoped(ProjectName, scaleKey + "IsValid", false).toBool());
    calibrateScale->setVisible(!virtualEncoder);
    layout->addWidget(calibrateScale);
    auto* polarity = new QCheckBox(tr("Raw reading decreases downstream"), &dialog);
    polarity->setToolTip(tr("Select this if the encoder value falls when the belt travels from A to B."));
    const int previousSign = variables.getVarScoped(ProjectName, key + "Belt.RawForwardSign",
        (savedScale < 0) != variables.getVarScoped(ProjectName, key + "ReverseEncoder", false).toBool() ? -1 : 1).toInt();
    polarity->setChecked(previousSign < 0);
    polarity->setVisible(!virtualEncoder);
    layout->addWidget(polarity);

    auto* grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("X (mm)"), &dialog), 0, 1);
    grid->addWidget(new QLabel(tr("Y (mm)"), &dialog), 0, 2);
    grid->addWidget(new QLabel(tr("Z (mm)"), &dialog), 0, 3);
    auto* rawHeader = new QLabel(tr("Raw encoder"), &dialog);
    grid->addWidget(rawHeader, 0, 5);
    layout->addLayout(grid);

    struct Sample
    {
        QLabel* label = nullptr;
        std::array<QLineEdit*, 3> xyz{};
        QPushButton* pick = nullptr;
        QLineEdit* raw = nullptr;
        QPushButton* read = nullptr;
    };
    std::array<Sample, 3> samples;
    const std::array<QString, 3> names{tr("A"), tr("B"), tr("Check")};
    const std::array<QString, 3> suffixes{QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("Check")};
    auto* image = new HomographyImageView(&dialog);
    image->hide();
    image->setPickingEnabled(false);

    const auto point = [&](int index) -> std::optional<QVector3D> {
        const auto& fields = samples[index].xyz;
        const auto x = fieldValue(fields[0]), y = fieldValue(fields[1]), z = fieldValue(fields[2]);
        if (!x || !y || !z)
            return std::nullopt;
        return QVector3D(*x, *y, *z);
    };
    const auto measurement = [&] {
        const auto a = point(0), b = point(1);
        if (!a || !b)
            return CellCalibration::BeltMeasurement{};
        if (!calibrateScale->isChecked())
            return CellCalibration::measureBelt(*a, *b);
        const auto rawA = fieldValue(samples[0].raw), rawB = fieldValue(samples[1].raw);
        return rawA && rawB ? CellCalibration::measureBelt(*a, *b, *rawA, *rawB)
                            : CellCalibration::measureBelt(*a, *b);
    };

    for (int i = 0; i < static_cast<int>(samples.size()); ++i) {
        auto& sample = samples[i];
        const int row = i + 1;
        sample.label = new QLabel(names[i], &dialog);
        sample.label->setToolTip(i == 2 ? tr("Optional independent check. Use a third stop and measure the point again.") : QString());
        grid->addWidget(sample.label, row, 0);
        const QVariant stored = variables.getVarScoped(ProjectName, key + "Belt." + suffixes[i]);
        const QVector3D saved = stored.value<QVector3D>();
        const QString axes = QStringLiteral("XYZ");
        for (int axis = 0; axis < 3; ++axis) {
            auto* field = new QLineEdit(&dialog);
            field->setObjectName(QStringLiteral("belt") + suffixes[i] + axes[axis]);
            field->setAccessibleName(tr("%1 %2 in millimetres").arg(names[i], axes.mid(axis, 1)));
            auto* validator = new QDoubleValidator(-1000000, 1000000, 4, field);
            validator->setLocale(QLocale::c());
            field->setValidator(validator);
            field->setAlignment(Qt::AlignRight);
            if (stored.isValid() || axis == 2)
                field->setText(QString::number(saved[axis], 'f', 3));
            sample.xyz[axis] = field;
            grid->addWidget(field, row, axis + 1);
        }
        sample.pick = new QPushButton(tr("Camera"), &dialog);
        sample.pick->setAccessibleName(tr("Pick %1 from camera").arg(names[i]));
        sample.pick->setToolTip(tr("Capture a fresh image of the stopped belt and click the mark to fill in X and Y."));
        grid->addWidget(sample.pick, row, 4);
        sample.raw = new QLineEdit(&dialog);
        sample.raw->setObjectName(QStringLiteral("beltRaw") + suffixes[i]);
        sample.raw->setAccessibleName(tr("%1 raw encoder reading").arg(names[i]));
        auto* validator = new QDoubleValidator(-1.e12, 1.e12, 6, sample.raw);
        validator->setLocale(QLocale::c());
        sample.raw->setValidator(validator);
        sample.raw->setAlignment(Qt::AlignRight);
        grid->addWidget(sample.raw, row, 5);
        sample.read = new QPushButton(tr("Read"), &dialog);
        sample.read->setAccessibleName(tr("Read encoder at %1").arg(names[i]));
        sample.read->setToolTip(tr("Request a fresh encoder reading. The belt should be stopped."));
        grid->addWidget(sample.read, row, 6);
    }

    layout->addWidget(image, 1);
    auto* feedback = new QLabel(&dialog);
    feedback->setWordWrap(true);
    layout->addWidget(feedback);
    auto* result = new QLabel(&dialog);
    result->setObjectName(QStringLiteral("beltMeasurement"));
    result->setWordWrap(true);
    layout->addWidget(result);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Save & apply"));
    buttons->button(QDialogButtonBox::Save)->setToolTip(tr("Apply to this tracking list and reacquire objects with the new calibration."));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    int cameraRow = -1;
    int readRow = -1;
    quint64 cameraRequest = 0;
    quint64 readRequest = 0;
    bool resumePreview = false;
    bool usedCamera = false;
    QTimer cameraTimeout(&dialog);
    cameraTimeout.setSingleShot(true);
    const auto update = [&] {
        const bool paired = calibrateScale->isChecked();
        polarity->setVisible(!virtualEncoder && !paired);
        rawHeader->setVisible(paired);
        const bool available = cameraAvailable();
        for (int i = 0; i < static_cast<int>(samples.size()); ++i) {
            const bool visible = i < 2 || paired;
            auto& sample = samples[i];
            sample.label->setVisible(visible);
            for (auto* field : sample.xyz)
                field->setVisible(visible);
            sample.pick->setVisible(visible && available);
            sample.pick->setEnabled(cameraRequest == 0);
            sample.raw->setVisible(paired);
            sample.read->setVisible(paired);
            sample.read->setEnabled(readRequest == 0 && cameraEditsAllowed());
        }
        const auto preview = measurement();
        const bool pointsValid = preview.travelMm >= 1;
        const bool valid = pointsValid && (!paired || !qFuzzyIsNull(preview.mmPerRawUnit)) &&
            cameraEditsAllowed() && !m_detectorTracking && (!usedCamera || available);
        buttons->button(QDialogButtonBox::Save)->setEnabled(valid && !cameraRequest && !readRequest);
        if (!pointsValid) {
            result->setText(tr("Enter two points at least 1 mm apart."));
            return;
        }
        QString message = tr("%1 mm · direction %2").arg(preview.travelMm, 0, 'f', 2).arg(vectorText(preview.direction));
        if (std::hypot(preview.direction.x(), preview.direction.y()) > 1.e-6)
            message += tr(" · %1°").arg(qRadiansToDegrees(std::atan2(preview.direction.y(), preview.direction.x())), 0, 'f', 1);
        if (paired && qFuzzyIsNull(preview.mmPerRawUnit)) {
            message += tr("\nEnter distinct encoder readings at A and B.");
        } else {
            const double scale = paired ? qAbs(preview.mmPerRawUnit) : qAbs(savedScale);
            message += tr("\n%1 mm/raw unit").arg(scale, 0, 'g', 8);
            if (!paired && !virtualEncoder &&
                !variables.getVarScoped(ProjectName, scaleKey + "IsValid", false).toBool())
                message += tr(" · assuming encoder reports mm");
            if (paired) {
                const bool falling = preview.mmPerRawUnit < 0;
                message += falling ? tr(" · raw decreases downstream") : tr(" · raw increases downstream");
                const auto checkPoint = point(2);
                const auto rawCheck = fieldValue(samples[2].raw);
                if (checkPoint && rawCheck) {
                    const auto error = (*checkPoint - *point(0)) - preview.travel(*rawCheck - *fieldValue(samples[0].raw));
                    message += tr("\nCheck error: %1 mm").arg(error.length(), 0, 'f', 2);
                }
            }
        }
        result->setText(message);
    };

    for (int index = 0; index < static_cast<int>(samples.size()); ++index) {
        auto& sample = samples[index];
        for (auto* field : sample.xyz)
            connect(field, &QLineEdit::textChanged, &dialog, update);
        connect(sample.raw, &QLineEdit::textChanged, &dialog, update);
        connect(sample.pick, &QPushButton::clicked, &dialog, [&, index] {
            if (!cameraAvailable() || !cameraEditsAllowed() || cameraRequest)
                return;
            if (CameraTimer.isActive()) {
                resumePreview = true;
                StartContinuousCapture(false);
            }
            cameraRow = index;
            cameraRequest = nextVisionSnapshotRequest();
            image->show();
            image->setFrame({});
            image->setPickingEnabled(false);
            feedback->setText(tr("Capturing %1…").arg(names[index]));
            cameraTimeout.start(6500);
            QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, id = cameraRequest] {
                camera->CaptureCalibration(id);
            }, Qt::QueuedConnection);
            update();
        });
        connect(sample.read, &QPushButton::clicked, &dialog, [&, index] {
            if (readRequest || !cameraEditsAllowed())
                return;
            readRow = index;
            readRequest = m_deviceCommandBroker->Submit(QStringLiteral("calibration/belt"), encoder,
                QStringLiteral("M317"), DeviceCommandBroker::Origin::Manual, true, 4000);
            feedback->setText(readRequest ? tr("Reading encoder at %1…").arg(names[index])
                                         : tr("Encoder is unavailable. Connect it or enter the raw reading."));
            update();
        });
    }
    const auto cameraFailed = [&](quint64 id, const QString& why) {
        if (!cameraRequest || cameraRequest != id)
            return;
        cameraRequest = 0;
        cameraTimeout.stop();
        feedback->setText(why);
        update();
    };
    connect(CameraInstance, &Camera::CaptureFailed, &dialog, [&](int routeId, quint64 id, const QString& why) {
        if (routeId == VisionFrame::CalibrationSnapshot)
            cameraFailed(id, why);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, &dialog, cameraFailed);
    connect(&cameraTimeout, &QTimer::timeout, &dialog, [&] {
        cameraFailed(cameraRequest, tr("No camera image received. Try again."));
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, &dialog,
            [&](quint64 id, const QPixmap& frame) {
        if (!cameraRequest || cameraRequest != id)
            return;
        if (!cameraAvailable() || (m_sceneImageSize.isValid() && frame.size() != m_sceneImageSize)) {
            cameraFailed(id, tr("Camera mapping changed. Reopen calibration to use the camera."));
            return;
        }
        cameraRequest = 0;
        cameraTimeout.stop();
        image->setFrame(frame);
        image->setPickingEnabled(true);
        feedback->setText(tr("Click the mark at %1.").arg(names[cameraRow]));
        update();
    });
    connect(image, &HomographyImageView::referencePicked, &dialog, [&](int, QPointF pixel) {
        QPointF mapped;
        if (!cameraAvailable() || !m_imagePipelineController->mapImagePoint(pixel, mapped)) {
            feedback->setText(tr("This image point could not be mapped."));
            return;
        }
        usedCamera = true;
        samples[cameraRow].xyz[0]->setText(QString::number(mapped.x(), 'f', 3));
        samples[cameraRow].xyz[1]->setText(QString::number(mapped.y(), 'f', 3));
        feedback->clear();
        update();
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, &dialog,
            [&](const QString& owner, const QString&, const QString& reply, quint64 id) {
        if (!readRequest || id != readRequest || owner != QStringLiteral("calibration/belt"))
            return;
        readRequest = 0;
        float raw = 0;
        if (DeviceReplies::encoder(reply, &raw) || DeviceReplies::number(reply, &raw)) {
            samples[readRow].raw->setText(QString::number(raw, 'g', 9));
            feedback->clear();
        } else {
            feedback->setText(tr("No encoder reading. Connect the encoder or enter the raw value."));
        }
        update();
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, &dialog, update);
    connect(m_imagePipelineController, &ImagePipelineController::mappingValidityChanged, &dialog, update);
    connect(calibrateScale, &QCheckBox::toggled, &dialog, update);
    UiTheme::polishWidgetTree(&dialog);
    update();

    const int choice = dialog.exec();
    if (resumePreview && cameraAvailable() && cameraEditsAllowed() && !m_detectorTracking)
        StartContinuousCapture(true);
    if (choice != QDialog::Accepted || !cameraEditsAllowed() || m_detectorTracking ||
        (usedCamera && !cameraAvailable()) || route != beltEncoderRoute(encoder) ||
        encoder != variables.getVarScoped(ProjectName, key + "EncoderSource", "encoder0").toString())
        return;
    const auto solution = measurement();
    const bool paired = calibrateScale->isChecked();
    if (solution.travelMm < 1 || (paired && qFuzzyIsNull(solution.mmPerRawUnit)))
        return;

    const int sign = (paired ? solution.mmPerRawUnit < 0 : polarity->isChecked()) ? -1 : 1;
    QHash<QString, QVariant> values{
        {key + "CellConveyor", QStringLiteral("measured")},
        {key + "Belt.Direction", QVariant::fromValue(solution.direction)},
        {key + "Belt.Route", route},
        {key + "Belt.RawForwardSign", sign},
        {key + "Belt.A", QVariant::fromValue(*point(0))},
        {key + "Belt.B", QVariant::fromValue(*point(1))}
    };
    if (paired) {
        const double rawA = *fieldValue(samples[0].raw);
        const double rawB = *fieldValue(samples[1].raw);
        const double scale = std::copysign(qAbs(solution.mmPerRawUnit), savedScale);
        values.insert(scaleKey + "SchemaVersion", 1);
        values.insert(scaleKey + "IsValid", true);
        values.insert(scaleKey + "Scale", scale);
        values.insert(scaleKey + "RawReference", rawA);
        values.insert(scaleKey + "WorldReference", 0.0);
        values.insert(scaleKey + "RawDelta", rawB - rawA);
        values.insert(scaleKey + "MeasuredDistanceMm", (rawB - rawA) * scale);
        values.insert(scaleKey + "EncoderType", encoderType);
        values.insert(scaleKey + "Route", route);
        values.insert(scaleKey + "UpdatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    }
    variables.updateBatchScoped(ProjectName, values);
    variables.scheduleSave();
    if (paired) {
        QMetaObject::invokeMethod(TrackingManagerInstance, "ReloadEncoderCalibration",
                                  Qt::QueuedConnection, Q_ARG(int, encoderId));
        m_encoderLastSampleEpochMs.remove(encoderId);
    }
    refreshSceneTrackingSelector();
    refreshSceneTracking();
    statusBar()->showMessage(tr("Belt calibration saved for Tracking %1.").arg(target + 1), 6500);
}
