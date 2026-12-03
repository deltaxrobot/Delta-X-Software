#include "RobotWindow.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"

#include <QFontDatabase>
#include <QHeaderView>
#include <QScrollArea>
#include <QSplitter>
#include <QSpinBox>
#include <QStackedLayout>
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
    auto* workspace = ui->verticalLayout_25;
    workspace->setContentsMargins(8, 8, 8, 8);
    workspace->setSpacing(8);
    workspace->removeWidget(ui->saObjectDetecting);
    workspace->addWidget(toolbar);
    workspace->addWidget(ui->splitter, 1);

    ui->splitter->setOrientation(Qt::Horizontal);
    ui->splitter->setChildrenCollapsible(false);
    ui->splitter->setHandleWidth(7);
    ui->splitter->setStretchFactor(0, 1);
    ui->splitter->setStretchFactor(1, 0);
    ui->splitter->handle(1)->setAccessibleName(tr("Camera and settings divider"));
    ui->splitter->handle(1)->setToolTip(tr("Drag to resize the settings panel."));

    ui->gbImageViewer->setCheckable(false);
    ui->gbImageViewer->setTitle({});
    ui->gbImageViewer->setMinimumSize(295, 180);
    ui->fImageViewer->show();
    ui->verticalLayout_7->setContentsMargins(8, 8, 8, 6);
    ui->frame_15->hide();
    ui->frame_17->hide();
    ui->lbDisplayRatio_3->hide();

    auto* tools = new QHBoxLayout;
    tools->setSpacing(5);
    ui->pbCropTool->setText(tr("Crop"));
    ui->pbCropTool->setToolTip(tr("Toggle the crop. Turn it off to adjust the rectangle in the preview."));
    tools->addWidget(ui->pbFilterTool);
    tools->addWidget(ui->pbCropTool);
    tools->addWidget(ui->pbWarpTool);
    tools->addWidget(ui->pbCalibrateImageMapping);
    ui->pbCalibrateImageMapping->setToolTip(tr("Calibrate XY for the selected detector and camera."));
    ui->pbMappingPointTool->setStyleSheet({});
    ui->pbMappingPointTool->setAccessibleName(tr("Read XY"));
    tools->addWidget(ui->pbMappingPointTool);
    tools->addStretch();
    ui->verticalLayout_7->insertLayout(0, tools);
    ui->pbMappingPointTool->show();
    ui->fImageViewer->installEventFilter(this);
    updateDetectorImageTools();

    auto* preview = new QWidget(ui->fImageViewer);
    preview->setObjectName(QStringLiteral("detectorPreview"));
    auto* layers = new QStackedLayout(preview);
    layers->setStackingMode(QStackedLayout::StackAll);
    auto* empty = new QLabel(tr("No image"), preview);
    empty->setObjectName(QStringLiteral("detectorEmptyPreview"));
    empty->setAlignment(Qt::AlignCenter);
    empty->setProperty("settingsLabel", true);
    empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    ui->gvImageViewer->setAccessibleName(tr("Camera preview"));
    ui->gvImageViewer->setToolTip(tr("Scroll with Ctrl to zoom. Drag the image to pan."));
    layers->addWidget(ui->gvImageViewer);
    layers->addWidget(empty);
    auto* readout = new QWidget(preview);
    readout->setAttribute(Qt::WA_TransparentForMouseEvents);
    setupReadXY(readout);
    layers->addWidget(readout);
    layers->setCurrentWidget(readout);
    empty->raise();
    ui->horizontalLayout_7->addWidget(preview, 1);
    connect(ui->gvImageViewer, &ImageViewer::imageAvailabilityChanged, empty,
            [empty](bool available) {
        empty->setVisible(!available);
        if (!available)
            empty->raise();
    });

    auto* footer = new QHBoxLayout;
    footer->setSpacing(6);
    auto* fit = new QToolButton(ui->fImageViewer);
    fit->setObjectName(QStringLiteral("detectorFitImage"));
    fit->setText(tr("Fit"));
    fit->setToolTip(tr("Fit the whole image and keep it in view as the panel resizes."));
    connect(fit, &QToolButton::clicked, ui->gvImageViewer, &ImageViewer::FitImage);
    ui->pbZoomOutCameraView->setText(QStringLiteral("−"));
    ui->pbZoomOutCameraView->setAccessibleName(tr("Zoom out"));
    ui->pbZoomOutCameraView->setToolTip(tr("Zoom out"));
    ui->pbZoomInCameraView->setText(QStringLiteral("+"));
    ui->pbZoomInCameraView->setAccessibleName(tr("Zoom in"));
    ui->pbZoomInCameraView->setToolTip(tr("Zoom in"));
    for (auto* button : {ui->pbZoomOutCameraView, ui->pbZoomInCameraView}) {
        button->setProperty("iconOnly", true);
        button->show();
    }
    ui->lbDisplayRatio->setProperty("settingsLabel", true);
    ui->lbMatSize->setProperty("settingsLabel", true);
    ui->lbMatSize->setToolTip(tr("Original camera resolution"));
    footer->addWidget(ui->pbZoomOutCameraView);
    footer->addWidget(fit);
    footer->addWidget(ui->pbZoomInCameraView);
    footer->addWidget(ui->lbDisplayRatio);
    footer->addStretch();
    footer->addWidget(m_detectorStatus);
    m_detectorMotionReadout = new QLabel(ui->fImageViewer);
    m_detectorMotionReadout->setObjectName(QStringLiteral("detectorCameraMotionReadout"));
    m_detectorMotionReadout->hide();
    footer->addWidget(m_detectorMotionReadout);
    footer->addWidget(ui->lbMatSize);
    ui->verticalLayout_7->addLayout(footer);
    connect(ui->gvImageViewer, &ImageViewer::zoomChanged,
            this, &RobotWindow::updateCameraInfoDisplay);
    connect(ui->gvImageViewer, &ImageViewer::imageAvailabilityChanged,
            this, &RobotWindow::updateCameraInfoDisplay);
    updateCameraInfoDisplay();

    ui->cbTrackingEncoderSource->addItem(tr("Camera motion"), Tracking::cameraMotionSource());
    auto* settings = new QTabWidget(ui->fObjectDetectingTool);
    settings->setObjectName(QStringLiteral("detectorSettingsTabs"));
    settings->setUsesScrollButtons(true);
    ui->fObjectDetectingTool->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    ui->fObjectDetectingTool->setMinimumSize(275, 114);
    ui->verticalLayout_32->setContentsMargins(0, 0, 0, 0);
    ui->verticalSpacer_11->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->verticalLayout_32->insertWidget(0, settings, 1);

    auto addSection = [settings](const QString& name, const QList<QWidget*>& widgets,
                                  QScrollArea* scroll = nullptr) {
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
        settings->addTab(scroll, name);
    };

    for (auto* box : {ui->gbCameraObject, ui->gbTracking, ui->gbCameraVariable, ui->gbImageProvider}) {
        box->setTitle({});
        box->setCheckable(false);
    }
    for (auto* panel : {ui->fVisionObjectFrame, ui->fVisionVariableFrame, ui->fTracking,
                         ui->fImageProvider})
        panel->show();

    ui->horizontalLayout_17->setDirection(QBoxLayout::TopToBottom);
    ui->horizontalSpacer_49->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->verticalLayout_40->setContentsMargins(5, 5, 5, 5);
    ui->verticalLayout_31->setContentsMargins(0, 0, 0, 0);

    auto* blobs = ui->gridLayout_14;
    clearGrid(blobs);
    putRow(blobs, 0, {ui->label_163, ui->cbObjectType});
    ui->label_54->setText(tr("Size (px)"));
    ui->label_55->setText(tr("Target"));
    putRow(blobs, 1, {ui->label_54, ui->label_55, ui->label_172, ui->label_173});
    putRow(blobs, 2, {ui->label_42, ui->leWRec, ui->leMinWRec, ui->leMaxWRec});
    putRow(blobs, 3, {ui->label_43, ui->leLRec, ui->leMinLRec, ui->leMaxLRec});

    auto* circles = ui->gridLayout_29;
    clearGrid(circles);
    putRow(circles, 0, {ui->label_188, ui->leEdgeThreshold, ui->label_198});
    putRow(circles, 1, {ui->label_190, ui->leCenterThreshold, ui->label_199});
    putRow(circles, 2, {ui->label_192, ui->leMinRadius, ui->label_193});
    putRow(circles, 3, {ui->label_194, ui->leMaxRadius, ui->label_195});

    auto* external = ui->gridLayout_28;
    clearGrid(external);
    external->addWidget(ui->label_145, 0, 0, 1, 4);
    external->addWidget(ui->lePythonUrl, 1, 0, 1, 4);
    putRow(external, 2, {ui->pbExternalScriptOpen, ui->pbRunExternalScript,
                         ui->pbExternalScriptHelp});
    external->addWidget(ui->label_146, 3, 0, 1, 4);
    external->addWidget(ui->cbImageSource, 4, 0, 1, 4);
    external->addWidget(ui->label_149, 5, 0, 1, 4);
    external->addWidget(ui->cbSendingImageMethod, 6, 0, 1, 4);
    external->addWidget(ui->pbOpenScriptExample, 7, 0, 1, 4);
    for (auto* widget : QList<QWidget*>{ui->label_145, ui->lePythonUrl, ui->label_146,
                                        ui->cbImageSource, ui->label_149, ui->cbSendingImageMethod,
                                        ui->pbOpenScriptExample})
        widget->show();

    auto* extraTools = new QWidget;
    auto* extraRow = new QHBoxLayout(extraTools);
    extraRow->setContentsMargins(0, 0, 0, 0);
    extraRow->addWidget(ui->pbGetSizeTool);
    extraRow->addStretch();
    addSection(tr("Detect"), {ui->fObjectDetectingTitle, extraTools, ui->gbCameraObject});
    ui->verticalLayout_39->setContentsMargins(5, 5, 5, 5);
    ui->verticalLayout_51->setContentsMargins(0, 0, 0, 0);
    ui->horizontalSpacer_65->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->horizontalSpacer_62->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->lbCameraState->hide();
    ui->label_179->setText(QStringLiteral("×"));
    ui->leImageWidth->setAccessibleName(tr("Processing image width"));
    ui->leImageHeight->setAccessibleName(tr("Processing image height"));
    auto* imageActions = new QHBoxLayout;
    imageActions->addWidget(ui->pbSaveImage);
    imageActions->addWidget(ui->pbRefreshImageFolder);
    imageActions->addStretch();
    ui->verticalLayout_51->insertLayout(4, imageActions);
    addSection(tr("Camera"), {ui->gbImageProvider}, ui->saObjectDetecting);
    auto* trackingTarget = new QWidget;
    auto* targetRow = new QHBoxLayout(trackingTarget);
    targetRow->setContentsMargins(0, 0, 0, 0);
    targetRow->addWidget(ui->label_6);
    targetRow->addWidget(ui->cbTrackingThreadForCamera, 1);
    ui->label_176->parentWidget()->hide();
    auto* matching = ui->gridLayout_17;
    clearGrid(matching);
    putRow(matching, 0, {ui->label_45, ui->leIoUThreshold});
    ui->label_183->setText(tr("Distance X"));
    ui->label_225->setText(tr("Distance Y"));
    putRow(matching, 1, {ui->label_183, ui->leDistanceThreshold, ui->label_182});
    putRow(matching, 2, {ui->label_225, ui->leDistanceThreshold_Y, ui->label_237});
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
    ui->gbTrackingManager->setChecked(true);
    ui->gbTrackingManager->setCheckable(false);
    ui->fTrackingManager->show();
    runtimeScroll->setWidget(ui->gbTrackingManager);
    runtimeLayout->addWidget(runtimeScroll);
    auto* closeRuntime = new QPushButton(tr("Close"), runtimeDialog);
    runtimeLayout->addWidget(closeRuntime, 0, Qt::AlignRight);
    connect(runtime, &QPushButton::clicked, runtimeDialog, &QDialog::open);
    connect(closeRuntime, &QPushButton::clicked, runtimeDialog, &QDialog::close);
    addSection(tr("Track"), {trackingTarget, belt, runtime, ui->gbTracking});
    auto* table = ui->tvObjectTable;
    ui->verticalLayout_34->setContentsMargins(0, 0, 0, 0);
    ui->verticalLayout_34->setStretchFactor(table, 1);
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
    ui->lblConveyorTitle->setText(tr("Conveyor"));
    ui->verticalLayout_ConveyorViz->setContentsMargins(0, 0, 0, 0);
    ui->fConveyorVisualization->setMaximumHeight(250);
    ui->horizontalLayout_AddObject->setDirection(QBoxLayout::TopToBottom);
    ui->horizontalLayout_AddObject->setContentsMargins(0, 0, 0, 0);
    auto* testObject = ui->gridLayout_AddObject;
    clearGrid(testObject);
    ui->lblObjectX->setText(tr("X (mm)"));
    ui->lblObjectY->setText(tr("Y (mm)"));
    ui->lblObjectSize->setText(tr("Width"));
    ui->lblObjectHeight->setText(tr("Height"));
    putRow(testObject, 0, {ui->lblObjectX, ui->leAddObjectX});
    putRow(testObject, 1, {ui->lblObjectY, ui->leAddObjectY});
    putRow(testObject, 2, {ui->lblObjectSize, ui->leAddObjectWidth});
    putRow(testObject, 3, {ui->lblObjectHeight, ui->leAddObjectHeight});
    auto* bounds = ui->gridLayout_15;
    clearGrid(bounds);
    putRow(bounds, 0, {ui->label_196, ui->leDetectingObjectListName});
    ui->label_44->setText(tr("Bounds (mm)"));
    bounds->addWidget(ui->label_44, 1, 0, 1, 2);
    ui->label_44->show();
    putRow(bounds, 2, {ui->label_56, ui->leLimitMinX});
    putRow(bounds, 3, {ui->label_155, ui->leLimitMaxX});
    putRow(bounds, 4, {ui->label_156, ui->leLimitMinY});
    putRow(bounds, 5, {ui->label_157, ui->leLimitMaxY});
    ui->label_34->hide();
    ui->cbAutoUpdateObjectsDisplay->hide();
    ui->pbUpdateObjectToView->hide();
    ui->horizontalSpacer_50->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->pbClearDetectObjects->setText(tr("Clear"));
    ui->pbClearDetectObjects->setIcon({});
    ui->pbClearDetectObjects->setToolTip(tr("Clear objects from the selected tracking list."));
    ui->lblObjectCount->setStyleSheet({});
    ui->lblObjectCount->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui->lblObjectCount->setProperty("settingsLabel", true);
    ui->lblObjectCount->setText(tr("0 tracked"));
    auto* objectActions = new QHBoxLayout;
    objectActions->addWidget(ui->lblObjectCount, 1);
    auto* trackingTools = new QWidget(ui->gbCameraVariable);
    trackingTools->setObjectName(QStringLiteral("trackedTools"));
    auto* trackingToolsLayout = new QVBoxLayout(trackingTools);
    trackingToolsLayout->setContentsMargins(0, 0, 0, 0);
    trackingToolsLayout->addWidget(ui->fConveyorVisualization);
    trackingToolsLayout->addWidget(ui->fAddObjectPanel);
    trackingToolsLayout->addWidget(ui->fVisionVariableFrame);
    trackingTools->hide();
    auto* toolsToggle = new QToolButton(ui->gbCameraVariable);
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
    objectActions->addWidget(ui->pbClearDetectObjects);
    ui->verticalLayout_34->insertLayout(0, objectActions);
    ui->lblObjectCount->show();
    ui->verticalLayout_34->addWidget(trackingTools);
    auto* objectsScroll = new QScrollArea(settings);
    objectsScroll->setObjectName(QStringLiteral("detectorObjectsScroll"));
    m_detectorObjectModes = new QTabBar;
    m_detectorObjectModes->setObjectName(QStringLiteral("detectorObjectModes"));
    m_detectorObjectModes->setAccessibleName(tr("Object list view"));
    m_detectorObjectModes->setExpanding(false);
    m_detectorObjectModes->addTab(tr("Detected"));
    m_detectorObjectModes->addTab(tr("Tracked"));
    m_detectorObjectModes->setTabToolTip(0, tr("Observations from the displayed image."));
    m_detectorObjectModes->setTabToolTip(1, tr("Objects in the tracking list selected under Track."));

    m_detectedObjectsPane = new QWidget;
    auto* detectedLayout = new QVBoxLayout(m_detectedObjectsPane);
    detectedLayout->setContentsMargins(0, 0, 0, 0);
    auto* detectedHeader = new QHBoxLayout;
    m_detectedObjectsStatus = new QLabel(m_detectedObjectsPane);
    m_detectedObjectsStatus->setObjectName(QStringLiteral("detectedObjectsStatus"));
    m_detectedObjectsStatus->setWordWrap(true);
    detectedHeader->addWidget(m_detectedObjectsStatus, 1);
    m_liveDetectionsButton = new QToolButton(m_detectedObjectsPane);
    m_liveDetectionsButton->setObjectName(QStringLiteral("resumeDetectedView"));
    m_liveDetectionsButton->setText(tr("Live"));
    m_liveDetectionsButton->setToolTip(tr("Return to the latest frame."));
    m_liveDetectionsButton->hide();
    detectedHeader->addWidget(m_liveDetectionsButton);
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
    addSection(tr("Objects"), {m_detectorObjectModes, m_detectedObjectsPane, ui->gbCameraVariable},
               objectsScroll);
    auto* objectsLayout = qobject_cast<QVBoxLayout*>(objectsScroll->widget()->layout());
    objectsLayout->setStretchFactor(ui->gbCameraVariable, 1);
    connect(m_detectorObjectModes, &QTabBar::currentChanged, this,
            [this](int index) { showTrackedObjectList(index == 1); });
    connect(m_liveDetectionsButton, &QToolButton::clicked, this, &RobotWindow::resumeDetectorView);
    connect(m_detectedObjectsTable, &QTableWidget::itemSelectionChanged, this, [this] {
        // Detection row numbers only identify objects within this image.
        const auto selection = m_detectedObjectsTable->selectedItems();
        if (selection.isEmpty())
            return;
        const auto outline = m_displayedDetectorOutlines.value(selection.first()->row());
        ui->gvImageViewer->HighlightObject(outline);
        if (!outline.isEmpty()) {
            m_holdingDetectorView = true;
            m_liveDetectionsButton->show();
            updateDetectedObjectsStatus();
        }
    });
    showTrackedObjectList(false);
    updateDetectedObjectsStatus();
    connect(settings, &QTabWidget::currentChanged, this, [this, settings, objectsScroll] {
        if (settings->currentWidget() != objectsScroll)
            resumeDetectorView();
    });

    auto* settingsButton = new QToolButton(toolbar);
    settingsButton->setObjectName(QStringLiteral("detectorSettingsToggle"));
    settingsButton->setText(tr("Settings"));
    settingsButton->setAccessibleName(tr("Detector settings"));
    settingsButton->setCheckable(true);
    settingsButton->setChecked(true);
    settingsButton->setToolTip(tr("Show or hide the detector settings."));
    toolbar->layout()->addWidget(settingsButton);
    connect(settingsButton, &QToolButton::toggled, ui->fObjectDetectingTool, &QWidget::setVisible);
    connect(settingsButton, &QToolButton::toggled, this, [this](bool shown) {
        if (!shown)
            resumeDetectorView();
    });

    ui->splitter->setSizes({600, 290});
    ui->tObjectDetecting->installEventFilter(this);
    updateDetectorWorkspaceLayout();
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
    ui->gbCameraVariable->setVisible(tracked);
    if (tracked)
        resumeDetectorView();
}

void RobotWindow::showDetectorView(const DetectorViewFrame& frame)
{
    if (!m_detectedObjectsTable)
        return;
    m_latestDetectorView = frame;
    if (m_holdingDetectorView)
        return;

    const quint64 revision = m_imagePipelineController->revision();
    ui->gvImageViewer->SetImage(frame.image);
    if (m_imagePipelineController->revision() != revision)
        return;
    if (m_readXYHasFrame != !frame.image.isNull()) {
        m_readXYHasFrame = !frame.image.isNull();
        refreshReadXYAvailability();
    }
    m_displayedDetectorOutlines = frame.outlines;
    ui->gvImageViewer->DrawObjects(m_displayedDetectorOutlines);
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
    m_readXYHasFrame = false;
    refreshReadXYAvailability();
    m_displayedDetectorOutlines.clear();
    m_holdingDetectorView = false;
    m_liveDetectionsButton->hide();
    ui->gvImageViewer->DrawObjects({});
    ui->gvImageViewer->HighlightObject({});
    m_detectedObjectsTable->setRowCount(0);
    updateDetectedObjectsStatus();
}

void RobotWindow::resumeDetectorView()
{
    if (!m_holdingDetectorView)
        return;
    m_holdingDetectorView = false;
    m_liveDetectionsButton->hide();
    ui->gvImageViewer->HighlightObject({});
    const auto frame = m_latestDetectorView;
    showDetectorView(frame);
}

void RobotWindow::updateDetectedObjectsStatus()
{
    if (!m_detectedObjectsStatus)
        return;
    QString status = tr("%n detected", nullptr, m_detectedObjectsTable->rowCount());
    if (m_holdingDetectorView)
        status += tr(" · Frame held");
    else if (detectorHasLiveInput() && !m_imagePipelineController->hasValidMapping())
        status += tr(" · Calibration required for tracking");
    m_detectedObjectsStatus->setText(status);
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

    connect(ui->pbMappingPointTool, &QPushButton::clicked, this, [this](bool enabled) {
        if (!enabled) {
            ui->gvImageViewer->SelectNoTool();
            return;
        }
        const QSignalBlocker blockSize(ui->pbGetSizeTool);
        ui->pbGetSizeTool->setChecked(false);
        ui->gvImageViewer->SelectMappingTool();
        clearReadXYPoint();
    });
    connect(ui->gvImageViewer, &ImageViewer::changedMappingPoint,
            this, &RobotWindow::GetMappingPointFromImage);
    connect(ui->gvImageViewer, &ImageViewer::mappingPointerMoved, this,
            [this](QPointF pixel, bool onImage) {
        if (m_readXYPinned || !ui->pbMappingPointTool->isChecked())
            return;
        QPointF point;
        m_readXYPoint = onImage && m_imagePipelineController->mapImagePoint(pixel, point)
            ? std::optional<QPointF>(point) : std::nullopt;
        updateReadXYReadout();
    });
    connect(ui->gvImageViewer, &ImageViewer::imageAvailabilityChanged, this,
            [this](bool available) {
        if (!available) {
            m_readXYHasFrame = false;
            refreshReadXYAvailability();
        }
    });
    connect(ui->gvImageViewer, &ImageViewer::mappingPointUnpinned,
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
    if (!available && ui->pbMappingPointTool->isChecked())
        ui->gvImageViewer->SelectNoTool();
    ui->pbMappingPointTool->setEnabled(available);
    ui->pbMappingPointTool->setToolTip(!mapped ? tr("Calibrate XY to read robot coordinates.")
        : !m_readXYHasFrame ? tr("Capture a frame to read robot coordinates.")
        : tr("Hover to read XY. Click to pin and copy. Right-click to unpin."));
}

void RobotWindow::updateReadXYReadout()
{
    if (!m_readXYReadout)
        return;
    m_readXYReadout->setVisible(ui->pbMappingPointTool->isChecked());
    const QString x = m_readXYPoint ? QString::number(m_readXYPoint->x(), 'f', 2) : QStringLiteral("—");
    const QString y = m_readXYPoint ? QString::number(m_readXYPoint->y(), 'f', 2) : QStringLiteral("—");
    m_readXYReadout->setText(tr("X %1   Y %2 mm").arg(x, 7).arg(y, 7));
}

void RobotWindow::clearReadXYPoint()
{
    m_readXYPoint.reset();
    m_readXYPinned = false;
    ui->gvImageViewer->setMappingMarker({});
    updateReadXYReadout();
}

void RobotWindow::GetMappingPointFromImage(QPointF pixel)
{
    QPointF point;
    if (!m_readXYHasFrame || !ui->pbMappingPointTool->isChecked() ||
        !m_imagePipelineController->mapImagePoint(pixel, point))
        return;
    m_readXYPoint = point;
    m_readXYPinned = true;
    ui->gvImageViewer->setMappingMarker(pixel);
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
    const bool compact = ui->fImageViewer->width() < 520;
    if (compact == m_compactDetectorTools)
        return;
    m_compactDetectorTools = compact;
    const QList<QPair<QPushButton*, QString>> labels{
        {ui->pbFilterTool, ui->cbDetectingAlgorithm->currentText() == QLatin1String(DetectorTools::Mode)
            ? tr("Tools…") : tr("Filter")},
        {ui->pbCropTool, tr("Crop")},
        {ui->pbWarpTool, tr("Perspective…")},
        {ui->pbCalibrateImageMapping, tr("Calibrate XY…")}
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
    const auto direction = ui->tObjectDetecting->width() >= 670 ? Qt::Horizontal : Qt::Vertical;
    if (ui->splitter->orientation() == direction)
        return;
    ui->splitter->setOrientation(direction);
    const int length = direction == Qt::Horizontal ? ui->tObjectDetecting->width()
                                                   : ui->tObjectDetecting->height();
    const int side = direction == Qt::Horizontal ? 290 : length / 3;
    ui->splitter->setSizes({length - side, side});
}
