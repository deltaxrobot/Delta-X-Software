// Layout UI adapter. Worker and domain ownership stays in dedicated services.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include "RobotPanelLayout.h"
#include "MouseJogDialog.h"
#include "FeederTrayDialog.h"
#include "UiTheme.h"
#include "UnityTool.h"

void RobotWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    updateModuleTabLabels();
    updateResponsiveLayout();
}

void RobotWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    if (!m_workspaceSplitterInitialized) {
        QTimer::singleShot(0, this, [this] {
            if (!isVisible() || m_workspaceSplitterInitialized) return;
            resetWorkspaceSplitter();
            m_workspaceSplitterInitialized = true;
            updateModuleTabLabels();
        });
    }
}

bool RobotWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (ui && watched == ui->splitter_2->handle(1)
        && event->type() == QEvent::MouseButtonDblClick) {
        resetWorkspaceSplitter();
        return true;
    }

    return QMainWindow::eventFilter(watched, event);
}

void RobotWindow::updateModuleTabLabels()
{
    if (!ui || !ui->twModule)
        return;

    const bool compact = ui->twModule->width() < 700;
    if (auto* files = findChild<QWidget*>("gscriptExplorerPanel")) {
        if (!files->property("userVisibilityOverride").toBool())
            files->setVisible(ui->twModule->width() >= 1000);
        if (auto* toggle = findChild<QToolButton*>("gscriptFilesToggle")) {
            const QSignalBlocker syncing(toggle);
            toggle->setChecked(!files->isHidden());
        }
    }
    const struct ModuleTabLabel {
        int index;
        const char *full;
        const char *shortLabel;
    } labels[] = {
        { 0, "Program", "Program" },
        { 1, "Object Detector", "Vision" },
        { 2, "Point tools", "Points" },
        { 3, "Drawing", "Draw" },
        { 4, "Plugins", "Plugins" },
    };

    for (const ModuleTabLabel &label : labels) {
        if (label.index >= ui->twModule->count())
            continue;

        const QString fullLabel = QString::fromLatin1(label.full);
        const QString shortLabel = QString::fromLatin1(label.shortLabel);
        ui->twModule->setTabText(label.index,
            compact ? shortLabel : fullLabel);
        ui->twModule->setTabToolTip(label.index, fullLabel);
    }
}

void RobotWindow::setupResponsiveShell()
{
    // Cell services stay in one place across all module tabs and window sizes.
    ui->SocketFrame->setProperty("preserveLayoutHeight", true);
    ui->horizontalLayout_34->setSizeConstraint(QLayout::SetNoConstraint);
    ui->SocketFrame->setMinimumHeight(0);
    ui->SocketFrame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    ui->horizontalLayout_34->setContentsMargins(4, 2, 4, 2);
    ui->horizontalLayout_34->setSpacing(6);
    ui->horizontalLayout_34->removeItem(ui->horizontalSpacer_26);
    ui->horizontalLayout_34->removeWidget(ui->tbCopyVisionEndpoint);
    ui->horizontalLayout_34->insertWidget(2, ui->tbCopyVisionEndpoint);
    ui->horizontalLayout_34->insertItem(3, ui->horizontalSpacer_26);
    cellResetButton = new QPushButton(ui->SocketFrame);
    cellResetButton->setObjectName("cellResetButton");
    cellResetButton->hide();
    UiTheme::setControlRole(cellResetButton, "warning");
    ui->horizontalLayout_34->insertWidget(
        ui->horizontalLayout_34->indexOf(ui->pbOpenWebControl), cellResetButton);
    connect(cellResetButton, &QPushButton::clicked, this, [this] {
        if (recoveryStatus()["required"].toBool()) {
            showRecoveryDialog();
            if (cellStateName() == "Recovering")
                openCustomerSetup("devices");
        } else {
            const auto error = confirmClearCellStop(this);
            if (!error.isEmpty())
                QMessageBox::warning(this, tr("Cell status"), error);
        }
        refreshCellRestartAction();
    });
    ui->lbVisionEndpoint->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ui->lbVisionEndpoint->setAccessibleName(tr("External TCP socket address"));
    ui->label_161->setToolTip(tr("Socket access, permissions and integration guide. Phone access uses Web Control."));
    ui->tbCopyVisionEndpoint->setAccessibleName(tr("Copy socket address"));
    ui->tbCopyVisionEndpoint->setToolTip(tr("Copy the TCP socket address"));
    ui->tbCopyVisionEndpoint->setProperty("iconOnly", true);
    ui->tbCopyVisionEndpoint->setFixedSize(30, 30);
    ui->pbOpenWebControl->setToolTip(tr("Phone access, QR code and web connection settings for this cell"));
    UiTheme::setControlRole(ui->pbOpenWebControl, QStringLiteral("primary"));
    ui->pbOpenWebControl->ensurePolished();
    ui->SocketFrame->setFixedHeight(qMax(44, ui->pbOpenWebControl->sizeHint().height() + 4));
    ui->twDevices->setUsesScrollButtons(true);
    ui->twDevices->setElideMode(Qt::ElideNone);
    // Inactive device pages must not widen the dock; its tab bar can scroll.
    ui->twDevices->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    ui->splitter_2->setChildrenCollapsible(true);
    ui->splitter_2->setCollapsible(0, true);
    ui->splitter_2->setCollapsible(1, true);
    ui->splitter_2->setHandleWidth(10);
    ui->splitter_2->setStretchFactor(0, 1);
    ui->splitter_2->setStretchFactor(1, 0);
    ui->splitter_2->handle(1)->setToolTip(
        tr("Drag to resize the workspace and device panel. Double-click to reset."));
    ui->splitter_2->handle(1)->setAccessibleName(tr("Workspace and device panel divider"));
    ui->splitter_2->handle(1)->installEventFilter(this);
    connect(ui->splitter_2, &QSplitter::splitterMoved, this,
            [this](int, int) { updateModuleTabLabels(); });

    auto* corner = new QWidget(ui->twModule);
    corner->setObjectName(QStringLiteral("workspaceCornerControls"));
    auto* cornerLayout = new QHBoxLayout(corner);
    cornerLayout->setContentsMargins(0, 0, 2, 0);
    cornerLayout->setSpacing(2);

    auto* workflow = new QToolButton(corner);
    workflow->setObjectName(QStringLiteral("workflowSetupButton"));
    workflow->setText(tr("Workflow…"));
    workflow->setToolTip(tr("Open or return to this cell's workflow setup"));
    workflow->setAccessibleName(tr("Return to workflow setup"));
    cornerLayout->addWidget(workflow);
    connect(workflow, &QToolButton::clicked, this, [this] {
        if (findChild<FeederTrayDialog*>()) ShowFeederTraySetup();
        else openCustomerSetup("workflow");
    });

    m_deviceDockToggle = new QToolButton(corner);
    m_deviceDockToggle->setObjectName(QStringLiteral("deviceDockToggle"));
    m_deviceDockToggle->setAutoRaise(true);
    m_deviceDockToggle->setCheckable(true);
    m_deviceDockToggle->setIcon(
        QIcon(QStringLiteral(":/icon/icons8_split_vertical_32px.png")));
    m_deviceDockToggle->setIconSize(QSize(16, 16));
    m_deviceDockToggle->setProperty("iconOnly", true);
    m_deviceDockToggle->setFixedSize(30, 30);
    m_deviceDockToggle->setAccessibleName(tr("Device panel"));

    cornerLayout->addWidget(m_deviceDockToggle);
    ui->twModule->setCornerWidget(corner, Qt::TopRightCorner);

    connect(m_deviceDockToggle, &QToolButton::clicked, this, [this]() {
        setDeviceDockVisible(ui->DeviceTabManagerWidget->isHidden(), true);
    });
    connect(ui->twModule, &QTabWidget::currentChanged, this,
            [this](int) { updateResponsiveLayout(); });

    updateShellToggleState();
}

void RobotWindow::updateResponsiveLayout()
{
    if (!ui || !ui->twModule)
        return;

    // Device controls stay one click away on compact workspaces. Cell services
    // remain visible above every module; tab selection never moves that bar.
    const int module = ui->twModule->currentIndex();
    const bool compactWorkspace = width() < 1380 || module == 1 || module >= 3;
    if (!m_deviceDockUserOverride)
        setDeviceDockVisible(!compactWorkspace);
    updateShellToggleState();
}

void RobotWindow::setDeviceDockVisible(bool visible, bool userInitiated)
{
    if (userInitiated)
        m_deviceDockUserOverride = true;

    if (visible == !ui->DeviceTabManagerWidget->isHidden()) {
        if (visible && ui->DeviceTabManagerWidget->width() < 320)
            resetWorkspaceSplitter();
        updateShellToggleState();
        return;
    }

    if (!visible) {
        const QList<int> currentSizes = ui->splitter_2->sizes();
        if (currentSizes.size() == 2 && currentSizes.at(1) > 0)
            m_splitterSizesBeforeDeviceHide = currentSizes;
        ui->DeviceTabManagerWidget->hide();
    } else {
        ui->DeviceTabManagerWidget->show();
        if (width() >= 1380 && m_splitterSizesBeforeDeviceHide.size() == 2) {
            ui->splitter_2->setSizes(m_splitterSizesBeforeDeviceHide);
            if (ui->DeviceTabManagerWidget->width() < 320)
                resetWorkspaceSplitter();
        } else {
            resetWorkspaceSplitter();
        }
    }
    updateModuleTabLabels();
    updateShellToggleState();
}

void RobotWindow::resetWorkspaceSplitter()
{
    if (!ui || !ui->splitter_2 || ui->DeviceTabManagerWidget->isHidden())
        return;

    const int available = qMax(0, ui->splitter_2->width() - ui->splitter_2->handleWidth());
    // XYZ and WUV occupy separate rows, so the dock need not grow with the
    // window or reserve width for every inactive device page.
    const auto* devicePage = ui->twDevices->currentWidget();
    const bool cameraList = devicePage && devicePage->objectName() == "cameraDevices";
    const int dock = qMin(cameraList ? 360 : 480, available / 2);
    ui->splitter_2->setSizes({qMax(0, available - dock), dock});
}

void RobotWindow::updateShellToggleState()
{
    if (m_deviceDockToggle) {
        const bool visible = !ui->DeviceTabManagerWidget->isHidden();
        m_deviceDockToggle->setChecked(visible);
        m_deviceDockToggle->setToolTip(
            visible ? tr("Hide device panel") : tr("Show device panel"));
    }
}

void RobotWindow::makeCollapsibleGroup(QGroupBox* group,
                                       bool initiallyExpanded)
{
    if (!group || !group->layout() || group->property("collapsibleReady").toBool())
        return;

    QList<QPointer<QWidget>> contentWidgets;
    std::function<void(QLayout*)> collectWidgets =
        [&](QLayout* layout) {
            if (!layout)
                return;
            for (int index = 0; index < layout->count(); ++index) {
                QLayoutItem* item = layout->itemAt(index);
                if (!item)
                    continue;
                if (QWidget* widget = item->widget())
                    contentWidgets.append(widget);
                else if (QLayout* childLayout = item->layout())
                    collectWidgets(childLayout);
            }
        };
    collectWidgets(group->layout());

    group->setProperty("collapsibleReady", true);
    group->setCheckable(true);
    group->setProperty("collapsibleSection", true);
    group->setMinimumHeight(0);
    auto applyExpandedState = [contentWidgets, group](bool expanded) {
        for (const QPointer<QWidget>& widget : contentWidgets) {
            if (widget)
                widget->setVisible(expanded);
        }
        group->setMaximumHeight(expanded ? QWIDGETSIZE_MAX : qMax(30, group->fontMetrics().height() + 16));
    };
    connect(group, &QGroupBox::toggled, this, applyExpandedState);
    group->setChecked(initiallyExpanded);
    applyExpandedState(initiallyExpanded);
}

void RobotWindow::setupPointToolWorkspace()
{
    if (!ui || !ui->fPointTool ||
        ui->fPointTool->property("pointToolWorkspaceReady").toBool()) {
        return;
    }

    auto* toolLayout = qobject_cast<QVBoxLayout*>(ui->fPointTool->layout());
    if (!toolLayout)
        return;

    ui->fPointTool->setProperty("pointToolWorkspaceReady", true);
    ui->wPointTool->setMinimumHeight(0);
    ui->wPointTool->setSizePolicy(QSizePolicy::Expanding,
                                  QSizePolicy::Preferred);
    toolLayout->setSpacing(7);

    const QList<QGroupBox*> sections = {
        ui->gbCameraCalibration_2,
        ui->gbCameraObject_4,
        ui->gbCameraCalibration_3,
        ui->gbCameraObject_3,
        ui->gbCloudPointMapping,
        ui->gbCameraObject_2,
        ui->gbTrackingManager,
    };
    for (QGroupBox* section : sections) {
        if (!section)
            continue;
        section->setProperty("pointToolSection", true);
        toolLayout->removeWidget(section);
    }

    ui->gbCameraCalibration_2->setTitle(tr("2-Point Similarity Transform"));
    ui->gbCameraObject_4->setTitle(tr("Apply Transform to Test Point"));
    ui->gbCameraCalibration_3->setTitle(tr("Scaled Direction Vector"));
    ui->gbCameraObject_3->setTitle(tr("4-Point Planar Homography"));
    ui->gbCloudPointMapping->setTitle(
        tr("Interpolated Multi-Point Mapping"));
    ui->gbCameraObject_2->setTitle(tr("Position List Editor"));
    ui->gbTrackingManager->setTitle(tr("Tracking Runtime Configuration"));

    const auto addDescription = [this](QGroupBox* group,
                                       const QString& description) {
        auto* layout = group ? qobject_cast<QBoxLayout*>(group->layout()) : nullptr;
        if (!layout)
            return;
        group->setToolTip(description);
    };

    addDescription(
        ui->gbCameraCalibration_2,
        tr("Record two matching camera-image and robot-workspace references. "
           "The solver estimates translation, rotation, and uniform scale; it "
           "does not correct perspective distortion."));
    addDescription(
        ui->gbCameraObject_4,
        tr("Apply a saved 2D transform to an independent camera-image point, then "
           "compare the result with the measured robot position."));
    addDescription(
        ui->gbCameraCalibration_3,
        tr("Calculate end minus start, normalize the direction, then multiply "
           "it by the requested output magnitude. This is commonly used for the "
           "conveyor tracking direction."));
    addDescription(
        ui->gbCameraObject_3,
        tr("Solve a planar homography from exactly four non-collinear camera-image "
           "and robot-workspace reference pairs."));
    addDescription(
        ui->gbCloudPointMapping,
        tr("Interpolate a camera-to-robot mapping from distributed reference pairs. "
           "Three pairs can build a grid; four or more are required for "
           "leave-one-out validation."));
    addDescription(
        ui->gbCameraObject_2,
        tr("Append a reusable 3D robot position to a position-list variable. This "
           "utility does not calculate a camera transform."));
    addDescription(
        ui->gbTrackingManager,
        tr("Bind a tracking instance to its tracked-object list, encoder, and direction "
           "vector, then configure real-time age, timeout, and queue limits."));

    auto* overview = new QFrame(ui->fPointTool);
    overview->setObjectName(QStringLiteral("pointToolOverview"));
    auto* overviewLayout = new QVBoxLayout(overview);
    overviewLayout->setContentsMargins(14, 12, 14, 12);
    overviewLayout->setSpacing(9);

    auto* headingRow = new QHBoxLayout;
    headingRow->setSpacing(10);
    auto* title = new QLabel(tr("Point tools"), overview);
    title->setObjectName(QStringLiteral("pointToolTitle"));
    title->setToolTip(
        tr("Convert camera-image coordinates into robot-workspace positions, then "
           "verify the transform before enabling conveyor tracking."));
    headingRow->addWidget(title, 1);

    auto* guideButton = new QPushButton(tr("Calibration Guide"), overview);
    guideButton->setObjectName(QStringLiteral("pointToolGuideButton"));
    guideButton->setToolTip(tr("Open the camera-to-robot calibration guide"));
    guideButton->setAccessibleName(tr("Open camera-to-robot calibration guide"));
    headingRow->addWidget(guideButton, 0, Qt::AlignTop);
    auto* workflowCalibration = new QPushButton(tr("Workflow calibration…"), overview);
    workflowCalibration->setObjectName("pointToolWorkflowCalibration");
    workflowCalibration->setToolTip(tr("Measure and verify the camera, conveyor, robot and tool frames for an automation recipe"));
    connect(workflowCalibration, &QPushButton::clicked, this, &RobotWindow::ShowAutomationSetup);
    headingRow->addWidget(workflowCalibration, 0, Qt::AlignTop);
    overviewLayout->addLayout(headingRow);

    auto* coordinateRow = new QHBoxLayout;
    coordinateRow->setSpacing(7);
    const QStringList coordinateLabels = {
        tr("Source frame: Camera image (px)"),
        tr("Target frame: Robot workspace (mm)"),
        tr("Verification: Required"),
    };
    QLabel* validationChip = nullptr;
    for (const QString& text : coordinateLabels) {
        auto* chip = new QLabel(text, overview);
        chip->setProperty("pointToolRole", "chip");
        chip->setAlignment(Qt::AlignCenter);
        coordinateRow->addWidget(chip);
        if (text == coordinateLabels.constLast())
            validationChip = chip;
    }
    coordinateRow->addStretch(1);
    overviewLayout->addLayout(coordinateRow);

    auto* methodRow = new QHBoxLayout;
    methodRow->setSpacing(8);
    auto* methodLabel = new QLabel(tr("Transform model"), overview);
    auto* methodSelector = new QComboBox(overview);
    methodSelector->setObjectName(QStringLiteral("pointToolMethodSelector"));
    methodSelector->setAccessibleName(tr("Transform model"));
    methodSelector->addItem(tr("2-Point Similarity Transform"));
    methodSelector->addItem(tr("4-Point Planar Homography"));
    methodSelector->addItem(tr("Interpolated Mapping (3+ reference pairs)"));
    methodSelector->addItem(tr("Scaled Direction Vector (2 robot positions)"));
    methodSelector->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* openButton = new QPushButton(tr("Open Model"), overview);
    openButton->setObjectName(QStringLiteral("pointToolOpenButton"));
    openButton->setAccessibleName(tr("Open selected transform model"));
    methodRow->addWidget(methodLabel);
    methodRow->addWidget(methodSelector, 1);
    methodRow->addWidget(openButton);
    overviewLayout->addLayout(methodRow);

    const QStringList methodDescriptions = {
        tr("Recommended for a flat conveyor when translation, rotation, and uniform "
           "scale are sufficient. Perspective distortion is not corrected."),
        tr("Use for a flat conveyor viewed at an angle. All four reference pairs "
           "must be distinct and non-collinear on the same physical plane."),
        tr("Use when residual error varies across the workspace. Three pairs can "
           "build the grid, four can validate it, and six or more distributed "
           "pairs are recommended for production."),
        tr("Produces a vector with the requested magnitude from two robot positions. "
           "It supports tracking but does not replace coordinate calibration."),
    };
    const QList<QGroupBox*> methodGroups = {
        ui->gbCameraCalibration_2,
        ui->gbCameraObject_3,
        ui->gbCloudPointMapping,
        ui->gbCameraCalibration_3,
    };

    const auto updateMethodDescription =
        [methodDescriptions, methodSelector, openButton](int index) {
            if (index >= 0 && index < methodDescriptions.size()) {
                methodSelector->setToolTip(methodDescriptions.at(index));
                openButton->setToolTip(methodDescriptions.at(index));
            }
        };
    connect(methodSelector, qOverload<int>(&QComboBox::currentIndexChanged),
            this, updateMethodDescription);
    updateMethodDescription(methodSelector->currentIndex());

    const auto openSection = [this](QGroupBox* section) {
        if (!section)
            return;
        section->setChecked(true);
        QTimer::singleShot(0, this, [this, section]() {
            ui->saPointTool->ensureWidgetVisible(section, 16, 16);
        });
    };
    connect(openButton, &QPushButton::clicked, this,
            [methodSelector, methodGroups, openSection]() {
                const int index = methodSelector->currentIndex();
                if (index >= 0 && index < methodGroups.size())
                    openSection(methodGroups.at(index));
            });

    connect(guideButton, &QPushButton::clicked, this, [this]() {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            QDir(appDir).filePath(QStringLiteral("docs/point-tool-calibration.md")),
            QDir(appDir).filePath(QStringLiteral("../docs/point-tool-calibration.md")),
            QDir(appDir).filePath(QStringLiteral("../../docs/point-tool-calibration.md")),
            QDir(appDir).filePath(
                QStringLiteral("../share/DeltaXSoftware/docs/point-tool-calibration.md")),
            QDir::current().filePath(QStringLiteral("docs/point-tool-calibration.md")),
        };
        for (const QString& candidate : candidates) {
            const QFileInfo guide(candidate);
            if (guide.exists() && guide.isFile()) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(guide.absoluteFilePath()));
                return;
            }
        }
        QMessageBox::information(
            this, tr("Calibration Guide"),
            tr("The local guide was not found. Reinstall the documentation or open "
               "docs/point-tool-calibration.md from the source repository."));
    });

    if (validationChip) {
        connect(ui->pbCalculateTestPoint, &QPushButton::clicked, this,
                [this, validationChip]() {
                    QTimer::singleShot(0, this, [this, validationChip]() {
                        const bool hasResult =
                            !ui->leTargetTestPointX->text().trimmed().isEmpty() &&
                            !ui->leTargetTestPointY->text().trimmed().isEmpty();
                        validationChip->setText(
                            hasResult ? tr("Verification: Compare result")
                                      : tr("Verification: Required"));
                    });
                });
    }

    auto* calibrationCategory = new QLabel(
        tr("COORDINATE TRANSFORMS"), ui->fPointTool);
    calibrationCategory->setProperty("pointToolRole", "category");
    auto* supportingCategory = new QLabel(
        tr("TRACKING AND POSITION UTILITIES"), ui->fPointTool);
    supportingCategory->setProperty("pointToolRole", "category");

    int insertIndex = 0;
    toolLayout->insertWidget(insertIndex++, overview);
    toolLayout->insertWidget(insertIndex++, calibrationCategory);
    toolLayout->insertWidget(insertIndex++, ui->gbCameraCalibration_2);
    toolLayout->insertWidget(insertIndex++, ui->gbCameraObject_4);
    toolLayout->insertWidget(insertIndex++, ui->gbCameraCalibration_3);
    toolLayout->insertWidget(insertIndex++, ui->gbCameraObject_3);
    toolLayout->insertWidget(insertIndex++, ui->gbCloudPointMapping);
    toolLayout->insertWidget(insertIndex++, supportingCategory);
    toolLayout->insertWidget(insertIndex++, ui->gbCameraObject_2);
    toolLayout->insertWidget(insertIndex++, ui->gbTrackingManager);

    // Similarity-transform terminology.
    ui->label_165->setText(tr("Transform variable"));
    ui->label_166->setText(tr("Camera image (px)"));
    ui->label_200->setText(tr("Robot workspace (mm)"));
    ui->label_203->setText(tr("Reference 1"));
    ui->label_201->setText(tr("Reference 2"));
    ui->label_204->setText(tr("Reference 1"));
    ui->label_205->setText(tr("Reference 2"));

    // Homography terminology.
    ui->label_216->setText(tr("Transform variable"));
    ui->label_167->setText(tr("Camera image (px)"));
    ui->label_207->setText(tr("Robot workspace (mm)"));
    for (QLabel* label : {ui->label_211, ui->label_220})
        label->setText(tr("Reference 1"));
    for (QLabel* label : {ui->label_217, ui->label_233})
        label->setText(tr("Reference 2"));
    for (QLabel* label : {ui->label_234, ui->label_212})
        label->setText(tr("Reference 3"));
    for (QLabel* label : {ui->label_235, ui->label_219})
        label->setText(tr("Reference 4"));

    // Test-point transformation terminology.
    ui->label_239->setText(tr("Image X (px)"));
    ui->label_240->setText(tr("Image Y (px)"));
    ui->label_223->setText(tr("Apply transform"));
    ui->label_222->setText(tr("Transform variable"));
    ui->label_241->setText(QString::fromUtf8("\xE2\x86\x92"));
    ui->label_221->setText(tr("Robot X (mm)"));
    ui->label_214->setText(tr("Robot Y (mm)"));

    // Scaled-vector terminology.
    ui->label_229->setText(tr("Vector variable"));
    ui->label_213->setText(tr("Start position"));
    ui->label_231->setText(tr("End position"));
    ui->label_197->setText(tr("Output magnitude"));
    ui->pbAnglePoint1->setToolTip(tr("Capture the current robot position as the start"));
    ui->pbAnglePoint2->setToolTip(tr("Capture the current robot position as the end"));
    ui->leVectorValue->setToolTip(
        tr("Length of the output vector after the direction is normalized"));

    // Position-list and tracking-runtime terminology.
    ui->label_136->setText(tr("Position list variable"));
    ui->label_137->setText(tr("Robot X (mm)"));
    ui->label_138->setText(tr("Robot Y (mm)"));
    ui->label_143->setText(tr("Robot Z (mm)"));
    ui->label_160->setText(tr("Tracking instance"));
    ui->label_144->setText(tr("Tracked-object list"));
    ui->label_164->setText(tr("Encoder source"));
    ui->label_168->setText(tr("Direction-vector variable"));
    ui->label_169->setText(tr("Reverse encoder direction"));
    ui->label_180->setText(tr("Continuously update test position"));
    ui->label_11->setText(tr("Test X (mm)"));
    ui->label_230->setText(tr("Test Y (mm)"));
    ui->label_236->setText(tr("Test Z (mm)"));
    ui->labelTrackingPublishInterval->setText(tr("Publish period (ms)"));
    ui->labelTrackingVisionStale->setText(tr("Maximum camera age (ms)"));
    ui->labelTrackingEncoderStale->setText(tr("Maximum encoder age (ms)"));
    ui->labelTrackingFrameTimeout->setText(tr("Frame completion timeout (ms)"));
    ui->labelTrackingMaxFrames->setText(tr("Maximum queued frames"));
    ui->labelTrackingMaxEncoderReads->setText(
        tr("Maximum queued encoder samples"));
    ui->lbTrackingRealtimeState->setText(tr("Tracking status: not started"));
    ui->pbMoveTestTrackingPoint->setText(tr("Advance test position"));
    ui->pbMoveTestTrackingPoint->setToolTip(
        tr("Move the test position by the distance entered on this row"));
    ui->leMovingValue->setToolTip(tr("Test-position travel distance in millimeters"));
    ui->tbAutoMove->setToolTip(
        tr("Continuously refresh the test position from the tracking runtime"));
    ui->tbAutoMove->setAccessibleName(
        tr("Toggle continuous test-position updates"));
    ui->cbReverseEncoderValue->setToolTip(
        tr("Invert the encoder sign used by this tracking instance"));
    ui->tbPasteTestTrackingPoint->setText(tr("Paste position"));
    ui->tbPasteTestTrackingPoint->setToolButtonStyle(
        Qt::ToolButtonTextBesideIcon);
    ui->tbPasteTestTrackingPoint->setToolTip(
        tr("Paste a three-axis robot test position from the clipboard"));
    ui->tbPasteTestTrackingPoint->setAccessibleName(
        tr("Paste tracking test position"));
    ui->tbCopyTestTrackingPoint->setText(tr("Copy position"));
    ui->tbCopyTestTrackingPoint->setToolButtonStyle(
        Qt::ToolButtonTextBesideIcon);
    ui->tbCopyTestTrackingPoint->setToolTip(
        tr("Copy the tracking test position to the clipboard"));
    ui->tbCopyTestTrackingPoint->setAccessibleName(
        tr("Copy tracking test position"));

    // Interpolated multi-point terminology.
    ui->label_242->setText(tr("Interpolation algorithm"));
    ui->label_243->setText(tr("Image grid cell size"));
    ui->sbGridResolution->setSuffix(tr(" px"));
    ui->cbAutoRebuild->setText(tr("Rebuild grid automatically"));
    ui->label_244->setText(tr("Camera-to-robot reference pairs"));
    ui->label_245->setText(tr("Test image X (px)"));
    ui->label_246->setText(tr("Test image Y (px)"));
    ui->label_247->setText(tr("Mapped robot X (mm)"));
    ui->label_248->setText(tr("Mapped robot Y (mm)"));
    ui->label_249->setText(tr("Confidence score"));
    ui->label_250->setText(tr("Estimated error (mm)"));
    ui->label_251->setText(tr("Reference count:"));
    ui->label_252->setText(tr("Mean residual (mm):"));
    ui->label_253->setText(tr("Maximum residual (mm):"));
    ui->label_254->setText(tr("Image-area coverage:"));
    ui->labelCloudMappingStatus->setText(tr("Validation status:"));
    ui->lbCloudMappingStatus->setText(tr("Not validated"));

    const QList<QLineEdit*> imageInputs = {
        ui->leMappingSourcePoint1X, ui->leMappingSourcePoint1Y,
        ui->leMappingSourcePoint2X, ui->leMappingSourcePoint2Y,
        ui->lePerspectiveSourcePoint1X, ui->lePerspectiveSourcePoint1Y,
        ui->lePerspectiveSourcePoint2X, ui->lePerspectiveSourcePoint2Y,
        ui->lePerspectiveSourcePoint3X, ui->lePerspectiveSourcePoint3Y,
        ui->lePerspectiveSourcePoint4X, ui->lePerspectiveSourcePoint4Y,
        ui->leTestPointX, ui->leTestPointY,
        ui->leCloudTestInputX, ui->leCloudTestInputY,
    };
    for (QLineEdit* edit : imageInputs) {
        if (edit)
            edit->setToolTip(tr("Camera-image coordinate in pixels"));
    }

    const QList<QLineEdit*> robotInputs = {
        ui->leMappingDestinationPoint1X, ui->leMappingDestinationPoint1Y,
        ui->leMappingDestinationPoint2X, ui->leMappingDestinationPoint2Y,
        ui->lePerspectiveDestinationPoint1X, ui->lePerspectiveDestinationPoint1Y,
        ui->lePerspectiveDestinationPoint2X, ui->lePerspectiveDestinationPoint2Y,
        ui->lePerspectiveDestinationPoint3X, ui->lePerspectiveDestinationPoint3Y,
        ui->lePerspectiveDestinationPoint4X, ui->lePerspectiveDestinationPoint4Y,
        ui->leVectorPoint1X, ui->leVectorPoint1Y, ui->leVectorPoint1Z,
        ui->leVectorPoint2X, ui->leVectorPoint2Y, ui->leVectorPoint2Z,
        ui->leObjectX, ui->leObjectY, ui->leObjectZ,
    };
    for (QLineEdit* edit : robotInputs) {
        if (edit)
            edit->setToolTip(tr("Robot-workspace coordinate in millimeters"));
    }

    ui->leMatrixName->setToolTip(
        tr("Variable name used to store the solved similarity transform"));
    ui->lePointMatrixName->setToolTip(
        tr("Variable name used to store the solved planar homography"));
    ui->leTestMatrixName->setToolTip(
        tr("Saved 2D transform variable to apply to the test point"));
    ui->leObjectListName->setToolTip(
        tr("Position-list variable that will receive the robot position"));
    ui->pbAddVariablePoint->setToolTip(
        tr("Append this robot position to the selected position list"));

    ui->pbCalculateMappingMatrixTool->setText(tr("Solve Similarity Transform"));
    ui->pbAddMappingMatrix->setText(tr("Save Transform Variable"));
    ui->pbCalculatePointMatrixTool->setText(tr("Solve Homography"));
    ui->pbAddPointMatrix->setText(tr("Save Homography Variable"));
    ui->pbCalVector->setText(tr("Calculate Scaled Vector"));
    ui->pbAddVector->setText(tr("Save Vector Variable"));
    ui->pbCalculateTestPoint->setText(tr("Transform Test Point"));
    ui->pbAddVariablePoint->setText(tr("Append Robot Position"));
    ui->pbSaveTrackingManager->setText(tr("Apply Tracking Settings"));
    ui->pbAddCalibrationPoint->setText(tr("Add Pair"));
    ui->pbUpdateCalibrationPoint->setText(tr("Edit Pair"));
    ui->pbRemoveCalibrationPoint->setText(tr("Delete Pair"));
    ui->pbClearCalibrationPoints->setText(tr("Clear Pairs"));
    ui->pbRebuildMapping->setText(tr("Build Grid"));
    ui->pbValidateMapping->setText(tr("Cross-Validate"));
    ui->pbTransformCloudPoint->setText(tr("Map Test Point"));
    ui->pbSaveCloudMapping->setText(tr("Save Profile"));
    ui->pbLoadCloudMapping->setText(tr("Load Profile"));
    ui->pbExportToVariables->setText(tr("Export Variable"));
    ui->pbImportFromVariables->setText(tr("Import Variable"));

    ui->pbAddCalibrationPoint->setToolTip(
        tr("Add one measured camera-image and robot-workspace reference pair"));
    ui->pbUpdateCalibrationPoint->setToolTip(tr("Edit the selected reference pair"));
    ui->pbRemoveCalibrationPoint->setToolTip(tr("Delete the selected reference pair"));
    ui->pbClearCalibrationPoints->setToolTip(tr("Delete every reference pair"));
    ui->pbRebuildMapping->setToolTip(
        tr("Rebuild the interpolation grid; at least three pairs are required"));
    ui->pbValidateMapping->setToolTip(
        tr("Run leave-one-out validation; at least four pairs are required"));
    ui->pbTransformCloudPoint->setToolTip(
        tr("Map the test image point into robot-workspace coordinates"));
    ui->pbSaveCloudMapping->setToolTip(tr("Save the mapping profile as JSON"));
    ui->pbLoadCloudMapping->setToolTip(tr("Load a mapping profile from JSON"));
    ui->pbExportToVariables->setToolTip(
        tr("Export this mapping profile to the project variable store"));
    ui->pbImportFromVariables->setToolTip(
        tr("Import a mapping profile from the project variable store"));

    for (QListWidget* list : {ui->lwMappingMatrixList, ui->lwPointMatrixList}) {
        list->setMinimumHeight(54);
        list->setMaximumHeight(84);
    }
    ui->lwMappingMatrixList->setToolTip(
        tr("Saved 2-point similarity-transform variables in this project"));
    ui->lwMappingMatrixList->setAccessibleName(
        tr("Saved similarity-transform variables"));
    ui->lwPointMatrixList->setToolTip(
        tr("Saved 4-point planar-homography variables in this project"));
    ui->lwPointMatrixList->setAccessibleName(tr("Saved homography variables"));

    // The controller stores eleven fields per reference pair. Configure the
    // Designer-owned table to match that data model instead of the legacy
    // eight-column source/target view.
    ui->tableCalibrationPoints->setColumnCount(11);
    ui->tableCalibrationPoints->setHorizontalHeaderLabels({
        tr("#"),
        tr("Image X (px)"),
        tr("Image Y (px)"),
        tr("Image Z"),
        tr("Robot X (mm)"),
        tr("Robot Y (mm)"),
        tr("Robot Z (mm)"),
        tr("Confidence score"),
        tr("Reference label"),
        tr("Residual (mm)"),
        tr("Captured at"),
    });
    ui->tableCalibrationPoints->horizontalHeader()->setStretchLastSection(true);
    ui->tableCalibrationPoints->setAlternatingRowColors(true);
    ui->tableCalibrationPoints->setAccessibleName(
        tr("Camera-to-robot reference pairs"));
    ui->tableCalibrationPoints->setToolTip(
        tr("Measured camera-image and robot-workspace pairs used by interpolation"));
    for (QLabel* preview : {ui->lbMatrixDisplay, ui->lbPointMatrixDisplay}) {
        preview->setProperty("previewField", true);
        preview->setTextFormat(Qt::PlainText);
        preview->setText(QStringLiteral(
            "| m11  m12  m13 |\n| m21  m22  m23 |\n| m31  m32  m33 |"));
        preview->setMinimumHeight(58);
        preview->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    }

    ui->leMappingSourcePoint1X->setPlaceholderText(tr("X px"));
    ui->leMappingSourcePoint1Y->setPlaceholderText(tr("Y px"));
    ui->leMappingSourcePoint2X->setPlaceholderText(tr("X px"));
    ui->leMappingSourcePoint2Y->setPlaceholderText(tr("Y px"));
    ui->leMappingDestinationPoint1X->setPlaceholderText(tr("X mm"));
    ui->leMappingDestinationPoint1Y->setPlaceholderText(tr("Y mm"));
    ui->leMappingDestinationPoint2X->setPlaceholderText(tr("X mm"));
    ui->leMappingDestinationPoint2Y->setPlaceholderText(tr("Y mm"));
    ui->leTestPointX->setPlaceholderText(tr("Image X px"));
    ui->leTestPointY->setPlaceholderText(tr("Image Y px"));
    ui->leTargetTestPointX->setPlaceholderText(tr("Robot X mm"));
    ui->leTargetTestPointY->setPlaceholderText(tr("Robot Y mm"));
    ui->leCloudTestInputX->setPlaceholderText(tr("Image X px"));
    ui->leCloudTestInputY->setPlaceholderText(tr("Image Y px"));
    ui->leCloudTestOutputX->setPlaceholderText(tr("Robot X mm"));
    ui->leCloudTestOutputY->setPlaceholderText(tr("Robot Y mm"));
}

void RobotWindow::setupProgressiveDisclosure()
{
    // Vision keeps acquisition and the image viewport primary. Detector,
    // tracking and test data remain available without dominating the page.
    makeCollapsibleGroup(ui->gbCameraObject, false);
    makeCollapsibleGroup(ui->gbTracking, false);
    makeCollapsibleGroup(ui->gbCameraVariable, false);
    makeCollapsibleGroup(ui->gbObjectManagement, false);

    setupPointToolWorkspace();

    // Calibration starts with a guided workflow. Detailed forms stay available
    // on demand so a new user is not presented with every calibration method.
    makeCollapsibleGroup(ui->gbTrackingManager, false);
    makeCollapsibleGroup(ui->gbCameraCalibration_3, false); // Vector
    makeCollapsibleGroup(ui->gbCameraCalibration_2, false); // Similarity transform
    makeCollapsibleGroup(ui->gbCameraObject_2, false);       // Position variables
    makeCollapsibleGroup(ui->gbCameraObject_3, false);       // Planar homography
    makeCollapsibleGroup(ui->gbCameraObject_4, false);       // Apply transform
    makeCollapsibleGroup(ui->gbCloudPointMapping, false);

    // Robot I/O has its own page; banks remain expanded there.
}

void RobotWindow::integrateBlockProgrammingPanel(QWidget* panel)
{
    if (!panel || m_programModes)
        return;

    QWidget* codePage = ui->tGcodeEditor;
    int programIndex = ui->twModule->indexOf(codePage);
    if (programIndex < 0)
        programIndex = 0;
    else
        ui->twModule->removeTab(programIndex);

    m_programPage = new QWidget(ui->twModule);
    m_programPage->setObjectName(QStringLiteral("programWorkspace"));
    auto* layout = new QVBoxLayout(m_programPage);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_programModes = new QTabWidget(m_programPage);
    m_programModes->setObjectName(QStringLiteral("programModeTabs"));
    m_programModes->setDocumentMode(true);
    m_programModes->addTab(codePage, tr("Code"));
    m_programModes->addTab(panel, tr("Blocks"));
    m_programModes->setTabToolTip(0, tr("Edit and run G-Script source"));
    m_programModes->setTabToolTip(1, tr("Build the same program visually"));
    layout->addWidget(m_programModes);

    ui->twModule->insertTab(programIndex, m_programPage, tr("Program"));
    ui->twModule->setCurrentWidget(m_programPage);
    m_programModes->setCurrentWidget(codePage);
    ui->pbBlockly->setText(tr("Blocks"));
    ui->pbBlockly->setToolTip(tr("Open the visual block editor"));
    ui->pbBlockly->setVisible(true);
    updateModuleTabLabels();
}

void RobotWindow::SetMainStackedWidgetAndPages(QStackedWidget *mainStack, QWidget *mainPage, QWidget *fullDisplayPage, QLayout *fullDisplayLayout)
{
    this->MainWindowStackedWidget = mainStack;
    this->MainWindowPage = mainPage;
    this->FullDisplayPage = fullDisplayPage;
    this->FullDisplayLayout = fullDisplayLayout;
    connect(ui->twDevices, SIGNAL(tabBarDoubleClicked(int)), this, SLOT(MaximizeTab(int)));
    connect(ui->twModule, SIGNAL(tabBarDoubleClicked(int)), this, SLOT(MaximizeTab(int)));
    updateModuleTabLabels();
}

void RobotWindow::SetSubStackedWidget(QStackedWidget *subStackedWidget)
{
    this->SubWindowStackedWidget = subStackedWidget;
}

QWidget *RobotWindow::GetWidget(QString name)
{
    QWidget* widget = this->findChild<QWidget*>(GetRealNameWidget(name));

    return widget;
}
