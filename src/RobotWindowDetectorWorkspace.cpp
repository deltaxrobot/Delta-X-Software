#include "RobotWindow.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"
#include "GeometryPage.h"
#include "ui_GeometryPage.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"

#include <QButtonGroup>
#include <QFontDatabase>
#include <QHeaderView>
#include "ElidedLabel.h"
#include <QScrollArea>
#include <QSplitter>
#include <QSpinBox>
#include <QGridLayout>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <cmath>

namespace {
class TrackedRowDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QString displayText(const QVariant& value, const QLocale& locale) const override
    {
        if (value.userType() == QMetaType::Float || value.userType() == QMetaType::Double)
            return locale.toString(value.toDouble(), 'f', 1);
        return QStyledItemDelegate::displayText(value, locale);
    }
};

QLabel* stepHint(const QString& text, QWidget* parent)
{
    auto* hint = new QLabel(text, parent);
    hint->setProperty("textRole", "hint");
    hint->setWordWrap(true);
    return hint;
}

void clearGrid(QGridLayout* grid)
{
    while (auto* item = grid->takeAt(0)) {
        if (auto* widget = item->widget())
            widget->hide();
        delete item;
    }
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(5);
}

void putRow(QGridLayout* grid, int row, const QList<QWidget*>& widgets)
{
    for (int column = 0; column < widgets.size(); ++column) {
        grid->addWidget(widgets.at(column), row, column);
        widgets.at(column)->show();
    }
}
}

void RobotWindow::setupDetectorWorkspace(QWidget* toolbar)
{
    auto* workspace = m_visionPage->ui->verticalLayout_25;
    workspace->setContentsMargins(8, 8, 8, 8);
    workspace->setSpacing(8);
    workspace->removeWidget(m_visionPage->ui->saObjectDetecting);
    m_visionWorkspace = new QStackedWidget(ui->tObjectDetecting);
    workspace->addWidget(m_visionWorkspace);
    auto* normal = new QWidget(m_visionWorkspace);
    auto* content = new QVBoxLayout(normal);
    content->setContentsMargins(0, 0, 0, 0);
    content->setSpacing(workspace->spacing());
    content->addWidget(toolbar);
    content->addWidget(createVisionStepBar());
    content->addWidget(m_visionPage->ui->splitter, 1);
    m_visionWorkspace->addWidget(normal);

    // The job is the saved unit of work, so it leads the toolbar.
    auto* toolbarRow = qobject_cast<QBoxLayout*>(toolbar->layout());
    m_visionPage->ui->label_191->setText(tr("Job"));
    m_visionPage->ui->label_191->setBuddy(m_visionPage->ui->cbSelectedDetecting);
    m_visionPage->ui->cbSelectedDetecting->setAccessibleName(tr("Vision job"));
    m_visionPage->ui->cbSelectedDetecting->setToolTip(
        tr("A job keeps its parts, calibration and output together. Programs name it in detect()."));
    for (auto* widget : QList<QWidget*>{m_visionPage->ui->label_191, m_visionPage->ui->cbSelectedDetecting})
        m_visionPage->ui->horizontalLayout_17->removeWidget(widget);
    toolbarRow->insertWidget(0, m_visionPage->ui->label_191);
    toolbarRow->insertWidget(1, m_visionPage->ui->cbSelectedDetecting);

    m_visionPage->ui->splitter->setOrientation(Qt::Horizontal);
    m_visionPage->ui->splitter->setChildrenCollapsible(false);
    m_visionPage->ui->splitter->setHandleWidth(7);
    m_visionPage->ui->splitter->setStretchFactor(0, 1);
    m_visionPage->ui->splitter->setStretchFactor(1, 0);
    m_visionPage->ui->splitter->handle(1)->setAccessibleName(tr("Camera and settings divider"));
    m_visionPage->ui->splitter->handle(1)->setToolTip(tr("Drag to resize the settings panel."));

    m_visionPage->ui->gbImageViewer->setCheckable(false);
    m_visionPage->ui->gbImageViewer->setTitle({});
    m_visionPage->ui->gbImageViewer->setMinimumSize(295, 180);
    m_visionPage->ui->fImageViewer->show();
    m_visionPage->ui->verticalLayout_7->setContentsMargins(8, 8, 8, 6);
    m_visionPage->ui->frame_15->hide();
    m_visionPage->ui->frame_17->hide();
    m_visionPage->ui->lbDisplayRatio_3->hide();

    auto* tools = new QHBoxLayout;
    tools->setSpacing(5);
    m_visionPage->ui->pbCropTool->setText(tr("Crop"));
    m_visionPage->ui->pbCropTool->setToolTip(tr("Toggle the crop. Turn it off to adjust the rectangle in the preview."));
    tools->addWidget(m_visionPage->ui->pbFilterTool);
    tools->addWidget(m_visionPage->ui->pbCropTool);
    tools->addWidget(m_visionPage->ui->pbWarpTool);
    tools->addWidget(m_visionPage->ui->pbCalibrateImageMapping);
    m_visionPage->ui->pbCalibrateImageMapping->setToolTip(tr("Calibrate XY for the selected job and camera."));
    m_visionPage->ui->pbMappingPointTool->setStyleSheet({});
    m_visionPage->ui->pbMappingPointTool->setAccessibleName(tr("Read XY"));
    tools->addWidget(m_visionPage->ui->pbMappingPointTool);
    tools->addStretch();
    m_visionPage->ui->verticalLayout_7->insertLayout(0, tools);
    m_visionPage->ui->fImageViewer->installEventFilter(this);

    auto* preview = new QWidget(m_visionPage->ui->fImageViewer);
    preview->setObjectName(QStringLiteral("detectorPreview"));
    auto* layers = new QGridLayout(preview);
    layers->setContentsMargins(0, 0, 0, 0);
    auto* empty = new QLabel(tr("No image"), preview);
    empty->setObjectName(QStringLiteral("detectorEmptyPreview"));
    empty->setAlignment(Qt::AlignCenter);
    empty->setProperty("textRole", "hint");
    empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_visionPage->ui->gvImageViewer->setAccessibleName(tr("Camera preview"));
    m_visionPage->ui->gvImageViewer->setToolTip(tr("Scroll with Ctrl to zoom. Drag the image to pan."));
    layers->addWidget(m_visionPage->ui->gvImageViewer, 0, 0);
    layers->addWidget(empty, 0, 0);
    auto* readout = new QWidget(preview);
    readout->setAttribute(Qt::WA_TransparentForMouseEvents);
    setupReadXY(readout);
    layers->addWidget(readout, 0, 0);
    m_frameState = new ElidedLabel(m_visionPage->ui->fImageViewer);
    m_frameState->setObjectName(QStringLiteral("visionFrameState"));
    m_frameAction = new QToolButton(m_visionPage->ui->fImageViewer);
    m_frameAction->setObjectName(QStringLiteral("visionFrameAction"));
    connect(m_frameAction, &QToolButton::clicked, this, [this] {
        if (detectorHasLiveInput() && !CameraTimer.isActive() && cameraEditsAllowed()) {
            resumeDetectorView();
            StartContinuousCapture(true);
        } else if (m_holdingDetectorView) {
            resumeDetectorView();
        } else if (!m_latestDetectorView.image.isNull()) {
            m_holdingDetectorView = true;
            updateDetectedObjectsStatus();
        }
    });
    m_visionPage->ui->horizontalLayout_7->addWidget(preview, 1);
    m_visionPage->ui->verticalLayout_7->setStretchFactor(m_visionPage->ui->horizontalLayout_7, 1);
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::imageAvailabilityChanged, empty,
            [empty](bool available) {
        empty->setVisible(!available);
    });

    auto* controls = new QHBoxLayout;
    controls->setSpacing(5);
    controls->addWidget(m_frameState);
    controls->addWidget(m_frameAction);
    controls->addSpacing(5);
    auto* fit = new QToolButton(m_visionPage->ui->fImageViewer);
    fit->setObjectName(QStringLiteral("detectorFitImage"));
    fit->setText(tr("Fit"));
    fit->setToolTip(tr("Fit the whole image and keep it in view as the panel resizes."));
    connect(fit, &QToolButton::clicked, m_visionPage->ui->gvImageViewer, &ImageViewer::FitImage);
    m_visionPage->ui->pbZoomOutCameraView->setText(QStringLiteral("−"));
    m_visionPage->ui->pbZoomOutCameraView->setAccessibleName(tr("Zoom out"));
    m_visionPage->ui->pbZoomOutCameraView->setToolTip(tr("Zoom out"));
    m_visionPage->ui->pbZoomInCameraView->setText(QStringLiteral("+"));
    m_visionPage->ui->pbZoomInCameraView->setAccessibleName(tr("Zoom in"));
    m_visionPage->ui->pbZoomInCameraView->setToolTip(tr("Zoom in"));
    for (auto* button : {m_visionPage->ui->pbZoomOutCameraView, m_visionPage->ui->pbZoomInCameraView}) {
        button->setProperty("iconOnly", true);
        button->show();
    }
    m_visionPage->ui->lbDisplayRatio->setProperty("textRole", "hint");
    m_visionPage->ui->lbMatSize->setProperty("textRole", "hint");
    m_visionPage->ui->lbMatSize->setToolTip(tr("Detector image size after resize, perspective and crop (pixels)"));
    controls->addWidget(m_visionPage->ui->pbZoomOutCameraView);
    controls->addWidget(fit);
    controls->addWidget(m_visionPage->ui->pbZoomInCameraView);
    controls->addWidget(m_visionPage->ui->lbDisplayRatio);
    controls->addStretch();
    auto* details = new QHBoxLayout;
    details->setSpacing(6);
    details->addWidget(m_detectorStatus);
    m_detectorMotionReadout = new ElidedLabel(m_visionPage->ui->fImageViewer);
    m_detectorMotionReadout->setObjectName(QStringLiteral("detectorCameraMotionReadout"));
    m_detectorMotionReadout->hide();
    details->addWidget(m_detectorMotionReadout);
    details->addWidget(m_visionPage->ui->lbMatSize);
    m_detectorFooter = new QBoxLayout(QBoxLayout::LeftToRight);
    m_detectorFooter->setSpacing(4);
    m_detectorFooter->addLayout(controls, 1);
    m_detectorFooter->addLayout(details);
    m_visionPage->ui->verticalLayout_7->addLayout(m_detectorFooter);
    updateDetectorImageTools();
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::zoomChanged,
            m_visionPage, &VisionPage::showImageInfo);
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::imageAvailabilityChanged,
            m_visionPage, &VisionPage::showImageInfo);
    m_visionPage->showImageInfo();

    m_geometryPage->ui->cbTrackingEncoderSource->addItem(tr("Camera motion"), Tracking::cameraMotionSource());
    auto* settings = new QTabWidget(m_visionPage->ui->fObjectDetectingTool);
    settings->setObjectName(QStringLiteral("detectorSettingsTabs"));
    settings->tabBar()->hide();
    m_visionPages = settings;
    m_visionPage->ui->fObjectDetectingTool->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_visionPage->ui->fObjectDetectingTool->setMinimumSize(275, 114);
    m_visionPage->ui->verticalLayout_32->setContentsMargins(0, 0, 0, 0);
    m_visionPage->ui->verticalSpacer_11->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_visionPage->ui->verticalLayout_32->insertWidget(0, settings, 1);

    m_visionNotice = new QWidget(m_visionPage->ui->fObjectDetectingTool);
    m_visionNotice->setObjectName(QStringLiteral("visionNotice"));
    auto* noticeRow = new QHBoxLayout(m_visionNotice);
    noticeRow->setContentsMargins(8, 5, 8, 5);
    m_visionNoticeText = new QLabel(m_visionNotice);
    m_visionNoticeText->setWordWrap(true);
    m_visionNoticeJump = new QPushButton(m_visionNotice);
    m_visionNoticeJump->setObjectName(QStringLiteral("visionNoticeJump"));
    noticeRow->addWidget(m_visionNoticeText, 1);
    noticeRow->addWidget(m_visionNoticeJump);
    m_visionNotice->hide();
    m_visionPage->ui->verticalLayout_32->insertWidget(0, m_visionNotice);
    connect(m_visionNoticeJump, &QPushButton::clicked, this, [this] {
        if (m_visionState.blockedStep >= 0)
            selectVisionStep(m_visionState.blockedStep);
    });

    // Pages follow the step order; index -1 appends.
    auto addSection = [settings](const QString& name, const QList<QWidget*>& widgets,
                                  QScrollArea* scroll = nullptr, int index = -1) {
        if (!scroll)
            scroll = new QScrollArea(settings);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* content = scroll->widget();
        if (!content)
            scroll->setWidget(content = new QWidget);
        auto* layout = qobject_cast<QVBoxLayout*>(content->layout());
        if (!layout)
            layout = new QVBoxLayout(content);
        content->setMinimumHeight(0);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(7);
        for (auto* widget : widgets) {
            layout->addWidget(widget);
            widget->show();
        }
        layout->addStretch();
        settings->insertTab(index < 0 ? settings->count() : index, scroll, name);
    };

    for (auto* box : {m_visionPage->ui->gbCameraObject, m_visionPage->ui->gbTracking, m_visionPage->ui->gbCameraVariable, m_visionPage->ui->gbImageProvider}) {
        box->setTitle({});
        box->setCheckable(false);
    }
    for (auto* panel : {m_visionPage->ui->fVisionObjectFrame, m_visionPage->ui->fVisionVariableFrame, m_visionPage->ui->fTracking,
                         m_visionPage->ui->fImageProvider})
        panel->show();

    m_visionPage->ui->horizontalLayout_17->setDirection(QBoxLayout::TopToBottom);
    m_visionPage->ui->horizontalSpacer_49->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_visionPage->ui->verticalLayout_40->setContentsMargins(5, 5, 5, 5);
    m_visionPage->ui->verticalLayout_31->setContentsMargins(0, 0, 0, 0);

    auto* blobs = m_visionPage->ui->gridLayout_14;
    clearGrid(blobs);
    putRow(blobs, 0, {m_visionPage->ui->label_163, m_visionPage->ui->cbObjectType});
    m_visionPage->ui->label_54->setText(tr("Size (px)"));
    m_visionPage->ui->label_55->setText(tr("Target"));
    putRow(blobs, 1, {m_visionPage->ui->label_54, m_visionPage->ui->label_55, m_visionPage->ui->label_172, m_visionPage->ui->label_173});
    putRow(blobs, 2, {m_visionPage->ui->label_42, m_visionPage->ui->leWRec, m_visionPage->ui->leMinWRec, m_visionPage->ui->leMaxWRec});
    putRow(blobs, 3, {m_visionPage->ui->label_43, m_visionPage->ui->leLRec, m_visionPage->ui->leMinLRec, m_visionPage->ui->leMaxLRec});

    auto* circles = m_visionPage->ui->gridLayout_29;
    clearGrid(circles);
    putRow(circles, 0, {m_visionPage->ui->label_188, m_visionPage->ui->leEdgeThreshold, m_visionPage->ui->label_198});
    putRow(circles, 1, {m_visionPage->ui->label_190, m_visionPage->ui->leCenterThreshold, m_visionPage->ui->label_199});
    putRow(circles, 2, {m_visionPage->ui->label_192, m_visionPage->ui->leMinRadius, m_visionPage->ui->label_193});
    putRow(circles, 3, {m_visionPage->ui->label_194, m_visionPage->ui->leMaxRadius, m_visionPage->ui->label_195});

    auto* extraTools = new QWidget;
    auto* extraRow = new QHBoxLayout(extraTools);
    extraRow->setContentsMargins(0, 0, 0, 0);
    extraRow->addWidget(m_visionPage->ui->pbGetSizeTool);
    extraRow->addStretch();
    addSection(VisionWorkflow::title(VisionWorkflow::Parts),
               {stepHint(tr("Choose how to detect parts."),
                         settings),
                m_visionPage->ui->fObjectDetectingTitle, extraTools, m_visionPage->ui->gbCameraObject});
    m_visionPage->ui->verticalLayout_39->setContentsMargins(5, 5, 5, 5);
    m_visionPage->ui->verticalLayout_51->setContentsMargins(0, 0, 0, 0);
    m_visionPage->ui->horizontalSpacer_65->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_visionPage->ui->horizontalSpacer_62->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_visionPage->ui->lbCameraState->hide();
    m_visionPage->ui->label_179->setText(QStringLiteral("×"));
    m_visionPage->ui->leImageWidth->setAccessibleName(tr("Processing image width"));
    m_visionPage->ui->leImageHeight->setAccessibleName(tr("Processing image height"));
    auto* imageActions = new QHBoxLayout;
    imageActions->addWidget(m_visionPage->ui->pbSaveImage);
    imageActions->addWidget(m_visionPage->ui->pbRefreshImageFolder);
    imageActions->addStretch();
    m_visionPage->ui->verticalLayout_51->insertLayout(4, imageActions);
    addSection(VisionWorkflow::title(VisionWorkflow::Image),
               {stepHint(tr("Pick the camera in the toolbar. Crop and Perspective above the image "
                            "choose the area to process."), settings),
                m_visionPage->ui->gbImageProvider}, m_visionPage->ui->saObjectDetecting, 0);

    m_visionCalibrationStatus = new QLabel(settings);
    m_visionCalibrationStatus->setObjectName(QStringLiteral("visionCalibrationStatus"));
    m_visionCalibrationStatus->setWordWrap(true);
    addSection(VisionWorkflow::title(VisionWorkflow::Calibration),
               {m_visionCalibrationStatus,
                stepHint(tr("Calibrate XY links points in the image to robot X and Y. "
                            "Read XY then shows the robot position under the pointer, so you can "
                            "check a few known points."), settings)});
    auto* trackingTarget = new QWidget;
    auto* targetRow = new QHBoxLayout(trackingTarget);
    targetRow->setContentsMargins(0, 0, 0, 0);
    targetRow->addWidget(m_visionPage->ui->label_6);
    targetRow->addWidget(m_visionPage->ui->cbTrackingThreadForCamera, 1);
    m_visionPage->ui->label_176->parentWidget()->hide();
    auto* matching = m_visionPage->ui->gridLayout_17;
    clearGrid(matching);
    putRow(matching, 0, {m_visionPage->ui->label_45, m_visionPage->ui->leIoUThreshold});
    m_visionPage->ui->label_183->setText(tr("Distance X"));
    m_visionPage->ui->label_225->setText(tr("Distance Y"));
    putRow(matching, 1, {m_visionPage->ui->label_183, m_visionPage->ui->leDistanceThreshold, m_visionPage->ui->label_182});
    putRow(matching, 2, {m_visionPage->ui->label_225, m_visionPage->ui->leDistanceThreshold_Y, m_visionPage->ui->label_237});
    auto* belt = new QWidget(settings);
    auto* beltLayout = new QVBoxLayout(belt);
    beltLayout->setContentsMargins(0, 0, 0, 0);
    auto* encoderRow = new QHBoxLayout;
    auto* encoderLabel = new QLabel(tr("Motion"), belt);
    m_beltEncoder = new QComboBox(belt);
    m_beltEncoder->setObjectName(QStringLiteral("detectorBeltEncoder"));
    m_beltEncoder->setAccessibleName(tr("Tracking motion source"));
    encoderLabel->setBuddy(m_beltEncoder);
    encoderRow->addWidget(encoderLabel);
    encoderRow->addWidget(m_beltEncoder, 1);
    beltLayout->addLayout(encoderRow);
    connect(m_beltEncoder, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        setTrackingEncoder(detectorTrackingTarget(), m_beltEncoder->itemData(index).toString());
    });
    m_detectorMotionFps = new QSpinBox(belt);
    m_detectorMotionFps->setObjectName(QStringLiteral("detectorCameraMotionFps"));
    m_detectorMotionFps->setAccessibleName(tr("Target tracking FPS"));
    m_detectorMotionFps->setToolTip(tr("Target tracking frame rate. The live readout shows the measured rate."));
    m_detectorMotionFps->setRange(2, 60);
    m_detectorMotionFps->setSuffix(tr(" FPS"));
    m_detectorMotionFps->setKeyboardTracking(false);
    beltLayout->addWidget(m_detectorMotionFps);
    connect(m_detectorMotionFps, qOverload<int>(&QSpinBox::valueChanged), this, [this](int fps) {
        const int target = detectorTrackingTarget();
        if (!cameraEditsAllowed() || !usesCameraMotion(target))
            return;
        auto& vars = VariableManager::instance();
        vars.updateVarScoped(ProjectName, QStringLiteral("tracking%1.CameraMotion.Fps").arg(target), fps);
        vars.scheduleSave();
        if (m_detectorTracking && target == m_runningDetectorTrackingId)
            CameraTimer.setInterval(qRound(1000.0 / fps));
    });
    m_beltTrackingButton = new QPushButton(tr("Calibrate belt…"), belt);
    m_beltTrackingButton->setObjectName(QStringLiteral("detectorCalibrateBelt"));
    m_beltTrackingButton->setToolTip(tr("Measure the belt direction and optionally calibrate encoder travel."));
    m_beltTrackingStatus = new QLabel(belt);
    m_beltTrackingStatus->setObjectName(QStringLiteral("detectorBeltStatus"));
    m_beltTrackingStatus->setWordWrap(true);
    beltLayout->addWidget(m_beltTrackingButton);
    beltLayout->addWidget(m_beltTrackingStatus);
    connect(m_beltTrackingButton, &QPushButton::clicked, this,
            [this] { openBeltCalibration(detectorTrackingTarget()); });
    auto* runtime = new QPushButton(tr("Tracking runtime…"), settings);
    runtime->setObjectName(QStringLiteral("trackingRuntimeSettings"));
    auto* runtimeDialog = new QDialog(this);
    runtimeDialog->setWindowTitle(tr("Tracking Runtime Configuration"));
    runtimeDialog->resize(700, 620);
    auto* runtimeLayout = new QVBoxLayout(runtimeDialog);
    auto* runtimeScroll = new QScrollArea(runtimeDialog);
    runtimeScroll->setWidgetResizable(true);
    runtimeScroll->setFrameShape(QFrame::NoFrame);
    m_geometryPage->ui->gbTrackingManager->setChecked(true);
    m_geometryPage->ui->gbTrackingManager->setCheckable(false);
    m_geometryPage->ui->fTrackingManager->show();
    runtimeScroll->setWidget(m_geometryPage->ui->gbTrackingManager);
    runtimeLayout->addWidget(runtimeScroll);
    auto* closeRuntime = new QPushButton(tr("Close"), runtimeDialog);
    runtimeLayout->addWidget(closeRuntime, 0, Qt::AlignRight);
    connect(runtime, &QPushButton::clicked, runtimeDialog, &QDialog::open);
    connect(closeRuntime, &QPushButton::clicked, runtimeDialog, &QDialog::close);
    addSection(VisionWorkflow::title(VisionWorkflow::Output),
               {stepHint(tr("None: the program reads parts with detect(). "
                            "A tracking list: parts on a moving belt are followed until the robot picks them."),
                         settings),
                trackingTarget, belt, runtime, m_visionPage->ui->gbTracking});
    auto* table = m_visionPage->ui->tvObjectTable;
    m_visionPage->ui->verticalLayout_34->setContentsMargins(0, 0, 0, 0);
    m_visionPage->ui->verticalLayout_34->setStretchFactor(table, 1);
    table->setMinimumHeight(210);
    table->setAccessibleName(tr("Tracked objects"));
    table->setToolTip(tr("Double-click a row for details. Right-click for actions."));
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setItemDelegate(new TrackedRowDelegate(table));
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(29);
    auto* trackedHeader = table->horizontalHeader();
    trackedHeader->setMinimumSectionSize(32);
    trackedHeader->setSectionResizeMode(QHeaderView::Stretch);
    for (int column = 0; column < table->model()->columnCount(); ++column)
        table->setColumnHidden(column, column != ObjectInfoModel::Uid && column != ObjectInfoModel::X &&
                                      column != ObjectInfoModel::Y && column != ObjectInfoModel::State);
    trackedHeader->setSectionResizeMode(ObjectInfoModel::Uid, QHeaderView::Fixed);
    trackedHeader->setSectionResizeMode(ObjectInfoModel::State, QHeaderView::Fixed);
    table->setColumnWidth(ObjectInfoModel::Uid, 44);
    table->setColumnWidth(ObjectInfoModel::State, 76);
    table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_visionPage->ui->lblConveyorTitle->setText(tr("Conveyor"));
    m_visionPage->ui->verticalLayout_ConveyorViz->setContentsMargins(0, 0, 0, 0);
    m_visionPage->ui->fConveyorVisualization->setMaximumHeight(250);
    m_visionPage->ui->horizontalLayout_AddObject->setDirection(QBoxLayout::TopToBottom);
    m_visionPage->ui->horizontalLayout_AddObject->setContentsMargins(0, 0, 0, 0);
    auto* testObject = m_visionPage->ui->gridLayout_AddObject;
    clearGrid(testObject);
    m_visionPage->ui->lblObjectX->setText(tr("X (mm)"));
    m_visionPage->ui->lblObjectY->setText(tr("Y (mm)"));
    m_visionPage->ui->lblObjectSize->setText(tr("Width"));
    m_visionPage->ui->lblObjectHeight->setText(tr("Height"));
    putRow(testObject, 0, {m_visionPage->ui->lblObjectX, m_visionPage->ui->leAddObjectX});
    putRow(testObject, 1, {m_visionPage->ui->lblObjectY, m_visionPage->ui->leAddObjectY});
    putRow(testObject, 2, {m_visionPage->ui->lblObjectSize, m_visionPage->ui->leAddObjectWidth});
    putRow(testObject, 3, {m_visionPage->ui->lblObjectHeight, m_visionPage->ui->leAddObjectHeight});
    auto* bounds = m_visionPage->ui->gridLayout_15;
    clearGrid(bounds);
    putRow(bounds, 0, {m_visionPage->ui->label_196, m_visionPage->ui->leDetectingObjectListName});
    m_visionPage->ui->label_44->setText(tr("Bounds (mm)"));
    bounds->addWidget(m_visionPage->ui->label_44, 1, 0, 1, 2);
    m_visionPage->ui->label_44->show();
    putRow(bounds, 2, {m_visionPage->ui->label_56, m_visionPage->ui->leLimitMinX});
    putRow(bounds, 3, {m_visionPage->ui->label_155, m_visionPage->ui->leLimitMaxX});
    putRow(bounds, 4, {m_visionPage->ui->label_156, m_visionPage->ui->leLimitMinY});
    putRow(bounds, 5, {m_visionPage->ui->label_157, m_visionPage->ui->leLimitMaxY});
    m_visionPage->ui->label_34->hide();
    m_visionPage->ui->cbAutoUpdateObjectsDisplay->hide();
    m_visionPage->ui->pbUpdateObjectToView->hide();
    m_visionPage->ui->horizontalSpacer_50->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_visionPage->ui->pbClearDetectObjects->setText(tr("Clear"));
    m_visionPage->ui->pbClearDetectObjects->setIcon({});
    m_visionPage->ui->pbClearDetectObjects->setToolTip(tr("Clear objects from the selected tracking list."));
    m_visionPage->ui->lblObjectCount->setStyleSheet({});
    m_visionPage->ui->lblObjectCount->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_visionPage->ui->lblObjectCount->setProperty("textRole", "hint");
    m_visionPage->ui->lblObjectCount->setText(tr("0 tracked"));
    auto* objectActions = new QHBoxLayout;
    objectActions->addWidget(m_visionPage->ui->lblObjectCount, 1);
    auto* trackingTools = new QWidget(m_visionPage->ui->gbCameraVariable);
    trackingTools->setObjectName(QStringLiteral("trackedTools"));
    auto* trackingToolsLayout = new QVBoxLayout(trackingTools);
    trackingToolsLayout->setContentsMargins(0, 0, 0, 0);
    trackingToolsLayout->addWidget(m_visionPage->ui->fConveyorVisualization);
    trackingToolsLayout->addWidget(m_visionPage->ui->fAddObjectPanel);
    trackingToolsLayout->addWidget(m_visionPage->ui->fVisionVariableFrame);
    trackingTools->hide();
    auto* toolsToggle = new QToolButton(m_visionPage->ui->gbCameraVariable);
    toolsToggle->setObjectName(QStringLiteral("trackedToolsToggle"));
    toolsToggle->setText(tr("Tools"));
    toolsToggle->setCheckable(true);
    toolsToggle->setArrowType(Qt::RightArrow);
    toolsToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolsToggle->setToolTip(tr("Show the conveyor map, test objects and tracking bounds."));
    connect(toolsToggle, &QToolButton::toggled, this, [trackingTools, toolsToggle](bool expanded) {
        trackingTools->setVisible(expanded);
        toolsToggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
    });
    objectActions->addWidget(toolsToggle);
    objectActions->addWidget(m_visionPage->ui->pbClearDetectObjects);
    m_visionPage->ui->verticalLayout_34->insertLayout(0, objectActions);
    m_visionPage->ui->lblObjectCount->show();
    m_visionPage->ui->verticalLayout_34->addWidget(trackingTools);
    auto* objectsScroll = new QScrollArea(settings);
    objectsScroll->setObjectName(QStringLiteral("detectorObjectsScroll"));
    m_detectorObjectModes = new QTabBar;
    m_detectorObjectModes->setObjectName(QStringLiteral("detectorObjectModes"));
    m_detectorObjectModes->setAccessibleName(tr("Object list view"));
    m_detectorObjectModes->setExpanding(false);
    m_detectorObjectModes->addTab(tr("Detected"));
    m_detectorObjectModes->addTab(tr("Tracked"));
    m_detectorObjectModes->setTabToolTip(0, tr("Observations from the displayed image."));
    m_detectorObjectModes->setTabToolTip(1, tr("Objects in the tracking list selected under Output."));

    m_detectedObjectsPane = new QWidget;
    auto* detectedLayout = new QVBoxLayout(m_detectedObjectsPane);
    detectedLayout->setContentsMargins(0, 0, 0, 0);
    auto* detectedHeader = new QHBoxLayout;
    m_detectedObjectsStatus = new QLabel(m_detectedObjectsPane);
    m_detectedObjectsStatus->setObjectName(QStringLiteral("detectedObjectsStatus"));
    m_detectedObjectsStatus->setWordWrap(true);
    detectedHeader->addWidget(m_detectedObjectsStatus, 1);
    detectedLayout->addLayout(detectedHeader);

    m_detectedObjectsTable = new QTableWidget(0, 4, m_detectedObjectsPane);
    m_detectedObjectsTable->setObjectName(QStringLiteral("detectedObjectsTable"));
    m_detectedObjectsTable->setAccessibleName(tr("Detected objects"));
    m_detectedObjectsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_detectedObjectsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_detectedObjectsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_detectedObjectsTable->setMinimumHeight(150);
    m_detectedObjectsTable->setHorizontalHeaderLabels(
        {QStringLiteral("#"), tr("Type"), tr("X (px)"), tr("Y (px)")});
    m_detectedObjectsTable->verticalHeader()->hide();
    auto* detectionHeader = m_detectedObjectsTable->horizontalHeader();
    detectionHeader->setMinimumSectionSize(25);
    detectionHeader->setSectionResizeMode(QHeaderView::Stretch);
    detectionHeader->setSectionResizeMode(0, QHeaderView::Fixed);
    m_detectedObjectsTable->setColumnWidth(0, 28);
    detectedLayout->addWidget(m_detectedObjectsTable);
    addSection(VisionWorkflow::title(VisionWorkflow::Run),
               {m_detectorObjectModes, m_detectedObjectsPane, m_visionPage->ui->gbCameraVariable}, objectsScroll);
    auto* objectsLayout = qobject_cast<QVBoxLayout*>(objectsScroll->widget()->layout());
    objectsLayout->setStretchFactor(m_visionPage->ui->gbCameraVariable, 1);
    connect(m_detectorObjectModes, &QTabBar::currentChanged, this,
            [this](int index) { showTrackedObjectList(index == 1); });
    connect(m_detectedObjectsTable, &QTableWidget::itemSelectionChanged, this, [this] {
        // Detection row numbers only identify objects within this image.
        const auto selection = m_detectedObjectsTable->selectedItems();
        if (selection.isEmpty())
            return;
        const auto outline = m_displayedDetectorOutlines.value(selection.first()->row());
        m_visionPage->ui->gvImageViewer->HighlightObject(outline);
        if (!outline.isEmpty()) {
            m_holdingDetectorView = true;
            updateDetectedObjectsStatus();
        }
    });
    showTrackedObjectList(false);
    updateDetectedObjectsStatus();
    connect(settings, &QTabWidget::currentChanged, this, [this] {
        refreshVisionSteps();
    });
    settings->setCurrentIndex(VisionWorkflow::Image);

    auto* settingsButton = new QToolButton(toolbar);
    settingsButton->setObjectName(QStringLiteral("detectorSettingsToggle"));
    settingsButton->setText(tr("Settings"));
    settingsButton->setAccessibleName(tr("Vision settings"));
    settingsButton->setCheckable(true);
    settingsButton->setChecked(true);
    settingsButton->setToolTip(tr("Show or hide the settings of the selected step."));
    toolbar->layout()->addWidget(settingsButton);
    connect(settingsButton, &QToolButton::toggled, m_visionPage->ui->fObjectDetectingTool, &QWidget::setVisible);
    connect(settingsButton, &QToolButton::toggled, this, [this](bool shown) {
        if (!shown)
            resumeDetectorView();
    });

    m_visionPage->ui->splitter->setSizes({600, 290});
    ui->tObjectDetecting->installEventFilter(this);
    updateDetectorWorkspaceLayout();
    refreshVisionSteps();
}

QWidget* RobotWindow::createVisionStepBar()
{
    auto* bar = new QWidget(ui->tObjectDetecting);
    bar->setObjectName(QStringLiteral("visionSteps"));
    bar->setAccessibleName(tr("Vision setup steps"));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);
    auto* group = new QButtonGroup(bar);
    for (int step = 0; step < VisionWorkflow::StepCount; ++step) {
        auto* button = new QPushButton(bar);
        button->setObjectName(QStringLiteral("visionStep"));
        button->setCheckable(true);
        button->setMinimumWidth(56);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* box = new QVBoxLayout(button);
        box->setSizeConstraint(QLayout::SetNoConstraint);
        box->setContentsMargins(9, 4, 9, 5);
        box->setSpacing(0);
        auto* head = new QHBoxLayout;
        head->setSpacing(4);
        auto* title = new ElidedLabel(
            QStringLiteral("%1  %2").arg(step + 1).arg(VisionWorkflow::title(step)), button);
        title->setObjectName(QStringLiteral("visionStepTitle"));
        auto* mark = new QLabel(button);
        mark->setObjectName(QStringLiteral("visionStepMark"));
        auto* summary = new ElidedLabel(button);
        summary->setObjectName(QStringLiteral("visionStepSummary"));
        for (auto* label : QList<QLabel*>{title, mark, summary})
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
        head->addWidget(title, 1);
        head->addWidget(mark);
        box->addLayout(head);
        box->addWidget(summary);
        group->addButton(button, step);
        row->addWidget(button, 1);
        m_visionStepButtons << button;
        m_visionStepMarks << mark;
        m_visionStepSummaries << summary;
        connect(button, &QPushButton::clicked, this, [this, step] { selectVisionStep(step); });
    }
    m_visionStepButtons.first()->setChecked(true);
    return bar;
}

int RobotWindow::visionStep() const
{
    return m_visionPages ? m_visionPages->currentIndex() : 0;
}

void RobotWindow::selectVisionStep(int step)
{
    if (!m_visionPages || step < 0 || step >= m_visionPages->count())
        return;
    // A step that was asked for must be visible, even if the settings were hidden.
    if (auto* toggle = findChild<QToolButton*>(QStringLiteral("detectorSettingsToggle"));
        toggle && !toggle->isChecked())
        toggle->setChecked(true);
    m_visionPages->setCurrentIndex(step);
    refreshVisionSteps();
}

VisionWorkflow::Inputs RobotWindow::visionInputs() const
{
    VisionWorkflow::Inputs in;
    in.sourceReady = m_detectorBackend != "Offline" && !m_detectorBackend.isEmpty();
    in.liveCamera = detectorHasLiveInput();
    in.sourceName = m_detectorCamera ? m_detectorCamera->currentText() : QString();
    in.fault = m_detectorFault;
    in.method = m_visionPage->ui->cbDetectingAlgorithm->currentText();
    in.detectorIssue = in.method == "YOLO" && !externalVisionConnected ? tr("Check YOLO model")
        : m_imagePipelineController ? m_imagePipelineController->detectorToolIssue() : QString();
    in.partCount = in.method == QLatin1String(DetectorTools::Mode) ? m_visionPartCount : -1;
    in.hasFrame = m_readXYHasFrame;
    in.foundCount = m_detectedObjectsTable ? m_detectedObjectsTable->rowCount() : 0;
    in.calibrated = m_imagePipelineController && m_imagePipelineController->hasValidMapping();
    in.trackingTarget = detectorTrackingTarget();
    in.trackingName = m_visionPage->ui->cbTrackingThreadForCamera->currentText();
    in.needsBeltCalibration = in.trackingTarget >= 0 && needsBeltCalibration(in.trackingTarget);
    in.editsAllowed = cameraEditsAllowed();
    in.tracking = m_detectorTracking;
    in.trackingReady = m_detectorTracking && m_detectorTrackingHealth == "READY";
    in.cameraMotion = in.trackingTarget >= 0 && usesCameraMotion(in.trackingTarget);
    in.preview = !m_detectorTracking && CameraTimer.isActive();
    return in;
}

void RobotWindow::updateVisionState()
{
    m_visionState = VisionWorkflow::evaluate(visionInputs());
    refreshVisionSteps();
}

void RobotWindow::refreshVisionSteps()
{
    if (!m_visionPages || m_visionStepButtons.isEmpty())
        return;
    const auto action = m_visionState.action;
    m_detectorTrackingButton->setEnabled(action != VisionWorkflow::Action::Unavailable);
    m_detectorTrackingButton->setToolTip(m_visionState.actionHint);
    m_detectorTrackingButton->setText(m_visionState.actionLabel);
    UiTheme::setControlRole(m_detectorTrackingButton, m_detectorTracking ? QStringLiteral("danger") :
        action == VisionWorkflow::Action::Start ? QStringLiteral("success") : QStringLiteral("primary"));
    // Re-polishing restyles the widget, so only do it when the role changes.
    const auto setRole = [](QWidget* widget, const QString& role) {
        if (widget->property("statusRole").toString() != role)
            UiTheme::setStatusRole(widget, role);
    };
    const int current = visionStep();
    for (int step = 0; step < VisionWorkflow::StepCount; ++step) {
        const auto& info = m_visionState.steps[step];
        const bool ok = info.level == VisionWorkflow::Level::Ok;
        const bool attention = info.level == VisionWorkflow::Level::Attention;
        auto* button = m_visionStepButtons.at(step);
        button->setChecked(step == current);
        auto* mark = m_visionStepMarks.at(step);
        mark->setText(ok ? QStringLiteral("✓") : attention ? QStringLiteral("!") : QString());
        setRole(mark, ok ? QStringLiteral("success") : QStringLiteral("warning"));
        auto* summary = m_visionStepSummaries.at(step);
        setRole(summary, attention ? QStringLiteral("warning") : QStringLiteral("muted"));
        // This runs for every frame, so leave the texts alone unless they changed.
        if (summary->text() == info.summary && !button->accessibleName().isEmpty())
            continue;
        summary->setText(info.summary);
        button->setToolTip(info.summary);
        button->setAccessibleName(tr("Step %1, %2: %3")
            .arg(step + 1).arg(VisionWorkflow::title(step), info.summary));
    }

    // The tools above the image belong to the step being worked on.
    m_visionPage->ui->pbCropTool->setVisible(current == VisionWorkflow::Image);
    m_visionPage->ui->pbWarpTool->setVisible(current == VisionWorkflow::Image);
    m_visionPage->ui->pbFilterTool->setVisible(current == VisionWorkflow::Parts);
    m_visionPage->ui->pbCalibrateImageMapping->setVisible(current == VisionWorkflow::Calibration);
    const bool readXY = current >= VisionWorkflow::Calibration;
    if (!readXY && m_visionPage->ui->pbMappingPointTool->isChecked())
        m_visionPage->ui->pbMappingPointTool->click();
    m_visionPage->ui->pbMappingPointTool->setVisible(readXY);

    if (m_visionCalibrationStatus) {
        const bool calibrated = m_visionState.steps[VisionWorkflow::Calibration].level
                             == VisionWorkflow::Level::Ok;
        m_visionCalibrationStatus->setText(calibrated
            ? tr("Calibrated for this job and camera.")
            : tr("Not calibrated. Positions stay in pixels until you calibrate XY."));
        setRole(m_visionCalibrationStatus, calibrated ? QStringLiteral("success")
                                                      : QStringLiteral("warning"));
    }

    // Say why tracking cannot start, on the Run step and on the step that fixes it.
    const int fix = m_visionState.blockedStep;
    const bool notice = !m_detectorTracking && !m_visionState.blocked.isEmpty() &&
                        (current == VisionWorkflow::Run || current == fix);
    if (!m_visionNotice)
        return;
    m_visionNotice->setVisible(notice);
    if (notice) {
        m_visionNoticeText->setText(m_visionState.blocked);
        setRole(m_visionNoticeText, m_visionState.advisory ? QStringLiteral("muted")
                                                           : QStringLiteral("warning"));
        const bool jump = fix >= 0 && fix != current;
        m_visionNoticeJump->setVisible(jump);
        if (jump)
            m_visionNoticeJump->setText(tr("Go to %1").arg(VisionWorkflow::title(fix)));
    }
}

void RobotWindow::showTrackedObjectList(bool tracked)
{
    if (!m_detectorObjectModes)
        return;
    const int mode = tracked ? 1 : 0;
    if (m_detectorObjectModes->currentIndex() != mode) {
        m_detectorObjectModes->setCurrentIndex(mode);
        return;
    }
    m_detectedObjectsPane->setVisible(!tracked);
    m_visionPage->ui->gbCameraVariable->setVisible(tracked);
}

void RobotWindow::showDetectorView(const DetectorViewFrame& frame)
{
    if (!m_detectedObjectsTable)
        return;
    m_latestDetectorView = frame;
    if (m_holdingDetectorView)
        return;

    const quint64 revision = m_imagePipelineController->revision();
    const bool sizeChanged = m_visionPage->ui->gvImageViewer->GetImageSize() != frame.image.size();
    m_visionPage->ui->gvImageViewer->SetImage(frame.image);
    if (sizeChanged)
        m_visionPage->showImageInfo();
    if (m_imagePipelineController->revision() != revision)
        return;
    if (m_readXYHasFrame != !frame.image.isNull()) {
        m_readXYHasFrame = !frame.image.isNull();
        refreshReadXYAvailability();
    }
    m_displayedDetectorOutlines = frame.outlines;
    if (frame.boxLabels.isEmpty())
        m_visionPage->ui->gvImageViewer->DrawObjects(m_displayedDetectorOutlines);
    else
        m_visionPage->ui->gvImageViewer->setDetectionBoxes(frame.boxLabels);
    const QSignalBlocker block(m_detectedObjectsTable);
    m_detectedObjectsTable->clearSelection();
    m_detectedObjectsTable->setCurrentItem(nullptr);
    const bool pixels = !frame.detections.frameId || frame.detections.coordinateSpace.isEmpty()
                     || frame.detections.coordinateSpace.trimmed().compare(
                            QStringLiteral("image"), Qt::CaseInsensitive) == 0;
    m_detectedObjectsTable->setHorizontalHeaderLabels(
        {QStringLiteral("#"), tr("Type"), pixels ? tr("X (px)") : tr("X (mm)"),
                                          pixels ? tr("Y (px)") : tr("Y (mm)")});
    m_detectedObjectsTable->setRowCount(frame.detections.objects.size());
    for (int i = 0; i < frame.detections.objects.size(); ++i) {
        const auto& object = frame.detections.objects.at(i);
        const QString type = object.label.isEmpty() ? QString::number(object.type) : object.label;
        const QStringList cells{QString::number(i + 1), type,
                                QString::number(object.center.x(), 'f', 1),
                                QString::number(object.center.y(), 'f', 1)};
        const QString details = tr("%1 × %2 %3 · %4°")
            .arg(object.width, 0, 'f', 1).arg(object.height, 0, 'f', 1)
            .arg(pixels ? tr("px") : tr("mm")).arg(object.angle, 0, 'f', 1);
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = m_detectedObjectsTable->item(i, column);
            if (!item) {
                item = new QTableWidgetItem;
                m_detectedObjectsTable->setItem(i, column, item);
            }
            item->setText(cells.at(column));
            item->setToolTip(details);
        }
    }
    updateDetectedObjectsStatus();
}

void RobotWindow::clearDetectorView()
{
    if (!m_detectedObjectsTable)
        return;
    m_latestDetectorView = {};
    if (m_holdingDetectorView)
        return;
    m_readXYHasFrame = false;
    refreshReadXYAvailability();
    m_displayedDetectorOutlines.clear();
    m_visionPage->ui->gvImageViewer->DrawObjects({});
    m_visionPage->ui->gvImageViewer->HighlightObject({});
    m_detectedObjectsTable->setRowCount(0);
    updateDetectedObjectsStatus();
}

void RobotWindow::resumeDetectorView()
{
    if (!m_holdingDetectorView)
        return;
    m_holdingDetectorView = false;
    m_visionPage->ui->gvImageViewer->HighlightObject({});
    const auto frame = m_latestDetectorView;
    showDetectorView(frame);
}

void RobotWindow::updateDetectedObjectsStatus()
{
    if (!m_detectedObjectsStatus)
        return;
    const bool hasFrame = !m_latestDetectorView.image.isNull();
    const bool paused = detectorHasLiveInput() && !CameraTimer.isActive();
    m_frameState->setText(m_holdingDetectorView ? tr("Frozen") :
        !m_detectorFault.isEmpty() ? tr("Camera issue") :
        paused ? tr("Preview paused") :
        CameraTimer.isActive() ? (hasFrame ? tr("Live") : tr("Waiting for frame")) :
        hasFrame ? tr("Still") : tr("No feed"));
    const QString action = paused ? tr("Start preview") :
        m_holdingDetectorView ? tr("Resume live") : tr("Freeze frame");
    if (m_frameAction->text() != action) {
        m_frameAction->setText(action);
        m_frameAction->setAccessibleName(action);
        m_frameAction->setIcon(style()->standardIcon(paused || m_holdingDetectorView ?
            QStyle::SP_MediaPlay : QStyle::SP_MediaPause));
        m_frameAction->setToolTip(paused ? tr("Start taking new frames from this camera.") :
            m_holdingDetectorView ? tr("Show the latest frame. Tracking is unchanged.") :
            tr("Hold this image and its detections. Tracking continues independently."));
    }
    m_frameAction->setEnabled(paused ? cameraEditsAllowed() : (m_holdingDetectorView || hasFrame));
    QString status = tr("%n detected", nullptr, m_detectedObjectsTable->rowCount());
    if (m_holdingDetectorView)
        status += tr(" · Frame held");
    else if (detectorHasLiveInput() && !m_imagePipelineController->hasValidMapping())
        status += tr(" · Calibration required for tracking");
    m_detectedObjectsStatus->setText(status);
    updateVisionState();
}

void RobotWindow::setupReadXY(QWidget* overlay)
{
    auto* layout = new QVBoxLayout(overlay);
    layout->setContentsMargins(8, 8, 8, 8);
    m_readXYReadout = new QLabel(overlay);
    m_readXYReadout->setObjectName(QStringLiteral("detectorReadXYReadout"));
    m_readXYReadout->setAccessibleName(tr("Robot XY in millimetres"));
    m_readXYReadout->setTextFormat(Qt::PlainText);
    auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(15);
    font.setWeight(QFont::DemiBold);
    m_readXYReadout->setFont(font);
    layout->addWidget(m_readXYReadout, 0, Qt::AlignRight);
    layout->addStretch();

    connect(m_visionPage->ui->pbMappingPointTool, &QPushButton::clicked, this, [this](bool enabled) {
        if (!enabled) {
            m_visionPage->ui->gvImageViewer->SelectNoTool();
            return;
        }
        const QSignalBlocker blockSize(m_visionPage->ui->pbGetSizeTool);
        m_visionPage->ui->pbGetSizeTool->setChecked(false);
        m_visionPage->ui->gvImageViewer->SelectMappingTool();
        clearReadXYPoint();
    });
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::changedMappingPoint,
            this, &RobotWindow::GetMappingPointFromImage);
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::mappingPointerMoved, this,
            [this](QPointF pixel, bool onImage) {
        if (m_readXYPinned || !m_visionPage->ui->pbMappingPointTool->isChecked())
            return;
        QPointF point;
        m_readXYPoint = onImage && m_imagePipelineController->mapImagePoint(pixel, point)
            ? std::optional<QPointF>(point) : std::nullopt;
        updateReadXYReadout();
    });
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::imageAvailabilityChanged, this,
            [this](bool available) {
        if (!available) {
            m_readXYHasFrame = false;
            refreshReadXYAvailability();
        }
    });
    connect(m_visionPage->ui->gvImageViewer, &ImageViewer::mappingPointUnpinned,
            this, &RobotWindow::clearReadXYPoint);
    updateReadXYReadout();
    refreshReadXYAvailability();
}

void RobotWindow::refreshReadXYAvailability()
{
    if (!m_readXYReadout)
        return;
    const bool mapped = m_imagePipelineController->hasValidMapping();
    const bool available = m_readXYHasFrame && mapped;
    if (!available && m_visionPage->ui->pbMappingPointTool->isChecked())
        m_visionPage->ui->gvImageViewer->SelectNoTool();
    m_visionPage->ui->pbMappingPointTool->setEnabled(available);
    m_visionPage->ui->pbMappingPointTool->setToolTip(!mapped ? tr("Calibrate XY to read robot coordinates.")
        : !m_readXYHasFrame ? tr("Capture a frame to read robot coordinates.")
        : tr("Hover to read XY. Click to pin and copy. Right-click to unpin."));
}

void RobotWindow::updateReadXYReadout()
{
    if (!m_readXYReadout)
        return;
    m_readXYReadout->setVisible(m_visionPage->ui->pbMappingPointTool->isChecked());
    const QString x = m_readXYPoint ? QString::number(m_readXYPoint->x(), 'f', 2) : QStringLiteral("—");
    const QString y = m_readXYPoint ? QString::number(m_readXYPoint->y(), 'f', 2) : QStringLiteral("—");
    m_readXYReadout->setText(tr("X %1   Y %2 mm").arg(x, 7).arg(y, 7));
}

void RobotWindow::clearReadXYPoint()
{
    m_readXYPoint.reset();
    m_readXYPinned = false;
    m_visionPage->ui->gvImageViewer->setMappingMarker({});
    updateReadXYReadout();
}

void RobotWindow::GetMappingPointFromImage(QPointF pixel)
{
    QPointF point;
    if (!m_readXYHasFrame || !m_visionPage->ui->pbMappingPointTool->isChecked() ||
        !m_imagePipelineController->mapImagePoint(pixel, point))
        return;
    m_readXYPoint = point;
    m_readXYPinned = true;
    m_visionPage->ui->gvImageViewer->setMappingMarker(pixel);
    updateReadXYReadout();
    updateVariablesOptimized({
        {QStringLiteral("#Test_Point.X"), std::round(point.x() * 100.0) / 100.0},
        {QStringLiteral("#Test_Point.Y"), std::round(point.y() * 100.0) / 100.0}
    });
    QApplication::clipboard()->setText(QStringLiteral("%1, %2, 0")
        .arg(QString::number(point.x(), 'f', 2), QString::number(point.y(), 'f', 2)));
}

void RobotWindow::updateDetectorImageTools()
{
    const bool compact = m_visionPage->ui->fImageViewer->width() < 520;
    if (m_detectorFooter) {
        m_detectorFooter->setDirection(m_visionPage->ui->fImageViewer->width() < 680
            ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        m_frameAction->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    }
    if (compact == m_compactDetectorTools)
        return;
    m_compactDetectorTools = compact;
    const QList<QPair<QPushButton*, QString>> labels{
        {m_visionPage->ui->pbFilterTool, m_visionPage->ui->cbDetectingAlgorithm->currentText() == QLatin1String(DetectorTools::Mode)
            ? tr("Tools…") : tr("Filter")},
        {m_visionPage->ui->pbCropTool, tr("Crop")},
        {m_visionPage->ui->pbWarpTool, tr("Perspective…")},
        {m_visionPage->ui->pbCalibrateImageMapping, tr("Calibrate XY…")}
    };
    for (const auto& [button, label] : labels) {
        button->setAccessibleName(label);
        button->setText(compact ? QString() : label);
        button->setProperty("iconOnly", compact);
        button->style()->unpolish(button);
        button->style()->polish(button);
    }
}

void RobotWindow::updateDetectorWorkspaceLayout()
{
    const bool compactSteps = ui->tObjectDetecting->width() < 560;
    for (auto* summary : m_visionStepSummaries)
        summary->setVisible(!compactSteps);
    // The height comes from the stylesheet so that it survives a theme change.
    for (auto* button : m_visionStepButtons) {
        if (button->property("compact").toBool() == compactSteps)
            continue;
        button->setProperty("compact", compactSteps);
        button->style()->unpolish(button);
        button->style()->polish(button);
    }
    const auto direction = ui->tObjectDetecting->width() >= 670 ? Qt::Horizontal : Qt::Vertical;
    if (m_visionPage->ui->splitter->orientation() == direction)
        return;
    m_visionPage->ui->splitter->setOrientation(direction);
    const int length = direction == Qt::Horizontal ? ui->tObjectDetecting->width()
                                                   : ui->tObjectDetecting->height();
    const int side = direction == Qt::Horizontal ? 290 : length / 3;
    m_visionPage->ui->splitter->setSizes({length - side, side});
}
