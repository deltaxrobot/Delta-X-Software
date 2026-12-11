#include "RobotWindow.h"

#include "HomographyImageView.h"
#include "ImagePipelineController.h"
#include "ImageUnity.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"

#include <QDialogButtonBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFutureWatcher>
#include <QSpinBox>
#include <QScopeGuard>
#include <QTabWidget>
#include <QtConcurrent/QtConcurrentRun>
#include <functional>

namespace
{
QSize unpackSize(const QVariant& value)
{
    const auto fields = value.toList();
    return fields.size() == 2 ? QSize(fields[0].toInt(), fields[1].toInt()) : QSize();
}

ImageRectification::Settings readSettings(const QString& project, const QString& key)
{
    auto& vars = VariableManager::instance();
    return {vars.getVarScoped(project, key + ".Corners").value<QPolygonF>(),
            vars.getVarScoped(project, key + ".Aspect", 1.).toDouble(),
            unpackSize(vars.getVarScoped(project, key + ".InputSize")),
            unpackSize(vars.getVarScoped(project, key + ".RawSize")),
            vars.getVarScoped(project, key + ".LensRevision").toString(),
            vars.getVarScoped(project, key + ".FullFrame", false).toBool()
                ? ImageRectification::Framing::FullFrame : ImageRectification::Framing::LegacyZoom};
}

bool matchesFrame(const ImageRectification::Settings& settings, const PerspectiveFrame& frame)
{
    return settings.inputSize == QSize(frame.image.cols, frame.image.rows) &&
           settings.rawSize == frame.rawSize && settings.lensRevision == frame.lensRevision;
}

class PerspectiveDialog final : public QDialog
{
public:
    PerspectiveDialog(const ImageRectification::Settings& saved, bool enabled, QWidget* parent)
        : QDialog(parent), m_saved(saved)
    {
        setWindowTitle(tr("Perspective Correction"));
        setMinimumSize(630, 530);
        resize(900, 660);
        auto* main = new QVBoxLayout(this);
        auto* tools = new QHBoxLayout;
        auto* reset = new QPushButton(tr("Clear points"), this);
        auto* fit = new QPushButton(tr("Fit"), this);
        auto* find = new QPushButton(tr("Detect board"), this);
        find->setObjectName("perspectiveFindChessboard");
        m_refresh = new QPushButton(tr("Refresh image"), this);
        m_refresh->setObjectName("perspectiveRefreshImage");
        auto* specifySize = new QCheckBox(tr("Specify size"), this);
        auto* cols = new QSpinBox(this);
        auto* rows = new QSpinBox(this);
        for (auto* field : {cols, rows})
            field->setRange(3, 20);
        cols->setValue(9);
        rows->setValue(6);
        cols->setAccessibleName(tr("Chessboard inner columns"));
        rows->setAccessibleName(tr("Chessboard inner rows"));
        tools->addWidget(m_refresh);
        tools->addWidget(reset);
        tools->addWidget(fit);
        tools->addStretch();
        tools->addWidget(specifySize);
        specifySize->setToolTip(tr("Leave off for automatic detection. Otherwise enter the number of inner corners, not squares."));
        tools->addWidget(cols);
        auto* times = new QLabel(QStringLiteral("×"), this);
        tools->addWidget(times);
        tools->addWidget(rows);
        tools->addWidget(find);
        for (auto* field : {static_cast<QWidget*>(cols), static_cast<QWidget*>(rows), static_cast<QWidget*>(times)})
            field->hide();
        connect(specifySize, &QCheckBox::toggled, this, [cols, rows, times](bool manual) {
            cols->setVisible(manual);
            rows->setVisible(manual);
            times->setVisible(manual);
        });
        main->addLayout(tools);

        m_tabs = new QTabWidget(this);
        m_source = new HomographyImageView(m_tabs);
        m_source->setObjectName("perspectiveOriginal");
        m_source->setReferenceOutlineVisible(true);
        m_preview = new HomographyImageView(m_tabs);
        m_preview->setObjectName("perspectivePreview");
        m_preview->setPickingEnabled(false);
        m_tabs->addTab(m_source, tr("Original"));
        m_tabs->addTab(m_preview, tr("Rectified"));
        m_tabs->setTabEnabled(1, false);
        main->addWidget(m_tabs, 1);

        auto* footer = new QHBoxLayout;
        auto* help = new QLabel(tr("Rectangle W/H"), this);
        m_ratio = new QDoubleSpinBox(this);
        m_ratio->setRange(.10, 10.);
        m_ratio->setDecimals(3);
        m_ratio->setValue(1.);
        m_ratio->setAccessibleName(tr("Target rectangle width divided by height"));
        m_ratio->setToolTip(tr("Use the physical width divided by height. For a square, use 1."));
        m_previewButton = new QPushButton(tr("Preview"), this);
        footer->addWidget(help);
        footer->addWidget(m_ratio);
        footer->addWidget(m_previewButton);
        footer->addStretch();
        main->addLayout(footer);
        m_status = new QLabel(tr("Waiting for a camera frame…"), this);
        m_status->setWordWrap(true);
        main->addWidget(m_status);

        auto* actions = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        m_apply = actions->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
        m_apply->setObjectName("perspectiveApply");
        m_apply->setToolTip(tr("Apply full-frame correction. Crop Area, if enabled, is separate."));
        auto* off = actions->addButton(tr("Turn off"), QDialogButtonBox::ActionRole);
        off->setVisible(enabled);
        off->setToolTip(tr("Disable perspective correction for this camera and detector."));
        main->addWidget(actions);
        UiTheme::setControlRole(m_apply, QStringLiteral("primary"));
        UiTheme::polishWidgetTree(this);

        m_find = find;
        updateControls();
        for (auto* button : findChildren<QPushButton*>()) {
            button->setAutoDefault(false);
            button->setDefault(false);
        }
        connect(actions, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(off, &QPushButton::clicked, this, [this] {
            disabled = true;
            accept();
        });
        connect(m_apply, &QPushButton::clicked, this, [this] {
            if (prepareRectifiedImage())
                accept();
        });
        connect(fit, &QPushButton::clicked, this, [this] {
            (m_tabs->currentIndex() == 0 ? m_source : m_preview)->fitFrame();
        });
        connect(reset, &QPushButton::clicked, this, [this] {
            m_source->clearReferences();
            changed();
        });
        connect(m_source, &HomographyImageView::referencePicked, this, [this](int i) {
            for (int step = 1; step < 4; ++step) {
                const int next = (i + step) % 4;
                if (!m_source->reference(next)) {
                    m_source->selectReference(next);
                    break;
                }
            }
            changed();
        });
        connect(m_ratio, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [this] { changed(); });
        connect(m_previewButton, &QPushButton::clicked, this, [this] {
            if (prepareRectifiedImage()) {
                m_tabs->setCurrentIndex(1);
                m_status->setText(tr("Full frame preserved. Apply to use this view in Vision."));
            }
        });
        connect(find, &QPushButton::clicked, this, [this, cols, rows, specifySize] {
            if (m_frame.image.empty() || m_searching)
                return;
            m_searching = true;
            updateControls();
            m_status->setText(tr("Detecting board…"));
            using Result = ImageRectification::BoardDetection;
            auto* watcher = new QFutureWatcher<Result>(this);
            connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher] {
                const auto result = watcher->result();
                watcher->deleteLater();
                m_searching = false;
                if (result.isValid()) {
                    for (int i = 0; i < 4; ++i)
                        m_source->setReference(i, result.corners[i]);
                    m_source->selectReference(0);
                    m_ratio->setValue(result.aspect);
                    changed();
                    if (transform.isValid())
                        m_status->setText(result.kind == ImageRectification::BoardKind::DeltaXCharuco
                            ? tr("ChArUco · %1 markers. Check the outline, then apply.").arg(result.observations)
                            : tr("Chessboard · %1 × %2 inner corners. Check the outline, then apply.")
                                .arg(result.innerCorners.width()).arg(result.innerCorners.height()));
                } else {
                    m_status->setText(tr("No reliable board found. Show the full board, reduce glare, or place the corners manually."));
                    updateControls();
                }
            });
            const auto image = m_frame.image;
            const QSize pattern = specifySize->isChecked() ? QSize(cols->value(), rows->value()) : QSize();
            watcher->setFuture(QtConcurrent::run([image, pattern] {
                return ImageRectification::detectBoard(image, pattern);
            }));
        });
    }

    void setCaptureRequest(std::function<void()> capture)
    {
        m_requestCapture = std::move(capture);
        connect(m_refresh, &QPushButton::clicked, this, [this] { requestFreshFrame(); });
    }

    void requestFreshFrame()
    {
        if (m_searching || m_waiting || !m_requestCapture)
            return;
        m_frame = {};
        m_source->setFrame({});
        changed();
        m_waiting = true;
        updateControls();
        m_status->setText(tr("Waiting for a camera frame…"));
        const auto ticket = ++m_captureTicket;
        m_requestCapture();
        QTimer::singleShot(5500, this, [this, ticket] {
            if (m_waiting && ticket == m_captureTicket) {
                m_waiting = false;
                updateControls();
                m_status->setText(tr("No image received. Check the selected source and refresh."));
            }
        });
    }

    void setFrame(const PerspectiveFrame& frame)
    {
        if (frame.image.empty() || !m_frame.image.empty())
            return;
        m_frame = frame;
        m_waiting = false;
        m_source->setFrame(ImageTool::cvMatToQPixmap(frame.image));
        if (m_saved.corners.size() == 4 && matchesFrame(m_saved, frame)) {
            for (int i = 0; i < 4; ++i)
                m_source->setReference(i, m_saved.corners[i]);
            m_ratio->setValue(m_saved.aspect);
        }
        changed();
    }

    ImageRectification::Transform transform;
    bool disabled = false;

private:
    ImageRectification::Transform solveDraft() const
    {
        QPolygonF points;
        for (int i = 0; i < 4; ++i) {
            if (const auto p = m_source->reference(i))
                points << *p;
        }
        return ImageRectification::solve({points, m_ratio->value(), m_source->frameSize(),
                                          m_frame.rawSize, m_frame.lensRevision});
    }

    bool prepareRectifiedImage()
    {
        if (m_tabs->isTabEnabled(1))
            return true;
        cv::Mat warped;
        if (!ImageRectification::warp(m_frame.image, transform, warped)) {
            m_status->setText(tr("Could not rectify this image. Check the corners or refresh the image."));
            return false;
        }
        m_preview->setFrame(ImageTool::cvMatToQPixmap(warped));
        m_tabs->setTabEnabled(1, true);
        return true;
    }

    void changed()
    {
        transform = solveDraft();
        m_tabs->setTabEnabled(1, false);
        m_tabs->setCurrentIndex(0);
        if (transform.isValid())
            m_status->setText(tr("Four corners ready. Check the ratio, then apply."));
        else if (transform.error == ImageRectification::SolveError::UnboundedFrame)
            m_status->setText(tr("This angle cannot preserve the whole frame. Try a less tilted camera view or adjust the corners."));
        else
            m_status->setText(tr("Detect a board, or click its four corners clockwise from top-left."));
        updateControls();
    }

    void updateControls()
    {
        const bool ready = !m_frame.image.empty() && !m_searching;
        m_refresh->setEnabled(!m_searching && !m_waiting);
        m_find->setEnabled(ready);
        m_source->setPickingEnabled(ready);
        m_ratio->setEnabled(ready);
        m_previewButton->setEnabled(ready && transform.isValid());
        m_apply->setEnabled(ready && transform.isValid());
    }

    PerspectiveFrame m_frame;
    ImageRectification::Settings m_saved;
    HomographyImageView *m_source = nullptr, *m_preview = nullptr;
    QTabWidget* m_tabs = nullptr;
    QDoubleSpinBox* m_ratio = nullptr;
    QPushButton *m_previewButton = nullptr, *m_find = nullptr, *m_apply = nullptr;
    QPushButton* m_refresh = nullptr;
    QLabel* m_status = nullptr;
    bool m_searching = false;
    bool m_waiting = false;
    quint64 m_captureTicket = 0;
    std::function<void()> m_requestCapture;
};
} // namespace

bool RobotWindow::restorePerspectiveTool()
{
    const auto prefix = m_visionPage->ui->cbSelectedDetecting->currentText() + ".WarpEnable";
    const auto key = sceneVisionKey();
    auto& vars = VariableManager::instance();
    const bool scoped = !key.isEmpty() && vars.containsFullKeyScoped(ProjectName, key + ".Perspective.Enabled");
    bool enabled = vars.getVarScoped(ProjectName, scoped ? key + ".Perspective.Enabled" : prefix, false).toBool();
    ImageRectification::Transform transform;
    bool valid = true;
    if (scoped && enabled) {
        transform = ImageRectification::solve(readSettings(ProjectName, key + ".Perspective"));
        valid = transform.isValid() && transform.settings.rawSize.isValid();
        enabled &= valid;
    }
    m_imagePipelineController->setRectification(transform);
    m_imagePipelineController->configureWarpCrop(enabled, m_visionPage->ui->pbCropTool->isChecked());
    m_visionPage->ui->pbWarpTool->setChecked(enabled);
    return valid;
}

void RobotWindow::openPerspectiveTool()
{
    const bool enabled = m_imagePipelineController->warpEnabled();
    m_visionPage->ui->pbWarpTool->setChecked(enabled); // Only Apply or Turn off changes this state.
    const auto key = sceneVisionKey();
    if (!cameraEditsAllowed() || m_detectorTracking || key.isEmpty() ||
        m_detectorBackend == QStringLiteral("Offline")) {
        statusBar()->showMessage(tr("Select an available source and stop tracking before editing Perspective."), 6000);
        return;
    }
    const auto epoch = m_cameraInputEpoch;
    const bool wasLive = CameraTimer.isActive();
    if (wasLive)
        StartContinuousCapture(false);
    const auto restorePreview = qScopeGuard([this, wasLive, key, epoch] {
        if (wasLive && epoch == m_cameraInputEpoch && key == sceneVisionKey() &&
            !CameraTimer.isActive() && !m_detectorTracking && cameraEditsAllowed() &&
            !m_detectorBackend.isEmpty() && m_detectorBackend != QStringLiteral("Offline"))
            StartContinuousCapture(true);
    });
    PerspectiveDialog dialog(readSettings(ProjectName, key + ".Perspective"), enabled, this);
    connect(m_imagePipelineController, &ImagePipelineController::perspectiveFrameReady, &dialog,
            [this, &dialog] { dialog.setFrame(m_imagePipelineController->perspectiveFrame()); });
    dialog.setCaptureRequest([this] {
        QMetaObject::invokeMethod(CameraInstance, &Camera::GeneralCapture, Qt::QueuedConnection);
    });
    const auto frame = m_imagePipelineController->perspectiveFrame();
    if (!frame.image.empty())
        dialog.setFrame(frame);
    else
        dialog.requestFreshFrame();
    if (dialog.exec() != QDialog::Accepted || key != sceneVisionKey() || epoch != m_cameraInputEpoch ||
        !cameraEditsAllowed() || m_detectorTracking)
        return;

    const auto prefix = key + ".Perspective";
    auto& vars = VariableManager::instance();
    if (dialog.disabled) {
        vars.updateVarScoped(ProjectName, prefix + ".Enabled", false);
    } else {
        const auto& settings = dialog.transform.settings;
        vars.updateBatchScoped(ProjectName, {{prefix + ".Enabled", true},
            {prefix + ".FullFrame", settings.framing == ImageRectification::Framing::FullFrame},
            {prefix + ".Corners", QVariant::fromValue(settings.corners)},
            {prefix + ".Aspect", settings.aspect},
            {prefix + ".InputSize", QVariantList{settings.inputSize.width(), settings.inputSize.height()}},
            {prefix + ".RawSize", QVariantList{settings.rawSize.width(), settings.rawSize.height()}},
            {prefix + ".LensRevision", settings.lensRevision}});
    }
    restorePerspectiveTool();
    vars.scheduleSave();
    QMetaObject::invokeMethod(CameraInstance, &Camera::GeneralCapture, Qt::QueuedConnection);
}
