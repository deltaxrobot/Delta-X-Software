#include "ActivityLog.h"
#include "YoloDetectorPanel.h"
#include "DevicePillBar.h"
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "SoftwareManager.h"
#include "MainWindow.h"
#include "ModernDialog.h"
#include "CameraSelectionDialog.h"
#include "CellScene.h"
#include "CellCalibration.h"
#include "PhoneCameraDialog.h"
#include "CameraCalibration.h"
#include "ImageUnity.h"
#include "GScriptEditorSupport.h"
#include "GScriptVariableInspector.h"
#include "DeviceReplies.h"
#include "ConveyorProtocol.h"
#include "PluginManager.h"
#include "PluginManagerWidget.h"
#include "PluginExtensionRegistry.h"
#include "UiTheme.h"
#include "RobotPanelLayout.h"
#include "ProjectSettingsDialog.h"
#include "RobotJogControls.h"
#include "RemoteControlApi.h"
#include "ProgramStartPage.h"
#include "ProgrammingReference.h"
#include "MouseJogPanel.h"
#include "sdk/DeltaXPanelProvider.h"
#include "UnityTool.h"  // ? For SoftwareLog function
#include <QFile>
#include <utility>
#include <QFileInfo>
#include <QDir>
#include <QTextStream>
#include <QCoreApplication>
#include <QRegularExpression>
#include <cmath>      // ? For Z-plane calculations
#include <algorithm>
#include <functional>
#include <QInputDialog>  // ? For test input dialog
#include <QtMath>      // ? For qAbs function
#include <random>      // For random number generation
#include <QElapsedTimer> // For performance timing
#include <QMessageBox>  // For dialog boxes
#include <QDebug>       // For debug logging
#include <QDateTime>
#include <QLocale>
#include <QPainter>
#include <QPointer>
#include <QFont>
#include <QVector3D>
#include <QDialog>
#include <QFontDatabase>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QLabel>
#include <QScrollBar>
#include <QAbstractScrollArea>
#include <QHelpEvent>
#include <QScopedValueRollback>
#include <QStyleOption>
#include <QTextBlock>
#include <QTextDocument>
#include <QToolTip>
#include <QFormLayout>
#include <QGroupBox>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTextBrowser>
#include <QTabWidget>
#include <QTabBar>
#include <QSplitter>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QShortcut>
#include <QKeyEvent>
#include <QEvent>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QToolButton>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QThread>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QString>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/core/version.hpp>
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && \
    (CV_VERSION_MINOR > 5 || (CV_VERSION_MINOR == 5 && CV_VERSION_REVISION >= 5)))
#include <opencv2/objdetect.hpp>
#endif
#include "sdk/DeltaXVersion.h"

namespace
{
const QString deviceShareKey = QStringLiteral("Layout/DeviceWidthFraction");
constexpr double defaultDeviceShare = 0.375;
constexpr int compactWindowWidth = 1380;
constexpr int workspaceHandleWidth = 30;
constexpr bool showCell3DWorkspace = false;

QList<QPair<QString, QHostAddress>> webControlNetworks()
{
    struct Candidate { QString name; QHostAddress address; int priority; };
    QList<Candidate> candidates;
    const QRegularExpression virtualNetwork(
        "virtual|vethernet|vmware|hyper-v|docker|wsl|tailscale|zerotier|vpn|wireguard",
        QRegularExpression::CaseInsensitiveOption);
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning) ||
            (flags & QNetworkInterface::IsLoopBack))
            continue;
        const auto name = interface.humanReadableName();
        int priority = interface.type() == QNetworkInterface::Wifi ? 0
                     : interface.type() == QNetworkInterface::Ethernet ? 1 : 2;
        if (virtualNetwork.match(name).hasMatch())
            priority = 3;
        for (const auto& entry : interface.addressEntries()) {
            if (SocketConnectionManager::isPrivateWebAddress(entry.ip()))
                candidates.append({name, entry.ip(), priority});
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.priority < b.priority;
    });
    QList<QPair<QString, QHostAddress>> result;
    QSet<QHostAddress> seen;
    for (const auto& candidate : candidates) {
        if (seen.contains(candidate.address))
            continue;
        seen.insert(candidate.address);
        result.append({candidate.name, candidate.address});
    }
    return result;
}

QString defaultGcodeDirectory()
{
#ifdef Q_OS_MACOS
    // A signed .app must stay immutable when the operator edits programs.
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("gcode"));
#else
    return QCoreApplication::applicationDirPath() + QStringLiteral("/gcode");
#endif
}

QString programPathKey(const QString& path)
{
    if (path.isEmpty())
        return {};
    const QFileInfo file(path);
    QString key = file.canonicalFilePath();
    if (key.isEmpty()) {
        const QString parent = QFileInfo(file.absolutePath()).canonicalFilePath();
        key = QDir(parent.isEmpty() ? file.absolutePath() : parent).filePath(file.fileName());
    }
#ifdef Q_OS_WIN
    key = key.toCaseFolded();
#endif
    return key;
}

class ProgramFindEdit final : public QLineEdit
{
public:
    using QLineEdit::QLineEdit;
    std::function<void()> closeSearch;
protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape && closeSearch) {
            closeSearch();
            event->accept();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};

bool savedSerialPortExists(const QString& address)
{
    QSerialPort serial;
    serial.setPortName(address);
    const QString portName = serial.portName();
#ifdef Q_OS_WIN
    constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
    constexpr auto caseSensitivity = Qt::CaseSensitive;
    const QString path = address.startsWith(QLatin1Char('/'))
        ? address : QStringLiteral("/dev/") + address;
    if (QFileInfo::exists(path))
        return true;
#endif
    const auto ports = QSerialPortInfo::availablePorts();
    return std::any_of(ports.cbegin(), ports.cend(), [&](const QSerialPortInfo& port) {
        return port.portName().compare(portName, caseSensitivity) == 0;
    });
}

int manualCommandTimeoutMs(const QString& deviceId, const QString& command)
{
    const QString opcode = command.simplified()
                               .section(QLatin1Char(' '), 0, 0)
                               .toUpper();
    if (deviceId.startsWith(QStringLiteral("robot")) &&
        opcode == QStringLiteral("G28")) {
        return 120000;
    }
    if (deviceId.startsWith(QStringLiteral("conveyor")) && opcode == QStringLiteral("M312"))
        return 120000;
    return 5000;
}

// Hosts the program editor and floats the value inspector over its top-right
// corner, clear of the scroll bar, so opening the knob never takes space from
// the code at any window width.
class ProgramValueArea final : public QWidget
{
public:
    explicit ProgramValueArea(QWidget* parent)
        : QWidget(parent), m_layout(new QVBoxLayout(this))
    {
        setObjectName(QStringLiteral("programValueArea"));
        m_layout->setContentsMargins(0, 0, 0, 0);
        m_layout->setSpacing(0);
    }

    void setWidgets(QAbstractScrollArea* editor, QWidget* inspector)
    {
        m_editor = editor;
        m_inspector = inspector;
        m_layout->addWidget(editor, 1);
        inspector->setParent(this);
        inspector->installEventFilter(this);
        editor->verticalScrollBar()->installEventFilter(this);
        placeInspector();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        placeInspector();
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::Resize:
        case QEvent::LayoutRequest:
            placeInspector();
            break;
        default:
            break;
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    void placeInspector()
    {
        if (!m_editor || !m_inspector || m_placing)
            return;
        const QScopedValueRollback placing(m_placing, true);
        // Size for the panel's fixed width so wrapped text gets its full height.
        const int width = m_inspector->width();
        const int height = m_inspector->hasHeightForWidth() ? m_inspector->heightForWidth(width)
                                                            : m_inspector->sizeHint().height();
        m_inspector->resize(width, qMax(height, m_inspector->minimumSizeHint().height()));
        const QScrollBar* bar = m_editor->verticalScrollBar();
        const int scrollBar = bar && bar->isVisible() ? bar->width() : 0;
        constexpr int margin = 6;
        const QRect editor = m_editor->geometry();
        m_inspector->move(editor.right() + 1 - scrollBar - margin - m_inspector->width(),
                          editor.top() + margin);
        m_inspector->raise();
    }

    QVBoxLayout* m_layout;
    QAbstractScrollArea* m_editor = nullptr;
    QWidget* m_inspector = nullptr;
    bool m_placing = false;
};

// Status text that always stays on one line: a long fault is elided instead of
// wrapping and pushing the editor down. Hover shows the whole message.
class OneLineLabel final : public QLabel
{
public:
    explicit OneLineLabel(const QString& text, QWidget* parent)
        : QLabel(text, parent)
    {
        setWordWrap(false);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }

    QSize minimumSizeHint() const override { return {0, lineHeight()}; }
    // A "hintText" property asks only for the room of that text (e.g. the cell
    // state without its reason); the rest of the line elides into what is left.
    QSize sizeHint() const override
    {
        const QMargins margins = contentsMargins();
        const QVariant hint = property("hintText");
        const QString measured = hint.isValid() ? hint.toString() : text();
        return {fontMetrics().horizontalAdvance(measured) + margins.left() + margins.right(), lineHeight()};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOption option;
        option.initFrom(this);
        QPainter painter(this);
        style()->drawPrimitive(QStyle::PE_Widget, &option, &painter, this);
        const QRect area = contentsRect();
        style()->drawItemText(&painter, area, int(alignment()) | Qt::TextSingleLine, palette(), isEnabled(),
                              fontMetrics().elidedText(text(), Qt::ElideRight, area.width()), foregroundRole());
    }

    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::ToolTip && toolTip().isEmpty() &&
            fontMetrics().horizontalAdvance(text()) > contentsRect().width()) {
            QToolTip::showText(static_cast<QHelpEvent*>(event)->globalPos(), text(), this);
            return true;
        }
        return QLabel::event(event);
    }

private:
    int lineHeight() const
    {
        const QMargins margins = contentsMargins();
        return fontMetrics().height() + margins.top() + margins.bottom();
    }
};

// "CELL: STATE", plus the reason unless the program status beside it already
// shows that message, so one fault is not printed twice.
void formatCellState(QLabel* cell, const QLabel* program)
{
    if (!cell)
        return;
    const QString state = cell->property("cellState").toString();
    const QString reason = cell->property("cellReason").toString();
    const bool shownBeside = !reason.isEmpty() && program && program->text().contains(reason);
    cell->setText(reason.isEmpty() || shownBeside ? state : QStringLiteral("%1 — %2").arg(state, reason));
    cell->setToolTip(reason.isEmpty() ? QString() : QStringLiteral("%1 — %2").arg(state, reason));
    cell->setProperty("hintText", state);
    cell->updateGeometry();
}
}

RobotWindow::RobotWindow(QWidget *parent, QString projectName) :
    QMainWindow(parent),
    ui(new Ui::RobotWindow),
    ProjectName(projectName),
    m_variableManager(&VariableManager::instance()),
    m_batchUpdateTimer(new QTimer(this))
{
    ui->setupUi(this);
    // Shared controls are styled globally by UiTheme. Clear the legacy
    // Designer presentation rules as well as the window-level stylesheet.
    // Preserve only domain canvases; jogging uses its own shared-theme rules.
    const QList<QWidget*> preservedVisualRoots = {
        ui->wConveyorCanvas,
        ui->ImageFrame,
        ui->lbImageForDrawing,
        ui->lbDrawingArea,
    };
    UiTheme::prepareForm(this, preservedVisualRoots);
    // Only XYZ continuous jogging is implemented. The old rotary placeholders
    // all carried Shift+W and conflicted with the actual Y+ step shortcut.
    for (QToolButton* unused : {ui->pbContinuous4Plus, ui->pbContinuous4Sub,
                               ui->pbContinuous5Plus, ui->pbContinuous5Sub,
                               ui->pbContinuous6Plus, ui->pbContinuous6Sub}) {
        unused->setShortcut(QKeySequence());
        unused->hide();
    }
    ui->twModule->tabBar()->setUsesScrollButtons(true);
    setupResponsiveShell();
    updateModuleTabLabels();
    setWindowTitle(tr("Delta X Software - Version %1 (%2)")
                       .arg(QString::fromLatin1(DeltaXVersion::Application),
                            QString::fromLatin1(DeltaXVersion::Revision)));

    m_deviceCommandBroker = new DeviceCommandBroker(this);
    m_cellSupervisor = new CellSupervisor(this);

    logProjectActivity("Load project: " + ProjectName);
    
    // Initialize batch update timer
    m_batchUpdateTimer->setSingleShot(true);
    m_batchUpdateTimer->setInterval(50); // 50ms batching window
    connect(m_batchUpdateTimer, &QTimer::timeout, this, &RobotWindow::processBatchUpdates);
    
    InitVariables();
    loadDeviceInventory();
    InitOtherThreadObjects();
    InitEvents();

    {
        const QSignalBlocker block(ui->cbSelectedDetecting);
        const auto profile = VariableManager::instance().getVarScoped(
            ProjectName, QStringLiteral("Camera.DetectorProfile")).toString();
        const int index = ui->cbSelectedDetecting->findText(profile);
        if (profile.startsWith(QStringLiteral("detect")) && index >= 0)
            ui->cbSelectedDetecting->setCurrentIndex(index);
    }
    LoadSettings();
    InitDefaultValue();

    // Initialize interpolated multi-point mapping after all other objects are ready.
    if (m_pointToolController) {
        m_pointToolController->initializeUI(ui->tPointTool);
    }
    setupProgressiveDisclosure();
    RobotPanelLayout::setup(*ui);
    m_deviceRobotRecovery = new QPushButton(tr("Recover robot"), ui->frame_12);
    m_deviceRobotRecovery->setObjectName("deviceRobotRecovery");
    UiTheme::setControlRole(m_deviceRobotRecovery, QStringLiteral("primary"));
    ui->frame_12->layout()->addWidget(m_deviceRobotRecovery);
    connect(m_deviceRobotRecovery, &QPushButton::clicked, this, [this] {
        confirmRobotRecovery(m_deviceRobotRecovery->property("robot").toString());
    });
    updateRobotRecoveryControls();
    setupDeviceInventory();
    Load3DComponents();
    setupProgramStart();
    const auto startupRobot = m_variableManager->getVarScoped(ProjectName, "Devices.View.StartupRobot").toString();
    if (startupRobot.startsWith("robot") && m_inventoryIds.contains(startupRobot))
        selectInventoryDevice(startupRobot);
    auto* mouseHost = findChild<QWidget*>(QStringLiteral("mouseControlHost"));
    m_mouseJog = new MouseJogPanel(m_deviceCommandBroker, mouseHost);
    mouseHost->layout()->addWidget(m_mouseJog);
    // Taught point lists (Geometry → Points) are drawn on the mouse map and are snap targets.
    m_mouseJog->setPointSource([this] {
        const auto values = m_variableManager->readGroupScoped(ProjectName, QStringLiteral("Geometry.Points"));
        QStringList lists;
        for (auto it = values.cbegin(); it != values.cend(); ++it)
            if (it.key().endsWith(QStringLiteral(".Count"))) lists.append(it.key().chopped(6));
        lists.sort(Qt::CaseInsensitive);
        QVector<MousePoint> points;
        for (const auto& list : lists) {
            const int count = qBound(0, values.value(list + QStringLiteral(".Count")).toInt(), 1000);
            for (int i = 0; i < count; ++i) {
                const QString key = list + '.' + QString::number(i) + '.';
                bool okX = false, okY = false, okZ = false;
                const double x = values.value(key + 'X').toDouble(&okX);
                const double y = values.value(key + 'Y').toDouble(&okY);
                const double z = values.value(key + 'Z').toDouble(&okZ);
                if (okX && okY && okZ && std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
                    points.append({QStringLiteral("%1 %2").arg(list).arg(i + 1), QVector3D(float(x), float(y), float(z))});
            }
        }
        return points;
    });
    updateHomeAvailability();
    connect(ui->twModule, &QTabWidget::currentChanged, m_mouseJog, &MouseJogPanel::stop);
    const QList<QWidget*> primaryActions = {
        ui->pbExecuteGcodes, ui->pbSaveGcode, ui->pbRunExternalScript,
        ui->pbSaveTrackingManager, ui->pbConnectRobot,
        ui->pbConveyorConnect, ui->pbConnectEncoder, ui->pbSlidingConnect
    };
    for (QWidget* action : primaryActions)
        UiTheme::setControlRole(action, QStringLiteral("primary"));

    const QList<QWidget*> startActions = {
        ui->pbStartScheduledEncoder,
        ui->pbStartCustomConveyor1, ui->pbStartCustomConveyor2,
        ui->pbStartCustomConveyor3
    };
    for (QWidget* action : startActions)
        UiTheme::setControlRole(action, QStringLiteral("success"));

    const QList<QWidget*> stopOrDestructiveActions = {
        ui->pbStopConveyor, ui->pbStopCustomConveyor1,
        ui->pbStopCustomConveyor2, ui->pbStopCustomConveyor3,
        ui->tbDeleteGcodeFile, ui->pbClearAllObjects,
        ui->pbClearDetectObjects, ui->pbClearCalibrationPoints
    };
    for (QWidget* action : stopOrDestructiveActions)
        UiTheme::setControlRole(action, QStringLiteral("danger"));

    UiTheme::setControlRole(ui->tbDisableRobot, QStringLiteral("warning"));
    UiTheme::setControlRole(ui->pbResetEncoder, QStringLiteral("warning"));
    UiTheme::polishWidgetTree(this);
    QTimer::singleShot(0, this, [this]() {
        updateResponsiveLayout();
        applyWorkspaceSplit();
    });
}

RobotWindow::~RobotWindow()
{
    qDebug() << "RobotWindow::~RobotWindow" << ProjectName;
    if (m_yoloPanel) m_yoloPanel->shutdown();
    delete m_mouseJog;
    m_mouseJog = nullptr;
    if (m_remoteControl) m_remoteControl->cancelJog();

    // Stop the capture producer before the frame coordinator. StartedCapture
    // uses a blocking hand-off so a frame cannot overtake its encoder snapshot;
    // shutting the manager down first could otherwise strand the camera thread.
    CameraTimer.stop();
    disconnect(CameraInstance, &Camera::StartedCapture,
               TrackingManagerInstance, &TrackingManager::SaveCapturePosition);
    CameraThread->quit();
    CameraThread->wait();
    delete CameraThread;

    DeviceManagerInstance->thread()->quit();
    DeviceManagerInstance->thread()->wait();

    for (int i = 0; i < TrackingManagerInstance->Trackings.count(); i++)
    {
        TrackingManagerInstance->Trackings[i]->thread()->quit();
        TrackingManagerInstance->Trackings[i]->thread()->wait();
    }

    TrackingManagerInstance->thread()->quit();
    TrackingManagerInstance->thread()->wait();

    ConnectionManager->thread()->quit();
    ConnectionManager->thread()->wait();

    ImageProcessingInstance->thread()->quit();
    ImageProcessingInstance->thread()->wait();

    for (int i = 0; i < GcodeScripts.count(); i++)
    {
        GcodeScripts.at(i)->thread()->quit();
        GcodeScripts.at(i)->thread()->wait();
    }

    if (process && process->state() != QProcess::NotRunning) {
        QProcess* child = process;
        disconnect(child, nullptr, this, nullptr);
        child->terminate();
        if (!child->waitForFinished(2000)) {
            child->kill();
            child->waitForFinished(1000);
        }
    }

    // Clean up Point Tool Controller
    delete m_pointToolController;

    if (m_pluginManager) {
        QSettings settings;
        m_pluginManager->saveSettings(settings, ProjectName);
        logProjectActivity(QStringLiteral("Plugin System: unloading %1 plugins")
                        .arg(m_pluginManager->loadedPluginIds().size()));
        m_pluginManager->shutdown();
    }
    
    // Reset plugin pointers
    industrialCameraPlugin = nullptr;

    delete ui;
}

void RobotWindow::InitVariables()
{
    //--------- Register ----------
    qRegisterMetaType< QList<QStringList>>("QList<QStringList>");
    qRegisterMetaType< QVector<ObjectInfo> >("QVector<ObjectInfo>");
    qRegisterMetaType< cv::Mat >("cv::Mat");
    qRegisterMetaType< cv::Size >("cv::Size");
    qRegisterMetaType< Object >("Object");
    qRegisterMetaType< QVector<Object>* >("QVector<Object>*");
    qRegisterMetaType< QVector<Object> >("QVector<Object>&");
    qRegisterMetaType< QVector<Object>* >("QVector<Object>");
    qRegisterMetaType< QVector<QSharedPointer<Object>> >("QVector<QSharedPointer<Object>>");
    qRegisterMetaType< QList<QPolygonF> >("QList<QPolygonF>");
    qRegisterMetaType< QVector<ObjectInfo> >("QVector<ObjectInfo>");
    qRegisterMetaType< QList<int> >("QList<int>");

    //---------- Connection -----------
    InitSocketConnection();

    //--------- Init Dialog -------------
    CloseDialog = new SmartDialog(this);
    CloseDialog->SetType(CloseDialog->CLOSE_DIALOG);

    // ---- Init UI ----

    VarViewModel.setHorizontalHeaderLabels(QStringList() << "Name" << "Value");
    ui->tvCurrentVariable->setModel(&VarViewModel);

    connect(ui->cbVariableDisplayOption, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), [=](int index){
        if (index == 1)
        {
            ui->tvCurrentVariable->setModel(&SoftwareManager::GetInstance()->SoftwarePointer->VariableTreeModel);
        }
        else
        {
            ui->tvCurrentVariable->setModel(&VarViewModel);
        }
    });

    ObjectModel = new ObjectInfoModel(this);
    ui->tvObjectTable->setModel(ObjectModel);
    
    // Initialize context menu for object table
    initObjectTableContextMenu();

    performanceTimer.start();


    //---- Init pointer --------
    initInputValueLabels();
    connect(ui->pbAddPositionVariable, &QPushButton::clicked,
            this, &RobotWindow::openPositionVariableDialog);

#ifdef Q_OS_WIN
    #ifdef JOY_STICK
        //------Joystick-----
        joystick = QJoysticks::getInstance();
        joystick->setVirtualJoystickRange(ui->leJoystickRange->text().toDouble());
        joystick->setVirtualJoystickAxisSensibility(ui->leJoystickSensibility->text().toDouble());
//        qDebug() << "joystick device: " << joystick->deviceNames();
        ui->cbJoystickDevice->addItems(joystick->deviceNames());
    #endif
#endif

    // ------- Log and Debug -----
    Debugs.push_back(ui->teDebug);
    QFont debugFont = ui->teDebug->document()->defaultFont();
    if (debugFont.pointSize() <= 0)
        debugFont.setPointSize(11);
    debugFont.setPointSize(14); // ensure debug console is readable
    ui->teDebug->document()->setDefaultFont(debugFont);
    ui->teDebug->setFont(debugFont);

    //-------- 2Drawing Module ------------

    DeltaDrawingExporter = new DrawingExporter(this);
    DeltaDrawingExporter->SetDrawingParameterPointer(ui->lbImageForDrawing, ui->lbImageWidth, ui->lbImageHeight, ui->leHeightScale, ui->leWidthScale, ui->leSpace, ui->leDrawingThreshold, ui->hsDrawingThreshold, ui->cbReverseDrawing, ui->cbDrawMethod, ui->cbConversionTool);
    DeltaDrawingExporter->SetDrawingAreaWidget(ui->lbDrawingArea);
    DeltaDrawingExporter->SetGcodeEditor(ui->pteGcodeArea);
    DeltaDrawingExporter->SetEffector(ui->cbDrawingEffector);
    DeltaDrawingExporter->SetGcodeExportParameterPointer(ui->leSafeZHeight, ui->leTravelSpeed, ui->leDrawingSpeed, ui->leDrawingAcceleration);
    DeltaDrawingExporter->SetDrawingPointInPlane(ui->leADrawingPoint, ui->leBDrawingPoint, ui->leCDrawingPoint);
    DeltaDrawingExporter->SetupPanel(ui->tDrawing);
    connect(DeltaDrawingExporter, &DrawingExporter::parametersChanged, this, [this] {
        VariableManager::instance().updateVarScoped(ProjectName, "Drawing.Parameters",
                                                    DeltaDrawingExporter->parameters());
    });

    // --------- UI Update -------

    InitUIController();

    //--------------Timer-------------

    UIEvent = new QTimer(this);
    connect(UIEvent, SIGNAL(timeout()), this, SLOT(ProcessUIEvent()));
    UIEvent->start(500);

    ShortcutKeyTimer = new QTimer(this);
    connect(ShortcutKeyTimer, SIGNAL(timeout()), this, SLOT(ProcessShortcutKey()));
    ShortcutKeyTimer->start(100);

    //------------ Loading Popup ------------
    lbLoadingPopup = new QLabel();
    mvLoadingPopup = new QMovie(":/icon/deltax-loading.gif");

    lbLoadingPopup->setMovie(mvLoadingPopup);
    lbLoadingPopup->setMinimumHeight(120);
    lbLoadingPopup->setMinimumWidth(200);
    lbLoadingPopup->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    lbLoadingPopup->setObjectName(QStringLiteral("loadingPopup"));
    CameraOpenTimeoutTimer.setSingleShot(true);
    connect(&CameraOpenTimeoutTimer, &QTimer::timeout, this, &RobotWindow::HandleCameraOpenTimeout);

    //---------- Object Detector Init -------------

//    TrackingObjectTable = new ObjectVariableTable(this);


//    ui->gbCameraCalibration->setChecked(false);
//    ui->gbCameraObject->setChecked(false);
//    ui->gbCameraVariable->setChecked(false);

    // Initialize Point Tool Controller
    m_pointToolController = new PointToolController(this);
}

void RobotWindow::InitOtherThreadObjects()
{
    //------ Device Managers ----------
    DeviceManagerInstance = new DeviceManager(ProjectName);

    QThread* thread = new QThread(this);
    DeviceManagerInstance->moveToThread(thread);
    connect(thread, &QThread::finished, DeviceManagerInstance, &QObject::deleteLater);
    thread->start();

    connect(DeviceManagerInstance, SIGNAL(GotDeviceInfo(QString)), this, SLOT(GetDeviceInfo(QString)));
    connect(DeviceManagerInstance, &DeviceManager::ConveyorScanFinished, this,
            [this](const QString& device, const QString& error) {
        m_scanningConveyors.remove(device);
        m_openingInventoryDevices.remove(device);
        if (device == ui->cbSelectedConveyor->currentText())
            updateConveyorConnectionButton();
        if (!error.isEmpty()) {
            statusBar()->showMessage(error, 7000);
            recordDeviceError(device, error);
        }
    });
    for (const auto& id : std::as_const(m_removedSerialDevices))
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetDeviceExcluded", Qt::QueuedConnection,
                                  Q_ARG(QString, id), Q_ARG(bool, true));
    connect(this, &RobotWindow::ChangeDeviceState, this,
            [this](const QString& id, bool open, const QString& address, int baudrate) {
        if (open && m_removedSerialDevices.contains(id)) {
            statusBar()->showMessage(tr("Restore this device in Devices before connecting it."), 5000);
            return;
        }
        if (open && id.startsWith("conveyor") &&
            address.trimmed().compare("auto", Qt::CaseInsensitive) == 0) {
            startConveyorSerialScan(id);
            return;
        }
        if (open)
            m_openingInventoryDevices.insert(id);
        if (id.startsWith("conveyor") && id == ui->cbSelectedConveyor->currentText())
            updateConveyorConnectionButton();
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetDeviceState", Qt::QueuedConnection,
                                  Q_ARG(QString, id), Q_ARG(bool, open),
                                  Q_ARG(QString, address), Q_ARG(int, baudrate));
    });
    connect(DeviceManagerInstance, SIGNAL(Log(QString,QString,int)), this, SLOT(UpdateTermite(QString,QString,int)));
    connect(DeviceManagerInstance, SIGNAL(DeviceResponded(QString,QString)), this, SLOT(GetDeviceResponse(QString,QString)));

    for (int i = 0; i < 3; i++)
    {
        RobotPara robotPara;
        RobotParameters.append(robotPara);
    }

    //------------ Devices --------

        //-------- Camera --------
    CameraInstance = new Camera();
    CameraInstance->ProjectName = ProjectName;
    CameraThread = new QThread(this);
    CameraInstance->moveToThread(CameraThread);
    connect(CameraThread, &QThread::finished, CameraInstance, &QObject::deleteLater);
    connect(CameraInstance, &Camera::StopCameraRequest, this, &RobotWindow::StopCapture);

    CameraThread->start();

    if(ui->cbSourceForImageProvider->findText("Phone Camera")<0)
        ui->cbSourceForImageProvider->addItem("Phone Camera");
    connect(CameraInstance->phoneServer,&PhoneCameraServer::pairedChanged,this,[this](bool paired){
        if(!paired && isCameraLoaded && cameraBackend(m_liveVisionCamera)=="Phone Camera")
            StopCapture();
    });
    connect(CameraInstance->phoneServer,&PhoneCameraServer::frameReady,this,[this](const QImage& image,quint64,int){
        if(!isCameraLoaded || detectorInput()!=m_liveVisionCamera ||
           cameraBackend(m_liveVisionCamera)!="Phone Camera") return;
        QHash<QString,QVariant> dimensions;
        dimensions.insert(QStringLiteral("Camera.Width"),image.width());
        dimensions.insert(QStringLiteral("Camera.Height"),image.height());
        VariableManager::instance().updateBatchScoped(ProjectName,dimensions,VariableManager::Persistence::Runtime);
    });

    InitControlPlane();

    connect(CameraInstance, &Camera::connectedResult, this, &RobotWindow::UpdateCameraConnectedState);
    connect(CameraInstance, &Camera::connectedResult, this, [this](bool, int) {
        updateCameraInfoDisplay();
    });

    connect(&CameraTimer, &QTimer::timeout, this, &RobotWindow::detectorCaptureTick);
//    SelectImageProviderOption(0);


    //------- New image processing thread --------
    InitObjectDetectingModule();

        //-------- Robot ---------
    connect(ui->pbConnectRobot, SIGNAL(clicked(bool)), this, SLOT(ConnectRobot()));
    connect(ui->cbSelectedRobot, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedRobot(int)));
    connect(ui->tbDisableRobot, SIGNAL(clicked(bool)), this, SLOT(SetRobotState(bool)));
    connect(ui->tbRequestPosition, SIGNAL(clicked(bool)), this, SLOT(RequestPosition()));
    connect(ui->cbRobotDOF, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeRobotDOF(int)));
    connect(ui->cbRobotModel, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeRobotModel(int)));

        //-------- Conveyor --------
    connect(ui->cbSelectedConveyor, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedConveyor(int)));
    connect(ui->pbConveyorConnect, SIGNAL(clicked(bool)), this, SLOT(ConnectConveyor()));
    connect(ui->cbAutoScanConveyor, &QCheckBox::toggled, this, [this](bool automatic) {
        const QString conveyor = ui->cbSelectedConveyor->currentText();
        if (!conveyor.startsWith("conveyor"))
            return;
        auto& variables = VariableManager::instance();
        variables.updateVarScoped(ProjectName, conveyor + ".AutoScan", automatic);
        variables.scheduleSave();
    });
    connect(ui->cbConveyorMode, &QComboBox::currentIndexChanged, this, [this] { updateConveyorControls(); });
    connect(ui->pbSetConveyorMode, &QPushButton::clicked, [=](bool checked)
    {
        SetConveyorMode(ui->cbConveyorMode->currentIndex());
    });

    connect(ui->leConveyorXPosition, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));
    connect(ui->pbMoveConveyorByDistance, SIGNAL(clicked(bool)), this, SLOT(SetConveyorPosition()));
    connect(ui->leConveyorXAbsolutePosition, SIGNAL(returnPressed()), this, SLOT(SetConveyorAbsolutePosition()));
    connect(ui->pbMoveConveyorPosition, SIGNAL(clicked(bool)), this, SLOT(SetConveyorAbsolutePosition()));
    connect(ui->leConveyorXSpeed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));
    connect(ui->pbSetConveyorSpeed, SIGNAL(clicked(bool)), this, SLOT(SetConveyorSpeed()));
    connect(ui->pbStopConveyor, SIGNAL(clicked(bool)), this, SLOT(StopConveyor()));
    connect(ui->pbResetConveyorOrigin, &QPushButton::clicked, this, [this] {
        const QString conveyor = ui->cbSelectedConveyor->currentText();
        if (!m_deviceCommandBroker->resetConveyorPositionOrigin("manual/conveyor-origin", conveyor))
            return;
        ui->leConveyorXAbsolutePosition->clear();
        auto& variables = VariableManager::instance();
        variables.updateVarScoped(ProjectName, conveyor + ".ConveyorAbsolutePosition", QStringLiteral(""));
        variables.scheduleSave();
    });
    connect(ui->cbConveyorType, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeConveyorType(int)));
    ChangeConveyorType(0);
    connect(ui->pbForwardConveyor, &QPushButton::pressed, this, &RobotWindow::ForwardConveyor);
    connect(ui->pbForwardConveyor, &QPushButton::released, this, &RobotWindow::StopConveyor);
    connect(ui->pbBackwardConveyor, &QPushButton::pressed, this, &RobotWindow::BackwardConveyor);
    connect(ui->pbBackwardConveyor, &QPushButton::released, this, &RobotWindow::StopConveyor);
    const auto setMotorPin = [this](int level) {
        emit Send(DeviceManager::CONVEYOR,
                  QStringLiteral("M314 P%1 V%2").arg(ui->cbConveyorMotorPin->currentIndex()).arg(level));
    };
    connect(ui->pbConveyorPinLow, &QPushButton::clicked, this, [setMotorPin] { setMotorPin(0); });
    connect(ui->pbConveyorPinHigh, &QPushButton::clicked, this, [setMotorPin] { setMotorPin(1); });

    connect(ui->leSubConveyor1Speed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));
    connect(ui->leSubConveyor2Speed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));
    connect(ui->leSubConveyor3Speed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));

    connect(ui->leSubConveyor1Position, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));
    connect(ui->leSubConveyor2Position, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));
    connect(ui->leSubConveyor3Position, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));

    connect(ui->cbSubConveyor1Mode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMovingMode(int)));
    connect(ui->cbSubConveyor2Mode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMovingMode(int)));
    connect(ui->cbSubConveyor3Mode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMovingMode(int)));

    connect(ui->pbStartCustomConveyor1, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor1Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor2, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor2Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor3, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor3Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));

    connect(ui->pbStopCustomConveyor1, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor1Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor2, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor2Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor3, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor3Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));



        //-------- Encoder --------
    connect(ui->pbConnectEncoder, SIGNAL(clicked(bool)), this, SLOT(ConnectEncoder()));
    connect(ui->cbSelectedEncoder, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int id) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, DeviceManager::ENCODER), Q_ARG(int, id));
        loadEncoderSettings();
    });

    connect(ui->pbReadEncoder, SIGNAL(clicked(bool)), this, SLOT(ReadEncoder()));
    connect(ui->pbSetEncoderInterval, SIGNAL(clicked(bool)), this, SLOT(SetEncoderAutoRead()));
    connect(ui->pbResetEncoder, SIGNAL(clicked(bool)), this, SLOT(ResetEncoderPosition()));
    connect(ui->pbSetEncoderVelocity, SIGNAL(clicked(bool)), this, SLOT(SetEncoderVelocity()));
    if (QPushButton* calibrateEncoderButton = findChild<QPushButton*>(QStringLiteral("pbCalibrateEncoder"))) {
        connect(calibrateEncoderButton, &QPushButton::clicked, this, &RobotWindow::CalibrateEncoder);
    }

    connect(ui->cbEncoderType, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeEncoderType(int)));
    connect(ui->cbLinkToConveyorX, SIGNAL(stateChanged(int)), this, SLOT(ChangeConveyorLinkToEncoder(int)));
    connect(ui->cbConveyorLinkToEncoder, &QComboBox::currentTextChanged, this, [this](const QString& conveyor) {
        const QString encoder = ui->cbSelectedEncoder->currentText();
        if (!encoder.startsWith("encoder"))
            return;
        VariableManager::instance().updateVarScoped(ProjectName, encoder + ".ConveyorSource", conveyor);
        VariableManager::instance().scheduleSave();
        applyEncoderRoute(encoder);
        updateEncoderChannelControl();
    });
    connect(ui->sbConveyorEncoderChannel, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int channel) {
        const QString encoder = ui->cbSelectedEncoder->currentText();
        if (!encoder.startsWith("encoder"))
            return;
        VariableManager::instance().updateVarScoped(ProjectName, encoder + ".ConveyorChannel", channel);
        VariableManager::instance().scheduleSave();
        applyEncoderRoute(encoder);
    });

    connect(ui->pbStartScheduledEncoder, SIGNAL(clicked(bool)), this, SLOT(StartScheduledEncoder()));

    //-------- Slider --------

    connect(ui->pbSlidingConnect, SIGNAL(clicked(bool)), this, SLOT(ConnectSliding()));
    connect(ui->cbSelectedSlider, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int id) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, DeviceManager::SLIDER), Q_ARG(int, id));
    });
    connect(ui->pbSlidingHome, SIGNAL(clicked(bool)), this, SLOT(GoHomeSliding()));
    connect(ui->pbSlidingDisable, SIGNAL(clicked(bool)), this, SLOT(DisableSliding()));
    connect(ui->leSlidingSpeed, SIGNAL(returnPressed()), this, SLOT(SetSlidingSpeed()));
    connect(ui->leSlidingPosition, SIGNAL(returnPressed()), this, SLOT(SetSlidingPosition()));

        //-------- MCU --------
    connect(ui->pbExternalControllerConnect, SIGNAL(clicked(bool)), this, SLOT(ConnectExternalMCU()));
    connect(ui->cbSelectedDevice, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int id) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, DeviceManager::DEVICE), Q_ARG(int, id));
    });
    connect(ui->leTransmitToMCU, SIGNAL(returnPressed()), this, SLOT(TransmitTextToExternalMCU()));

    //----- Tracking -----
    InitTrackingThread();
    connect(ui->cbSelectedTracking, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedTracking(int)));
    connect(ui->cbTrackingEncoderSource, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedTrackingEncoder(int)));
    connect(ui->cbReverseEncoderValue, &QCheckBox::clicked, this, [this](bool reverse) {
        const int id = ui->cbSelectedTracking->currentIndex();
        if (auto* tracking = TrackingManagerInstance->Trackings.value(id)) {
            VariableManager::instance().updateVarScoped(ProjectName,
                QStringLiteral("tracking%1.ReverseEncoder").arg(id), reverse);
            QMetaObject::invokeMethod(tracking, [tracking, reverse] {
                tracking->SetEncoderReverse(reverse);
            }, Qt::QueuedConnection);
        }
    });
    
    // Setup visualizations AFTER TrackingManager is initialized
    setupConveyorVisualization();

    //----- Gcode Programing----------

    InitGcodeEditorModule();

    //----- Plugin ------
    LoadPlugin();
}

void RobotWindow::InitControlPlane()
{
    if (!m_deviceCommandBroker || !m_cellSupervisor || !DeviceManagerInstance)
        return;

    connect(m_deviceCommandBroker, &DeviceCommandBroker::DispatchCommand,
            this, [this](const QString& deviceId, const QString& command) {
        if (PluginExtensionRegistry::instance().hasDevice(deviceId))
            return;
        if (command.compare("M84", Qt::CaseInsensitive) == 0 &&
            deviceId == selectedDeviceName(DeviceManager::ROBOT)) {
            const QSignalBlocker blocker(ui->tbDisableRobot);
            ui->tbDisableRobot->setChecked(false);
        }
        QMetaObject::invokeMethod(
            DeviceManagerInstance, "SendGcode", Qt::QueuedConnection,
            Q_ARG(QString, deviceId), Q_ARG(QString, command));
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandDispatched,
            this, [this](quint64 requestId, const QString&, const QString& deviceId,
                         const QString& command, DeviceCommandBroker::Origin) {
        PluginExtensionRegistry& registry = PluginExtensionRegistry::instance();
        if (!registry.hasDevice(deviceId))
            return;
        QString error;
        if (!registry.dispatchDeviceCommand(deviceId, command, requestId, &error)) {
            m_deviceCommandBroker->HandleDeviceResponse(
                deviceId, QStringLiteral("error: plugin device rejected command: %1")
                              .arg(error));
        }
    });
    connect(DeviceManagerInstance, &DeviceManager::DeviceResponded,
            m_deviceCommandBroker, &DeviceCommandBroker::HandleDeviceResponse,
            Qt::QueuedConnection);
    connect(DeviceManagerInstance, &DeviceManager::DeviceNotAvailable,
            m_deviceCommandBroker, &DeviceCommandBroker::HandleDeviceUnavailable,
            Qt::QueuedConnection);
    const auto refreshConveyor = [this](const QString& device) {
        if (device == ui->cbSelectedConveyor->currentText())
            updateConveyorControls();
    };
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ConveyorModeChanged, this, [this](const QString& device) {
        if (device != ui->cbSelectedConveyor->currentText())
            return;
        const int mode = m_deviceCommandBroker->conveyorMode(device);
        if (mode >= 0 && ConveyorProtocol::hasModeQuery(conveyorProfile(device))) {
            const QSignalBlocker blocker(ui->cbConveyorMode);
            ui->cbConveyorMode->setCurrentIndex(ConveyorProtocol::Outputs - mode);
        }
        updateConveyorControls();
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::QueueDepthChanged, this, refreshConveyor);
    connect(m_deviceCommandBroker, &DeviceCommandBroker::RobotVacuumConfirmed, this,
            [this](const QString& device, bool on) {
        m_confirmedVacuum.insert(device, on);
        updateVacuumControls();
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::QueueDepthChanged, this,
            [this](const QString& device) {
        if (device == selectedDeviceName(DeviceManager::ROBOT))
            updateVacuumControls();
    });

    connect(this, &RobotWindow::Send, this,
            [this](int deviceType, const QString& command) {
        if (!m_deviceCommandBroker)
            return;
        const QString device = selectedDeviceName(deviceType);
        m_deviceCommandBroker->Submit(QStringLiteral("manual/ui"), device, command,
                                      DeviceCommandBroker::Origin::Manual, true,
                                      manualCommandTimeoutMs(device, command));
    });

    connect(m_cellSupervisor, &CellSupervisor::StateChanged, this,
            [this](CellSupervisor::State state, const QString& stateName,
                   const QString& reason) {
        if (m_deviceCommandBroker)
            m_deviceCommandBroker->SetCellState(stateName);
        if (state != CellSupervisor::State::Ready && m_remoteControl)
            m_remoteControl->cancelJog();
        updateCellStateUi(state, stateName, reason);
        updateHomeAvailability();
        updateConveyorControls();

        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("Cell.State"), stateName);
        values.insert(QStringLiteral("Cell.FaultReason"),
                      state == CellSupervisor::State::Faulted ? reason : QString());
        values.insert(QStringLiteral("Cell.UpdatedAt"),
                      QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, this,
            [this](const QStringList& owners) {
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("Cell.ActiveWorkers"), owners);
        values.insert(QStringLiteral("Cell.ActiveWorkerCount"), owners.size());
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        updateRobotRecoveryControls();
    });
    connect(m_cellSupervisor, &CellSupervisor::ControlledStopRequested,
            this, &RobotWindow::performControlledCellStop);

    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandRejected, this,
            [this](const QString& owner, const QString& device,
                   const QString& command, const QString& reason) {
        const QString message = tr("Command rejected [%1 → %2]: %3 (%4)")
                                    .arg(owner, device, command, reason);
        recordDeviceError(device, message);
        if (owner.startsWith("manual/") && (device.startsWith("conveyor") || device.startsWith("robot")))
            statusBar()->showMessage(reason, 6000);
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("Cell.LastRejectedCommand"), command);
        values.insert(QStringLiteral("Cell.LastRejectedDevice"), device);
        values.insert(QStringLiteral("Cell.LastRejectedOwner"), owner);
        values.insert(QStringLiteral("Cell.LastRejectedReason"), reason);
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        if (owner.startsWith(QStringLiteral("plugin/"))) {
            PluginExtensionRegistry::instance().publishEvent(
                QStringLiteral("host"), QStringLiteral("devices.rejected"),
                {{QStringLiteral("owner"), owner},
                 {QStringLiteral("deviceId"), device},
                 {QStringLiteral("command"), command},
                 {QStringLiteral("reason"), reason}});
        }
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, this,
            [this](const QString& owner, const QString& device,
               const QString& response, quint64 requestId) {
        if (owner == "recovery/robot" && device == m_reconnectingRobot &&
            requestId == m_recoveryPositionRequest) {
            finishRobotRecovery(DeviceReplies::position(response) ? QString() : response);
            return;
        }
        if (owner == "manual/vacuum" && response.trimmed().compare("Ok", Qt::CaseInsensitive) != 0)
            statusBar()->showMessage(tr("Vacuum not confirmed (%1): %2").arg(device, response), 8000);
        if (owner == "manual/conveyor-origin" && device == ui->cbSelectedConveyor->currentText()) {
            const bool reset = response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0;
            QString message = tr("Position reset interrupted. %1").arg(response);
            if (reset)
                message = tr("Position reset to 0 mm. Enter a new target.");
            else if (response == "error: command broker timeout")
                message = tr("No position reset reply. Reconnect the conveyor and retry.");
            statusBar()->showMessage(message, 8000);
        }
        if (!owner.startsWith(QStringLiteral("plugin/")))
            return;
        PluginExtensionRegistry::instance().publishEvent(
            QStringLiteral("host"), QStringLiteral("devices.response"),
            {{QStringLiteral("owner"), owner},
             {QStringLiteral("deviceId"), device},
             {QStringLiteral("response"), response},
             {QStringLiteral("requestId"), QVariant::fromValue(requestId)}});
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandTimedOut, this,
            [this](quint64, const QString& owner, const QString& device,
                   const QString& command) {
        const QString fault = tr("Command broker timeout [%1 → %2]: %3")
                                  .arg(owner, device, command);
        recordDeviceError(device, fault);
        if (owner.startsWith(QStringLiteral("plugin/"))) {
            PluginExtensionRegistry::instance().publishEvent(
                QStringLiteral("host"), QStringLiteral("devices.timeout"),
                {{QStringLiteral("owner"), owner},
                 {QStringLiteral("deviceId"), device},
                 {QStringLiteral("command"), command}});
        }
        if (owner == "manual/conveyor-mode")
            statusBar()->showMessage(tr("No conveyor mode reply. Check the selected type and reconnect."), 8000);
        else if (owner != "manual/conveyor-origin" && m_cellSupervisor &&
                 !DeviceReplies::isRobotInfoQuery(device, command)) {
            QMetaObject::invokeMethod(m_cellSupervisor,
                                      [this, fault]() {
                if (m_cellSupervisor)
                    m_cellSupervisor->ReportFault(fault);
            }, Qt::QueuedConnection);
        }
    });

    for (int index = 0; index < 3; ++index) {
        m_deviceCommandBroker->RegisterDevice(QString("robot%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("conveyor%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("slider%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("encoder%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("device%1").arg(index));
    }

    m_deviceCommandBroker->SetCellState(m_cellSupervisor->stateName());
    updateCellStateUi(m_cellSupervisor->state(), m_cellSupervisor->stateName(), QString());
    updateHomeAvailability();
    QHash<QString, QVariant> initialState;
    initialState.insert(QStringLiteral("Cell.State"), m_cellSupervisor->stateName());
    initialState.insert(QStringLiteral("Cell.ActiveWorkerCount"), 0);
    initialState.insert(QStringLiteral("Cell.FaultReason"), QString());
    VariableManager::instance().updateBatchScoped(
        ProjectName, initialState, VariableManager::Persistence::Runtime);
}

QString RobotWindow::selectedDeviceName(int deviceType) const
{
    QString prefix;
    QComboBox* combo = nullptr;
    switch (deviceType) {
    case DeviceManager::ROBOT:
        prefix = QStringLiteral("robot");
        combo = ui->cbSelectedRobot;
        break;
    case DeviceManager::CONVEYOR:
        prefix = QStringLiteral("conveyor");
        combo = ui->cbSelectedConveyor;
        break;
    case DeviceManager::ENCODER:
        prefix = QStringLiteral("encoder");
        combo = ui->cbSelectedEncoder;
        break;
    case DeviceManager::SLIDER:
        prefix = QStringLiteral("slider");
        combo = ui->cbSelectedSlider;
        break;
    case DeviceManager::DEVICE:
        prefix = QStringLiteral("device");
        combo = ui->cbSelectedDevice;
        break;
    default:
        return QString();
    }

    const QString selected = combo ? combo->currentText().trimmed().toLower() : QString();
    const QRegularExpression exact(QStringLiteral("^%1\\d+$")
                                       .arg(QRegularExpression::escape(prefix)),
                                   QRegularExpression::CaseInsensitiveOption);
    if (exact.match(selected).hasMatch())
        return selected;
    const int index = combo ? qMax(0, combo->currentIndex()) : 0;
    return prefix + QString::number(index);
}

void RobotWindow::updateHomeAvailability()
{
    if (!ui || !ui->pbHome)
        return;

    updateVacuumControls();
    refreshHomographyEditor();
    const bool cellReady = m_cellSupervisor &&
        m_cellSupervisor->state() == CellSupervisor::State::Ready;
    const auto robot = selectedDeviceName(DeviceManager::ROBOT);
    const bool recoveryRequired = m_reconnectingRobot == robot ||
        (m_deviceCommandBroker && m_deviceCommandBroker->needsReconnect(robot));
    const bool resyncing = m_deviceCommandBroker && m_deviceCommandBroker->isResyncing(robot);
    if (m_mouseJog)
        m_mouseJog->setRobotModel(ui->cbRobotModel->currentText());
    if (m_mouseJog)
        m_mouseJog->setRobot(robot, m_selectedRobotConnected && cellReady && !recoveryRequired,
                            !m_selectedRobotConnected ? tr("Connect the robot") :
                            resyncing ? tr("Checking the robot connection…") :
                            recoveryRequired ? tr("Recover the robot connection") : tr("Cell must be Ready"));
    ui->pbHome->setEnabled(m_selectedRobotConnected && cellReady && !recoveryRequired);

    if (resyncing) {
        ui->pbHome->setToolTip(tr("Checking the robot connection…"));
    } else if (recoveryRequired) {
        ui->pbHome->setToolTip(tr("Recover the robot connection before homing"));
    } else if (!m_selectedRobotConnected) {
        ui->pbHome->setToolTip(tr("Connect the selected robot before homing"));
    } else if (!cellReady) {
        ui->pbHome->setToolTip(tr("Homing is unavailable while the cell is %1")
                                   .arg(m_cellSupervisor->stateName()));
    } else {
        ui->pbHome->setToolTip(tr("Home the selected robot"));
    }

    const bool deltaX2 = ui->cbRobotModel->currentText() == "Delta X 2";
    ui->tbDisableRobot->setCheckable(!deltaX2);
    const QString motorAction = deltaX2 ? tr("Release motors") : tr("Motor hold");
    ui->tbDisableRobot->setText(motorAction);
    ui->tbDisableRobot->setAccessibleName(motorAction);
    ui->tbDisableRobot->setToolTip(deltaX2
        ? tr("Release motors. Use Home to enable them again.")
        : tr("Toggle motor holding state (M85 / M84)."));
}

bool RobotWindow::submitManualDeviceCommand(const QString& commandLine,
                                            const QString& owner)
{
    if (!m_deviceCommandBroker)
        return false;

    const QString line = commandLine.trimmed();
    const int separator = line.indexOf(QRegularExpression(QStringLiteral("\\s")));
    if (separator <= 0) {
        logProjectActivity(tr("Manual command rejected: use '<device><index> <G-code>', "
                       "for example 'conveyor0 M310 100'."));
        return false;
    }

    const QString device = line.left(separator).trimmed().toLower();
    static const QRegularExpression devicePattern(
        QStringLiteral("^(robot|device|conveyor|slider|encoder)\\d+$"),
        QRegularExpression::CaseInsensitiveOption);
    const QString command = line.mid(separator).trimmed();
    if (!devicePattern.match(device).hasMatch() || command.isEmpty()) {
        logProjectActivity(tr("Manual command rejected: invalid device-qualified command '%1'.")
                        .arg(commandLine));
        return false;
    }

    m_deviceCommandBroker->RegisterDevice(device);
    return m_deviceCommandBroker->Submit(owner, device, command,
                                         DeviceCommandBroker::Origin::Manual,
                                         true,
                                         manualCommandTimeoutMs(device, command)) != 0;
}

void RobotWindow::performControlledCellStop(const QString& reason)
{
    logProjectActivity(tr("Controlled cell stop: %1").arg(reason));
    CameraTimer.stop();
    if (m_deviceCommandBroker)
        m_deviceCommandBroker->RequestControlledStop(reason);

    for (GcodeScript* script : std::as_const(GcodeScripts)) {
        if (script && script->IsRunning())
            QMetaObject::invokeMethod(script, "Stop", Qt::QueuedConnection);
    }
}

void RobotWindow::updateCellStateUi(CellSupervisor::State state,
                                    const QString& stateName,
                                    const QString& reason)
{
    if (cellStateLabel) {
        QString statusRole;
        if (state == CellSupervisor::State::Ready)
            statusRole = QStringLiteral("success");
        else if (state == CellSupervisor::State::AutoRunning)
            statusRole = QStringLiteral("info");
        else if (state == CellSupervisor::State::Paused ||
                 state == CellSupervisor::State::Recovering)
            statusRole = QStringLiteral("warning");
        else if (state == CellSupervisor::State::Faulted)
            statusRole = QStringLiteral("danger");
        UiTheme::setStatusRole(cellStateLabel, statusRole);
        cellStateLabel->setProperty("cellState", tr("CELL: %1").arg(stateName.toUpper()));
        cellStateLabel->setProperty("cellReason", reason);
        formatCellState(cellStateLabel, gscriptStatusLabel);
    }
    updateRobotRecoveryControls();
}

void RobotWindow::InitSocketConnection()
{
    // ---------- Server ---------

    // T�m ip local c?a m�y
    QSettings networkSettings;
    const bool allowLanControl = networkSettings.value(
        QStringLiteral("Network/AllowLanControl"), false).toBool();
    QString localIP = allowLanControl
        ? networkSettings.value(QStringLiteral("Network/ListenAddress"),
                                SocketConnectionManager::printLocalIpAddresses()).toString()
        : QStringLiteral("127.0.0.1");
    const QString prefix = QStringLiteral("Network/Projects/%1/").arg(ProjectName);
    if (allowLanControl)
        localIP = networkSettings.value(prefix + "ListenAddress", localIP).toString();
    // The listener tries the requested port and up to nine subsequent ports.
    const int port = qBound(1, networkSettings.value(prefix + "FirstPort", 8844).toInt(), 65526);
    ConnectionManager = new SocketConnectionManager(localIP, port, nullptr, 5000,
                                                      QStringLiteral("127.0.0.1"));
    if (ConnectionManager->IsServerOpen()) {
        const auto* server = ConnectionManager->Server;
        const auto addr = server->serverAddress();
        m_serverEndpoint = (addr.protocol() == QAbstractSocket::IPv6Protocol
            ? QStringLiteral("[%1]:%2") : QStringLiteral("%1:%2"))
            .arg(addr.toString()).arg(server->serverPort());
    }
    ConnectionManager->ProjectName = ProjectName;
    ConnectionManager->setIndexFileName(QStringLiteral("Jogging.html"));
    const auto readStep = [this](const QString& device) {
        return RobotParameters.value(getIDfromName(device)).Step;
    };
    const auto displayStep = [this](const QString& device, float value) {
        if (selectedDeviceName(DeviceManager::ROBOT) == device)
            RobotJogControls::displayStep(*ui, value);
    };
    m_remoteControl = new RemoteControlApi(m_deviceCommandBroker, {
        [this, readStep] {
            QJsonArray devices;
            for (const auto& device : m_inventoryIds) {
                QJsonObject info{{"id", device}, {"connected", m_onlineDevices.contains(device)}};
                if (device.startsWith("robot")) {
                    info.insert("step", readStep(device));
                    const auto& variables = VariableManager::instance();
                    const int rotary = qBound(0, variables.getVarScoped(ProjectName, device + ".DOF", 0).toInt(), 3);
                    info.insert("rotaryAxes", QStringLiteral("WUV").left(rotary));
                }
                devices.append(info);
            }
            return devices;
        },
        readStep,
        [this, displayStep](const QString& device, float step) {
            const int index = getIDfromName(device);
            if (index < 0) return;
            while (RobotParameters.size() <= index) RobotParameters.append(RobotPara{});
            RobotParameters[index].Step = step;
            displayStep(device, step);
        },
        [readStep, displayStep](const QString& device, float) { displayStep(device, readStep(device)); },
        [this](const QString& device) { return m_localJogDevice != device; }
    }, this);
    connect(ConnectionManager, &SocketConnectionManager::controlRequest,
            m_remoteControl, &RemoteControlApi::handleWebRequest);
    connect(m_remoteControl, &RemoteControlApi::webReply,
            ConnectionManager, &SocketConnectionManager::completeControlRequest, Qt::QueuedConnection);
    connect(ConnectionManager, &SocketConnectionManager::controlSessionEnded,
            m_remoteControl, &RemoteControlApi::endSession);
    connect(ConnectionManager, &SocketConnectionManager::phoneControlChanged, this,
            [this](bool active, const QJsonArray& devices) {
        m_phoneControlActive = active;
        m_phoneDevices = devices;
        emit phoneControlStateChanged();
    });

    QThread* thread = new QThread(this);

    ConnectionManager->moveToThread(thread);

    connect(ConnectionManager->thread(), &QThread::finished, ConnectionManager, &QObject::deleteLater);

    thread->start();

    connect(ConnectionManager, &SocketConnectionManager::eventReceived, this, &RobotWindow::ActiveWidgetByName);
    connect(ConnectionManager, &SocketConnectionManager::remoteControlRejected,
            this, [this](const QString& operation, const QString& reason) {
        logProjectActivity(tr("Remote control rejected [%1]: %2").arg(operation, reason));
    });

    connect(this, &RobotWindow::projectSettingsRequested, this, [this, prefix, localIP, port](const QString& projectLabel) {
        QSettings settings;
        ProjectSettingsDialog::Context ctx;
        ProjectSettingsDialog::Values before;
        auto& vars = *m_variableManager;
        ctx.project = projectLabel;
        ctx.endpoint = m_serverEndpoint;
        ctx.lan = settings.value("Network/AllowLanControl", false).toBool();
        ctx.addresses.append({tr("This computer (127.0.0.1)"), "127.0.0.1"});
        before.address = QStringLiteral("127.0.0.1");
        if (ctx.lan) {
            for (const auto& [name, ip] : webControlNetworks())
                ctx.addresses.append({QString("%1 (%2)").arg(name, ip.toString()), ip.toString()});
            before.address = settings.value(prefix + "ListenAddress", localIP).toString();
            if (std::none_of(ctx.addresses.cbegin(), ctx.addresses.cend(),
                [&](const auto& entry) { return entry.second == before.address; }))
                ctx.addresses.append({before.address, before.address});
        }
        before.port = settings.value(prefix + "FirstPort", port).toInt();
        before.startupRobot = vars.getVarScoped(ProjectName, "Devices.View.StartupRobot").toString();
        before.compact = vars.getVarScoped(ProjectName, "Devices.View.Compact", false).toBool();
        before.showIds = vars.getVarScoped(ProjectName, "Devices.View.ShowIds", false).toBool();
        for (int i = 0; i < m_devicePills->count(); ++i) {
            const QString id = m_devicePills->tabData(i).toString();
            if (id != QStringLiteral("industrialSetup"))
                ctx.devices.append({m_devicePills->tabToolTip(i).section('\n', 0, 0), id});
        }
        for (const auto& id : std::as_const(m_inventoryIds))
            if (id.startsWith("robot"))
                ctx.robots.append({tr("Robot %1").arg(getIDfromName(id) + 1), id});
        if (!before.startupRobot.isEmpty() && !m_inventoryIds.contains(before.startupRobot))
            ctx.robots.append({tr("%1 (unavailable)").arg(before.startupRobot), before.startupRobot});
        const auto targetEditable = [this] {
            return m_programTarget && m_programTarget->isEnabled() && m_pendingGScriptStarts.isEmpty() &&
                std::none_of(GcodeScripts.cbegin(), GcodeScripts.cend(),
                             [](GcodeScript* worker) { return worker && worker->IsRunning(); });
        };
        ctx.editableTarget = targetEditable();
        for (int i = 0; m_programTarget && i < m_programTarget->count(); ++i)
            ctx.targets.append({m_programTarget->itemText(i), m_programTarget->itemData(i).toString()});
        if (m_programTarget) before.defaultRobot = m_programTarget->currentData().toString();
        const auto* scales = ui->cbGScriptEditorZoom;
        for (int i = 0; i < scales->count(); ++i) ctx.zooms << scales->itemText(i);
        before.zoom = scales->currentText();
        auto* files = ui->tGcodeEditor->findChild<QToolButton*>("programFilesToggle");
        before.filesVisible = files && files->isChecked();
        ProjectSettingsDialog dialog(ctx, before, this);
        const auto openRequestedDevice = [&] {
            const auto id = dialog.requestedDevice();
            if (id.isEmpty()) return;
            if (m_devicePills->indexOfDevice(id) >= 0) {
                setDeviceDockVisible(true, true);
                selectInventoryDevice(id);
                if (id.startsWith("robot")) {
                    auto* tabs = ui->tRobot->findChild<QTabWidget*>("robotControlTabs");
                    if (tabs) tabs->setCurrentWidget(tabs->findChild<QWidget*>("robotSetupPage"));
                }
                return;
            }
        };
        if (dialog.exec() != QDialog::Accepted) {
            openRequestedDevice();
            return;
        }
        const auto after = dialog.values();
        if (before.defaultRobot != after.defaultRobot && (!targetEditable() || !m_inventoryIds.contains(after.defaultRobot))) {
            QMessageBox::information(this, tr("Project Settings"), tr("The program or device list changed. No settings were saved."));
            return;
        }
        QHash<QString, QVariant> changes;
        if (before.defaultRobot != after.defaultRobot) changes.insert("Program.DefaultRobot", after.defaultRobot);
        if (before.startupRobot != after.startupRobot) changes.insert("Devices.View.StartupRobot", after.startupRobot);
        if (before.compact != after.compact) changes.insert("Devices.View.Compact", after.compact);
        if (before.showIds != after.showIds) changes.insert("Devices.View.ShowIds", after.showIds);
        if (!changes.isEmpty()) {
            vars.updateBatchScoped(ProjectName, changes);
            vars.scheduleSave();
            refreshDeviceInventory();
        }
        if (before.zoom != after.zoom) ui->cbGScriptEditorZoom->setCurrentText(after.zoom);
        if (files && before.filesVisible != after.filesVisible) files->setChecked(after.filesVisible);
        if (before.port != after.port) settings.setValue(prefix + "FirstPort", after.port);
        if (ctx.lan && before.address != after.address) settings.setValue(prefix + "ListenAddress", after.address);
        openRequestedDevice();
    });

    connect(this, &RobotWindow::webControlRequested, this, [this]
    {
        auto* manager = ConnectionManager;
        const auto networks = webControlNetworks();
        QDialog dialog(this);
        dialog.setObjectName("webControlPairDialog");
        dialog.setWindowTitle(tr("Phone control"));
        auto* layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(16, 16, 16, 14);
        layout->setSpacing(14);
        layout->setSizeConstraint(QLayout::SetFixedSize);

        auto* phone = new QFrame(&dialog);
        phone->setObjectName("webPhonePanel");
        auto* phoneLayout = new QVBoxLayout(phone);
        phoneLayout->setContentsMargins(16, 14, 16, 14);
        phoneLayout->setSpacing(10);
        layout->addWidget(phone);
        auto* heading = new QLabel(tr("Pair a phone"), phone);
        heading->setObjectName("webPhoneHeading");
        phoneLayout->addWidget(heading);
        auto* hint = new QLabel(tr("Connect both devices to the same Wi-Fi."), phone);
        hint->setProperty("textRole", "hint");
        hint->setWordWrap(true);
        phoneLayout->addWidget(hint);

        auto* network = new QComboBox(phone);
        network->setObjectName("webControlNetwork");
        network->setAccessibleName(tr("Network adapter"));
        network->setToolTip(tr("Choose the private network shared with your device."));
        for (const auto& [name, address] : networks)
            network->addItem(tr("%1 · %2").arg(name, address.toString()), address.toString());
        const auto previous = QSettings().value(QStringLiteral("Network/WebControlAddress")).toString();
        if (const int index = network->findData(previous); index >= 0)
            network->setCurrentIndex(index);
        network->setVisible(network->count() > 1);
        phoneLayout->addWidget(network);

        auto* qr = new QLabel(phone);
        qr->setObjectName("webControlQr");
        qr->setAccessibleName(tr("Web Control pairing QR"));
        qr->setAlignment(Qt::AlignCenter);
        qr->hide();
        phoneLayout->addWidget(qr, 0, Qt::AlignHCenter);
        auto* state = new QLabel(phone);
        state->setObjectName("webControlPairState");
        state->setWordWrap(true);
        phoneLayout->addWidget(state);

        auto* actions = new QHBoxLayout;
        auto* pair = new QPushButton(tr("Pair phone"), phone);
        auto* copy = new QPushButton(tr("Copy link"), phone);
        pair->setObjectName("webControlPairPhone");
        pair->setAutoDefault(false);
        copy->setObjectName("webControlCopy");
        copy->setAutoDefault(false);
        pair->setEnabled(!networks.isEmpty());
        copy->setEnabled(false);
        copy->hide();
        actions->addWidget(pair);
        actions->addWidget(copy);
        actions->addStretch();
        auto* turnOff = new QPushButton(tr("Turn off access"), phone);
        turnOff->setObjectName("webControlTurnOff");
        turnOff->setAccessibleName(tr("Turn off phone access"));
        turnOff->setToolTip(tr("Close phone access for this project and disconnect every paired device."));
        turnOff->setAutoDefault(false);
        turnOff->hide();
        actions->addWidget(turnOff);
        phoneLayout->addLayout(actions);

        // Paired devices, each with its own Disconnect.
        auto* devices = new QWidget(phone);
        devices->setObjectName("webControlDevices");
        auto* devicesLayout = new QVBoxLayout(devices);
        devicesLayout->setContentsMargins(0, 6, 0, 0);
        devicesLayout->setSpacing(6);
        auto* devicesTitle = new QLabel(tr("Paired devices"), devices);
        devicesTitle->setObjectName("webControlDevicesTitle");
        devicesLayout->addWidget(devicesTitle);
        auto* deviceRows = new QVBoxLayout;
        deviceRows->setSpacing(6);
        devicesLayout->addLayout(deviceRows);
        devices->hide();
        phoneLayout->addWidget(devices);

        auto* footer = new QHBoxLayout;
        auto* open = new QPushButton(tr("Open on this computer"), &dialog);
        open->setObjectName("webControlOpenDesktop");
        open->setFlat(true);
        open->setAutoDefault(false);
        open->setCursor(Qt::PointingHandCursor);
        open->setToolTip(tr("Open Web Control in a browser on this computer. Phone access is not needed."));
        open->setEnabled(!manager->controlUrl().isEmpty());
        auto* close = new QPushButton(tr("Done"), &dialog);
        close->setAutoDefault(false);
        footer->addWidget(open);
        footer->addStretch();
        footer->addWidget(close);
        layout->addLayout(footer);
        UiTheme::prepareForm(&dialog);
        UiTheme::setControlRole(pair, QStringLiteral("primary"));
        // prepareForm makes frame layouts impose their minimum size, which
        // would shrink the panel to its narrowest content. A fixed width keeps
        // the hint on one line and the dialog width steady when the QR or the
        // device list appears.
        phoneLayout->setSizeConstraint(QLayout::SetDefaultConstraint);
        phone->setFixedWidth(416);

        const auto refreshDevices = [&] {
            while (auto* item = deviceRows->takeAt(0)) {
                delete item->widget();
                delete item;
            }
            turnOff->setVisible(m_phoneControlActive);
            devices->setVisible(m_phoneControlActive);
            if (!m_phoneControlActive)
                return;
            if (m_phoneDevices.isEmpty()) {
                auto* none = new QLabel(tr("No device is paired yet."), devices);
                none->setObjectName("webControlDeviceDetail");
                deviceRows->addWidget(none);
            }
            for (const auto& value : std::as_const(m_phoneDevices)) {
                const auto device = value.toObject();
                auto* row = new QWidget(devices);
                row->setObjectName("webControlDevice");
                auto* rowLayout = new QHBoxLayout(row);
                rowLayout->setContentsMargins(0, 0, 0, 0);
                auto* text = new QVBoxLayout;
                text->setSpacing(0);
                auto* name = new QLabel(device.value("name").toString(), row);
                name->setObjectName("webControlDeviceName");
                const auto paired = QDateTime::fromString(device.value("paired").toString(), Qt::ISODate);
                auto* detail = new QLabel(tr("%1 · paired at %2")
                                              .arg(device.value("address").toString(),
                                                   QLocale().toString(paired.time(), QLocale::ShortFormat)), row);
                detail->setObjectName("webControlDeviceDetail");
                text->addWidget(name);
                text->addWidget(detail);
                rowLayout->addLayout(text, 1);
                auto* disconnect = new QPushButton(tr("Disconnect"), row);
                disconnect->setObjectName("webControlDisconnect");
                disconnect->setAutoDefault(false);
                disconnect->setAccessibleName(tr("Disconnect %1").arg(name->text()));
                rowLayout->addWidget(disconnect);
                const auto id = device.value("id").toString();
                connect(disconnect, &QPushButton::clicked, &dialog, [manager, id, disconnect] {
                    disconnect->setEnabled(false);
                    QMetaObject::invokeMethod(manager, [manager, id] { manager->endPhoneSession(id); },
                                              Qt::QueuedConnection);
                });
                deviceRows->addWidget(row);
            }
            UiTheme::polishWidgetTree(devices);
        };

        QUrl pairUrl;
        QTimer expiry;
        expiry.setSingleShot(true);
        const auto clear = [&](const QString& text) {
            expiry.stop();
            pairUrl.clear();
            qr->clear();
            qr->hide();
            copy->setEnabled(false);
            copy->hide();
            copy->setText(tr("Copy link"));
            pair->setText(tr("Pair phone"));
            hint->setText(tr("Connect both devices to the same Wi-Fi."));
            state->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            state->setVisible(!text.isEmpty());
            state->setText(text);
        };
        const auto generate = [&] {
            clear(QString());
            if (network->count() == 0) {
                state->setText(tr("Connect this computer and your device to the same private network."));
                return;
            }
            const QHostAddress address(network->currentData().toString());
            QSettings().setValue(QStringLiteral("Network/WebControlAddress"), address.toString());
            QMetaObject::invokeMethod(manager, [&] {
                if (!manager->enablePhoneControl(address).isEmpty())
                    pairUrl = manager->issueControlPairingLink(true);
            }, Qt::BlockingQueuedConnection);
            if (pairUrl.isEmpty()) {
                state->show();
                state->setText(tr("Network access could not start. Try another adapter."));
                return;
            }
            pair->setText(tr("New QR"));
            copy->show();
            copy->setEnabled(true);
            expiry.start(SocketConnectionManager::ControlPairingLifetimeMs);
            hint->setText(tr("Scan with your phone camera to open Web Control."));
            state->show();
            state->setText(tr("Valid for 2 minutes · One device"));
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && \
    (CV_VERSION_MINOR > 5 || (CV_VERSION_MINOR == 5 && CV_VERSION_REVISION >= 5)))
            try {
                cv::Mat matrix;
                cv::QRCodeEncoder::create()->encode(pairUrl.toString(QUrl::FullyEncoded).toStdString(), matrix);
                if (!matrix.empty()) {
                    const QImage data(matrix.data, matrix.cols, matrix.rows, int(matrix.step), QImage::Format_Grayscale8);
                    QImage framed(matrix.cols + 8, matrix.rows + 8, QImage::Format_RGB32);
                    framed.fill(Qt::white);
                    QPainter painter(&framed);
                    painter.drawImage(4, 4, data);
                    painter.end();
                    const int pixels = framed.width() * qMax(1, 250 / framed.width());
                    qr->setPixmap(QPixmap::fromImage(framed).scaled(pixels, pixels, Qt::KeepAspectRatio,
                                                                   Qt::FastTransformation));
                    state->setAlignment(Qt::AlignCenter);
                    qr->show();
                    return;
                }
            } catch (const cv::Exception&) {
                // The pairing link still works on builds without a QR encoder.
            }
#endif
            state->setText(tr("QR is unavailable. Use Copy link instead."));
        };
        connect(pair, &QPushButton::clicked, &dialog, generate);
        connect(copy, &QPushButton::clicked, &dialog, [&] {
            if (pairUrl.isEmpty()) return;
            QApplication::clipboard()->setText(pairUrl.toString(QUrl::FullyEncoded));
            copy->setText(tr("Link copied"));
        });
        connect(open, &QPushButton::clicked, &dialog, [&] {
            QUrl desktopUrl;
            QMetaObject::invokeMethod(manager, [&] {
                desktopUrl = manager->issueControlPairingLink();
            }, Qt::BlockingQueuedConnection);
            if (!desktopUrl.isEmpty()) QDesktopServices::openUrl(desktopUrl);
        });
        connect(turnOff, &QPushButton::clicked, &dialog, [&] {
            QMetaObject::invokeMethod(manager, [manager] { manager->disablePhoneControl(); },
                                      Qt::BlockingQueuedConnection);
            clear(tr("Phone access is off."));
        });
        connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
        connect(&expiry, &QTimer::timeout, &dialog, [&] { clear(tr("QR expired. Select Pair phone for a new code.")); });
        connect(manager, &SocketConnectionManager::controlPairingRedeemed, &dialog, [&](bool phone) {
            if (phone) clear(tr("Device paired."));
        });
        connect(this, &RobotWindow::phoneControlStateChanged, &dialog, refreshDevices);
        refreshDevices();
        if (networks.isEmpty())
            clear(tr("No private network available for pairing."));
        else if (m_phoneControlActive)
            clear(tr("Phone access is on."));
        else
            state->hide();
        close->setFocus();
        dialog.exec();
    });
}

void RobotWindow::InitObjectDetectingModule()
{
    // ---------- Image Processing Thread ---------

    ImageProcessingInstance = new ImageProcessing();
    ImageProcessingInstance->ProjectName = ProjectName;

    // --------- Init Task Node --------

    ImageProcessingInstance->CreateTaskNode("GetImageNode", TaskNode::GET_IMAGE_NODE);
    ImageProcessingInstance->CreateTaskNode("ResizeImageNode", TaskNode::RESIZE_IMAGE_NODE, "GetImageNode");
    ImageProcessingInstance->CreateTaskNode("GetPerspectiveNode", TaskNode::GET_PERSPECTIVE_NODE);
    ImageProcessingInstance->CreateTaskNode("WarpImageNode", TaskNode::WARP_IMAGE_NODE, "ResizeImageNode|GetPerspectiveNode");
    ImageProcessingInstance->CreateTaskNode("CropImageNode", TaskNode::CROP_IMAGE_NODE, "WarpImageNode");

    ImageProcessingInstance->CreateTaskNode("MappingMatrixNode", TaskNode::MAPPING_MATRIX_NODE);
    ImageProcessingInstance->CreateTaskNode("ColorFilterNode", TaskNode::COLOR_FILTER_NODE, "CropImageNode");
    ImageProcessingInstance->CreateTaskNode("GetObjectsNode", TaskNode::GET_OBJECTS_NODE, "ColorFilterNode");
    ImageProcessingInstance->CreateTaskNode("FindCirclesNode", TaskNode::FIND_CIRCLES_NODE, "ColorFilterNode");
    ImageProcessingInstance->CreateTaskNode("VisibleObjectsNode", TaskNode::VISIBLE_OBJECTS_NODE, "GetObjectsNode|FindCirclesNode|MappingMatrixNode");

    ImageProcessingInstance->CreateTaskNode("DisplayImageNode", TaskNode::DISPLAY_IMAGE_NODE, "CropImageNode");

    // Initialize pipeline controller after nodes are ready
    m_imagePipelineController = new ImagePipelineController(ImageProcessingInstance, this);
    connect(m_imagePipelineController, &ImagePipelineController::mappingMatrixUpdated,
            this, &RobotWindow::onMappingMatrixUpdated);
    connect(m_imagePipelineController, &ImagePipelineController::mappingValidityChanged,
            this, [this](bool valid, const QString& reason) {
        QString detectingKey = ui->cbSelectedDetecting->currentText();
        if (detectingKey.isEmpty())
            detectingKey = QStringLiteral("tracking0");
        if (!valid) {
            clearHomographyImage();
            m_mappingMatrices.remove(detectingKey);
            if (m_restoringCameraMapping)
                return;
            stopDetectorTracking();
            invalidateSceneVision();
            VariableManager::instance().updateVarScoped(
                ProjectName, detectingKey + QStringLiteral(".Calibration.Mapping.IsValid"), false);
            statusBar()->showMessage(reason, 7000);
            logProjectActivity(QStringLiteral("Camera mapping invalidated: ") + reason);
        }
        refreshDetectorControls();
    });
    connect(m_imagePipelineController, &ImagePipelineController::previewFailed,
            this, [this](const QString& reason) {
        if (ui->cbDetectingAlgorithm->currentText() == "YOLO" &&
            reason == QStringLiteral("External Vision detector is not connected"))
            return;
        m_detectorFault = reason;
        refreshDetectorControls();
    });
    connect(CameraInstance, &Camera::CaptureFailed, this,
            [this](int tracking, quint64 request, const QString& reason) {
        if (request == 0 && (tracking < 0 || tracking == m_runningDetectorTrackingId) &&
            m_detectorFault != reason) {
            m_detectorFault = reason;
            refreshDetectorControls();
        }
    });
    m_imagePipelineController->configureWarpCrop(false, false);
    CameraCalibration::Profile intrinsicProfile;
    if (CameraCalibration::loadFromVariables(ProjectName, QStringLiteral("Camera.Intrinsic"),
                                             intrinsicProfile)) {
        m_imagePipelineController->setIntrinsicCalibration(intrinsicProfile);
    }
    if (m_imagePipelineController) {
        connect(CameraInstance,&Camera::FrameCaptured,this,[this](VisionFrame frame) {
            const bool canceled = frame.periodicGeneration &&
                                  frame.periodicGeneration != CameraInstance->periodicGeneration();
            const bool wrongTarget = frame.feedsTracking() && frame.requestId == 0 &&
                (!m_detectorTracking || frame.trackingId != m_runningDetectorTrackingId);
            if (canceled || wrongTarget) {
                if (frame.feedsTracking())
                    QMetaObject::invokeMethod(TrackingManagerInstance,
                        [manager = TrackingManagerInstance, frame] {
                            manager->RejectVisionFrame(frame.trackingId, frame.frameId, frame.requestId,
                                                       QStringLiteral("Periodic detector capture canceled"));
                        }, Qt::QueuedConnection);
                return;
            }
            if (m_detectorCamera && frame.inputEpoch==m_cameraInputEpoch && frame.isValid()) {
                const QSize old(m_calibrationFrame.cols,m_calibrationFrame.rows);
                m_calibrationFrame=frame.image;
                m_cachedVisionFrameAge.start();
                const QSize current(frame.image.cols,frame.image.rows);
                const auto key=sceneVisionKey();
                if (old!=current && !key.isEmpty()) {
                    auto& vars=VariableManager::instance();
                    const auto saved=vars.getVarScoped(ProjectName,key+".RawSize").toList();
                    if (saved.size()==2 && current!=QSize(saved[0].toInt(),saved[1].toInt()))
                        m_imagePipelineController->invalidateMapping(
                            tr("Camera capture size changed. Recalibrate the detector input."));
                    const auto id=detectorInput();
                    QHash<QString,QVariant> state{{"Camera.Width",current.width()},
                                                   {"Camera.Height",current.height()}};
                    if (id.startsWith("camera")) {
                        state.insert(id+".Capture.ActualWidth",current.width());
                        state.insert(id+".Capture.ActualHeight",current.height());
                    }
                    vars.updateBatchScoped(ProjectName,state,VariableManager::Persistence::Runtime);
                    if (m_cameraDeviceId==id) refreshCameraDevices();
                }
            }
            m_imagePipelineController->inputFrame(std::move(frame));
        });
        connect(m_imagePipelineController, &ImagePipelineController::externalFrameReady,
                ConnectionManager, &SocketConnectionManager::sendVisionFrame);
        connect(m_imagePipelineController, &ImagePipelineController::externalFrameFinished,
                ConnectionManager, &SocketConnectionManager::retireVisionFrame);
        connect(CameraInstance, &Camera::CaptureFailed, m_imagePipelineController,
                [pipeline = m_imagePipelineController](int target, quint64 request, const QString& reason) {
            if (target == VisionFrame::DetectionRequest) pipeline->failDetectionRequest(request, reason);
        });
    } else {
        connect(CameraInstance, SIGNAL(GotImage(cv::Mat)), ImageProcessingInstance->GetNode("GetImageNode"), SLOT(Input(cv::Mat)));
    }
    connect(CameraInstance, &Camera::VideoFinished, this, [this](quint64 epoch) {
        if (epoch != m_cameraInputEpoch || m_detectorBackend != "Video")
            return;
        StartContinuousCapture(false);
        m_detectorFault = tr("End of video");
        refreshDetectorControls();
    });
//    connect(CameraInstance, SIGNAL(GotImage(cv::Mat)), ImageProcessingInstance, SLOT(GotImage(cv::Mat)));
//    connect(this, SIGNAL(GotResizePara(cv::Size)), ImageProcessingInstance, SLOT(GotResizeValue(cv::Size)));
//    connect(ImageProcessingInstance->GetNode("GetPerspectiveNode"), SIGNAL(HadOutput(cv::Mat)), ImageProcessingInstance, SLOT(GotPerspectiveMatrix(cv::Mat)));



    // ---------- Blob Filter Window---------
    ParameterPanel = new FilterWindow(this, ProjectName);

    // ---------- Main UI -------

    connect(ui->pbLoadCamera, SIGNAL(clicked(bool)), this, SLOT(LoadWebcam()));
    connect(ui->pbLoadTestImage, SIGNAL(clicked(bool)), this, SLOT(LoadImages()));
    if (QPushButton* intrinsicButton = findChild<QPushButton*>(QStringLiteral("pbIntrinsicCalibration"))) {
        connect(intrinsicButton, &QPushButton::clicked,
                this, &RobotWindow::CalibrateCameraIntrinsics);
    }
    connect(ui->cbDetectingAlgorithm, SIGNAL(currentIndexChanged(int)), this, SLOT(SelectObjectDetectingAlgorithm(int)));

    connect(ui->cbSendingImageMethod, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), [=](int index){
        ConnectionManager->imageSendingMethod = index;
    });

    InitExternalVisionUI();

    ui->gvImageViewer->ProjectName = ProjectName;

    connect(ui->pbGetSizeTool, &QPushButton::toggled,  [=](bool checked)
    {
        if (checked == true)
        {
            if (ui->pbMappingPointTool->isChecked()) {
                const QSignalBlocker block(ui->pbGetSizeTool);
                ui->gvImageViewer->SelectNoTool();
                ui->pbGetSizeTool->setChecked(true);
            }

            ui->gvImageViewer->SelectRectTool();

            ui->pbCapture->clicked();
        }
        else
        {
            ui->gvImageViewer->SelectNoTool();
        }
    });
    connect(ui->pbCalibrateImageMapping, &QPushButton::clicked, this, &RobotWindow::openDetectorXYCalibration);
    connect(ui->pbCropTool, &QPushButton::clicked, [=](bool checked)
    {
        EditImage(ui->pbWarpTool->isChecked(), ui->pbCropTool->isChecked());

    });

    ui->pbWarpTool->setText(tr("Perspective…"));
    ui->pbWarpTool->setToolTip(tr("Straighten an image with four corners or a chessboard"));
    connect(ui->pbWarpTool, &QPushButton::clicked, this, &RobotWindow::openPerspectiveTool);

    ui->pbFilterTool->setToolTip(tr("Box one object to sample its color and size."));
    ui->pbGetSizeTool->setToolTip(tr("Measure pixels manually. For local detection, use Filter to sample color and size together."));
    connect(ui->pbFilterTool, &QPushButton::clicked, this, &RobotWindow::OpenColorFilterWindow);

    connect(ui->pbClearDetectObjects, &QPushButton::clicked, this, &RobotWindow::ClearDetectObjects);

    connect(ui->gvImageViewer, &ImageViewer::selectedNoTool, this, &RobotWindow::UnselectToolButtons);

    connect(ui->gvImageViewer, &ImageViewer::changedRect, this, &RobotWindow::GetObjectSizeFromImage);

    auto applyThresholdsToCurrentTracking = [=]()
    {
        if (!TrackingManagerInstance)
            return;
        int index = ui->cbSelectedTracking->currentIndex();
        if (index < 0 || index >= TrackingManagerInstance->Trackings.count())
            return;
        QMetaObject::invokeMethod(
            TrackingManagerInstance->Trackings.at(index),
            "SetAssociationThresholds", Qt::QueuedConnection,
            Q_ARG(float, ui->leIoUThreshold->text().toFloat()),
            Q_ARG(float, ui->leDistanceThreshold->text().toFloat()));
    };

    connect(ui->leIoUThreshold, &QLineEdit::returnPressed, this, [=](){ applyThresholdsToCurrentTracking(); });
    connect(ui->leDistanceThreshold, &QLineEdit::returnPressed, this, [=](){ applyThresholdsToCurrentTracking(); });

    connect(ui->pbZoomInCameraView, &QPushButton::clicked, this,
            [this] { ui->gvImageViewer->ZoomIn(1.25); });
    connect(ui->pbZoomOutCameraView, &QPushButton::clicked, this,
            [this] { ui->gvImageViewer->ZoomOut(1.25); });

    const auto applyTrackingBounds = [this]() {
        const int index = detectorTrackingTarget();
        if (!TrackingManagerInstance || index < 0 || index >= TrackingManagerInstance->Trackings.size())
            return;
        QMetaObject::invokeMethod(
            TrackingManagerInstance->Trackings.at(index),
            "SetTrackingBounds", Qt::QueuedConnection,
            Q_ARG(float, ui->leLimitMinX->text().toFloat()),
            Q_ARG(float, ui->leLimitMaxX->text().toFloat()),
            Q_ARG(float, ui->leLimitMinY->text().toFloat()),
            Q_ARG(float, ui->leLimitMaxY->text().toFloat()));
    };
    connect(ui->leLimitMinX, &QLineEdit::returnPressed, this, applyTrackingBounds);
    connect(ui->leLimitMaxX, &QLineEdit::returnPressed, this, applyTrackingBounds);
    connect(ui->leLimitMinY, &QLineEdit::returnPressed, this, applyTrackingBounds);
    connect(ui->leLimitMaxY, &QLineEdit::returnPressed, this, applyTrackingBounds);


    // ---------- Image Provider -------

    connect(ui->pbCapture, &QPushButton::clicked, CameraInstance, &Camera::GeneralCapture);
    connect(ui->leCaptureInterval, &QLineEdit::returnPressed, this, [this]() {
        bool valid = false;
        const int interval = ui->leCaptureInterval->text().trimmed().toInt(&valid);
        if (!valid || interval < 10 || interval > 10000)
        {
            logProjectActivity("Capture interval must be between 10 and 10000 ms");
            statusBar()->showMessage(tr("Enter a capture interval from 10 to 10000 ms."), 5000);
            ui->leCaptureInterval->selectAll();
            return;
        }

        ui->leCaptureInterval->setText(QString::number(interval));
        const QString prefix = ProjectName + "." +
                               ui->cbSelectedDetecting->currentText() + ".";
        UpdateVariable(prefix + "WebcamInterval", interval);

        if (CameraTimer.isActive())
            CameraTimer.setInterval(interval);

        const double requestedFps = 1000.0 / interval;
        if (detectorInput().startsWith(QStringLiteral("camera"))) {
            auto& vars = VariableManager::instance();
            vars.updateVarScoped(ProjectName, detectorInput() + ".Capture.Fps", requestedFps);
            vars.scheduleSave();
        }
        const QString state = CameraTimer.isActive()
                                  ? tr("applied now")
                                  : tr("saved for the next acquisition");
        const QString message = tr("Capture interval: %1 ms (~%2 FPS), %3.")
                                    .arg(interval)
                                    .arg(requestedFps, 0, 'f', 1)
                                    .arg(state);
        logProjectActivity(message);
        statusBar()->showMessage(message, 5000);
    });

    connect(ui->pbSaveImage, &QPushButton::clicked, [=](bool checked)
    {
        ui->fCapturingImages->setVisible(true);
        ui->lwImageList->setVisible(true);

        QString absolutePath = checkAndCreateDir(ui->leImageFolder->text());

        if (!m_calibrationFrame.empty())
            saveImageWithUniqueName(m_calibrationFrame, absolutePath);
    });

    connect(ui->tbOpenSaveFolder, &QPushButton::clicked, [=](bool checked)
    {
        QString absolutePath = checkAndCreateDir(ui->leImageFolder->text());
        QDesktopServices::openUrl(QUrl::fromLocalFile(absolutePath));
    });

    connect(ui->pbRefreshImageFolder, &QPushButton::clicked, [=](bool checked)
    {
        ui->fCapturingImages->setVisible(true);
        ui->lwImageList->setVisible(true);

        QString absolutePath = checkAndCreateDir(ui->leImageFolder->text());
        loadImages(absolutePath, ui->lwImageList);
    });

    connect(ui->lwImageList, &QListWidget::itemClicked, this, &RobotWindow::onImageItemClicked);

    if (m_imagePipelineController) {
        connect(this, SIGNAL(GotResizePara(cv::Size)), m_imagePipelineController, SLOT(inputResize(cv::Size)));
        connect(ui->gvImageViewer, SIGNAL(changedQuadrangle(QPolygonF)), m_imagePipelineController, SLOT(inputPerspectiveQuadrangle(QPolygonF)));
        connect(ui->gvImageViewer, SIGNAL(changedArea(QRectF)), m_imagePipelineController, SLOT(inputCropArea(QRectF)));
    }

    connect(ui->leImageWidth, &QLineEdit::returnPressed,
    [=] (){
        int newW = ui->leImageWidth->text().toInt();

       int imgW = 0;
       int imgH = 0;
       if (m_imagePipelineController) {
           FrameSnapshot snap = m_imagePipelineController->currentFrameSnapshot();
           imgW = snap.width;
           imgH = snap.height;
       }

        int newH = ImageTool::Map(newW, imgW, imgH);

        ui->leImageHeight->setText(QString::number(newH));

        emit GotResizePara(cv::Size(newW, newH));

        SaveDetectingUI();
    });

    connect(ui->leImageHeight, &QLineEdit::returnPressed,
    [=] (){
        int newH = ui->leImageHeight->text().toInt();

       int imgW = 0;
       int imgH = 0;
       if (m_imagePipelineController) {
           FrameSnapshot snap = m_imagePipelineController->currentFrameSnapshot();
           imgW = snap.width;
           imgH = snap.height;
       }

        int newW = ImageTool::Map(newH, imgH, imgW);

        ui->leImageWidth->setText(QString::number(newW));

        emit GotResizePara(cv::Size(newW, newH));

        SaveDetectingUI();
    });

    connect(ui->tbAutoResizeImage, &QToolButton::toggled, [=](bool checked)
    {
        VariableManager::instance().updateVarScoped(ProjectName,
            ui->cbSelectedDetecting->currentText() + ".ResizeEnabled", checked);
        if (m_imagePipelineController) {
            m_imagePipelineController->configureAutoResize(checked);
        } else {
            TaskNode* resizeImageNode = ImageProcessingInstance->GetNode("ResizeImageNode");
            if (resizeImageNode) {
                QMetaObject::invokeMethod(resizeImageNode,
                                          [resizeImageNode, checked]() {
                                              resizeImageNode->SetPassThrough(!checked);
                                          },
                                          Qt::QueuedConnection);
            }
        }
    });
        
    if (m_imagePipelineController) {
        connect(m_imagePipelineController, &ImagePipelineController::detectorViewReady,
                this, &RobotWindow::showDetectorView);
        connect(m_imagePipelineController, &ImagePipelineController::detectorViewInvalidated,
                this, &RobotWindow::clearDetectorView);
        connect(m_imagePipelineController, &ImagePipelineController::legacyDetectorOverlayReady,
                this, [this](const QList<QPolygonF>& overlay) {
            if (!m_holdingDetectorView && !m_latestDetectorView.detections.frameId)
                ui->gvImageViewer->DrawObjects(overlay);
        });
    } else {
        connect(ImageProcessingInstance->GetNode("DisplayImageNode"), SIGNAL(HadOutput(QPixmap)), ui->gvImageViewer, SLOT(SetImage(QPixmap)));
    }

    connect(ParameterPanel, &FilterWindow::filterChanged,
            m_imagePipelineController, &ImagePipelineController::configureColorFilter);

    connect(this, SIGNAL(GotObjects(QVector<Object>)), m_imagePipelineController, SLOT(inputVisibleObjects(QVector<Object>)));
    connect(this, &RobotWindow::GotMappingMatrix,
            m_imagePipelineController, &ImagePipelineController::inputMappingMatrix);
    connect(this, SIGNAL(GotOjectFilterInfo(Object)), m_imagePipelineController, SLOT(inputObjectFilter(Object)));
    // VisibleObjects forwarding handled by controller via pipeline

    connect(ui->leDetectingObjectListName, &QLineEdit::returnPressed, this, [=]()
    {
        QMetaObject::invokeMethod(
            ImageProcessingInstance, "SetObjectsName", Qt::QueuedConnection,
            Q_ARG(QString, ui->leDetectingObjectListName->text()));
    });

    // ========== CIRCLE DETECTION PARAMETERS ==========
    connect(ui->leEdgeThreshold, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    connect(ui->leCenterThreshold, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    connect(ui->leMinRadius, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    connect(ui->leMaxRadius, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    
    // Load default circle parameters
    ui->leEdgeThreshold->setText("100");
    ui->leCenterThreshold->setText("30"); 
    ui->leMinRadius->setText("10");
    ui->leMaxRadius->setText("100");


    // Khai b�o v� kh?i t?o lu?ng
    QThread* thread = new QThread;
    ImageProcessingInstance->moveToThread(thread);

    // K?t n?i d? d?m b?o s? s?ch s?
    connect(thread, &QThread::finished, ImageProcessingInstance, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater); // �?m b?o lu?ng cung t? h?y khi k?t th�c

    // B?t d?u lu?ng
    thread->start();

//    qDebug() << "Main Thread id: " << QThread::currentThreadId();

    ParameterPanel->RequestValue();

    // --------- init gcode script -----
}

void RobotWindow::InitGcodeEditorModule()
{
    // ------- Script ---------
    InitScriptThread();
    connect(ConnectionManager, &SocketConnectionManager::gcodeReceived,
            this, &RobotWindow::DispatchRemoteGScript, Qt::UniqueConnection);
    connect(ConnectionManager, &SocketConnectionManager::gscriptEditorReceived,
            this, &RobotWindow::LoadGscriptFromRemote, Qt::UniqueConnection);
    connect(ui->cbProgramThreadID, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedEditorThread(int)));

    //----- Gcode Editor -----


    // Thi?t l?p m�u cho van b?n

    // �p d?ng QPalette m?i cho textEdit

    highlighter = new GCodeHighlighter(ui->pteGcodeArea->document());

    ui->pteGcodeArea->setTabWidth(4);
    InitGScriptWorkspace();

    // ------- Gcode Explorer -----

    const QString openPath = defaultGcodeDirectory();

    QDir dir(openPath);
    if (!dir.exists())
        dir.mkpath(openPath);

    ui->leGcodeExplorer->setText(openPath);

    explorerModel.setRootPath(QDir::currentPath());
    ui->tvGcodeExplorer->setModel(&explorerModel);
    ui->tvGcodeExplorer->setRootIndex(explorerModel.index(openPath));

    ui->tvGcodeExplorer->setHeaderHidden(true); // Hi?n th? header
    ui->tvGcodeExplorer->header()->setSectionResizeMode(0, QHeaderView::Stretch); // Ch?nh d? r?ng c?t
    ui->tvGcodeExplorer->header()->setSectionHidden(1, true); // ?n c?t Size
    ui->tvGcodeExplorer->header()->setSectionHidden(2, true); // ?n c?t Type
    ui->tvGcodeExplorer->header()->setSectionHidden(3, true); // ?n c?t Type

    connect(ui->tvGcodeExplorer, &QTreeView::clicked, this, &RobotWindow::LoadGcodeFromFileToEditor);
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto* openSelection = new QShortcut(QKeySequence(key), ui->tvGcodeExplorer);
        openSelection->setContext(Qt::WidgetShortcut);
        connect(openSelection, &QShortcut::activated, this, [this] {
            LoadGcodeFromFileToEditor(ui->tvGcodeExplorer->currentIndex());
        });
    }

    QObject::connect(ui->tbBackGcodeFolder, &QPushButton::clicked, this, &RobotWindow::BackParentExplorer);

    QObject::connect(ui->tbNewGcodeFile, &QPushButton::clicked, this, &RobotWindow::CreateNewGcodeFile);

    QObject::connect(ui->tbOpenGcodePath, &QPushButton::clicked, this, &RobotWindow::SelectGcodeExplorer);

    QObject::connect(ui->tbRefreshExplorer, &QPushButton::clicked, this, &RobotWindow::RefreshExplorer);

    QObject::connect(ui->tbDeleteGcodeFile, &QPushButton::clicked, this, &RobotWindow::DeleteGcodeFile);
    
    // Initialize GScript Help documentation
    InitGScriptHelp();
}

void RobotWindow::InitExternalVisionUI()
{
    ui->cbSendingImageMethod->clear();
    ui->cbSendingImageMethod->addItem(QStringLiteral("DXV2 · Binary JPEG"));
    ui->cbSendingImageMethod->setEnabled(false);
    ui->cbSendingImageMethod->setToolTip(
        tr("External Vision tracking always uses the correlated DXV2 protocol."));
    ui->pbExternalScriptHelp->setToolTip(tr("Open the External Vision setup and protocol guide"));
    ui->pbOpenScriptExample->setToolTip(tr("Open the supplied DXV2 Python examples"));
    ui->pbRunExternalScript->setToolTip(tr("Start or stop the selected Python detector"));
    ui->pbExternalScriptOpen->setToolTip(tr("Select a Python detector script"));

    if (QGridLayout* layout = qobject_cast<QGridLayout*>(ui->fExternalScriptPanel->layout())) {
        // Build this panel once. Rebuilding its grid when the workspace opens
        // used to hide the runtime status and the interpreter selector.
        while (auto* item = layout->takeAt(0)) {
            if (item->widget())
                item->widget()->hide();
            delete item;
        }
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(5);
        layout->addWidget(ui->label_145, 0, 0, 1, 4);
        layout->addWidget(ui->lePythonUrl, 1, 0, 1, 3);
        layout->addWidget(ui->pbExternalScriptOpen, 1, 3);
        layout->addWidget(ui->pbRunExternalScript, 2, 0);
        layout->addWidget(ui->pbOpenScriptExample, 2, 1, 1, 2);
        layout->addWidget(ui->pbExternalScriptHelp, 2, 3);
        for (QWidget* widget : QList<QWidget*>{ui->label_145, ui->lePythonUrl,
                 ui->pbExternalScriptOpen, ui->pbRunExternalScript, ui->pbOpenScriptExample,
                 ui->pbExternalScriptHelp})
            widget->show();
        QLabel* statusTitle = new QLabel(tr("Detector status"), ui->fExternalScriptPanel);
        externalVisionStatusLabel = new QLabel(ui->fExternalScriptPanel);
        externalVisionStatusLabel->setObjectName(QStringLiteral("externalVisionStatus"));
        externalVisionStatusLabel->setWordWrap(true);
        externalVisionMetricsLabel = new QLabel(ui->fExternalScriptPanel);
        externalVisionMetricsLabel->setWordWrap(true);
        externalVisionMetricsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        UiTheme::setStatusRole(externalVisionMetricsLabel, QStringLiteral("muted"));
        layout->addWidget(statusTitle, 5, 0, 1, 4);
        layout->addWidget(externalVisionStatusLabel, 6, 0, 1, 4);
        layout->addWidget(externalVisionMetricsLabel, 7, 0, 1, 4);
        externalVisionMetricsLabel->setAccessibleName(tr("Activity"));

        externalVisionPythonEdit = new QLineEdit(ui->fExternalScriptPanel);
#ifdef Q_OS_WIN
        const QString defaultPython = QStringLiteral("python");
#else
        const QString defaultPython = QStringLiteral("python3");
#endif
        externalVisionPythonEdit->setObjectName(QStringLiteral("externalDetectorPython"));
        externalVisionPythonEdit->setText(
            QSettings().value(QStringLiteral("ExternalVision/PythonExecutable"),
                              defaultPython).toString());
        externalVisionPythonEdit->setToolTip(
            tr("Python executable name or full path used by the Play button"));
        QPushButton* pythonBrowse = new QPushButton(QStringLiteral("..."),
                                                    ui->fExternalScriptPanel);
        pythonBrowse->setMaximumWidth(32);
        layout->addWidget(new QLabel(tr("Python executable"), ui->fExternalScriptPanel), 3, 0, 1, 4);
        layout->addWidget(externalVisionPythonEdit, 4, 0, 1, 3);
        layout->addWidget(pythonBrowse, 4, 3);
        ui->pbOpenScriptExample->setText(tr("Examples"));
        connect(externalVisionPythonEdit, &QLineEdit::editingFinished, this, [this]() {
            QSettings().setValue(QStringLiteral("ExternalVision/PythonExecutable"),
                                 externalVisionPythonEdit->text().trimmed());
        });
        connect(pythonBrowse, &QPushButton::clicked, this, [this]() {
            const QString executable = QFileDialog::getOpenFileName(
                this, tr("Select Python executable"), QString(),
#ifdef Q_OS_WIN
                tr("Executable (*.exe);;All files (*)"));
#else
                tr("All files (*)"));
#endif
            if (!executable.isEmpty()) {
                externalVisionPythonEdit->setText(QDir::toNativeSeparators(executable));
                QSettings().setValue(QStringLiteral("ExternalVision/PythonExecutable"),
                                     executable);
            }
        });
    }

    const quint16 serverPort = ConnectionManager && ConnectionManager->Server
        ? ConnectionManager->Server->serverPort() : 0;
    const QString adapterPath = QStringLiteral("script-example/yolov8_detect.py");
    QString adapter = resolveExternalVisionFile(adapterPath);
    // Prefer the installed adapter and its adjacent runtime over the working directory.
    for (const auto& base : {QStringLiteral("../Resources/"), QStringLiteral("./")}) {
        QFileInfo packaged(QDir(QCoreApplication::applicationDirPath()).filePath(base + adapterPath));
        if (packaged.isFile()) {
            adapter = packaged.absoluteFilePath();
            break;
        }
    }
    auto host = ConnectionManager->hostAddress;
    if (host == "0.0.0.0" || host == "::")
        host = "127.0.0.1";
    m_yoloPanel = new YoloDetectorPanel(adapter, serverPort, host, ui->gbCameraObject);
    ui->verticalLayout_31->addWidget(m_yoloPanel);
    connect(m_yoloPanel, &YoloDetectorPanel::datasetRequested, this, &RobotWindow::openYoloDataset);
    connect(m_yoloPanel, &YoloDetectorPanel::confidenceChanged, m_imagePipelineController,
            &ImagePipelineController::setYoloConfidence);
    connect(m_yoloPanel, &YoloDetectorPanel::confidenceChanged, this, [this](int percent) {
        if (!m_restoringCameraMapping)
            VariableManager::instance().updateVarScoped(ProjectName,
                ui->cbSelectedDetecting->currentText() + ".YOLO.ConfidencePercent", percent);
    });
    connect(m_yoloPanel, &YoloDetectorPanel::pickRulesChanged, this, [this](const QJsonObject& rules) {
        m_imagePipelineController->setYoloPickRules(rules);
        clearDetectorView();
        VariableManager::instance().updateVarScoped(ProjectName,
            ui->cbSelectedDetecting->currentText() + ".YOLO.PickRules", QString::fromUtf8(QJsonDocument(rules).toJson(QJsonDocument::Compact)));
    });
    connect(m_yoloPanel, &YoloDetectorPanel::modelSelected, this, [this](const QString& path) {
        VariableManager::instance().updateVarScoped(ProjectName,
            ui->cbSelectedDetecting->currentText() + ".YOLO.Model", path);
    });
    connect(m_yoloPanel, &YoloDetectorPanel::sessionChanged, ConnectionManager,
            &SocketConnectionManager::setVisionSession, Qt::QueuedConnection);
    connect(m_yoloPanel, &YoloDetectorPanel::sessionChanged, this, [this] {
        if (m_detectorFault == QStringLiteral("External Vision detector is not connected"))
            m_detectorFault.clear();
        if (m_imagePipelineController)
            m_imagePipelineController->resetFrameJobs(tr("YOLO model changed"));
        clearDetectorView();
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionStatusChanged,
            m_yoloPanel, &YoloDetectorPanel::detectorConnected);
    setExternalVisionStatus(
        QStringLiteral("NOT CONNECTED"),
        tr("Listening at %1:%2").arg(ConnectionManager->hostAddress).arg(serverPort),
        QStringLiteral("warning"));
    if (externalVisionMetricsLabel)
        externalVisionMetricsLabel->setText(tr("Frames sent: 0 | Results: 0 | Last latency: --"));

    connect(ConnectionManager, &SocketConnectionManager::externalVisionStatusChanged,
            this, [this](bool connected, const QString& peer) {
        externalVisionConnected = connected;
        refreshDetectorControls();
        if (connected) {
            setExternalVisionStatus(QStringLiteral("CONNECTED"), peer,
                                    QStringLiteral("success"));
        } else {
            setExternalVisionStatus(QStringLiteral("NOT CONNECTED"),
                                    tr("Detector disconnected: %1").arg(peer),
                                    QStringLiteral("warning"));
        }
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionFrameSent,
            this, [this](quint64 frameId, quint64 requestId, int trackingId, qint64 payloadBytes) {
        ++externalVisionFramesSent;
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("ExternalVision.FramesSent"),
                      QVariant::fromValue<qulonglong>(externalVisionFramesSent));
        values.insert(QStringLiteral("ExternalVision.LastFrameId"),
                      QVariant::fromValue<qulonglong>(frameId));
        values.insert(QStringLiteral("ExternalVision.LastRequestId"),
                      QVariant::fromValue<qulonglong>(requestId));
        values.insert(QStringLiteral("ExternalVision.LastTrackingId"), trackingId);
        values.insert(QStringLiteral("ExternalVision.LastPayloadBytes"), payloadBytes);
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        if (externalVisionMetricsLabel) {
            externalVisionMetricsLabel->setText(
                tr("Frames sent: %1 | Results: %2 | Last TX: F%3/R%4/T%5 (%6 KB)")
                    .arg(externalVisionFramesSent).arg(externalVisionResultsReceived)
                    .arg(frameId).arg(requestId).arg(trackingId)
                    .arg(payloadBytes / 1024.0, 0, 'f', 1));
        }
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionResultReceived,
            this, [this](quint64 frameId, quint64 requestId, int trackingId,
                         int objectCount, qint64 latencyMs) {
        ++externalVisionResultsReceived;
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("ExternalVision.ResultsReceived"),
                      QVariant::fromValue<qulonglong>(externalVisionResultsReceived));
        values.insert(QStringLiteral("ExternalVision.LastFrameId"),
                      QVariant::fromValue<qulonglong>(frameId));
        values.insert(QStringLiteral("ExternalVision.LastRequestId"),
                      QVariant::fromValue<qulonglong>(requestId));
        values.insert(QStringLiteral("ExternalVision.LastTrackingId"), trackingId);
        values.insert(QStringLiteral("ExternalVision.LastObjectCount"), objectCount);
        values.insert(QStringLiteral("ExternalVision.LastLatencyMs"), latencyMs);
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        setExternalVisionStatus(
            QStringLiteral("CONNECTED"),
            tr("Last result: %1 object(s), frame %2").arg(objectCount).arg(frameId),
            QStringLiteral("success"));
        if (externalVisionMetricsLabel) {
            const QString latency = latencyMs >= 0 ? tr("%1 ms").arg(latencyMs)
                                                   : QStringLiteral("--");
            externalVisionMetricsLabel->setText(
                tr("Frames sent: %1 | Results: %2 | Last: F%3/R%4/T%5 | Latency: %6")
                    .arg(externalVisionFramesSent).arg(externalVisionResultsReceived)
                    .arg(frameId).arg(requestId).arg(trackingId).arg(latency));
        }
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionProtocolError,
            this, [this](const QString& peer, const QString& message) {
        setExternalVisionStatus(QStringLiteral("PROTOCOL ERROR"),
                                tr("%1: %2").arg(peer, message),
                                QStringLiteral("danger"));
        logProjectActivity(QStringLiteral("External Vision error: %1: %2").arg(peer, message));
    });
    if (m_imagePipelineController) {
        connect(ConnectionManager, &SocketConnectionManager::externalVisionReplyIgnored,
                m_imagePipelineController, &ImagePipelineController::externalResponseIgnored);
        connect(m_imagePipelineController, &ImagePipelineController::externalResponseIgnored,
                this, [this](quint64 frameId, quint64 requestId, int trackingId,
                             const QString& reason) {
            setExternalVisionStatus(
                QStringLiteral("STALE RESULT IGNORED"),
                tr("F%1/R%2/T%3: %4").arg(frameId).arg(requestId).arg(trackingId).arg(reason),
                QStringLiteral("warning"));
        });
    }

    connect(ui->lePythonUrl, &QLineEdit::editingFinished, this, [this]() {
        QString detectingKey = ui->cbSelectedDetecting->currentText();
        if (detectingKey.isEmpty())
            detectingKey = QStringLiteral("tracking0");
        VariableManager::instance().updateVarScoped(
            ProjectName, detectingKey + QStringLiteral(".ExternalVision.Script"),
            ui->lePythonUrl->text().trimmed());
    });
}

void RobotWindow::setExternalVisionStatus(const QString& state, const QString& detail,
                                           const QString& statusRole)
{
    QHash<QString, QVariant> values;
    values.insert(QStringLiteral("ExternalVision.State"), state);
    values.insert(QStringLiteral("ExternalVision.Detail"), detail);
    values.insert(QStringLiteral("ExternalVision.Connected"), externalVisionConnected);
    values.insert(QStringLiteral("ExternalVision.UpdatedAt"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    VariableManager::instance().updateBatchScoped(
        ProjectName, values, VariableManager::Persistence::Runtime);

    if (!externalVisionStatusLabel)
        return;
    externalVisionStatusLabel->setText(
        detail.isEmpty() ? state : QStringLiteral("%1 — %2").arg(state, detail));
    UiTheme::setStatusRole(externalVisionStatusLabel, statusRole);
}

void RobotWindow::InitGScriptWorkspace()
{
    gscriptValidationTimer = new QTimer(this);
    gscriptValidationTimer->setSingleShot(true);
    gscriptValidationTimer->setInterval(350);
    connect(gscriptValidationTimer, &QTimer::timeout,
            this, &RobotWindow::ValidateGScriptNow);

    gscriptCompletionRefreshTimer = new QTimer(this);
    gscriptCompletionRefreshTimer->setSingleShot(true);
    gscriptCompletionRefreshTimer->setInterval(750);
    connect(gscriptCompletionRefreshTimer, &QTimer::timeout,
            this, &RobotWindow::RefreshGScriptAssistant);

    QWidget* programTab = ui->twGcodeEditor->widget(0);
    if (!programTab)
        return;
    QVBoxLayout* programLayout = qobject_cast<QVBoxLayout*>(programTab->layout());
    if (!programLayout)
        return;

    auto* editor = ui->pteGcodeArea;
    const int editorIndex = programLayout->indexOf(editor);
    programLayout->removeWidget(editor);
    auto* valueArea = new ProgramValueArea(programTab);
    auto* inspector = new GScriptVariableInspector(ProjectName, editor, valueArea,
        [this] { return canEditSelectedProgram(); });
    // The live operand under a selection, as a column in its line, or -1.
    const auto liveColumn = [](const QTextCursor& number) {
        const auto block = number.block();
        for (const auto& operand : GScriptSyntax::liveOperands(block.text())) {
            if (number.selectionStart() == block.position() + operand.start &&
                number.selectionEnd() == block.position() + operand.start + operand.length)
                return operand.start;
        }
        return -1;
    };
    inspector->setLiveSpeedAccess(
        [this, liveColumn](const QTextCursor& number) -> std::optional<GScriptSyntax::LiveSpeed> {
            auto* worker = GcodeScripts.value(ui->cbProgramThreadID->currentIndex());
            const int column = liveColumn(number);
            if (!worker || column < 0)
                return std::nullopt;
            return worker->liveValue(number.blockNumber(), number.block().text(), column);
        },
        [this, liveColumn](const QTextCursor& number, quint64 run, double value) {
            auto* worker = GcodeScripts.value(ui->cbProgramThreadID->currentIndex());
            const int column = liveColumn(number);
            return worker && column >= 0 &&
                worker->queueLiveValue(number.blockNumber(), number.block().text(), column, run, value);
        });
    valueArea->setWidgets(editor, inspector);
    programLayout->insertWidget(editorIndex, valueArea, 1);
    connect(editor, &CodeEditor::variableClicked, inspector, &GScriptVariableInspector::inspect);
    connect(editor, &CodeEditor::numberClicked, inspector, &GScriptVariableInspector::inspectNumber);
    connect(ui->twModule, &QTabWidget::currentChanged, inspector, &QWidget::hide);
    connect(ui->twGcodeEditor, &QTabWidget::currentChanged, inspector, &QWidget::hide);
    connect(ui->cbProgramThreadID, QOverload<int>::of(&QComboBox::currentIndexChanged), inspector, &QWidget::hide);

    QFrame* statusBar = new QFrame(programTab);
    m_programStatusBar = statusBar;
    statusBar->setObjectName("gscriptStatusBar");
    statusBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QVBoxLayout* statusLayout = new QVBoxLayout(statusBar);
    statusLayout->setContentsMargins(6, 3, 6, 3);
    statusLayout->setSpacing(4);

    gscriptStatusLabel = new OneLineLabel(tr("Ready"), statusBar);
    gscriptStatusLabel->setObjectName("gscriptStatusLabel");
    gscriptValidationLabel = new QLabel(programTab);
    gscriptValidationLabel->setObjectName("gscriptValidationLabel");
    cellStateLabel = new OneLineLabel(QString(), statusBar);
    cellStateLabel->setObjectName("cellStateLabel");
    cellResetButton = new QPushButton(tr("Reset fault"), statusBar);
    cellResetButton->setObjectName("cellResetButton");
    cellResetButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    cellResetButton->setVisible(false);
    cellResetButton->setToolTip(
        tr("Acknowledge a software fault after external safety and hardware conditions are verified"));
    programReconnectButton = new QPushButton(tr("Reconnect robot"), statusBar);
    programReconnectButton->setObjectName(QStringLiteral("programReconnectButton"));
    programReconnectButton->hide();
    gscriptSignatureLabel = new QLabel(statusBar);
    gscriptSignatureLabel->setObjectName("gscriptSignatureLabel");
    gscriptSignatureLabel->setMinimumWidth(0);
    gscriptSignatureLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    gscriptCursorLabel = new QLabel(tr("Ln 1, Col 1"), statusBar);
    gscriptTemplateButton = new QPushButton(tr("New from template"), statusBar);
    gscriptTemplateButton->setToolTip(
        tr("Generate a validated vision or robot worker skeleton"));
    gscriptValidateButton = new QPushButton(tr("Validate"), statusBar);
    gscriptValidateButton->setToolTip(tr("Analyze the program without moving any device"));
    gscriptDetailsButton = new QToolButton(statusBar);
    gscriptDetailsButton->setObjectName("gscriptDetailsButton");
    gscriptDetailsButton->setText(tr("Inspect"));
    gscriptDetailsButton->setCheckable(true);
    gscriptDetailsButton->setToolTip(tr("Show problems, watched variables, threads and the device console"));
    // One status row: the cell state keeps its short text, the program status
    // takes the rest of the width and elides a long message.
    // Both labels always keep some width: the cell label asks for its short
    // state, and any spare width is shared 1:2 so a long reason never hides
    // the program status.
    auto* healthRow = new QHBoxLayout;
    healthRow->addWidget(cellStateLabel, 1);
    healthRow->addWidget(gscriptStatusLabel, 2);
    healthRow->addWidget(cellResetButton);
    healthRow->addWidget(programReconnectButton);
    statusLayout->addLayout(healthRow);
    cellStateLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    gscriptTemplateButton->hide();
    gscriptValidateButton->hide();

    gscriptInspectionTabs = new QTabWidget(programTab);
    gscriptInspectionTabs->setObjectName("gscriptInspectionTabs");
    gscriptInspectionTabs->setMaximumHeight(220);
    gscriptInspectionTabs->setDocumentMode(true);

    QWidget* problemsPage = new QWidget(gscriptInspectionTabs);
    QVBoxLayout* problemsLayout = new QVBoxLayout(problemsPage);
    problemsLayout->setContentsMargins(0, 0, 0, 0);
    gscriptProblemsTable = new QTableWidget(0, 4, problemsPage);
    gscriptProblemsTable->setObjectName("gscriptProblemsTable");
    gscriptProblemsTable->setHorizontalHeaderLabels(
        {tr("Severity"), tr("Line"), tr("Code"), tr("Message")});
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    gscriptProblemsTable->verticalHeader()->setVisible(false);
    gscriptProblemsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    gscriptProblemsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    gscriptProblemsTable->setAlternatingRowColors(true);
    problemsLayout->addWidget(gscriptProblemsTable);
    gscriptInspectionTabs->addTab(problemsPage, tr("Problems (0)"));

    QWidget* watchPage = new QWidget(gscriptInspectionTabs);
    QVBoxLayout* watchLayout = new QVBoxLayout(watchPage);
    watchLayout->setContentsMargins(0, 0, 0, 0);
    QHBoxLayout* watchControls = new QHBoxLayout;
    gscriptWatchEdit = new QLineEdit(watchPage);
    gscriptWatchEdit->setPlaceholderText(tr("Pin variable, e.g. Tracking.0.State"));
    QPushButton* addWatchButton = new QPushButton(tr("Add"), watchPage);
    QPushButton* removeWatchButton = new QPushButton(tr("Remove"), watchPage);
    watchControls->addWidget(gscriptWatchEdit, 1);
    watchControls->addWidget(addWatchButton);
    watchControls->addWidget(removeWatchButton);
    ui->pbAddPositionVariable->setText(tr("Capture position…"));
    ui->pbAddPositionVariable->setMaximumWidth(QWIDGETSIZE_MAX);
    watchControls->addWidget(ui->pbAddPositionVariable);
    gscriptWatchTable = new QTableWidget(0, 3, watchPage);
    gscriptWatchTable->setObjectName("gscriptWatchTable");
    gscriptWatchTable->setHorizontalHeaderLabels({tr("Variable"), tr("Value"), tr("Type")});
    gscriptWatchTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    gscriptWatchTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    gscriptWatchTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    gscriptWatchTable->verticalHeader()->setVisible(false);
    gscriptWatchTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    gscriptWatchTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    watchLayout->addLayout(watchControls);
    watchLayout->addWidget(gscriptWatchTable);
    gscriptInspectionTabs->addTab(watchPage, tr("Watch"));

    QWidget* threadsPage = new QWidget(gscriptInspectionTabs);
    QVBoxLayout* threadsLayout = new QVBoxLayout(threadsPage);
    threadsLayout->setContentsMargins(0, 0, 0, 0);
    gscriptThreadTable = new QTableWidget(0, 6, threadsPage);
    gscriptThreadTable->setObjectName("gscriptThreadTable");
    gscriptThreadTable->setHorizontalHeaderLabels(
        {tr("Worker"), tr("Program"), tr("State"), tr("Line"), tr("Device"), tr("Detail")});
    for (int column = 0; column < 5; ++column)
        gscriptThreadTable->horizontalHeader()->setSectionResizeMode(
            column, QHeaderView::ResizeToContents);
    gscriptThreadTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    gscriptThreadTable->verticalHeader()->setVisible(false);
    gscriptThreadTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    gscriptThreadTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    threadsLayout->addWidget(gscriptThreadTable);
    gscriptInspectionTabs->addTab(threadsPage, tr("Workers"));
    connect(gscriptThreadTable, &QTableWidget::cellDoubleClicked,
            this, [this](int row, int) {
        if (row >= 0 && row < GcodeScripts.size())
            ui->cbProgramThreadID->setCurrentIndex(row);
    });

    // Keep inspection tools together instead of permanently compressing the editor.
    ui->saTermite->takeWidget();
    ui->label_5->hide();
    ui->gridLayout_4->setRowStretch(1, 1);
    gscriptInspectionTabs->addTab(ui->wgTermite, tr("Console"));
    ui->verticalLayout_3->removeWidget(ui->fTermite);
    ui->fTermite->hide();
    ui->verticalLayout_3->setStretch(1, 1);
    programLayout->addWidget(gscriptInspectionTabs);
    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(4, 0, 4, 0);
    footer->addWidget(gscriptValidationLabel);
    footer->addWidget(gscriptSignatureLabel, 1);
    footer->addWidget(gscriptCursorLabel);
    ui->cbGScriptEditorZoom->setAccessibleName(tr("Editor zoom"));
    ui->cbGScriptEditorZoom->setToolTip(tr("Editor zoom"));
    footer->addWidget(ui->cbGScriptEditorZoom);
    footer->addWidget(gscriptDetailsButton);
    programLayout->addLayout(footer);
    gscriptInspectionTabs->hide();
    connect(gscriptDetailsButton, &QToolButton::toggled,
            gscriptInspectionTabs, &QWidget::setVisible);
    connect(gscriptDetailsButton, &QToolButton::toggled, this, [this](bool visible) {
        if (visible) RefreshGScriptRuntimePanels();
    });
    connect(gscriptInspectionTabs, &QTabWidget::currentChanged, this, &RobotWindow::RefreshGScriptRuntimePanels);

    connect(gscriptValidateButton, &QPushButton::clicked,
            this, &RobotWindow::ValidateGScriptNow);
    connect(cellResetButton, &QPushButton::clicked, this, [this]() {
        confirmRobotRecovery(cellResetButton->property("robot").toString());
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ReconnectRequiredChanged,
            this, &RobotWindow::updateRobotRecoveryControls);
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommunicationResynced, this,
            [this](const QString& device) {
        logProjectActivity(tr("%1 is ready again: its replies are back in step.").arg(device));
        QMainWindow::statusBar()->showMessage(tr("%1 is ready again.").arg(device), 5000);
    });
    connect(programReconnectButton, &QPushButton::clicked, this, [this] {
        confirmRobotRecovery(programReconnectButton->property("robot").toString());
    });
    connect(gscriptTemplateButton, &QPushButton::clicked,
            this, &RobotWindow::ShowGScriptTemplateWizard);
    connect(gscriptProblemsTable, &QTableWidget::cellDoubleClicked,
            this, [this](int row, int) {
        if (row >= 0 && row < gscriptDiagnostics.size())
            ui->pteGcodeArea->goToLine(gscriptDiagnostics.at(row).line);
    });
    connect(ui->pteGcodeArea, &QTextEdit::cursorPositionChanged, this, [this]() {
        const QTextCursor cursor = ui->pteGcodeArea->textCursor();
        if (gscriptCursorLabel)
            gscriptCursorLabel->setText(tr("Ln %1, Col %2")
                .arg(cursor.blockNumber() + 1).arg(cursor.positionInBlock() + 1));
        if (gscriptSignatureLabel) {
            const QString signature = GScriptEditorSupport::signatureHelp(
                cursor.block().text(), cursor.positionInBlock());
            gscriptSignatureLabel->setText(signature);
            gscriptSignatureLabel->setToolTip(signature);
        }
    });
    connect(ui->pteGcodeArea, &QTextEdit::textChanged, this, [this]() {
        if (gscriptCompletionRefreshTimer && !gscriptCompletionRefreshTimer->isActive())
            gscriptCompletionRefreshTimer->start();
    });

    auto pinWatch = [this]() {
        if (!gscriptWatchEdit)
            return;
        const QString name = GScriptEditorSupport::normalizeWatchName(gscriptWatchEdit->text());
        if (name.isEmpty()) {
            gscriptWatchEdit->setProperty("validationState", "error");
            gscriptWatchEdit->style()->unpolish(gscriptWatchEdit);
            gscriptWatchEdit->style()->polish(gscriptWatchEdit);
            return;
        }
        gscriptWatchEdit->setProperty("validationState", QVariant());
        gscriptWatchEdit->style()->unpolish(gscriptWatchEdit);
        gscriptWatchEdit->style()->polish(gscriptWatchEdit);
        gscriptPinnedWatch.insert(name);
        gscriptWatchEdit->clear();
        RefreshGScriptRuntimePanels();
    };
    connect(addWatchButton, &QPushButton::clicked, this, pinWatch);
    connect(gscriptWatchEdit, &QLineEdit::returnPressed, this, pinWatch);
    connect(removeWatchButton, &QPushButton::clicked, this, [this]() {
        if (!gscriptWatchTable)
            return;
        const auto rows = gscriptWatchTable->selectionModel()->selectedRows();
        for (const QModelIndex& row : rows) {
            if (QTableWidgetItem* item = gscriptWatchTable->item(row.row(), 0))
                gscriptPinnedWatch.remove(item->data(Qt::UserRole).toString());
        }
        RefreshGScriptRuntimePanels();
    });

    VariableManager& variables = VariableManager::instance();
    auto scheduleCompletionRefresh = [this]() {
        if (gscriptCompletionRefreshTimer && !gscriptCompletionRefreshTimer->isActive())
            gscriptCompletionRefreshTimer->start();
    };
    connect(&variables, &VariableManager::varAdded, this,
            [this, scheduleCompletionRefresh](const QString& key, const QVariant&) {
        if (!gscriptKnownCompletionKeys.contains(key))
            scheduleCompletionRefresh();
    });
    connect(&variables, &VariableManager::varsUpdated, this,
            [this, scheduleCompletionRefresh](const QHash<QString, QVariant>& values) {
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            if (!gscriptKnownCompletionKeys.contains(it.key())) {
                scheduleCompletionRefresh();
                break;
            }
        }
    });
    connect(&variables, &VariableManager::varsRemoved, this,
            [scheduleCompletionRefresh](const QStringList&) {
        scheduleCompletionRefresh();
    });

    gscriptRuntimeUiTimer = new QTimer(this);
    gscriptRuntimeUiTimer->setTimerType(Qt::CoarseTimer);
    gscriptRuntimeUiTimer->setInterval(200);
    connect(gscriptRuntimeUiTimer, &QTimer::timeout,
            this, &RobotWindow::RefreshGScriptRuntimePanels);
    gscriptRuntimeUiTimer->start();

    ui->pbExecuteGcodes->setText(tr("Run"));
    ui->pbExecuteGcodes->setToolTip(tr("Validate and run the complete program"));
    if (m_cellSupervisor)
        updateCellStateUi(m_cellSupervisor->state(), m_cellSupervisor->stateName(),
                          m_cellSupervisor->faultReason());
    RefreshGScriptAssistant();
    RefreshGScriptRuntimePanels();
    ValidateGScriptNow();
}

QString RobotWindow::robotRecoveryAddress(const QString& device) const
{
    if (!device.startsWith(QStringLiteral("robot")) || m_removedSerialDevices.contains(device))
        return {};
    const auto usable = [](const QString& address) {
        return !address.isEmpty() && address.compare("NONE", Qt::CaseInsensitive) != 0 &&
               address.compare("auto", Qt::CaseInsensitive) != 0;
    };
    const auto port = m_inventoryPorts.value(device).trimmed();
    if (usable(port))
        return port;
    const auto saved = VariableManager::instance().getVarScoped(
        ProjectName, device + ".COM.LastSerialPort").toString().trimmed();
    return usable(saved) ? saved : QString();
}

void RobotWindow::updateRobotRecoveryControls()
{
    if (!m_cellSupervisor || !m_deviceCommandBroker)
        return;
    const bool faulted = m_cellSupervisor->state() == CellSupervisor::State::Faulted;
    const bool pending = !m_reconnectingRobot.isEmpty();
    const bool idle = m_cellSupervisor->activeOwners().isEmpty() &&
        m_cellSupervisor->state() != CellSupervisor::State::Recovering;
    const QString selected = selectedDeviceName(DeviceManager::ROBOT);
    // A robot being checked unlocks itself in a moment; offer the reconnect
    // only when the check fails.
    const auto eligible = [this](const QString& robot) {
        return m_deviceCommandBroker->needsReconnect(robot) && !m_deviceCommandBroker->isResyncing(robot) &&
               !robotRecoveryAddress(robot).isEmpty();
    };

    QString device;
    if (pending) {
        device = m_reconnectingRobot;
    } else {
        auto online = m_onlineDevices.values();
        online.sort();
        if (m_onlineDevices.contains(selected) && eligible(selected))
            device = selected;
        else {
            const auto next = std::find_if(online.cbegin(), online.cend(), eligible);
            if (next != online.cend())
                device = *next;
            else if (eligible(selected))
                device = selected;
        }
    }

    const auto update = [&](QPushButton* button, const QString& target, bool visible) {
        if (!button)
            return;
        button->setProperty("robot", target);
        button->setVisible(visible);
        button->setEnabled(idle && !pending);
        button->setText(pending ? tr("Recovering…") : target.isEmpty() ? tr("Reset fault") :
                                  faulted ? tr("Recover robot") : tr("Reconnect robot"));
        button->setToolTip(pending ? tr("Connecting and checking robot position.") :
            target.isEmpty() ? tr("Acknowledge the software fault when the cell is safe.") :
            tr("Reconnect %1 on %2 and check its position.").arg(target, robotRecoveryAddress(target)));
    };

    update(cellResetButton, device, faulted);
    update(programReconnectButton, device, !faulted && !device.isEmpty());
    const bool selectedEligible = eligible(selected) || (pending && m_reconnectingRobot == selected);
    update(m_deviceRobotRecovery, selectedEligible ? selected : device, faulted || selectedEligible);
    updateHomeAvailability();
}

void RobotWindow::confirmRobotRecovery(const QString& device)
{
    if (!m_reconnectingRobot.isEmpty() || !m_cellSupervisor->activeOwners().isEmpty())
        return;
    const bool cellFault = m_cellSupervisor->state() == CellSupervisor::State::Faulted;
    if (!cellFault && !m_deviceCommandBroker->needsReconnect(device))
        return;
    const QString port = robotRecoveryAddress(device);
    if (cellFault || !m_deviceCommandBroker->needsQueryReconnect(device)) {
        QMessageBox dialog(QMessageBox::Warning, tr("Robot recovery"),
            tr("Confirm the fault is resolved, the E-stop is released and the cell is clear."),
            QMessageBox::Ok | QMessageBox::Cancel, this);
        dialog.button(QMessageBox::Ok)->setText(device.isEmpty() ? tr("Reset fault") : tr("Recover"));
        dialog.setDefaultButton(QMessageBox::Cancel);
        if (dialog.exec() != QMessageBox::Ok)
            return;
    }
    if (device.isEmpty()) {
        QString error;
        if (!resetCellFault(true, &error))
            statusBar()->showMessage(error, 7000);
        return;
    }
    if (port.isEmpty() || m_removedSerialDevices.contains(device) ||
        !m_cellSupervisor->activeOwners().isEmpty())
        return;

    m_reconnectingRobot = device;
    m_recoveryResetsCell = cellFault;
    const auto attempt = ++m_robotRecoveryAttempt;
    updateRobotRecoveryControls();
    emit ChangeDeviceState(device, true, port, savedSerialBaudrate(device));
    QTimer::singleShot(8000, this, [this, attempt] {
        if (attempt == m_robotRecoveryAttempt && !m_reconnectingRobot.isEmpty() && !m_recoveryPositionRequest)
            finishRobotRecovery(tr("Connection timed out. Check the robot port and retry."));
    });
}

void RobotWindow::finishRobotRecovery(const QString& error)
{
    const QString device = std::exchange(m_reconnectingRobot, QString());
    const bool resetCell = std::exchange(m_recoveryResetsCell, false);
    m_recoveryPositionRequest = 0;
    QString failure = error;
    if (failure.isEmpty() && resetCell)
        resetCellFault(true, &failure);
    if (!failure.isEmpty() && m_onlineDevices.contains(device) &&
        !m_deviceCommandBroker->needsReconnect(device)) {
        m_deviceCommandBroker->HandleDeviceUnavailable(device, failure);
    }
    const QString message = failure.isEmpty()
        ? tr("%1 is responding. Home if its position was lost.").arg(device)
        : tr("%1 recovery failed: %2").arg(device, failure);
    if (gscriptStatusLabel)
        setProgramStatusText(message);
    statusBar()->showMessage(message, 8000);
    updateRobotRecoveryControls();
}

void RobotWindow::RefreshGScriptAssistant()
{
    if (!ui || !ui->pteGcodeArea)
        return;

    QStringList completions = GScriptEditorSupport::builtInCompletions();
    const QString root = VariableManager::normalizeKey(ProjectName);
    const QString prefix = root.isEmpty() ? QString() : root + '.';
    const QStringList variableKeys = VariableManager::instance().keys(ProjectName, true);
    gscriptKnownCompletionKeys.clear();
    for (const QString& key : variableKeys)
        gscriptKnownCompletionKeys.insert(key);
    int addedVariables = 0;
    for (const QString& absoluteKey : variableKeys) {
        QString relative = absoluteKey;
        if (!prefix.isEmpty() && relative.startsWith(prefix))
            relative.remove(0, prefix.size());
        if (relative.isEmpty() || relative.size() > 160)
            continue;
        completions.append('#' + relative);
        if (++addedVariables >= 6000)
            break;
    }
    const QStringList referenced = GScriptEditorSupport::referencedVariables(
        ui->pteGcodeArea->toPlainText());
    for (const QString& name : referenced)
        completions.append('#' + name);

    ui->pteGcodeArea->setCompletionWords(completions);
}

void RobotWindow::RefreshGScriptRuntimePanels()
{
    if (!ui)
        return;

    VariableManager& variables = VariableManager::instance();
    if (gscriptWatchTable && gscriptWatchTable->isVisible() && ui->pteGcodeArea) {
        const int documentRevision = ui->pteGcodeArea->document()->revision();
        if (documentRevision != gscriptWatchDocumentRevision) {
            gscriptAutomaticWatch = GScriptEditorSupport::referencedVariables(
                ui->pteGcodeArea->toPlainText());
            gscriptWatchDocumentRevision = documentRevision;
        }
        QSet<QString> watched = gscriptPinnedWatch;
        for (const QString& name : gscriptAutomaticWatch)
            watched.insert(name);
        QStringList names(watched.cbegin(), watched.cend());
        names.sort(Qt::CaseInsensitive);

        QSet<QString> selectedNames;
        const auto selectedRows = gscriptWatchTable->selectionModel()->selectedRows();
        for (const QModelIndex& selectedRow : selectedRows) {
            if (QTableWidgetItem* item = gscriptWatchTable->item(selectedRow.row(), 0))
                selectedNames.insert(item->data(Qt::UserRole).toString());
        }

        gscriptWatchTable->setUpdatesEnabled(false);
        gscriptWatchTable->setRowCount(names.size());
        for (int row = 0; row < names.size(); ++row) {
            const QString& name = names.at(row);
            const QVariant value = variables.getVarScoped(ProjectName, name);
            QTableWidgetItem* nameItem = new QTableWidgetItem('#' + name);
            nameItem->setData(Qt::UserRole, name);
            if (!gscriptPinnedWatch.contains(name)) {
                QFont automaticFont = nameItem->font();
                automaticFont.setItalic(true);
                nameItem->setFont(automaticFont);
                nameItem->setToolTip(tr("Automatically watched because the variable appears in the editor"));
            }

            QString displayValue;
            QString typeName;
            if (!value.isValid()) {
                displayValue = tr("<not published>");
                typeName = tr("unknown/local");
            } else {
                displayValue = value.toString();
                if (displayValue.isEmpty() && value.userType() != QMetaType::QString) {
                    QDebug debug(&displayValue);
                    debug.noquote().nospace() << value;
                }
                typeName = QString::fromLatin1(value.typeName() ? value.typeName() : "QVariant");
            }
            QTableWidgetItem* valueItem = UiTheme::statusItem(displayValue, value.isValid() ? QString() : QStringLiteral("muted"));
            valueItem->setToolTip(displayValue);
            gscriptWatchTable->setItem(row, 0, nameItem);
            gscriptWatchTable->setItem(row, 1, valueItem);
            gscriptWatchTable->setItem(row, 2, new QTableWidgetItem(typeName));
            if (selectedNames.contains(name))
                gscriptWatchTable->selectRow(row);
        }
        gscriptWatchTable->setUpdatesEnabled(true);
    }

    if (gscriptThreadTable && gscriptThreadTable->isVisible()) {
        gscriptThreadTable->setUpdatesEnabled(false);
        gscriptThreadTable->setRowCount(GcodeScripts.size());
        for (int row = 0; row < GcodeScripts.size(); ++row) {
            GcodeScript* script = GcodeScripts.at(row);
            const QString id = script ? script->ID : QString("thread%1").arg(row);
            const QString runtimePrefix = QString("GScript.%1.").arg(id);
            QString state = variables.getVarScoped(
                ProjectName, runtimePrefix + "State").toString();
            if (state.isEmpty() && script) {
                const QMetaEnum stateMeta = QMetaEnum::fromType<GcodeScript::ExecutionState>();
                state = QString::fromLatin1(
                    stateMeta.valueToKey(static_cast<int>(script->State())));
            }
            const QVariant line = variables.getVarScoped(
                ProjectName, runtimePrefix + "CurrentLine");
            const QString device = variables.getVarScoped(
                ProjectName, runtimePrefix + "ActiveDevice").toString();
            QString detail = variables.getVarScoped(
                ProjectName, runtimePrefix + "StateMessage").toString();
            const QString command = variables.getVarScoped(
                ProjectName, runtimePrefix + "ActiveCommand").toString();
            const QString error = variables.getVarScoped(
                ProjectName, runtimePrefix + "LastError").toString();
            if (state.compare("Faulted", Qt::CaseInsensitive) == 0 && !error.isEmpty())
                detail = error;

            QString stateRole;
            if (state == "Running" || state == "Completed")
                stateRole = QStringLiteral("success");
            else if (state.startsWith("Waiting"))
                stateRole = QStringLiteral("info");
            else if (state == "Faulted")
                stateRole = QStringLiteral("danger");
            else if (state == "Stopping")
                stateRole = QStringLiteral("warning");

            auto* stateItem = UiTheme::statusItem(state, stateRole);
            QTableWidgetItem* deviceItem = new QTableWidgetItem(device);
            deviceItem->setToolTip(command);
            auto* workerItem = new QTableWidgetItem(tr("Worker %1").arg(row + 1));
            workerItem->setToolTip(id);
            const QString file = variables.getVarScoped(ProjectName, runtimePrefix + "Program").toString();
            const auto title = row == m_editorProgramWorker ? ui->twGcodeEditor->tabText(0)
                : m_programDrafts.value(row).title;
            gscriptThreadTable->setItem(row, 0, workerItem);
            gscriptThreadTable->setItem(row, 1, new QTableWidgetItem(!file.isEmpty() && script &&
                script->IsRunning() ? file : title.isEmpty() ? tr("Untitled") : title));
            gscriptThreadTable->setItem(row, 2, stateItem);
            gscriptThreadTable->setItem(row, 3,
                new QTableWidgetItem(line.isValid() ? line.toString() : QStringLiteral("—")));
            gscriptThreadTable->setItem(row, 4, deviceItem);
            auto* detailItem = new QTableWidgetItem(detail);
            detailItem->setToolTip(detail);
            gscriptThreadTable->setItem(row, 5, detailItem);
        }
        gscriptThreadTable->setUpdatesEnabled(true);
    }
    refreshProgramRunSummary();
}

void RobotWindow::refreshProgramRunSummary()
{
    if (!m_programWorkers)
        return;
    const int active = std::count_if(GcodeScripts.cbegin(), GcodeScripts.cend(),
        [](GcodeScript* worker) { return worker && worker->IsRunning(); });
    const auto title = active ? tr("Workers (%1 running)").arg(active) : tr("Workers");
    if (m_programWorkers->text() != title)
        m_programWorkers->setText(title);
}

void RobotWindow::refreshProgramTargets()
{
    if (!m_programTarget)
        return;
    const QSignalBlocker block(m_programTarget);
    const auto saved = VariableManager::instance().getVarScoped(ProjectName, "Program.DefaultRobot");
    const QString previous = saved.isValid() ? saved.toString() : m_programTarget->currentData().toString();
    QList<QPair<QString, QString>> choices;
    for (const auto& id : std::as_const(m_inventoryIds)) {
        if (!id.startsWith("robot"))
            continue;
        const auto name = tr("Robot %1").arg(getIDfromName(id) + 1);
        choices.append({m_onlineDevices.contains(id) ? name : tr("%1 (offline)").arg(name), id});
    }
    if (choices.isEmpty())
        choices.append({tr("No robot"), QStringLiteral("unassigned")});
    if (saved.isValid() && !previous.isEmpty() && previous.startsWith("robot") &&
        std::none_of(choices.cbegin(), choices.cend(), [&previous](const auto& item) { return item.second == previous; }))
        choices.prepend({tr("Robot %1 (unavailable)").arg(getIDfromName(previous) + 1), previous});
    bool unchanged = choices.size() == m_programTarget->count();
    for (int i = 0; unchanged && i < choices.size(); ++i)
        unchanged = m_programTarget->itemText(i) == choices[i].first &&
                    m_programTarget->itemData(i).toString() == choices[i].second;
    if (!unchanged) {
        m_programTarget->clear();
        for (const auto& item : choices)
            m_programTarget->addItem(item.first, item.second);
    }
    m_programTarget->setCurrentIndex(qMax(0, m_programTarget->findData(previous)));
}

void RobotWindow::ShowGScriptTemplateWizard()
{
    if (!ui || !ui->pteGcodeArea || !canEditSelectedProgram())
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("New G-Script from template"));
    dialog.setMinimumWidth(520);
    QVBoxLayout* root = new QVBoxLayout(&dialog);
    QLabel* explanation = new QLabel(
        tr("Generate a safe starting point. Calibration variables, zones, poses and limits must still be verified on the real cell."),
        &dialog);
    explanation->setWordWrap(true);
    root->addWidget(explanation);

    QFormLayout* form = new QFormLayout;
    QComboBox* role = new QComboBox(&dialog);
    role->addItems({tr("Vision / tracking worker"), tr("Robot pick worker"), tr("Tabletop color sorting")});
    QSpinBox* trackingId = new QSpinBox(&dialog);
    trackingId->setRange(0, 999);
    QSpinBox* loopDelay = new QSpinBox(&dialog);
    loopDelay->setRange(0, 60000);
    loopDelay->setValue(10);
    loopDelay->setSuffix(tr(" ms"));
    QSpinBox* robotId = new QSpinBox(&dialog);
    robotId->setRange(0, 999);
    QSpinBox* typeFilter = new QSpinBox(&dialog);
    typeFilter->setRange(-1, 999999);
    typeFilter->setSpecialValueText(tr("Any type"));
    typeFilter->setValue(-1);
    QDoubleSpinBox* minX = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* maxX = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* minY = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* maxY = new QDoubleSpinBox(&dialog);
    for (QDoubleSpinBox* spin : {minX, maxX, minY, maxY}) {
        spin->setRange(-1000000.0, 1000000.0);
        spin->setDecimals(3);
        spin->setSuffix(tr(" mm"));
    }
    minX->setValue(-180.0);
    maxX->setValue(180.0);
    minY->setValue(300.0);
    maxY->setValue(450.0);
    QCheckBox* vacuumFeedback = new QCheckBox(tr("Require vacuum confirmation"), &dialog);
    QLineEdit* vacuumVariable = new QLineEdit(QStringLiteral("Vacuum.R0.OK"), &dialog);

    form->addRow(tr("Template"), role);
    form->addRow(tr("Tracking ID"), trackingId);
    form->addRow(tr("Vision loop delay"), loopDelay);
    form->addRow(tr("Robot ID"), robotId);
    form->addRow(tr("Object type"), typeFilter);
    form->addRow(tr("Claim min X"), minX);
    form->addRow(tr("Claim max X"), maxX);
    form->addRow(tr("Claim min Y"), minY);
    form->addRow(tr("Claim max Y"), maxY);
    form->addRow(QString(), vacuumFeedback);
    form->addRow(tr("Vacuum variable"), vacuumVariable);
    root->addLayout(form);

    const QList<QWidget*> robotFields = {
        robotId, typeFilter, minX, maxX, minY, maxY, vacuumFeedback, vacuumVariable
    };
    auto updateRole = [role, form, trackingId, loopDelay, robotFields, vacuumFeedback, vacuumVariable, explanation, this]() {
        const bool robotWorker = role->currentIndex() == 1;
        const bool tabletop = role->currentIndex() == 2;
        auto fields = robotFields;
        fields << trackingId << loopDelay;
        for (auto* field : fields) {
            field->setVisible(!tabletop);
            if (auto* label = form->labelForField(field)) label->setVisible(!tabletop);
        }
        explanation->setText(tabletop
            ? tr("Starts in camera-only mode. Set up Detector Tools and verify calibrated XY before enabling motion.")
            : tr("Generate a safe starting point. Calibration variables, zones, poses and limits must still be verified on the real cell."));
        loopDelay->setEnabled(!robotWorker);
        for (QWidget* field : robotFields)
            field->setEnabled(robotWorker);
        vacuumVariable->setEnabled(robotWorker && vacuumFeedback->isChecked());
    };
    connect(role, QOverload<int>::of(&QComboBox::currentIndexChanged),
            &dialog, [updateRole](int) { updateRole(); });
    connect(vacuumFeedback, &QCheckBox::toggled,
            &dialog, [updateRole](bool) { updateRole(); });
    connect(robotId, QOverload<int>::of(&QSpinBox::valueChanged),
            &dialog, [vacuumVariable](int id) {
        vacuumVariable->setText(QString("Vacuum.R%1.OK").arg(id));
    });
    updateRole();

    QDialogButtonBox* buttons = new QDialogButtonBox(
        QDialogButtonBox::Cancel | QDialogButtonBox::Ok, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Generate"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString generated;
    if (role->currentIndex() == 0) {
        generated = GScriptEditorSupport::visionTemplate(
            trackingId->value(), loopDelay->value());
    } else if (role->currentIndex() == 2) {
        QFile sample(QStringLiteral(":/script-example/robot-workshop/04-table-color-sort.gcode"));
        if (!sample.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("G-Script templates"), tr("The tabletop example is not available."));
            return;
        }
        generated = QString::fromUtf8(sample.readAll());
        generated.replace(QStringLiteral("\"detect0\""),
                          QStringLiteral("\"%1\"").arg(ui->cbSelectedDetecting->currentText()));
    } else {
        GScriptRobotTemplateOptions options;
        options.trackingId = trackingId->value();
        options.robotId = robotId->value();
        options.typeFilter = typeFilter->value();
        options.minX = minX->value();
        options.maxX = maxX->value();
        options.minY = minY->value();
        options.maxY = maxY->value();
        options.useVacuumFeedback = vacuumFeedback->isChecked();
        options.vacuumVariable = vacuumVariable->text();
        generated = GScriptEditorSupport::robotTemplate(options);
    }

    newProgramDocument(generated, tr("Untitled template"));
}

void RobotWindow::InitGScriptHelp()
{
    ui->verticalLayout_20->addWidget(new ProgrammingReference(
        PluginExtensionRegistry::instance().gscriptPrimitives(), ui->tab_3));
}

void RobotWindow::InitUIController()
{
    connect(&UpdateUITimer, &QTimer::timeout, this, &RobotWindow::UpdateRobotPositionToUI);
    UpdateUITimer.start(100);

    connect(ui->pbHome, &QPushButton::clicked, this, [=](){emit Send(DeviceManager::ROBOT, "G28");});    

    connect(ui->tbCopyRobotPosition, &QPushButton::clicked, [=]()
    {
        // Copy gi� tr? v�o clipboard
        QString text = QString("%1, %2, %3, %4, %5, %6").arg(ui->leX->text()).arg(ui->leY->text()).arg(ui->leZ->text()).arg(ui->leW->text()).arg(ui->leU->text()).arg(ui->leV->text());
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(text);
        
    });

    connect(ui->leX, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].X = ui->leX->text().toFloat();
//        UpdateVariable("X", QString::number(RobotParameters[RbID].X));
        emit Send(DeviceManager::ROBOT, QString("G01 X") + ui->leX->text());});
    connect(ui->leY, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].Y = ui->leY->text().toFloat();
//        UpdateVariable("Y", QString::number(RobotParameters[RbID].Y));
        emit Send(DeviceManager::ROBOT, QString("G01 Y") + ui->leY->text());});
    connect(ui->leZ, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].Z = ui->leZ->text().toFloat();
//        UpdateVariable("Z", QString::number(RobotParameters[RbID].Z));
        emit Send(DeviceManager::ROBOT, QString("G01 Z") + ui->leZ->text());});
    connect(ui->leW, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].W = ui->leW->text().toFloat();
//        UpdateVariable("W", QString::number(RobotParameters[RbID].W));
        emit Send(DeviceManager::ROBOT, QString("G01 W") + ui->leW->text());});
    connect(ui->leU, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].U = ui->leU->text().toFloat();
//        UpdateVariable("U", QString::number(RobotParameters[RbID].U));
        emit Send(DeviceManager::ROBOT, QString("G01 U") + ui->leU->text());});
    connect(ui->leV, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].V = ui->leV->text().toFloat();
//        UpdateVariable("V", QString::number(RobotParameters[RbID].V));
        emit Send(DeviceManager::ROBOT, QString("G01 V") + ui->leV->text());});

    RobotJogControls::bind(*ui,
        [this] { return RobotParameters[RbID].Step; },
        [this](float step) { RobotParameters[RbID].Step = step; },
        [this](QChar axis, float step) { MoveRobot(QString(axis), step); },
        [this](QChar axis, float increment) { Jogging(axis, increment); });
    connect(ui->leVelocity, &QLineEdit::returnPressed, this, &RobotWindow::UpdateVelocity);
    connect(ui->leAccel, &QLineEdit::returnPressed, this, &RobotWindow::UpdateAccel);
    connect(ui->leStartSpeed, &QLineEdit::returnPressed, this, &RobotWindow::UpdateStartSpeed);
    connect(ui->leEndSpeed, &QLineEdit::returnPressed, this, &RobotWindow::UpdateEndSpeed);
    connect(ui->leJerk, &QLineEdit::returnPressed, this, &RobotWindow::UpdateJerk);

}

void RobotWindow::InitEvents()
{
    // -------- Debug Log --------
//    connect(ui->tbExpandLogBox, &QToolButton::toggled, this, &RobotWindow::ExpandLogBox);


    // ----------GScript----------
    connect(ui->pbSaveGcode, SIGNAL(clicked(bool)), this, SLOT(SaveProgram()));


    connect(ui->pbExecuteGcodes, SIGNAL(clicked(bool)), this, SLOT(ExecuteProgram()));
    connect(ui->pbBlockly, &QToolButton::clicked, this, &RobotWindow::OpenBlocklyEditor);
    ui->pbBlockly->setVisible(false);
    connect(ui->pteGcodeArea, SIGNAL(textChanged()), this, SLOT(OnEditorTextChanged()));
    // ------------ Jogging -----------

    //---------- End effector -----------
	connect(ui->hsGripperAngle, SIGNAL(valueChanged(int)), this, SLOT(AdjustGripperAngle(int)));
	connect(ui->pbGrip, SIGNAL(clicked(bool)), this, SLOT(Grip()));
    for (auto* button : {ui->pbPump, ui->pbPumpX3})
        connect(button, &QPushButton::clicked, this, [this](bool confirmed) { SetPump(!confirmed); });
	connect(ui->pbLaser, SIGNAL(clicked(bool)), this, SLOT(SetLaser(bool)));

    //----- Delta X 3 IO -----
    connect(ui->cbX3D0, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));
    connect(ui->cbX3D1, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));
    connect(ui->cbX3D2, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));
    connect(ui->cbX3D3, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));

    connect(ui->pbReadI0X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadI1X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadI2X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadI3X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadA0X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadA1X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));

    //----- Delta X S IO -----
    connect(ui->cbD0, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD1, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD2, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD3, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD4, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD5, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD6, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD7, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));

    connect(ui->cbDx, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbRx, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));

    connect(ui->pbReadI0, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadI1, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadI2, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadI3, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadIx, SIGNAL(clicked()), this, SLOT(RequestValueInput()));

    connect(ui->pbReadA0, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadA1, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadAx, SIGNAL(clicked()), this, SLOT(RequestValueInput()));




    //------------- 2D control ----------------

    //------------- 3D control -------------------

#ifdef Q_OS_WIN
    #ifdef JOY_STICK
        //------------- Joystick -----------
        connect(joystick, SIGNAL(buttonEvent (const QJoystickButtonEvent&)), SLOT(ProcessJoystickButton(const QJoystickButtonEvent&)));
//        connect(joystick, SIGNAL(axisEvent(const QJoystickAxisEvent&)), SLOT(ProcessJoystickAxis(const QJoystickAxisEvent&)));
        connect(joystick, SIGNAL(POVEvent(const QJoystickPOVEvent&)), SLOT(ProcessJoystickPOV(const QJoystickPOVEvent&)));
    #endif
#endif
    //------------- Terminal ---------------
	connect(ui->leTerminal, SIGNAL(returnPressed()), this, SLOT(TerminalTransmit()));

    //------------- Connection --------------

    //------------- Gcode Editor -------------
	connect(ui->pbFormat, SIGNAL(clicked(bool)), this, SLOT(StandardFormatEditor()));
	connect(ui->pbOpenGcodeDocs, SIGNAL(clicked(bool)), this, SLOT(OpenGcodeReference()));

    connect(ui->cbGScriptEditorZoom, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RobotWindow::changeFontSize);

    //------------ Image Processing -----------


    connect(ui->pbRunExternalScript, SIGNAL(clicked(bool)), this, SLOT(RunExternalScript()));
    connect(ui->pbExternalScriptOpen, SIGNAL(clicked(bool)), this, SLOT(OpenExternalScriptFolder()));
    connect(ui->pbExternalScriptHelp, &QPushButton::clicked,
            this, &RobotWindow::OpenExternalVisionGuide);
    connect(ui->pbOpenScriptExample, &QPushButton::clicked,
            this, &RobotWindow::OpenExternalVisionExample);

    connect(ui->cbSourceForImageProvider, SIGNAL(currentIndexChanged(int)), this, SLOT(SelectImageProviderOption(int)));

//    SelectImageProviderOption(0);

    // -------- Point Tool -------

    connect(ui->tbCopyEncoderPosition, &QPushButton::clicked, [=]()
    {
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(ui->leEncoderCurrentPosition->text());

    });

    connect(ui->tbCopyTestTrackingPoint, &QPushButton::clicked, [=]()
    {
        // Copy gi� tr? v�o clipboard
        QString text = QString("%1, %2, %3").arg(ui->leTestTrackingPointX->text()).arg(ui->leTestTrackingPointY->text()).arg(ui->leTestTrackingPointZ->text());
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(text);

    });

    connect(ui->tbPasteTestTrackingPoint, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leTestTrackingPointX, ui->leTestTrackingPointY, ui->leTestTrackingPointZ);
        }
    });

    connect(ui->pbMoveTestTrackingPoint, &QPushButton::clicked, this, &RobotWindow::MoveTestTrackingPoint);

    connect(ui->tbAutoMove, &QToolButton::toggled, [=](bool checked)
    {
        if (TrackingManagerInstance && !TrackingManagerInstance->Trackings.isEmpty()) {
            QMetaObject::invokeMethod(
                TrackingManagerInstance->Trackings.at(0),
                "SetUpdateTestPoint", Qt::QueuedConnection,
                Q_ARG(bool, checked));
        }
    });

    connect(ui->pbCalculateMappingMatrixTool, SIGNAL(clicked(bool)), this, SLOT(CalculateMappingMatrixTool()));
    connect(ui->pbCalculateTestPoint, SIGNAL(clicked(bool)), this, SLOT(CalculateTestPoint()));
    connect(ui->pbCalVector, SIGNAL(clicked(bool)), this, SLOT(CalculateVector()));

    connect(ui->pbAnglePoint1, &QPushButton::clicked, [=](){
        if (m_pointToolController) {
            m_pointToolController->setCurrentRobotPosition(ui->leVectorPoint1X, ui->leVectorPoint1Y, ui->leVectorPoint1Z);
        }
    });
    connect(ui->pbAnglePoint2, &QPushButton::clicked, [=](){
        if (m_pointToolController) {
            m_pointToolController->setCurrentRobotPosition(ui->leVectorPoint2X, ui->leVectorPoint2Y, ui->leVectorPoint2Z);
        }
    });

    connect(ui->tbPasteVectorPoint1, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leVectorPoint1X, ui->leVectorPoint1Y, ui->leVectorPoint1Z);
        }
    });

    connect(ui->tbPasteVectorPoint2, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leVectorPoint2X, ui->leVectorPoint2Y, ui->leVectorPoint2Z);
        }
    });

    connect(ui->tbPasteSourcePoint1, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingSourcePoint1X, ui->leMappingSourcePoint1Y, nullptr);
        }
    });
    connect(ui->tbPasteSourcePoint2, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingSourcePoint2X, ui->leMappingSourcePoint2Y, nullptr);
        }
    });
    connect(ui->tbPasteDestinationPoint1, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingDestinationPoint1X, ui->leMappingDestinationPoint1Y, nullptr);
        }
    });
    connect(ui->tbPasteDestinationPoint2, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingDestinationPoint2X, ui->leMappingDestinationPoint2Y, nullptr);
        }
    });


    // ---- Object Detector Add Object Panel ----
    connect(ui->pbAddObjectHere, &QPushButton::clicked, this, &RobotWindow::AddObjectAtPosition);
    connect(ui->pbAddRandomObject, &QPushButton::clicked, this, &RobotWindow::AddRandomObject);
    connect(ui->pbClearAllObjects, &QPushButton::clicked, this, &RobotWindow::ClearAllTrackedObjects);
    connect(ui->pbEncoderPickProbe, &QPushButton::clicked, this, &RobotWindow::openEncoderPickProbe);

    // ---- Setting ----

    //----------- Camera -----------


    //---------- Menu -----------

    //----------- Drawing -----------
	connect(ui->pbOpenPicture, SIGNAL(clicked(bool)), DeltaDrawingExporter, SLOT(OpenImage()));
	connect(ui->pbPainting, SIGNAL(clicked(bool)), DeltaDrawingExporter, SLOT(ConvertToDrawingArea()));

	connect(ui->pbDrawLine, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectLineTool()));
	connect(ui->pbDrawRectangle, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectRectangleTool()));
	connect(ui->pbDrawCircle, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectCircleTool()));
	connect(ui->pbDrawArc, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectArcTool()));
	connect(ui->pbZoomIn, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectZoomInTool()));
	connect(ui->pbZoomOut, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectZoomOutTool()));
    connect(ui->pbEraserAll, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(EraserAll()));
	connect(ui->pbCursor, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectCursor()));

    connect(ui->pbExportDrawingGcodes, SIGNAL(clicked(bool)), DeltaDrawingExporter, SLOT(ExportGcodes()));
    connect(ui->pbGetPlaneAPoint, &QPushButton::clicked, [=]()
    {
        pastePointValues(ui->leADrawingPoint);
    });
    connect(ui->pbGetPlaneBPoint, &QPushButton::clicked, [=]()
    {
        pastePointValues(ui->leBDrawingPoint);
    });
    connect(ui->pbGetPlaneCPoint, &QPushButton::clicked, [=]()
    {
        pastePointValues(ui->leCDrawingPoint);
    });


}

void RobotWindow::DisablePositionUpdatingEvents()
{
    ui->leX->blockSignals(true);
    ui->leY->blockSignals(true);
    ui->leZ->blockSignals(true);
    ui->leW->blockSignals(true);
    ui->leU->blockSignals(true);
    ui->leV->blockSignals(true);

    ui->leVelocity->blockSignals(true);
    ui->leAccel->blockSignals(true);
    ui->leStartSpeed->blockSignals(true);
    ui->leEndSpeed->blockSignals(true);
}

void RobotWindow::EnablePositionUpdatingEvents()
{
    ui->leX->blockSignals(false);
    ui->leY->blockSignals(false);
    ui->leZ->blockSignals(false);
    ui->leW->blockSignals(false);
    ui->leU->blockSignals(false);
    ui->leV->blockSignals(false);  

    ui->leVelocity->blockSignals(false);
    ui->leAccel->blockSignals(false);
    ui->leStartSpeed->blockSignals(false);
    ui->leEndSpeed->blockSignals(false);
}


void RobotWindow::ExportBlocklyToGcode()
{
	/*QWebEnginePage* clone = new QWebEnginePage();
	
	ui->wevBlockly->page()->runJavaScript("document.getElementsByTagName(\"body\")[0].innerHTML = document.getElementById(\"content_javascript\").innerText");

	ui->wevBlockly->page()->toPlainText([this](const QString &result)
	{
		ui->pteGcodeArea->setText(result);
	});*/
}

void RobotWindow::OpenBlocklyEditor()
{
    if (m_programModes && m_programPage && m_programModes->count() > 1) {
        ui->twModule->setCurrentWidget(m_programPage);
        m_programModes->setCurrentIndex(1);
        return;
    }
    QMessageBox::information(
        this, tr("Block Programming"),
        tr("Block Programming is experimental and disabled. Enable it in the Plugin Manager, then restart Delta X Software."));
}

void RobotWindow::ExecuteRequestsFromExternal(QString request)
{
	request = request.replace("\n", "");
	request = request.replace("\r", "");

	if (request == "Execute All")
	{
        return;
	}

    QStringList paras = request.split(" ");

    for (int i = 0; i < paras.length() - 1; i++)
    {
        if (paras[i] == "Move")
        {
            if (paras[i + 1] == "Up")
            {
                ui->tbStepZPlus->click();
            }
            if (paras[i + 1] == "Down")
            {
                ui->tbStepZMinus->click();
            }
            if (paras[i + 1] == "Left")
            {
                ui->tbStepXMinus->click();
            }
            if (paras[i + 1] == "Right")
            {
                ui->tbStepXPlus->click();
            }
            if (paras[i + 1] == "Forward")
            {
                ui->tbStepYPlus->click();
            }
            if (paras[i + 1] == "Backward")
            {
                ui->tbStepYMinus->click();
            }
            if (paras[i + 1] == "Home")
            {
                ui->pbHome->click();
            }

            if (paras[i + 1] == "Demo")
            {

                DoADemo();
            }
        }

        if (paras[i] == "Change")
        {
            if (paras[i + 1] == "Division" && i + 2 < paras.size())
            {
                RobotParameters[RbID].Step = paras[i + 2].toFloat();
                RobotJogControls::displayStep(*ui, RobotParameters[RbID].Step);
            }

            if (paras[i + 1] == "ConveyorPosition")
            {
                ui->leConveyorXPosition->setText(paras[i + 2]);
                emit ui->leConveyorXPosition->returnPressed();
            }
        }

        if (paras[i] == "Update")
        {
            if (paras[i + 1] == "ConveyorCalibPoint1")
            {

            }
            if (paras[i + 1] == "ConveyorCalibPoint2")
            {

            }
        }

        if (paras[i] == "Add")
        {
            if (paras[i + 1] == "Gcode")
            {
                if (paras[i + 2] == "G01")
                {
                    QString gcode = QString("G01 X%1 Y%2 Z%3").arg(RobotParameters[RbID].X).arg(RobotParameters[RbID].Y).arg(RobotParameters[RbID].Z);

                    AddGcodeLine(gcode);
                }

                if (paras[i + 2] == "M03")
                {
                    QString gcode = QString("M03 %1").arg(paras[i + 3]);

                    AddGcodeLine(gcode);
                }

                if (paras[i + 2] == "M05")
                {
                    QString gcode = QString("M05 %1").arg(paras[i + 3]);

                    AddGcodeLine(gcode);
                }
            }
        }

        if (paras[i] == "Send")
        {
            if (paras[i + 1] == "Robot")
            {
                QString gcode = paras[i + 2];
                for (int j = i + 3; j < paras.count(); j++)
                {
                    gcode += QString(" ") + paras[j];
                }

                emit Send(DeviceManager::ROBOT, gcode);
            }
        }
    }


}

void RobotWindow::AddGcodeLine(QString gcode)
{
    if (!gcode.endsWith(QLatin1Char('\n')))
        gcode += QLatin1Char('\n');

    ui->pteGcodeArea->moveCursor (QTextCursor::End);
    ui->pteGcodeArea->insertPlainText(gcode);
    ui->pteGcodeArea->moveCursor(QTextCursor::End);
}

void RobotWindow::LoadGcodeFromFileToEditor(const QModelIndex &index)
{
    const QString filePath = explorerModel.filePath(index);
    if (!QFileInfo(filePath).isFile())
        return;
    auto* worker = GcodeScripts.value(ui->cbProgramThreadID->currentIndex());
    if (worker && QFileInfo(worker->GetProgramPath()) == QFileInfo(filePath))
        return;
    LoadGcode(filePath);
}

bool RobotWindow::canEditSelectedProgram() const
{
    return canEditProgramWorker(ui->cbProgramThreadID->currentIndex());
}

bool RobotWindow::canEditProgramWorker(int workerIndex) const
{
    auto* worker = GcodeScripts.value(workerIndex);
    return worker && !worker->IsRunning() && !m_pendingGScriptStarts.contains(workerIndex);
}

bool RobotWindow::prepareProgramReplacement()
{
    if (!canEditSelectedProgram()) {
        statusBar()->showMessage(tr("Select an idle worker to open or create a program."), 5000);
        return false;
    }
    if (!hasUnsavedGcodeText())
        return true;
    const auto answer = QMessageBox::question(this, tr("Unsaved program"),
        tr("Save your changes before replacing this program?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return (answer == QMessageBox::Discard || (answer == QMessageBox::Save && saveProgramDocument(false))) &&
           canEditSelectedProgram();
}

void RobotWindow::openProgramDialog()
{
    if (!canEditSelectedProgram()) {
        statusBar()->showMessage(tr("Select an idle worker to open a program."), 5000);
        return;
    }
    const QString path = QFileDialog::getOpenFileName(this, tr("Open program"),
        ui->leGcodeExplorer->text(), tr("G-Script programs (*.gcode *.gscript *.nc *.dtgc *.txt);;All files (*)"));
    if (!path.isEmpty())
        LoadGcode(path);
}

void RobotWindow::LoadGcode(QString filePath)
{
    const int threadId = ui->cbProgramThreadID->currentIndex();
    if (!GcodeScripts.value(threadId) || !prepareProgramReplacement() ||
        threadId != ui->cbProgramThreadID->currentIndex())
        return;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Open program"), file.errorString());
        return;
    }
    QTextStream stream(&file);
    const QString content = stream.readAll();
    if (file.error() != QFile::NoError) {
        QMessageBox::warning(this, tr("Open program"), file.errorString());
        return;
    }
    const QFileInfo info(file);
    GcodeScripts.at(threadId)->SetGcodeScript(content);
    GcodeScripts.at(threadId)->SetProgramPath(info.absoluteFilePath());
    ui->pteGcodeArea->setPlainText(content);
    ui->twGcodeEditor->setTabText(0, info.fileName());
    ui->leGcodeExplorer->setText(info.absolutePath());
    ui->tvGcodeExplorer->setRootIndex(explorerModel.index(info.absolutePath()));
    ProgramStartPage::rememberFile(ProjectName, info.absoluteFilePath(), threadId);
    if (m_programEditorStack) m_programEditorStack->setCurrentIndex(1);
    markGcodeEditorClean();
    ui->pteGcodeArea->setFocus();
}

void RobotWindow::newProgramDocument(const QString& source, const QString& title)
{
    if (!prepareProgramReplacement())
        return;
    auto* worker = GcodeScripts.value(ui->cbProgramThreadID->currentIndex());
    if (!worker)
        return;
    worker->SetProgramPath(QString());
    worker->SetGcodeScript(source);
    ui->pteGcodeArea->setPlainText(source);
    ui->twGcodeEditor->setTabText(0, title);
    m_cleanGcodeText.clear();
    updateProgramTitle();
    m_programEditorStack->setCurrentIndex(1);
    ui->pteGcodeArea->setFocus();
}

void RobotWindow::setupProgramStart()
{
    auto* layout = ui->verticalLayout;
    m_programEditorStack = new QStackedWidget(ui->tGcodeEditor);
    auto* start = new ProgramStartPage;
    auto* editor = new QWidget(m_programEditorStack);
    editor->setObjectName("programEditorWorkspace");
    auto* editorLayout = new QVBoxLayout(editor);
    editorLayout->setContentsMargins(4, 4, 4, 4);
    editorLayout->setSpacing(6);
    // Keep the legacy widgets for compatibility with the generated UI and plugins,
    // but only mount the controls that belong to the new workspace.
    for (auto* part : {ui->robotTitile_16, ui->frame_53}) {
        layout->removeWidget(part);
        part->hide();
    }
    const auto makeButton = [editor](const QString& text, const char* name) {
        auto* button = new QPushButton(text, editor);
        button->setObjectName(QString::fromLatin1(name));
        return button;
    };
    auto* fileRow = new QHBoxLayout;
    auto* files = new QToolButton(editor);
    files->setObjectName("programFilesToggle");
    files->setText(tr("Files"));
    files->setCheckable(true);
    files->setToolTip(tr("Show or hide the program file browser"));
    m_programTitle = new QLabel(tr("Untitled"), editor);
    m_programTitle->setObjectName("programDocumentTitle");
    m_programTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto titleFont = m_programTitle->font();
    titleFont.setBold(true);
    m_programTitle->setFont(titleFont);
    const auto createBlankProgram = [this] { newProgramDocument({}, tr("Untitled")); };
    auto* newProgram = makeButton(tr("New program"), "programNew");
    UiTheme::setControlRole(newProgram, QStringLiteral("primary"));
    newProgram->setToolTip(tr("Create a new program (%1)")
        .arg(QKeySequence(QKeySequence::New).toString(QKeySequence::NativeText)));
    auto* open = makeButton(tr("Open…"), "programOpen");
    ui->pbSaveGcode->setText(tr("Save"));
    ui->pbSaveGcode->setAccessibleName(tr("Save program"));
    ui->pbSaveGcode->setToolButtonStyle(Qt::ToolButtonTextOnly);
    ui->pbSaveGcode->setToolTip(tr("Save program (Ctrl+S)"));
    ui->pbSaveGcode->setAutoRaise(false);
    ui->pbSaveGcode->setMaximumWidth(QWIDGETSIZE_MAX);
    ui->pbSaveGcode->setMinimumWidth(58);
    auto* more = new QToolButton(editor);
    more->setObjectName("programMore");
    more->setText(tr("More"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* commands = new QMenu(more);
    commands->addAction(tr("New from template…"), this, &RobotWindow::ShowGScriptTemplateWizard);
    commands->addAction(tr("Save as…"), this, [this] { saveProgramDocument(true); });
    commands->addSeparator();
    commands->addAction(tr("Format code"), this, [this] { if (canEditSelectedProgram()) StandardFormatEditor(); });
    commands->addAction(tr("Validate syntax"), this, &RobotWindow::ValidateGScriptNow);
    m_runCurrentProgramLine = commands->addAction(tr("Run current line…"), this, &RobotWindow::runCurrentProgramLine);
    commands->addSeparator();
    commands->addAction(tr("G-Script reference"), this, [this] {
        QDialog reference(this);
        reference.setWindowTitle(tr("G-Script reference"));
        reference.resize(760, 620);
        auto* root = new QVBoxLayout(&reference);
        root->addWidget(new ProgrammingReference(
            PluginExtensionRegistry::instance().gscriptPrimitives(), &reference), 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &reference);
        connect(buttons, &QDialogButtonBox::rejected, &reference, &QDialog::reject);
        root->addWidget(buttons);
        reference.exec();
    });
    connect(commands, &QMenu::aboutToShow, this, [this] {
        m_runCurrentProgramLine->setEnabled(canEditSelectedProgram() &&
                                          !ui->pteGcodeArea->textCursor().block().text().trimmed().isEmpty());
    });
    more->setMenu(commands);
    fileRow->addWidget(files);
    fileRow->addWidget(m_programTitle, 1);
    auto* findButton = makeButton(tr("Find"), "programFind");
    findButton->setToolTip(tr("Find in this program (Ctrl+F)"));
    for (auto* button : {static_cast<QWidget*>(newProgram), static_cast<QWidget*>(open),
                         static_cast<QWidget*>(ui->pbSaveGcode),
                         static_cast<QWidget*>(findButton), static_cast<QWidget*>(more)})
        fileRow->addWidget(button);
    editorLayout->addLayout(fileRow);
    connect(newProgram, &QPushButton::clicked, this, createBlankProgram);
    connect(open, &QPushButton::clicked, this, &RobotWindow::openProgramDialog);

    auto* findBar = new QWidget(editor);
    findBar->setObjectName("programFindBar");
    auto* findLayout = new QHBoxLayout(findBar);
    findLayout->setContentsMargins(0, 0, 0, 0);
    auto* query = new ProgramFindEdit(findBar);
    query->setObjectName("programFindQuery");
    query->setPlaceholderText(tr("Find text"));
    query->setAccessibleName(tr("Find in program"));
    auto* previousMatch = new QPushButton(tr("Previous"), findBar);
    auto* nextMatch = new QPushButton(tr("Next"), findBar);
    auto* closeFind = new QPushButton(tr("Close"), findBar);
    auto* findStatus = new QLabel(findBar);
    findStatus->setObjectName("programFindStatus");
    findLayout->addWidget(query, 1);
    findLayout->addWidget(findStatus);
    findLayout->addWidget(previousMatch);
    findLayout->addWidget(nextMatch);
    findLayout->addWidget(closeFind);
    findBar->hide();
    const auto showFind = [findBar, query, this] {
        const auto selection = ui->pteGcodeArea->textCursor().selectedText();
        if (!selection.isEmpty() && !selection.contains(QChar::ParagraphSeparator))
            query->setText(selection);
        findBar->show();
        query->setFocus();
        query->selectAll();
    };
    const auto search = [this, query, findStatus](bool reverse) {
        if (query->text().isEmpty())
            return;
        auto* text = ui->pteGcodeArea;
        const auto flags = reverse ? QTextDocument::FindFlags(QTextDocument::FindBackward)
                                   : QTextDocument::FindFlags();
        auto result = text->document()->find(query->text(), text->textCursor(), flags);
        if (result.isNull()) {
            QTextCursor edge(text->document());
            edge.movePosition(reverse ? QTextCursor::End : QTextCursor::Start);
            result = text->document()->find(query->text(), edge, flags);
        }
        findStatus->setText(result.isNull() ? tr("No match") : QString());
        if (!result.isNull()) {
            text->setTextCursor(result);
            text->ensureCursorVisible();
        }
    };
    const auto hideFind = [this, findBar] { findBar->hide(); ui->pteGcodeArea->setFocus(); };
    connect(findButton, &QPushButton::clicked, this, showFind);
    connect(query, &QLineEdit::returnPressed, this, [search] { search(false); });
    connect(query, &QLineEdit::textChanged, findStatus, &QLabel::clear);
    connect(previousMatch, &QPushButton::clicked, this, [search] { search(true); });
    connect(nextMatch, &QPushButton::clicked, this, [search] { search(false); });
    connect(closeFind, &QPushButton::clicked, this, hideFind);
    query->closeSearch = hideFind;

    auto* runRow = new QHBoxLayout;
    runRow->addWidget(new QLabel(tr("Worker"), editor));
    runRow->addWidget(ui->cbProgramThreadID);
    ui->cbProgramThreadID->setAccessibleName(tr("Program worker"));
    m_programWorkers = makeButton(tr("Workers"), "programWorkersButton");
    runRow->addWidget(m_programWorkers);
    runRow->addStretch();
    runRow->addWidget(new QLabel(tr("Default robot"), editor));
    m_programTarget = new QComboBox(editor);
    m_programTarget->setObjectName("programDefaultRobot");
    m_programTarget->setAccessibleName(tr("Default robot"));
    m_programTarget->setToolTip(tr("Target for robot commands without an explicit device ID."));
    runRow->addWidget(m_programTarget);
    runRow->addWidget(ui->pbExecuteGcodes);
    editorLayout->addLayout(runRow);
    editorLayout->addWidget(m_programStatusBar);
    editorLayout->addWidget(findBar);
    connect(m_programWorkers, &QPushButton::clicked, this, [this] {
        gscriptDetailsButton->setChecked(true);
        gscriptInspectionTabs->setCurrentWidget(gscriptThreadTable->parentWidget());
    });
    connect(m_programTarget, qOverload<int>(&QComboBox::activated), this, [this] {
        auto& vars = VariableManager::instance();
        vars.updateVarScoped(ProjectName, "Program.DefaultRobot", m_programTarget->currentData());
        vars.scheduleSave();
    });
    refreshProgramTargets();

    auto* split = new QSplitter(Qt::Horizontal, editor);
    split->setChildrenCollapsible(false);
    auto* browser = new QWidget(split);
    browser->setObjectName("programFilesPane");
    browser->setMinimumWidth(160);
    browser->setMaximumWidth(390);
    auto* browserLayout = new QVBoxLayout(browser);
    browserLayout->setContentsMargins(0, 0, 4, 0);
    auto* folderRow = new QHBoxLayout;
    folderRow->addWidget(ui->tbBackGcodeFolder);
    folderRow->addWidget(ui->tbOpenGcodePath);
    folderRow->addWidget(ui->leGcodeExplorer, 1);
    ui->tbBackGcodeFolder->setToolTip(tr("Parent folder"));
    ui->tbOpenGcodePath->setToolTip(tr("Choose program folder"));
    ui->leGcodeExplorer->setReadOnly(true);
    ui->leGcodeExplorer->setMinimumWidth(35);
    browserLayout->addLayout(folderRow);
    ui->tvGcodeExplorer->setToolTip(tr("Click a file to open it."));
    browserLayout->addWidget(ui->tvGcodeExplorer, 1);
    split->addWidget(browser);
    split->addWidget(ui->twGcodeEditor);
    ui->twGcodeEditor->tabBar()->hide();
    ui->pteGcodeArea->setMinimumSize(180, 130);
    ui->pteGcodeArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    ui->pteGcodeArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    split->setStretchFactor(1, 1);
    split->setSizes({210, 780});
    editorLayout->addWidget(split, 1);
    const auto filesKey = QStringLiteral("ProgramEditor/FilesVisible/") + ProjectName;
    const bool filesVisible = QSettings().value(filesKey, false).toBool();
    browser->setVisible(filesVisible);
    files->setChecked(filesVisible);
    connect(files, &QToolButton::toggled, editor, [browser, filesKey](bool visible) {
        browser->setVisible(visible);
        QSettings().setValue(filesKey, visible);
    });
    ui->tvGcodeExplorer->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->tvGcodeExplorer, &QTreeView::customContextMenuRequested, this, [this](const QPoint& point) {
        const auto index = ui->tvGcodeExplorer->indexAt(point);
        if (!index.isValid() || !QFileInfo(explorerModel.filePath(index)).isFile())
            return;
        ui->tvGcodeExplorer->setCurrentIndex(index);
        QMenu menu(this);
        menu.addAction(tr("Open"), this, [this, index] { LoadGcodeFromFileToEditor(index); });
        menu.addAction(tr("Delete file…"), this, &RobotWindow::DeleteGcodeFile);
        menu.exec(ui->tvGcodeExplorer->viewport()->mapToGlobal(point));
    });
    const auto addShortcut = [this](const QKeySequence& keys, auto action) {
        auto* shortcut = new QShortcut(keys, ui->tGcodeEditor);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, action);
    };
    addShortcut(QKeySequence::New, createBlankProgram);
    addShortcut(QKeySequence::Open, &RobotWindow::openProgramDialog);
    addShortcut(QKeySequence::Find, [this, showFind] {
        if (m_programEditorStack->currentIndex() == 1) showFind();
    });
    addShortcut(QKeySequence::Save, [this] {
        if (m_programEditorStack->currentIndex() == 1) SaveProgram();
    });
    addShortcut(QKeySequence::SaveAs, [this] {
        if (m_programEditorStack->currentIndex() == 1) saveProgramDocument(true);
    });
    m_programEditorStack->addWidget(start);
    m_programEditorStack->addWidget(editor);
    layout->addWidget(m_programEditorStack);
    UiTheme::prepareForm(editor);
    connect(start, &ProgramStartPage::openRequested, this, &RobotWindow::openProgramDialog);
    connect(start, &ProgramStartPage::exampleRequested, this, [this] {
        newProgramDocument(ProgramStartPage::exampleSource(), tr("First program"));
    });
    connect(start, &ProgramStartPage::blankRequested, this, createBlankProgram);
    QStringList unavailable;
    const auto savedFiles = ProgramStartPage::savedFiles(ProjectName);
    for (auto it = savedFiles.cbegin(); it != savedFiles.cend(); ++it) {
        const int worker = it.key();
        const auto& path = it.value();
        if (path.isEmpty())
            continue;
        if (!QFileInfo(path).isFile() || !QFileInfo(path).isReadable()) {
            unavailable.append(QDir::toNativeSeparators(path));
            continue;
        }
        while (GcodeScripts.size() <= worker)
            AddScriptThread();
        ui->cbProgramThreadID->setCurrentIndex(worker);
        LoadGcode(path);
    }
    ui->cbProgramThreadID->setCurrentIndex(0);
    if (!unavailable.isEmpty())
        statusBar()->showMessage(tr("Program files unavailable: %1").arg(unavailable.join(", ")), 12000);
    updateProgramTitle();
}

void RobotWindow::SelectGcodeExplorer()
{
    const QString path = defaultGcodeDirectory();

    QString dir = QFileDialog::getExistingDirectory(this, tr("Open G-code program directory"),
                                                 path,
                                                 QFileDialog::ShowDirsOnly
                                                 | QFileDialog::DontResolveSymlinks);

    if (dir != "")
    {
        ui->leGcodeExplorer->setText(dir);
        ui->tvGcodeExplorer->setRootIndex(explorerModel.index(dir));
    }
}

void RobotWindow::BackParentExplorer()
{
    QModelIndex rootIndex = ui->tvGcodeExplorer->rootIndex();
    QModelIndex parentIndex = rootIndex.parent();
    if (parentIndex.isValid())
    {
        ui->leGcodeExplorer->setText(explorerModel.filePath(parentIndex));
        ui->tvGcodeExplorer->setRootIndex(parentIndex);
    }
}

void RobotWindow::CreateNewGcodeFile()
{
    const QString fileName = QInputDialog::getText(nullptr,
                                                   tr("Enter the file name you want to create"),
                                                   tr("Gcode file name:"),
                                                   QLineEdit::Normal,
                                                   QString(),
                                                   nullptr,
                                                   Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);

    // L?y du?ng d?n d?n thu m?c dang ch?n tr�n dir view

    if (fileName == "")
        return;

    QString content = "G28\n";

    SaveGcodeFile(fileName, content);
}

QString RobotWindow::SaveGcodeFile(QString fileName, QString content)
{
    fileName = fileName.trimmed();
    if (fileName.isEmpty())
        return QString();

    QModelIndex index = ui->tvGcodeExplorer->currentIndex();
    QString path = explorerModel.filePath(index);

    if (path == "")
    {
        path = ui->leGcodeExplorer->text();
    }
    else
    {
        QFileInfo fileInfo(path);
        if (fileInfo.isFile())
            path = fileInfo.absolutePath();
    }

    // T?o d?i tu?ng QFile d? t?o file m?i v� m? file d? vi?t d? li?u v�o
    QFile file(path + QString("/") + fileName);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        QTextStream out(&file);
        out << content;
        file.close();
        return QFileInfo(file).absoluteFilePath();
    }
    return QString();
}

void RobotWindow::RefreshExplorer()
{
    ui->tvGcodeExplorer->setRootIndex(explorerModel.index(ui->leGcodeExplorer->text()));
}

void RobotWindow::DeleteGcodeFile()
{
    const QFileInfo file(explorerModel.filePath(ui->tvGcodeExplorer->currentIndex()));
    if (!file.isFile())
        return;
    if (std::any_of(GcodeScripts.cbegin(), GcodeScripts.cend(), [&file](GcodeScript* worker) {
        return worker && QFileInfo(worker->GetProgramPath()) == file;
    })) {
        statusBar()->showMessage(tr("Open a different program before deleting this file."), 5000);
        return;
    }
    if (QMessageBox::warning(this, tr("Delete file"), tr("Move %1 to the trash?").arg(file.fileName()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes) {
        QFile trash(file.absoluteFilePath());
        if (!trash.moveToTrash())
            QMessageBox::warning(this, tr("Could not delete file"), trash.errorString());
    }
}

void RobotWindow::ChangeSelectedEditorThread(int id)
{
    if (id == GcodeScripts.size() && id >= 0) {
        AddScriptThread();
    }

    LoadScriptThread();
}

void RobotWindow::SetRobotState(bool isHold)
{
    if (isHold && ui->cbRobotModel->currentText() == "Delta X 2") {
        const QSignalBlocker blocker(ui->tbDisableRobot);
        ui->tbDisableRobot->setChecked(false);
        statusBar()->showMessage(tr("Use Home to enable the motors on this Delta X 2 firmware."), 8000);
        return;
    }
    if (isHold == false)
    {
        emit Send(DeviceManager::ROBOT, "M84");
    }
    else
    {
        emit Send(DeviceManager::ROBOT, "M85");
    }
}

void RobotWindow::RequestPosition()
{
    emit Send(DeviceManager::ROBOT, "Position");
}

void RobotWindow::closeEvent(QCloseEvent * event)
{
    auto* manager = SoftwareManager::GetInstance()->SoftwareProjectManager;
    QList<RobotWindow*> projects = manager ? manager->RobotWindows : QList<RobotWindow*>{};
    if (!projects.contains(this))
        projects.append(this);
    if (!confirmCloseWithPrograms(this, projects, tr("Close software"),
                                  tr("Do you want to close the software?"))) {
        event->ignore();
        return;
    }
    for (auto* project : projects)
        if (project)
            project->flushPendingUpdates();
    VariableManager::instance().saveToQSettings();
    qApp->exit();
    event->accept();
}

QVariantList RobotWindow::pluginGScriptWorkers(QString* error) const
{
    if (QThread::currentThread() != thread()) {
        QVariantList result;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            const_cast<RobotWindow*>(this),
            [this, &result, &nestedError]() {
                result = pluginGScriptWorkers(&nestedError);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not query G-Script workers");
        if (error)
            *error = nestedError;
        return result;
    }

    auto stateName = [](GcodeScript::ExecutionState state) {
        switch (state) {
        case GcodeScript::ExecutionState::Idle: return QStringLiteral("Idle");
        case GcodeScript::ExecutionState::Validating: return QStringLiteral("Validating");
        case GcodeScript::ExecutionState::Running: return QStringLiteral("Running");
        case GcodeScript::ExecutionState::WaitingForDevice: return QStringLiteral("WaitingForDevice");
        case GcodeScript::ExecutionState::WaitingForTimer: return QStringLiteral("WaitingForTimer");
        case GcodeScript::ExecutionState::WaitingForCondition: return QStringLiteral("WaitingForCondition");
        case GcodeScript::ExecutionState::Stopping: return QStringLiteral("Stopping");
        case GcodeScript::ExecutionState::Completed: return QStringLiteral("Completed");
        case GcodeScript::ExecutionState::Faulted: return QStringLiteral("Faulted");
        case GcodeScript::ExecutionState::Failed: return QStringLiteral("Failed");
        }
        return QStringLiteral("Unknown");
    };

    QVariantList result;
    for (int index = 0; index < GcodeScripts.size(); ++index) {
        GcodeScript* worker = GcodeScripts.at(index);
        if (!worker)
            continue;
        const QString source = worker->GetGcodeScript();
        result.append(QVariantMap{
            {QStringLiteral("index"), index},
            {QStringLiteral("id"), worker->ID},
            {QStringLiteral("state"), stateName(worker->State())},
            {QStringLiteral("running"), worker->IsRunning()},
            {QStringLiteral("sourceLength"), source.size()},
        });
    }
    return result;
}

QVariantList RobotWindow::pluginValidateGScript(const QString& source,
                                                QString*) const
{
    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(source);
    QVariantList result;
    for (const GScriptDiagnostic& diagnostic : analysis.diagnostics) {
        result.append(QVariantMap{
            {QStringLiteral("severity"), diagnostic.severityName()},
            {QStringLiteral("code"), diagnostic.code},
            {QStringLiteral("line"), diagnostic.line},
            {QStringLiteral("column"), diagnostic.column},
            {QStringLiteral("message"), diagnostic.message},
            {QStringLiteral("hint"), diagnostic.hint},
        });
    }
    return result;
}

bool RobotWindow::pluginLoadGScript(int workerIndex, const QString& source,
                                    QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this,
            [this, workerIndex, source, &result, &nestedError]() {
                result = pluginLoadGScript(workerIndex, source, &nestedError);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not access the G-Script editor");
        if (error)
            *error = nestedError;
        return invoked && result;
    }

    const int selected = ui && ui->cbProgramThreadID
        ? ui->cbProgramThreadID->currentIndex() : -1;
    const int index = workerIndex < 0 ? selected : workerIndex;
    if (index < 0 || index >= GcodeScripts.size()) {
        if (error)
            *error = QStringLiteral("G-Script worker index is out of range");
        return false;
    }
    GcodeScript* worker = GcodeScripts.at(index);
    if (!worker || worker->IsRunning()) {
        if (error)
            *error = QStringLiteral("cannot replace a running G-Script worker");
        return false;
    }
    worker->SetGcodeScript(source);
    if (index == selected && ui && ui->pteGcodeArea) {
        ui->pteGcodeArea->setPlainText(source);
        ui->pteGcodeArea->moveCursor(QTextCursor::Start);
        ValidateGScriptNow();
    }
    return true;
}

bool RobotWindow::pluginRunGScript(int workerIndex, const QString& source,
                                   QString* error)
{
    return startGScript(workerIndex, source, error);
}

bool RobotWindow::requestRobotAutoConnect(QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this, [this, &result, &nestedError]() {
                result = requestRobotAutoConnect(&nestedError);
            }, Qt::BlockingQueuedConnection);
        if (error)
            *error = invoked ? nestedError : QStringLiteral("could not access the robot connection UI");
        return invoked && result;
    }
    if (!ui || !ui->pbConnectRobot || !ui->cbSelectedRobot) {
        if (error)
            *error = QStringLiteral("robot connection controls are unavailable");
        return false;
    }
    if (robotConnected())
        return true;
    const QString robotId = ui->cbSelectedRobot->currentText().trimmed();
    if (robotId.isEmpty() || m_removedSerialDevices.contains(robotId)) {
        if (error)
            *error = QStringLiteral("no robot is selected");
        return false;
    }
    emit ChangeDeviceState(robotId, true, QStringLiteral("auto"), savedSerialBaudrate(robotId));
    return true;
}

bool RobotWindow::resetCellFault(bool operatorConfirmedSafe, QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this, [this, operatorConfirmedSafe, &result, &nestedError]() {
                result = resetCellFault(operatorConfirmedSafe, &nestedError);
            }, Qt::BlockingQueuedConnection);
        if (error)
            *error = invoked ? nestedError : QStringLiteral("could not access the cell supervisor");
        return invoked && result;
    }
    if (!operatorConfirmedSafe) {
        if (error)
            *error = QStringLiteral("reset requires explicit operator safety confirmation");
        return false;
    }
    if (!m_cellSupervisor) {
        if (error)
            *error = QStringLiteral("cell supervisor is unavailable");
        return false;
    }
    if (m_cellSupervisor->state() != CellSupervisor::State::Faulted)
        return true;
    if (!m_cellSupervisor->activeOwners().isEmpty()) {
        if (error)
            *error = QStringLiteral("cannot reset while automation owners are active");
        return false;
    }
    if (!m_reconnectingRobot.isEmpty()) {
        if (error)
            *error = QStringLiteral("wait for the robot recovery position check");
        return false;
    }
    m_cellSupervisor->ResetFault();
    return m_cellSupervisor->state() == CellSupervisor::State::Recovering ||
           m_cellSupervisor->state() == CellSupervisor::State::Ready;
}

QString RobotWindow::cellStateName() const
{
    return m_cellSupervisor ? m_cellSupervisor->stateName() : QStringLiteral("Unavailable");
}

QString RobotWindow::cellFaultReason() const
{
    return m_cellSupervisor ? m_cellSupervisor->faultReason() : QString();
}

bool RobotWindow::robotConnected() const
{
    return ui && m_onlineDevices.contains(selectedDeviceName(DeviceManager::ROBOT));
}

bool RobotWindow::startGScript(int workerIndex, const QString& source,
                              QString* error, bool interactive, bool allowUnhomed,
                              bool preserveEditor)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this,
            [this, workerIndex, source, interactive, allowUnhomed, preserveEditor, &result, &nestedError]() {
                result = startGScript(workerIndex, source, &nestedError, interactive, allowUnhomed, preserveEditor);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not start the G-Script worker");
        if (error)
            *error = nestedError;
        return invoked && result;
    }

    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(source);
    if (analysis.hasErrors()) {
        recordScriptErrors(workerIndex, source, analysis.diagnostics, true);
        if (error) {
            *error = QStringLiteral("G-Script validation failed with %1 error(s)")
                         .arg(analysis.errorCount());
            if (!analysis.diagnostics.isEmpty())
                *error += QStringLiteral(": ") + analysis.diagnostics.first().message;
        }
        return false;
    }
    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed()) {
        if (error)
            *error = tr("cannot run while cell is %1")
                         .arg(m_cellSupervisor->stateName());
        return false;
    }

    const int selected = ui && ui->cbProgramThreadID
        ? ui->cbProgramThreadID->currentIndex() : -1;
    const int index = workerIndex < 0 ? selected : workerIndex;
    if (index < 0 || index >= GcodeScripts.size()) {
        if (error)
            *error = QStringLiteral("G-Script worker index is out of range");
        return false;
    }
    GcodeScript* worker = GcodeScripts.at(index);
    if (!worker || worker->IsRunning() || m_pendingGScriptStarts.contains(index)) {
        if (error)
            *error = QStringLiteral("the selected G-Script worker is already running");
        return false;
    }

    if (!interactive && unsavedProgramWorkers().contains(index)) {
        if (error) *error = QStringLiteral("The editor has unsaved changes. Save them or use another thread.");
        return false;
    }
    m_pendingGScriptStarts.insert(index);
    bool queued = false;
    const auto releaseReservation = qScopeGuard([this, index, &queued]() {
        if (!queued) m_pendingGScriptStarts.remove(index);
    });

    const QString selectedRobot = ui->cbSelectedRobot->currentText();
    const QString targetRobot = m_programTarget
        ? m_programTarget->currentData().toString() : selectedRobot;
    const auto height = VariableManager::instance().getVarScoped(ProjectName, targetRobot + ".Position.Z");
    const bool needsHomeWarning = targetRobot == selectedRobot
        ? robotConnected() && ui->leZ->text().toFloat() > -200
        : m_onlineDevices.contains(targetRobot) && height.isValid() && height.toFloat() > -200;
    if (!allowUnhomed && needsHomeWarning) {
        if (!interactive) {
            if (error) *error = QStringLiteral(
                "The GUI Home check requires confirmation. Home the robot first, or use --allow-unhomed (Run Anyway).");
            return false;
        }
        QMessageBox confirmDialog(this);
        confirmDialog.setIcon(QMessageBox::Warning);
        confirmDialog.setWindowTitle(tr("Confirm Program Run"));
        confirmDialog.setText(tr("%1 has not returned to Home.").arg(targetRobot));
        confirmDialog.setInformativeText(
            tr("Cancel and return the robot to Home, or explicitly continue the program."));
        QPushButton* cancelButton = confirmDialog.addButton(
            tr("Cancel Run"), QMessageBox::RejectRole);
        QPushButton* continueButton = confirmDialog.addButton(
            tr("Run Anyway"), QMessageBox::AcceptRole);
        confirmDialog.setDefaultButton(cancelButton);
        confirmDialog.exec();
        if (confirmDialog.clickedButton() != continueButton) {
            if (error)
                *error = QStringLiteral("operator cancelled the program run");
            return false;
        }
    }

    worker->SetGcodeScript(source);
    if (!interactive)
        worker->SetProgramPath(QString());
    if (ui) {
        worker->DefaultRobot = targetRobot;
        worker->DefaultConveyor = ui->cbSelectedConveyor->currentText();
        worker->DefaultEncoder = ui->cbSelectedEncoder->currentText();
        worker->DefaultSlider = ui->cbSelectedSlider->currentText();
        worker->DefaultDevice = ui->cbSelectedDevice->currentText();
        if (index == selected && ui->pteGcodeArea) {
            if (!preserveEditor && ui->pteGcodeArea->toPlainText() != source) {
                ui->pteGcodeArea->setPlainText(source);
                ui->pteGcodeArea->moveCursor(QTextCursor::Start);
            }
            if (!interactive) {
                ui->twGcodeEditor->setTabText(0, tr("CLI program"));
                markGcodeEditorClean();
            }
            if (ui->pbExecuteGcodes)
                ui->pbExecuteGcodes->setChecked(true);
        }
    }
    if (interactive)
        m_nonInteractiveRuns.remove(index);
    else
        m_nonInteractiveRuns.insert(index);
    queued = QMetaObject::invokeMethod(
        worker, "ExecuteGcode", Qt::QueuedConnection,
        Q_ARG(QString, source), Q_ARG(int, int(GcodeScript::BEGIN)));
    if (!queued && error) *error = QStringLiteral("Could not queue G-Script execution");
    if (queued && index == ui->cbProgramThreadID->currentIndex())
        UpdateGScriptExecutionState(GcodeScript::ExecutionState::Validating, tr("Starting Worker %1").arg(index + 1));
    return queued;
}

bool RobotWindow::pluginStopGScript(int workerIndex, QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this,
            [this, workerIndex, &result, &nestedError]() {
                result = pluginStopGScript(workerIndex, &nestedError);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not stop the G-Script worker");
        if (error)
            *error = nestedError;
        return invoked && result;
    }

    const int selected = ui && ui->cbProgramThreadID
        ? ui->cbProgramThreadID->currentIndex() : -1;
    const int index = workerIndex < 0 ? selected : workerIndex;
    if (index < 0 || index >= GcodeScripts.size()) {
        if (error)
            *error = QStringLiteral("G-Script worker index is out of range");
        return false;
    }
    GcodeScript* worker = GcodeScripts.at(index);
    if (!worker) {
        if (error)
            *error = QStringLiteral("G-Script worker is unavailable");
        return false;
    }
    QMetaObject::invokeMethod(worker, "Stop", Qt::QueuedConnection);
    return true;
}

void RobotWindow::LoadPlugin()
{
    if (m_pluginManager)
        return;

    m_pluginManager = new PluginManager(this);
    connect(m_pluginManager, &PluginManager::diagnostic, this,
            [this](const QString& message) {
                qInfo().noquote() << "Plugin System:" << message;
                logProjectActivity(QStringLiteral("Plugin System: ") + message);
            });

    QSettings settings;
    QSet<QString> disabledIds;
    const QStringList configuredDisabledIds =
        settings.value(QStringLiteral("PluginSystem/DisabledPluginIds"))
            .toStringList();
    for (const QString& id : configuredDisabledIds)
        disabledIds.insert(id);
    m_pluginManager->setDisabledPluginIds(disabledIds);
    QSet<QString> enabledIds;
    const QStringList configuredEnabledIds =
        settings.value(QStringLiteral("PluginSystem/EnabledPluginIds"))
            .toStringList();
    for (const QString& id : configuredEnabledIds)
        enabledIds.insert(id);
    m_pluginManager->setEnabledPluginIds(enabledIds);

    QHash<QString, QSet<QString>> grantedPermissions;
    settings.beginGroup(QStringLiteral("PluginSystem/GrantedPermissions"));
    for (const QString& pluginId : settings.childKeys()) {
        QSet<QString> permissions;
        for (const QString& permission : settings.value(pluginId).toStringList())
            permissions.insert(permission.trimmed().toLower());
        grantedPermissions.insert(pluginId.trimmed().toLower(), permissions);
    }
    settings.endGroup();
    m_pluginManager->setGrantedPermissions(grantedPermissions);

    PluginHostServices hostServices;
    hostServices.projectScope = ProjectName;
    hostServices.readVariable = [this](const QString& key,
                                       const QVariant& fallback) {
        return VariableManager::instance().getVarScoped(ProjectName, key, fallback);
    };
    hostServices.writeVariable = [this](const QString& key, const QVariant& value,
                                        bool persistent, QString* error) {
        const QString normalized = VariableManager::normalizeKey(key);
        if (normalized.isEmpty()) {
            if (error)
                *error = QStringLiteral("variable key is invalid");
            return false;
        }
        VariableManager::instance().updateVarScoped(
            ProjectName, normalized, value,
            persistent ? VariableManager::Persistence::Persistent
                       : VariableManager::Persistence::Runtime);
        if (persistent)
            VariableManager::instance().scheduleSave();
        return true;
    };
    hostServices.removeVariable = [this](const QString& key, QString* error) {
        const QString normalized = VariableManager::normalizeKey(key);
        if (normalized.isEmpty()) {
            if (error)
                *error = QStringLiteral("variable key is invalid");
            return false;
        }
        VariableManager::instance().removeVarScoped(ProjectName, normalized);
        return true;
    };
    hostServices.submitDeviceCommand =
        [this](const QString& owner, const QString& deviceId,
               const QString& command, bool waitForResponse, int timeoutMs,
               QString* error) {
        quint64 requestId = 0;
        auto submit = [this, &requestId, owner, deviceId, command,
                       waitForResponse, timeoutMs]() {
            requestId = m_deviceCommandBroker->Submit(
                owner, deviceId, command, DeviceCommandBroker::Origin::Plugin,
                waitForResponse, timeoutMs);
        };
        if (QThread::currentThread() == m_deviceCommandBroker->thread())
            submit();
        else
            QMetaObject::invokeMethod(m_deviceCommandBroker, submit,
                                      Qt::BlockingQueuedConnection);
        if (!requestId && error)
            *error = QStringLiteral("device command was rejected by the control plane");
        return requestId;
    };
    hostServices.completeDeviceCommand =
        [this](const QString& deviceId, const QString& response, QString* error) {
        if (deviceId.trimmed().isEmpty()) {
            if (error)
                *error = QStringLiteral("device id is required");
            return false;
        }
        QMetaObject::invokeMethod(
            m_deviceCommandBroker,
            [this, deviceId, response]() {
                m_deviceCommandBroker->HandleDeviceResponse(deviceId, response);
            },
            Qt::QueuedConnection);
        return true;
    };
    hostServices.registerDevice = [this](const QString& deviceId) {
        QMetaObject::invokeMethod(
            m_deviceCommandBroker,
            [this, deviceId]() {
                m_deviceCommandBroker->RegisterDevice(deviceId);
            },
            Qt::QueuedConnection);
    };
    hostServices.submitDetections = [this](const QVariantMap& frame,
                                           QString* error) {
        const int trackingId = frame.value(QStringLiteral("trackingId"), 0).toInt();
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return false;
        }
        VisionDetections detections;
        detections.frameId = frame.value(QStringLiteral("frameId")).toULongLong();
        detections.requestId = frame.value(QStringLiteral("requestId")).toULongLong();
        detections.trackingId = trackingId;
        detections.coordinateSpace =
            frame.value(QStringLiteral("coordinateSpace"),
                        QStringLiteral("conveyor")).toString().trimmed().toLower();
        if (!detections.frameId || detections.coordinateSpace !=
                QStringLiteral("conveyor")) {
            if (error)
                *error = QStringLiteral(
                    "frameId is required and coordinateSpace must be 'conveyor'");
            return false;
        }
        const QVariantList objects = frame.value(QStringLiteral("objects")).toList();
        for (const QVariant& value : objects) {
            const QVariantMap item = value.toMap();
            bool xOk = false;
            bool yOk = false;
            const float x = item.value(QStringLiteral("x")).toFloat(&xOk);
            const float y = item.value(QStringLiteral("y")).toFloat(&yOk);
            if (!xOk || !yOk) {
                if (error)
                    *error = QStringLiteral("every detection requires numeric x and y");
                return false;
            }
            ObjectInfo object(
                item.value(QStringLiteral("uid"), 0).toInt(),
                item.value(QStringLiteral("type"), 0).toInt(),
                QVector3D(x, y, item.value(QStringLiteral("z"), 0.0).toFloat()),
                item.value(QStringLiteral("width"), 0.0).toDouble(),
                item.value(QStringLiteral("height"), 0.0).toDouble(),
                item.value(QStringLiteral("angle"), 0.0).toDouble(), false,
                QVector3D(), QString(), 0,
                qBound(0.0, item.value(QStringLiteral("confidence"), 1.0).toDouble(),
                       1.0),
                item.value(QStringLiteral("label")).toString(),
                item.value(QStringLiteral("externalId")).toString());
            detections.objects.append(object);
        }
        QMetaObject::invokeMethod(
            TrackingManagerInstance, "SubmitDetections", Qt::QueuedConnection,
            Q_ARG(VisionDetections, detections));
        return true;
    };
    hostServices.trackingSnapshot = [this](int trackingId, QString* error) {
        QVariantList result;
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return result;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        QVector<ObjectInfo> snapshot;
        auto read = [tracking, &snapshot]() {
            snapshot = tracking->getTrackedObjectsCopy();
        };
        if (QThread::currentThread() == tracking->thread())
            read();
        else
            QMetaObject::invokeMethod(tracking, read, Qt::BlockingQueuedConnection);
        for (const ObjectInfo& object : snapshot) {
            result.append(QVariantMap{
                {QStringLiteral("uid"), object.uid},
                {QStringLiteral("type"), object.type},
                {QStringLiteral("x"), object.center.x()},
                {QStringLiteral("y"), object.center.y()},
                {QStringLiteral("z"), object.center.z()},
                {QStringLiteral("width"), object.width},
                {QStringLiteral("height"), object.height},
                {QStringLiteral("angle"), object.angle},
                {QStringLiteral("confidence"), object.confidence},
                {QStringLiteral("label"), object.label},
                {QStringLiteral("confirmed"), object.confirmed},
                {QStringLiteral("claimOwner"), object.claimOwner},
            });
        }
        return result;
    };
    hostServices.claimObject = [this](int trackingId, const QVariantMap& request,
                                      QString* error) {
        QVariantMap result;
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return result;
        }
        const QString owner = request.value(QStringLiteral("owner")).toString().trimmed();
        if (owner.isEmpty()) {
            if (error)
                *error = QStringLiteral("claim owner is required");
            return result;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        auto claim = [tracking, request, owner, &result]() {
            result = tracking->ClaimObject(
                owner,
                request.value(QStringLiteral("minX"), -1.0e9).toFloat(),
                request.value(QStringLiteral("maxX"), 1.0e9).toFloat(),
                request.value(QStringLiteral("minY"), -1.0e9).toFloat(),
                request.value(QStringLiteral("maxY"), 1.0e9).toFloat(),
                request.value(QStringLiteral("type"), -1).toInt(),
                request.value(QStringLiteral("leaseMs"), 30000).toInt());
        };
        if (QThread::currentThread() == tracking->thread())
            claim();
        else
            QMetaObject::invokeMethod(tracking, claim, Qt::BlockingQueuedConnection);
        return result;
    };
    hostServices.releaseObject = [this](int trackingId, int uid,
                                        const QString& owner, QString* error) {
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return false;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        bool result = false;
        auto release = [tracking, uid, owner, &result]() {
            result = tracking->ReleaseObject(uid, owner);
        };
        if (QThread::currentThread() == tracking->thread())
            release();
        else
            QMetaObject::invokeMethod(tracking, release, Qt::BlockingQueuedConnection);
        return result;
    };
    hostServices.completeObject = [this](int trackingId, int uid,
                                         const QString& owner, QString* error) {
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return false;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        bool result = false;
        auto complete = [tracking, uid, owner, &result]() {
            result = tracking->CompleteObject(uid, owner);
        };
        if (QThread::currentThread() == tracking->thread())
            complete();
        else
            QMetaObject::invokeMethod(tracking, complete, Qt::BlockingQueuedConnection);
        return result;
    };
    hostServices.gscriptWorkers = [this](QString* error) {
        return pluginGScriptWorkers(error);
    };
    hostServices.validateGScript = [this](const QString& source,
                                          QString* error) {
        return pluginValidateGScript(source, error);
    };
    hostServices.loadGScript = [this](int workerIndex, const QString& source,
                                      QString* error) {
        return pluginLoadGScript(workerIndex, source, error);
    };
    hostServices.runGScript = [this](int workerIndex, const QString& source,
                                     QString* error) {
        return pluginRunGScript(workerIndex, source, error);
    };
    hostServices.stopGScript = [this](int workerIndex, QString* error) {
        return pluginStopGScript(workerIndex, error);
    };
    hostServices.reportHealth = [this](const QString& pluginId,
                                       const QString& state,
                                       const QString& message,
                                       const QVariantMap& details,
                                       QString*) {
        VariableManager::instance().updateBatchScoped(
            ProjectName,
            {{QStringLiteral("PluginSystem.%1.Health.State").arg(pluginId), state},
             {QStringLiteral("PluginSystem.%1.Health.Message").arg(pluginId), message},
             {QStringLiteral("PluginSystem.%1.Health.Details").arg(pluginId), details},
             {QStringLiteral("PluginSystem.%1.Health.UpdatedAt").arg(pluginId),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}},
            VariableManager::Persistence::Runtime);
        return true;
    };
    hostServices.publishTelemetry = [this](const QString& pluginId,
                                           const QString& metric,
                                           const QVariant& value,
                                           const QVariantMap& attributes,
                                           QString* error) {
        const QString normalized = VariableManager::normalizeKey(metric);
        if (normalized.isEmpty()) {
            if (error)
                *error = QStringLiteral("telemetry metric is invalid");
            return false;
        }
        VariableManager::instance().updateBatchScoped(
            ProjectName,
            {{QStringLiteral("PluginSystem.%1.Telemetry.%2.Value")
                  .arg(pluginId, normalized), value},
             {QStringLiteral("PluginSystem.%1.Telemetry.%2.Attributes")
                  .arg(pluginId, normalized), attributes}},
            VariableManager::Persistence::Runtime);
        return true;
    };
    hostServices.requestControlledStop = [this](const QString& reason,
                                                QString* error) {
        if (!m_cellSupervisor) {
            if (error)
                *error = QStringLiteral("cell supervisor is unavailable");
            return false;
        }
        QMetaObject::invokeMethod(
            m_cellSupervisor,
            [this, reason]() { m_cellSupervisor->ReportFault(reason); },
            Qt::QueuedConnection);
        return true;
    };
    hostServices.log = [project = ProjectName](const QString& pluginId, const QString& level,
                          const QString& message) {
        ActivityEntry entry{QStringLiteral("Plugin [%1] %2: %3").arg(pluginId, level.trimmed().toUpper(), message), project};
        entry.error = level.compare("error", Qt::CaseInsensitive) == 0;
        recordActivity(entry);
    };
    m_pluginManager->setHostServices(hostServices);

    QStringList searchDirectories;
    searchDirectories.append(
        QDir(QApplication::applicationDirPath()).filePath(QStringLiteral("plugin")));
#ifdef Q_OS_MACOS
    searchDirectories.append(QDir(QApplication::applicationDirPath())
                                 .filePath(QStringLiteral("../PlugIns/deltax")));
#endif
    if (settings.value(QStringLiteral("PluginSystem/EnableUserPluginDirectory"),
                       false)
            .toBool()) {
        searchDirectories.append(
            QDir(QStandardPaths::writableLocation(
                     QStandardPaths::AppLocalDataLocation))
                .filePath(QStringLiteral("plugins")));
    }
    searchDirectories.append(
        settings.value(QStringLiteral("PluginSystem/AdditionalDirectories"))
            .toStringList());

    m_pluginManager->loadFromDirectories(searchDirectories);

    // V3 settings are loaded before initialize/start so plugins never begin
    // work with stale project configuration.
    m_pluginManager->loadSettings(settings, ProjectName);

    auto* pluginManagerPanel = new PluginManagerWidget(
        m_pluginManager, searchDirectories.constFirst(), ui->twModule);
    ui->twModule->addTab(pluginManagerPanel, tr("Plugins"));

    int loadedCount = 0;
    int disabledCount = 0;
    int rejectedCount = 0;
    QStringList diagnostics;
    const QVector<PluginDescriptor> descriptors = m_pluginManager->descriptors();
    for (const PluginDescriptor& descriptor : descriptors) {
        if (descriptor.state == PluginDescriptor::State::Rejected) {
            ++rejectedCount;
            diagnostics.append(QStringLiteral("%1: %2")
                                   .arg(descriptor.id, descriptor.error));
            continue;
        }
        if (descriptor.state == PluginDescriptor::State::Disabled) {
            ++disabledCount;
            continue;
        }
        if (descriptor.state != PluginDescriptor::State::Loaded)
            continue;

        ++loadedCount;
        QWidget* pluginUi = nullptr;
        try {
            if (DeltaXPanelProvider* provider =
                    m_pluginManager->panelProvider(descriptor.id)) {
                pluginUi = provider->panel();
            } else if (DeltaXPlugin* legacy =
                           m_pluginManager->legacyPlugin(descriptor.id)) {
                pluginUi = legacy->GetUI();
            }
        } catch (const std::exception& exception) {
            diagnostics.append(QStringLiteral("%1 panel: %2")
                                   .arg(descriptor.id,
                                        QString::fromUtf8(exception.what())));
        } catch (...) {
            diagnostics.append(
                QStringLiteral("%1 panel: unknown exception").arg(descriptor.id));
        }

        if (pluginUi) {
            UiTheme::polishWidgetTree(pluginUi);
            if (descriptor.hasCapability(QStringLiteral("camera.capture")) ||
                descriptor.id == QStringLiteral("industrialcamera"))
                m_industrialCameraPanel=pluginUi;
            else if (descriptor.id == QStringLiteral("deltax.block-programming"))
                integrateBlockProgrammingPanel(pluginUi);
            else
                ui->twModule->addTab(pluginUi, descriptor.displayName);
        } else if (descriptor.hasCapability(QStringLiteral("panel"))) {
            diagnostics.append(
                QStringLiteral("%1: panel provider returned no widget")
                    .arg(descriptor.id));
        }

        if (DeltaXPlugin* legacy =
                m_pluginManager->legacyPlugin(descriptor.id)) {
            connectPluginSignals(legacy);
        }
    }
    updateModuleTabLabels();

    QHash<QString, QVariant> pluginState;
    pluginState.insert(QStringLiteral("PluginSystem.LoadedCount"), loadedCount);
    pluginState.insert(QStringLiteral("PluginSystem.DisabledCount"), disabledCount);
    pluginState.insert(QStringLiteral("PluginSystem.RejectedCount"), rejectedCount);
    pluginState.insert(QStringLiteral("PluginSystem.LoadedIds"),
                       m_pluginManager->loadedPluginIds());
    pluginState.insert(QStringLiteral("PluginSystem.Diagnostics"), diagnostics);
    pluginState.insert(QStringLiteral("PluginSystem.GScriptPrimitives"),
                       [&]() {
        QStringList names;
        for (const PluginGScriptPrimitive& primitive :
             PluginExtensionRegistry::instance().gscriptPrimitives())
            names.append(primitive.name);
        return names;
    }());
    pluginState.insert(QStringLiteral("PluginSystem.DeviceIds"),
                       PluginExtensionRegistry::instance().deviceIds());
    pluginState.insert(QStringLiteral("PluginSystem.ServiceIds"),
                       PluginExtensionRegistry::instance().serviceIds());
    VariableManager::instance().updateBatchScoped(
        ProjectName, pluginState, VariableManager::Persistence::Runtime);

    logProjectActivity(QStringLiteral("Plugin System: %1 loaded, %2 rejected")
                    .arg(loadedCount)
                    .arg(rejectedCount));
    updateIndustrialCameraAvailability();
}

void RobotWindow::InitScriptThread()
{
    AddScriptThread();
    const QSignalBlocker block(ui->cbProgramThreadID);
    ui->cbProgramThreadID->clear();
    ui->cbProgramThreadID->addItem(tr("Worker 1"));
    ui->cbProgramThreadID->addItem(tr("Add worker…"));
}

void RobotWindow::AddScriptThread()
{
    GcodeScript* GcodeScriptThread = new GcodeScript();
    GcodeScriptThread->ProjectName = ProjectName;
    GcodeScriptThread->ID = QString("thread%1").arg(GcodeScripts.count());
    const QString commandOwner = QStringLiteral("gscript/") + GcodeScriptThread->ID;
    GcodeScriptThread->moveToThread(new QThread(this));

    connect(GcodeScriptThread->thread(), SIGNAL(finished()), GcodeScriptThread, SLOT(deleteLater()));

    connect(GcodeScriptThread, SIGNAL(Moved(int)), this, SLOT(HighLineCurrentLine(int)));
    connect(GcodeScriptThread, &GcodeScript::LiveValuesKept, this,
            [this, GcodeScriptThread](const QVariantList& edits) {
        // Values tuned with the knob during the run stay in that worker's
        // program: the editor when it shows this worker, otherwise its draft.
        // A line is only changed when it still reads as it did when the run
        // started; the result is left unsaved.
        const int worker = GcodeScripts.indexOf(GcodeScriptThread);
        if (worker < 0)
            return;
        if (m_nonInteractiveRuns.contains(worker)) {
            // A CLI/MCP run must not leave unsaved edits that block its next start.
            logProjectActivity(tr("Worker %1: values tuned during the CLI run were not written back.").arg(worker + 1));
            return;
        }
        QMap<int, QList<QVariantMap>> byLine;
        for (const QVariant& edit : edits) {
            const QVariantMap value = edit.toMap();
            byLine[value.value("line").toInt()].append(value);
        }
        // Applies one line's edits right to left; returns how many changed.
        const auto editLine = [](QString& line, QList<QVariantMap> lineEdits) {
            std::sort(lineEdits.begin(), lineEdits.end(), [](const QVariantMap& a, const QVariantMap& b) {
                return a.value("start").toInt() > b.value("start").toInt();
            });
            int changed = 0;
            for (const QVariantMap& value : std::as_const(lineEdits)) {
                const int start = value.value("start").toInt();
                const int length = value.value("length").toInt();
                const QString text = value.value("text").toString();
                if (start < 0 || start + length > line.size() || line.mid(start, length) == text)
                    continue;
                line.replace(start, length, text);
                ++changed;
            }
            return changed;
        };

        int kept = 0;
        if (worker == m_editorProgramWorker) {
            QTextDocument* document = ui->pteGcodeArea->document();
            QTextCursor cursor(document);
            cursor.beginEditBlock();
            for (auto it = byLine.cbegin(); it != byLine.cend(); ++it) {
                const QTextBlock block = document->findBlockByNumber(it.key());
                if (!block.isValid() || block.text() != it->first().value("source").toString())
                    continue;
                QString line = block.text();
                const int changed = editLine(line, *it);
                if (changed == 0)
                    continue;
                cursor.setPosition(block.position());
                cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
                cursor.insertText(line);
                kept += changed;
            }
            cursor.endEditBlock();
        } else {
            const QString title = GcodeScriptThread->GetProgramName();
            const QString source = GcodeScriptThread->GetGcodeScript();
            ProgramDraft draft = m_programDrafts.value(worker,
                {source, source, title.isEmpty() ? tr("Untitled") : title, 0, 0});
            QStringList lines = draft.text.split('\n');
            for (auto it = byLine.cbegin(); it != byLine.cend(); ++it) {
                if (it.key() >= lines.size() || lines.at(it.key()) != it->first().value("source").toString())
                    continue;
                kept += editLine(lines[it.key()], *it);
            }
            if (kept > 0) {
                draft.text = lines.join('\n');
                m_programDrafts[worker] = draft;
            }
        }
        if (kept > 0)
            logProjectActivity(tr("Worker %1: kept %n tuned value(s) in the program. Save the file to keep them.",
                           nullptr, kept).arg(worker + 1));
    });
    connect(GcodeScriptThread, &GcodeScript::SendGcodeToDevice,
            m_deviceCommandBroker,
            [this, commandOwner](const QString& device, const QString& command) {
        if (m_deviceCommandBroker) {
            m_deviceCommandBroker->Submit(commandOwner, device, command,
                                          DeviceCommandBroker::Origin::GScript,
                                          true, 120000);
        }
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner,
            GcodeScriptThread,
            [GcodeScriptThread, commandOwner](const QString& owner,
                                               const QString& device,
                                               const QString& response,
                                               quint64) {
        if (owner == commandOwner)
            GcodeScriptThread->GetResponse(device, response);
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandRejected,
            this, [this, GcodeScriptThread, commandOwner](const QString& owner,
                                                          const QString& device,
                                                          const QString& command,
                                                          const QString& reason) {
        if (owner != commandOwner)
            return;
        const bool reconnect = m_deviceCommandBroker->needsQueryReconnect(device);
        QMetaObject::invokeMethod(GcodeScriptThread, [GcodeScriptThread, device, command, reason, reconnect] {
            if (reconnect)
                GcodeScriptThread->FailDeviceRequest(device, command, reason);
            else
                GcodeScriptThread->GetResponse(device, QStringLiteral("error: ") + reason);
        }, Qt::QueuedConnection);
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandTimedOut,
            GcodeScriptThread, [GcodeScriptThread, commandOwner](quint64, const QString& owner,
                                                                const QString& device, const QString& command) {
        if (owner == commandOwner && DeviceReplies::isRobotInfoQuery(device, command))
            GcodeScriptThread->FailDeviceRequest(device, command, tr("Robot query timed out."));
    });
    connect(GcodeScriptThread, &GcodeScript::Finished,
            this, [this, GcodeScriptThread, commandOwner]() {
        m_pendingGScriptStarts.remove(GcodeScripts.indexOf(GcodeScriptThread));
        if (m_deviceCommandBroker)
            m_deviceCommandBroker->CancelOwner(commandOwner, QStringLiteral("G-Script finished"));
        if (m_cellSupervisor)
            m_cellSupervisor->EndAutomation(commandOwner);
        const int selected = ui->cbProgramThreadID->currentIndex();
        if (selected >= 0 && selected < GcodeScripts.size() &&
            GcodeScripts.at(selected) == GcodeScriptThread)
            ui->pbExecuteGcodes->setChecked(false);
    });
    connect(GcodeScriptThread, &GcodeScript::DiagnosticsReady,
            this, [this, GcodeScriptThread](const QList<GScriptDiagnostic>& diagnostics) {
        recordScriptErrors(GcodeScripts.indexOf(GcodeScriptThread), GcodeScriptThread->GetGcodeScript(), diagnostics);
        const int threadId = ui->cbProgramThreadID->currentIndex();
        if (threadId >= 0 && threadId < GcodeScripts.size() &&
            GcodeScripts.at(threadId) == GcodeScriptThread)
            ShowGScriptDiagnostics(diagnostics);
    });
    connect(GcodeScriptThread, &GcodeScript::ExecutionStateChanged,
            this, [this, GcodeScriptThread, commandOwner](GcodeScript::ExecutionState state,
                                                          const QString& message) {
        const bool active = state == GcodeScript::ExecutionState::Running ||
                            state == GcodeScript::ExecutionState::WaitingForDevice ||
                            state == GcodeScript::ExecutionState::WaitingForTimer ||
                            state == GcodeScript::ExecutionState::WaitingForCondition ||
                            state == GcodeScript::ExecutionState::Stopping;
        if (state == GcodeScript::ExecutionState::Completed)
            emit ActivityLog::instance().resolved(ProjectName, {}, GcodeScripts.indexOf(GcodeScriptThread));
        if (m_cellSupervisor) {
            if (state == GcodeScript::ExecutionState::Faulted) {
                m_cellSupervisor->ReportFault(
                    message.isEmpty() ? tr("%1 faulted").arg(GcodeScriptThread->ID) : message);
                m_cellSupervisor->EndAutomation(commandOwner);
            } else if (active) {
                if (!m_cellSupervisor->BeginAutomation(commandOwner))
                    QMetaObject::invokeMethod(GcodeScriptThread, "Stop", Qt::QueuedConnection);
            } else {
                m_cellSupervisor->EndAutomation(commandOwner);
            }
        }
        const int threadId = ui->cbProgramThreadID->currentIndex();
        if (threadId >= 0 && threadId < GcodeScripts.size() &&
            GcodeScripts.at(threadId) == GcodeScriptThread)
            UpdateGScriptExecutionState(state, message);
    });
    connect(GcodeScriptThread, SIGNAL(SendGcodeToDevice(QString, QString)), this, SLOT(UpdateGcodeValueToDeviceUI(QString, QString)));
    
    
    // Connect log message
    connect(GcodeScriptThread, &GcodeScript::LogMessage, this, &RobotWindow::handleLogMessage);
//    connect(GcodeScriptThread, SIGNAL(SaveVariable(QString, QString)), this, SLOT(UpdateVariable(QString, QString)));

//    connect(GcodeScriptThread, SIGNAL(DeleteAllObjects()), this, SLOT(ClearObjectsToVariableTable()));
//    connect(GcodeScriptThread, SIGNAL(DeleteObject1()), this, SLOT(DeleteFirstVariable()));
//    connect(GcodeScriptThread, SIGNAL(DeleteAllObjects()), ImageProcessingInstance->GetNode("TrackingObjectsNode"), SLOT(ClearOutput()));
//    connect(GcodeScriptThread, SIGNAL(DeleteObject(int)), ImageProcessingInstance->GetNode("TrackingObjectsNode"), SLOT(DeleteOutput(int)));

    connect(GcodeScriptThread, &GcodeScript::PauseCamera, this,
            [this](){ StartContinuousCapture(false); });
    connect(GcodeScriptThread, &GcodeScript::ResumeCamera, this,
            [this](){ StartContinuousCapture(true); });
    connect(GcodeScriptThread, &GcodeScript::CaptureCamera, CameraInstance, &Camera::GeneralCapture);
    connect(GcodeScriptThread, &GcodeScript::CaptureAndDetectRequest, CameraInstance, &Camera::CaptureAndDetect);
    connect(GcodeScriptThread, &GcodeScript::DetectRequest, this,
            [this, GcodeScriptThread](quint64 request, const QString& profile, bool allowTestMedia) {
        const bool available = CameraInstance && m_imagePipelineController && !sceneVisionKey().isEmpty() &&
            !m_detectorBackend.isEmpty() && m_detectorBackend != QStringLiteral("Offline");
        QString error;
        if (!available)
            error = tr("Select an available source in Vision");
        else if (profile != ui->cbSelectedDetecting->currentText())
            error = tr("Select job %1 in Vision").arg(profile);
        else if (m_detectorTracking)
            error = tr("Stop continuous tracking before requesting a detection list");
        else if (!allowTestMedia && detectorInput() == QStringLiteral("media"))
            error = tr("Select a live camera, or explicitly opt in to test media");
        else if (!m_imagePipelineController->prepareDetectionRequest(request))
            error = tr("Too many camera requests are pending");
        if (!error.isEmpty()) {
            QMetaObject::invokeMethod(GcodeScriptThread, [GcodeScriptThread, request, error] {
                GcodeScriptThread->GetDetectionList(request, 0, {{"Error", error}});
            }, Qt::QueuedConnection);
            return;
        }
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, request,
                                                 epoch = m_cameraInputEpoch, allowTestMedia] {
            camera->CaptureDetection(request, epoch, allowTestMedia);
        }, Qt::QueuedConnection);
    });
    connect(m_imagePipelineController, &ImagePipelineController::detectionListReady,
            GcodeScriptThread, &GcodeScript::GetDetectionList, Qt::QueuedConnection);

    connect(GcodeScriptThread, &GcodeScript::GetObjectsRequest, TrackingManagerInstance, &TrackingManager::GetObjectsInArea);
    connect(GcodeScriptThread, &GcodeScript::GetObjectsCorrelatedRequest,
            TrackingManagerInstance, &TrackingManager::GetObjectsInAreaCorrelated);
    connect(GcodeScriptThread, &GcodeScript::UpdateTrackingRequest, TrackingManagerInstance, &TrackingManager::UpdateTracking);
    connect(GcodeScriptThread, &GcodeScript::ClaimObjectRequest, TrackingManagerInstance, &TrackingManager::ClaimObject);
    connect(GcodeScriptThread, &GcodeScript::ReleaseObjectRequest, TrackingManagerInstance, &TrackingManager::ReleaseObject);
    connect(GcodeScriptThread, &GcodeScript::CompleteObjectRequest, TrackingManagerInstance, &TrackingManager::CompleteObject);
    connect(GcodeScriptThread, &GcodeScript::ClaimObjectCorrelatedRequest,
            TrackingManagerInstance, &TrackingManager::ClaimObjectCorrelated);
    connect(GcodeScriptThread, &GcodeScript::ReleaseObjectCorrelatedRequest,
            TrackingManagerInstance, &TrackingManager::ReleaseObjectCorrelated);
    connect(GcodeScriptThread, &GcodeScript::CompleteObjectCorrelatedRequest,
            TrackingManagerInstance, &TrackingManager::CompleteObjectCorrelated);
    connect(GcodeScriptThread, &GcodeScript::ObjectsInRectangleRequest,
            TrackingManagerInstance, &TrackingManager::GetObjectsInRectangleCorrelated);
    connect(GcodeScriptThread, &GcodeScript::SetObjectOffsetRequest,
            TrackingManagerInstance, &TrackingManager::SetObjectOffsetCorrelated);
    connect(GcodeScriptThread, &GcodeScript::RemoveObjectRequest,
            TrackingManagerInstance, &TrackingManager::RemoveObjectCorrelated);
    connect(GcodeScriptThread, &GcodeScript::UpdateTrackingCorrelatedRequest,
            TrackingManagerInstance, &TrackingManager::UpdateTrackingCorrelated);
    connect(GcodeScriptThread, &GcodeScript::ChangeExternalVariable, TrackingManagerInstance, &TrackingManager::UpdateVariable);
    connect(GcodeScriptThread, &GcodeScript::AddObject, TrackingManagerInstance, &TrackingManager::AddObject);
    connect(GcodeScriptThread, SIGNAL(DeleteAllObjects(QString)), TrackingManagerInstance, SLOT(ClearObjects(QString)));


    connect(TrackingManagerInstance, &TrackingManager::GotResponse, GcodeScriptThread, &GcodeScript::GetResponse);
    connect(TrackingManagerInstance, &TrackingManager::TrackingResponse,
            GcodeScriptThread, &GcodeScript::GetTrackingResponse);

    GcodeScriptThread->thread()->start();

    GcodeScripts.append(GcodeScriptThread);
    const int index = GcodeScripts.size() - 1;
    if (index > 0) {
        const QSignalBlocker block(ui->cbProgramThreadID);
        ui->cbProgramThreadID->setItemText(index, tr("Worker %1").arg(index + 1));
        ui->cbProgramThreadID->addItem(tr("Add worker…"));
    }

    connect(GcodeScriptThread, &GcodeScript::CatchVariable2, this, &RobotWindow::UpdateVarToView);
}

void RobotWindow::LoadScriptThread()
{
    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size())
        return;
    auto* editor = ui->pteGcodeArea;
    auto* worker = GcodeScripts.at(threadId);
    if (threadId != m_editorProgramWorker) {
        const QScopedValueRollback<bool> loading(m_loadingProgramDraft, true);
        m_programDrafts[m_editorProgramWorker] = {editor->toPlainText(), m_cleanGcodeText,
            ui->twGcodeEditor->tabText(0), editor->textCursor().position(),
            editor->verticalScrollBar()->value()};
        m_editorProgramWorker = threadId;
        const auto title = worker->GetProgramName();
        const auto source = worker->GetGcodeScript();
        const auto draft = m_programDrafts.value(threadId,
            {source, source, title.isEmpty() ? tr("Untitled") : title, 0, 0});
        editor->setPlainText(draft.text);
        m_cleanGcodeText = draft.clean;
        ui->twGcodeEditor->setTabText(0, draft.title);
        auto cursor = editor->textCursor();
        cursor.setPosition(qBound(0, draft.cursor, editor->document()->characterCount() - 1));
        editor->setTextCursor(cursor);
        editor->verticalScrollBar()->setValue(draft.scroll);
        ConnectionManager->updateLatestGscript(draft.text);
    }
    const auto& vars = VariableManager::instance();
    const auto runtimePrefix = QStringLiteral("GScript.%1.").arg(worker->ID);
    UpdateGScriptExecutionState(worker->State(), vars.getVarScoped(ProjectName, runtimePrefix + "StateMessage").toString());
    editor->setExecutionLine(worker->IsRunning() ?
        vars.getVarScoped(ProjectName, runtimePrefix + "CurrentLine", -1).toInt() : -1);
    ValidateGScriptNow();
    updateProgramTitle();
}

void RobotWindow::LoadGscriptFromRemote(QString gcode)
{
    if (!ui || !ui->pteGcodeArea || !canEditSelectedProgram() || hasUnsavedGcodeText())
        return;

    GcodeScripts.at(ui->cbProgramThreadID->currentIndex())->SetProgramPath({});
    ui->pteGcodeArea->setPlainText(gcode);
    ui->twGcodeEditor->setTabText(0, tr("Imported program"));
    m_cleanGcodeText.clear();
    updateProgramTitle();
    ui->pteGcodeArea->moveCursor(QTextCursor::Start);
    logProjectActivity(QString("Received a Blockly script from the web server (%1 characters).").arg(gcode.length()));
}

void RobotWindow::DispatchRemoteGScript(QString gcode)
{
    const int threadId = ui ? ui->cbProgramThreadID->currentIndex() : -1;
    if (threadId < 0 || threadId >= GcodeScripts.size()) {
        logProjectActivity(QStringLiteral("Remote G-Script rejected: no selected worker"));
        return;
    }
    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed()) {
        logProjectActivity(tr("Remote G-Script rejected while cell is %1")
                        .arg(m_cellSupervisor->stateName()));
        return;
    }

    GcodeScript* target = GcodeScripts.at(threadId);
    QMetaObject::invokeMethod(target, "ReceivedGcode", Qt::QueuedConnection,
                              Q_ARG(QString, gcode));
    logProjectActivity(tr("Remote G-Script routed to %1 only").arg(target->ID));
}

void RobotWindow::InitTrackingThread()
{
    TrackingManagerInstance = new TrackingManager();
    TrackingManagerInstance->ProjectName = ProjectName;
    QThread* thread = new QThread(this);
    TrackingManagerInstance->moveToThread(thread);
    connect(thread, &QThread::finished, TrackingManagerInstance, &QObject::deleteLater);
    thread->start();

    AddTrackingThread();

    ObjectModel->setObjectInfoList({});

    // Frame creation must complete before the camera publishes the image. This
    // prevents a fast detector from arriving before its encoder capture slot.
    CameraTimer.setTimerType(Qt::PreciseTimer);
    connect(CameraInstance, &Camera::StartedCapture,
            TrackingManagerInstance, &TrackingManager::SaveCapturePosition,
            Qt::BlockingQueuedConnection);
    connect(CameraInstance, &Camera::CaptureFailed,
            TrackingManagerInstance, &TrackingManager::OnCaptureFailed);
    connect(m_imagePipelineController, &ImagePipelineController::detectionsReady,
            TrackingManagerInstance, &TrackingManager::SubmitDetections);
    connect(m_imagePipelineController, &ImagePipelineController::frameRejected,
            TrackingManagerInstance, &TrackingManager::RejectVisionFrame);
    connect(DeviceManagerInstance, &DeviceManager::GotEncoderPosition, TrackingManagerInstance, &TrackingManager::SetEncoderPosition);
    connect(DeviceManagerInstance, &DeviceManager::GotEncoderPosition,
            this, &RobotWindow::OnEncoderPositionReceived, Qt::QueuedConnection);
    connect(DeviceManagerInstance, &DeviceManager::EncoderUnavailable,
            TrackingManagerInstance, &TrackingManager::SetEncoderUnavailable);
    connect(DeviceManagerInstance, &DeviceManager::EncoderUnavailable, this, [this](int id) {
        m_encoderLastSampleEpochMs.remove(id);
        VariableManager::instance().updateVarScoped(ProjectName, QString("Encoder.%1.Fresh").arg(id),
                                                    false, VariableManager::Persistence::Runtime);
    });
    connect(ConnectionManager, &SocketConnectionManager::objectUpdated,
            TrackingManagerInstance, &TrackingManager::AddObject,
            Qt::UniqueConnection);
}

void RobotWindow::AddTrackingThread()
{
    Tracking* tracking = new Tracking();
    tracking->ProjectName = ProjectName;
    tracking->ID = TrackingManagerInstance->Trackings.count();
    if (tracking->ID > 0)
        tracking->ListName = QString("#Objects%1").arg(tracking->ID + 1);
    tracking->EncoderName = VariableManager::instance().getVarScoped(ProjectName,
        QString("tracking%1.EncoderSource").arg(tracking->ID), "encoder0").toString();
    tracking->IsReverse = VariableManager::instance().getVarScoped(ProjectName,
        QStringLiteral("tracking%1.ReverseEncoder").arg(tracking->ID), false).toBool();

    const QString realtimePrefix = QString("tracking%1.Realtime.").arg(tracking->ID);
    tracking->publishIntervalMs = qBound(0, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "PublishIntervalMs", 50).toInt(), 5000);
    tracking->detectionStaleTimeoutMs = qBound(50, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "VisionStaleMs", 2000).toInt(), 120000);
    tracking->encoderStaleTimeoutMs = qBound(50, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "EncoderStaleMs", 2000).toInt(), 120000);
    tracking->frameTimeoutMs = qBound(100, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "FrameTimeoutMs", 3000).toInt(), 120000);
    tracking->maxPendingFrames = qBound(1, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "MaxPendingFrames", 8).toInt(), 1024);
    tracking->maxPendingEncoderReads = qBound(2, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "MaxPendingEncoderReads", 24).toInt(), 4096);
    tracking->ConfigureAdmission(
        VariableManager::instance().getVarScoped(ProjectName, realtimePrefix + "ConfirmationFrames", 2).toInt(),
        VariableManager::instance().getVarScoped(ProjectName, realtimePrefix + "DuplicateRadiusMm", 5.0).toDouble());

    QThread* trackingThread = new QThread(this);
    tracking->MoveToThread(trackingThread);
    connect(tracking->thread(), &QThread::finished, tracking, &QObject::deleteLater);
    connect(trackingThread, &QThread::started,
            tracking, &Tracking::StartRealtimeMonitor);


    connect(ui->pbSaveTrackingManager, &QPushButton::clicked, this, &RobotWindow::SaveTrackingManager,
            Qt::UniqueConnection);

    const QString trackingOwner = QString("tracking/%1").arg(tracking->ID);
    connect(tracking, &Tracking::SendGcodeRequest, m_deviceCommandBroker,
            [this, trackingOwner](const QString& device, const QString& command) {
        if (m_deviceCommandBroker) {
            m_deviceCommandBroker->Submit(trackingOwner, device, command,
                                          DeviceCommandBroker::Origin::Tracking,
                                          true, 5000);
        }
    });
    connect(tracking, SIGNAL(UpdateTrackingDone()), TrackingManagerInstance, SLOT(OnDoneUpdateTracking()));
    connect(tracking, &Tracking::DetectionFrameCommitted,
            TrackingManagerInstance, &TrackingManager::OnDetectionFrameCommitted);
    connect(tracking, &Tracking::DetectionFrameRejected,
            TrackingManagerInstance, &TrackingManager::OnDetectionFrameRejected);
    connect(tracking, &Tracking::SnapshotPublished, this,
            [this](int id, const QVector<ObjectInfo>& objects) {
        if (id == detectorTrackingTarget())
            updateTrackedObjectsView(objects);
        if (m_detectorTracking && m_runningDetectorTrackingId == id) {
            auto* active = TrackingManagerInstance->Trackings.value(id);
            const QString health = active ? active->HealthStatus() : QString();
            if (m_detectorTrackingHealth != health) {
                m_detectorTrackingHealth = health;
                refreshDetectorControls();
            }
            refreshCameraMotionReadout();
        }
        if (!ui || ui->cbSelectedTracking->currentIndex() != id)
            return;
        if (m_scene)
            m_scene->setTrackingObjects(objects, QStringLiteral("robot0"));

        const QString prefix = QString("Tracking.%1.").arg(id);
        const VariableManager& variables = VariableManager::instance();
        const QString state = variables.getVarScoped(ProjectName, prefix + "State", "-").toString();
        const qint64 encoderAge = variables.getVarScoped(ProjectName, prefix + "EncoderAgeMs", -1).toLongLong();
        const qint64 visionAge = variables.getVarScoped(ProjectName, prefix + "VisionAgeMs", -1).toLongLong();
        const int pendingFrames = variables.getVarScoped(ProjectName, prefix + "PendingFrames", 0).toInt();
        const int pendingEncoder = variables.getVarScoped(ProjectName, prefix + "PendingEncoderReads", 0).toInt();
        const qint64 latency = variables.getVarScoped(ProjectName, prefix + "LastCommitLatencyMs", 0).toLongLong();
        const QString lastFault = variables.getVarScoped(ProjectName, prefix + "LastFault").toString();
        ui->lbTrackingRealtimeState->setText(
            tr("Tracking status: %1 | encoder age %2 ms | camera age %3 ms | "
               "queued frames %4 | queued encoder samples %5 | commit latency %6 ms%7")
                .arg(state).arg(encoderAge).arg(visionAge).arg(pendingFrames)
                .arg(pendingEncoder).arg(latency)
                .arg(lastFault.isEmpty() ? QString() : tr(" | last fault: %1").arg(lastFault)));
    }, Qt::QueuedConnection);
    connect(tracking, &Tracking::VirtualEncoderPositionUpdated,
            this, [this, tracking](int, float position) {
        OnEncoderPositionReceived(getIDfromName(tracking->GetEncoderName()), position);
    }, Qt::QueuedConnection);

    connect(tracking, SIGNAL(TestPointUpdated(QVector3D)), this, SLOT(UpdateTestPoint(QVector3D)));

    // Initialize thresholds from current UI values
    tracking->IoUThreshold = ui->leIoUThreshold->text().toFloat();
    tracking->DistanceThreshold = ui->leDistanceThreshold->text().toFloat();
    TrackingManagerInstance->Trackings.append(tracking);
    trackingThread->start();
    const QString encoderType = trackingEncoderType(tracking->EncoderName);
    const float encoderSpeed = VariableManager::instance().getVarScoped(
        ProjectName, tracking->EncoderName + QStringLiteral(".Velocity")).toFloat();
    QMetaObject::invokeMethod(tracking, [tracking, encoderType, encoderSpeed] {
        tracking->SetVirtualEncoderVelocity(encoderSpeed);
        tracking->SetEncoderSourceType(encoderType);
    }, Qt::QueuedConnection);
    refreshDetectorTrackingTargets();
    if (m_scene)
        refreshSceneTracking();

    // Keep detection list name in sync with the currently created tracking
    if (ui && ui->leDetectingObjectListName)
    {
        ui->leDetectingObjectListName->setText(tracking->GetListName());
    }
    if (ImageProcessingInstance)
    {
        QMetaObject::invokeMethod(
            ImageProcessingInstance, "SetObjectsName", Qt::QueuedConnection,
            Q_ARG(QString, tracking->GetListName()));
    }
}

void RobotWindow::LoadTrackingThread()
{
    int id = ui->cbSelectedTracking->currentIndex();
    if (!TrackingManagerInstance || id < 0 || id >= TrackingManagerInstance->Trackings.count())
        return;
    Tracking* tracking = TrackingManagerInstance->Trackings.at(id);
    ui->leSelectedTrackingObjectList->setText(tracking->GetListName());
    const QSignalBlocker encoderSignals(ui->cbTrackingEncoderSource);
    const QString encoder = tracking->GetEncoderName();
    const int sourceIndex = ui->cbTrackingEncoderSource->findData(encoder);
    if (sourceIndex >= 0)
        ui->cbTrackingEncoderSource->setCurrentIndex(sourceIndex);
    else
        ui->cbTrackingEncoderSource->setCurrentText(encoder);
    ui->cbReverseEncoderValue->setChecked(VariableManager::instance().getVarScoped(
        ProjectName, QStringLiteral("tracking%1.ReverseEncoder").arg(id), false).toBool());
    ui->leVelocityVector->setText(VariableManager::instance().getVarScoped(
        ProjectName, QStringLiteral("tracking%1.DirectionVariable").arg(id),
        QStringLiteral("#tracking0.Vector1")).toString());
    if (m_scene) {
        refreshSceneTrackingSelector();
        m_scene->setTrackingObjects(tracking->getTrackedObjectsCopy(), QStringLiteral("robot0"));
    }

    const QString prefix = QString("tracking%1.Realtime.").arg(id);
    VariableManager& variables = VariableManager::instance();
    ui->sbTrackingPublishInterval->setValue(
        variables.getVarScoped(ProjectName, prefix + "PublishIntervalMs", 50).toInt());
    ui->sbTrackingVisionStale->setValue(
        variables.getVarScoped(ProjectName, prefix + "VisionStaleMs", 2000).toInt());
    ui->sbTrackingEncoderStale->setValue(
        variables.getVarScoped(ProjectName, prefix + "EncoderStaleMs", 2000).toInt());
    ui->sbTrackingFrameTimeout->setValue(
        variables.getVarScoped(ProjectName, prefix + "FrameTimeoutMs", 3000).toInt());
    ui->sbTrackingMaxFrames->setValue(
        variables.getVarScoped(ProjectName, prefix + "MaxPendingFrames", 8).toInt());
    ui->sbTrackingMaxEncoderReads->setValue(
        variables.getVarScoped(ProjectName, prefix + "MaxPendingEncoderReads", 24).toInt());
    ui->sbTrackingConfirmationFrames->setValue(
        variables.getVarScoped(ProjectName, prefix + "ConfirmationFrames", 2).toInt());
    ui->sbTrackingDuplicateRadius->setValue(
        variables.getVarScoped(ProjectName, prefix + "DuplicateRadiusMm", 5.0).toDouble());

}

void RobotWindow::LoadSettings()
{
    LoadGeneralSettings();
//    LoadJoggingSettings(setting);
//    Load2DSettings(setting);
//    Load3DSettings(setting);
    LoadExternalDeviceSettings();
//    LoadTerminalSettings(setting);
//    LoadGcodeEditorSettings(setting);
    LoadObjectDetectorSetting();
    DeltaDrawingExporter->restoreParameters(
        VariableManager::instance().getVarScoped(ProjectName, "Drawing.Parameters").toMap());
//    LoadPluginSetting(setting);
}

void RobotWindow::LoadGeneralSettings()
{
    QStringList devices = QStringList() << "robot" << "conveyor" << "encoder" << "slider" << "device";

    for (int i = 0; i < devices.count(); i++)
    {
        QString device = devices.at(i);
        
        for (int id = 0; id < 20; id++)
        {
            const QString name = device + QString::number(id);
            if (m_removedSerialDevices.contains(name))
                continue;
            const QString prefix = ProjectName + "." + name;
            if (m_inventoryIds.contains(name))
                QMetaObject::invokeMethod(DeviceManagerInstance, "EnsureRegistered", Qt::QueuedConnection,
                                          Q_ARG(int, i), Q_ARG(int, id));

            if (VariableManager::instance().containsSubKey(prefix))
            {
                if (device == "conveyor")
                    m_deviceCommandBroker->setConveyorProfile(name, conveyorProfile(name));
                if (device == "encoder")
                    applyEncoderRoute(name);
                const QString comName = VariableManager::instance()
                    .getVar(prefix + ".COM.Name", "NONE").toString().trimmed();
                if (comName.isEmpty() || comName == "NONE")
                    continue;
                m_inventoryPorts.insert(name, comName);

                const QString state = VariableManager::instance().getVar(prefix + ".COM.State", false).toString();
                if (state != "open")
                    continue;

                if (comName.compare(QStringLiteral("auto"), Qt::CaseInsensitive) != 0
                    && !Device::IsTcpAddress(comName) && !savedSerialPortExists(comName)) {
                    logProjectActivity(tr("%1 is offline. Saved serial port %2 is unavailable. "
                                   "Reconnect the device or select a port in Device.")
                                    .arg(name, comName));
                    continue;
                }
                emit ChangeDeviceState(name, true, comName, savedSerialBaudrate(name));
            }
        }
    }
    
    // Load robot settings after general settings
    LoadRobotSettings();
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
        ui->cbRobotDOF->setCurrentIndex(savedDOFIndex);
    }
    
    // Reset flag after loading
    isLoadingSettings = false;
}

void RobotWindow::LoadJoggingSettings(QSettings *setting)
{

}

void RobotWindow::Load2DSettings(QSettings *setting)
{

}

void RobotWindow::Load3DSettings(QSettings *setting)
{

}

void RobotWindow::LoadExternalDeviceSettings()
{
    loadConveyorSettings();
    loadEncoderSettings();
}

void RobotWindow::loadConveyorSettings()
{
    //---- Conveyor -----
    QString prefix = ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".";

    const QSignalBlocker blockType(ui->cbConveyorType);
    ui->cbConveyorType->setCurrentIndex(conveyorProfile(ui->cbSelectedConveyor->currentText()));
    const QSignalBlocker blockAuto(ui->cbAutoScanConveyor);
    ui->cbAutoScanConveyor->setChecked(VariableManager::instance().getVar(prefix + "AutoScan", false).toBool());
    // Loading a device's saved mode must never send M310 to the conveyor.
    const QSignalBlocker blockMode(ui->cbConveyorMode);
    ui->cbConveyorMode->setCurrentIndex(VariableManager::instance().getVar(prefix + "ConveyorMode").toInt());
    ui->leConveyorXSpeed->setText(VariableManager::instance().getVar(prefix + "ConveyorSpeed", 50).toString());
    ui->leConveyorXPosition->setText(VariableManager::instance().getVar(prefix + "ConveyorPosition", 0).toString());
    ui->leConveyorXAbsolutePosition->setText(VariableManager::instance().getVar(prefix + "ConveyorAbsolutePosition", 0).toString());
    for (auto* field : {ui->pbStartCustomConveyor1Command, ui->pbStopCustomConveyor1Command,
                        ui->pbStartCustomConveyor2Command, ui->pbStopCustomConveyor2Command,
                        ui->pbStartCustomConveyor3Command, ui->pbStopCustomConveyor3Command}) {
        if (field->property("defaultCommand").isValid())
            field->setText(VariableManager::instance().getVar(prefix + "Commands." + field->objectName(),
                                                              field->property("defaultCommand")).toString());
    }
    ChangeConveyorType(ui->cbConveyorType->currentIndex());
}

void RobotWindow::loadEncoderSettings()
{
    const QString encoder = ui->cbSelectedEncoder->currentText();
    if (!encoder.startsWith("encoder"))
        return;
    const QSignalBlocker blockType(ui->cbEncoderType);
    const QSignalBlocker blockLink(ui->cbLinkToConveyorX);
    const QSignalBlocker blockSource(ui->cbConveyorLinkToEncoder);
    const QSignalBlocker blockChannel(ui->sbConveyorEncoderChannel);
    const auto& variables = VariableManager::instance();
    const auto value = [&](const QString& key, const QVariant& fallback = {}) {
        return variables.getVarScoped(ProjectName, encoder + "." + key, fallback);
    };
    ui->cbEncoderType->setCurrentIndex(value("EncoderType", 0).toInt());
    ui->cbLinkToConveyorX->setCheckState(static_cast<Qt::CheckState>(value("ConveyorLinkToEncoder", 0).toInt()));
    const int sourceIndex = ui->cbConveyorLinkToEncoder->findText(value("ConveyorSource", "conveyor0").toString());
    ui->cbConveyorLinkToEncoder->setCurrentIndex(qMax(0, sourceIndex));
    ui->sbConveyorEncoderChannel->setValue(value("ConveyorChannel", getIDfromName(encoder) + 1).toInt());
    ui->leEncoderInterval->setText(value("Interval").toString());
    ui->leEncoderVelocity->setText(value("Velocity").toString());
    ChangeEncoderType(ui->cbEncoderType->currentIndex());
}

void RobotWindow::applyEncoderRoute(const QString& encoder)
{
    if (encoder.isEmpty())
        return;
    auto& variables = VariableManager::instance();
    const QString calibration = encoder + QStringLiteral(".Calibration.");
    const QString savedRoute = variables.getVarScoped(ProjectName, calibration + "Route").toString();
    if (!savedRoute.isEmpty() && savedRoute != beltEncoderRoute(encoder) &&
        variables.getVarScoped(ProjectName, calibration + "IsValid", false).toBool()) {
        variables.updateVarScoped(ProjectName, calibration + "IsValid", false);
        variables.scheduleSave();
        if (TrackingManagerInstance)
            QMetaObject::invokeMethod(TrackingManagerInstance, "ReloadEncoderCalibration",
                                      Qt::QueuedConnection, Q_ARG(int, getIDfromName(encoder)));
    }
    const int type = variables.getVarScoped(ProjectName, encoder + ".EncoderType", 0).toInt();
    const bool linked = variables.getVarScoped(ProjectName, encoder + ".ConveyorLinkToEncoder", 0).toInt() == Qt::Checked;
    QString source = (type == ui->cbEncoderType->findText("Sub Encoder") ||
                            (type == ui->cbEncoderType->findText("X Encoder") && linked))
        ? variables.getVarScoped(ProjectName, encoder + ".ConveyorSource", "conveyor0").toString()
        : QString();
    if (!source.isEmpty() && !m_removedSerialDevices.contains(source) &&
        ui->cbConveyorLinkToEncoder->findText(source) < 0)
        source = QStringLiteral("conveyor0");
    const int channel = ConveyorProtocol::hasModeQuery(conveyorProfile(source)) ? 0 :
        qBound(1, variables.getVarScoped(ProjectName, encoder + ".ConveyorChannel",
                                        getIDfromName(encoder) + 1).toInt(), 3);
    m_deviceCommandBroker->SetDeviceRoute(encoder, source, channel);
    QMetaObject::invokeMethod(DeviceManagerInstance, "SetEncoderLinkedConveyor", Qt::QueuedConnection,
                              Q_ARG(int, getIDfromName(encoder)),
                              Q_ARG(int, source.isEmpty() ? -1 : getIDfromName(source)),
                              Q_ARG(int, channel));
    refreshSceneTracking();
}

void RobotWindow::LoadTerminalSettings(QSettings *setting)
{

}

void RobotWindow::LoadGcodeEditorSettings(QSettings *setting)
{
    setting->beginGroup("GcodeEditor");

    setting->endGroup();
}

void RobotWindow::LoadObjectDetectorSetting()
{
    const QScopedValueRollback<bool> restoring(m_restoringCameraMapping, true);
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    if (ParameterPanel)
        ParameterPanel->SetProfile(ui->cbSelectedDetecting->currentText());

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
    const bool resizeEnabled =
        VariableManager::instance().getVar(prefix + "ResizeEnabled", true).toBool();
    {
        const QSignalBlocker blocker(ui->tbAutoResizeImage);
        ui->tbAutoResizeImage->setChecked(resizeEnabled);
    }
    m_imagePipelineController->configureAutoResize(resizeEnabled);

    emit GotResizePara(cv::Size(ui->leImageWidth->text().toInt(), ui->leImageHeight->text().toInt()));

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


    auto& variables = VariableManager::instance();
    ui->leEdgeThreshold->setText(variables.getVar(prefix + "EdgeThreshold", 100).toString());
    ui->leCenterThreshold->setText(variables.getVar(prefix + "CenterThreshold", 20).toString());
    ui->leMinRadius->setText(variables.getVar(prefix + "MinRadius", 5).toString());
    ui->leMaxRadius->setText(variables.getVar(prefix + "MaxRadius", 80).toString());
    const QString algorithm = variables.getVar(prefix + "DetectAlgorithm",
        QStringLiteral("Find Blobs")).toString();
    {
        const QSignalBlocker block(ui->cbDetectingAlgorithm);
        ui->cbDetectingAlgorithm->setCurrentIndex(qMax(0, ui->cbDetectingAlgorithm->findText(algorithm)));
    }
    SelectObjectDetectingAlgorithm(ui->cbDetectingAlgorithm->currentIndex());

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

void RobotWindow::InitDefaultValue()
{
    ChangeEncoderType(ui->cbEncoderType->currentIndex());

    ui->pbSaveTrackingManager->click();

    ui->twModule->setCurrentIndex(0);
    ui->twDevices->setCurrentIndex(0);

#ifdef Q_OS_MACOS
    baseFontSize = 14;
#else
    baseFontSize = 12;
#endif
    const QString zoomKey = QStringLiteral("ProgramEditor/Zoom/") + ProjectName;
    const int stored = QSettings().value(zoomKey, 100).toInt();
    const int zoom = ui->cbGScriptEditorZoom->findText(QStringLiteral("%1%").arg(stored));
    {
        const QSignalBlocker blocker(ui->cbGScriptEditorZoom);
        ui->cbGScriptEditorZoom->setCurrentIndex(zoom >= 0 ? zoom : 2);
    }
    changeFontSize(ui->cbGScriptEditorZoom->currentIndex());
    markGcodeEditorClean();

    ChangeRobotModel(ui->cbRobotModel->currentIndex());
    //------ Hide UI ----
    ui->fCapturingImages->setVisible(false);
    ui->lwImageList->setVisible(false);

    // ------- Tracking -------
    SaveTrackingManager();
}

void RobotWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    updateModuleTabLabels();
    updateResponsiveLayout();
}

bool RobotWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (ui && watched == ui->twModule && event->type() == QEvent::Resize)
        updateModuleTabLabels();
    if (ui && watched == ui->tObjectDetecting && event->type() == QEvent::Resize)
        updateDetectorWorkspaceLayout();
    if (ui && watched == ui->fImageViewer && event->type() == QEvent::Resize)
        updateDetectorImageTools();
    if (ui && watched == ui->splitter_2->handle(1)
        && event->type() == QEvent::MouseButtonDblClick) {
        m_preferredDeviceShare = -1.0;
        QSettings().remove(deviceShareKey);
        setDeviceDockVisible(true, true);
        applyWorkspaceSplit();
        return true;
    }
    if (ui && watched == ui->splitter_2 && event->type() == QEvent::Resize)
        applyWorkspaceSplit();

    return QMainWindow::eventFilter(watched, event);
}

void RobotWindow::updateModuleTabLabels()
{
    if (!ui || !ui->twModule)
        return;

    const bool compact = ui->twModule->width() < 700;
    const struct ModuleTabLabel {
        int index;
        const char *full;
        const char *shortLabel;
    } labels[] = {
        { 0, "Program", "Program" },
        { 1, "Vision", "Vision" },
        { 2, "Geometry", "Geometry" },
        { 3, "Drawing", "Draw" },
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
    // Hide the contents, not the splitter child: Qt otherwise hides the
    // adjacent handle too, taking the only way to reopen Device with it.
    auto* deviceSlot = new QWidget;
    auto* deviceLayout = new QVBoxLayout(deviceSlot);
    deviceLayout->setContentsMargins(0, 0, 0, 0);
    deviceLayout->addWidget(ui->DeviceTabManagerWidget);
    ui->splitter_2->insertWidget(0, deviceSlot);
    ui->splitter_2->setCollapsible(0, false);
    ui->splitter_2->setCollapsible(1, true);
    ui->splitter_2->setHandleWidth(workspaceHandleWidth);
    ui->splitter_2->setStretchFactor(0, 1);
    ui->splitter_2->setStretchFactor(1, 1);
    const double savedShare = QSettings().value(deviceShareKey, -1.0).toDouble();
    if (savedShare > 0.0 && savedShare <= 1.0)
        m_preferredDeviceShare = savedShare;
    ui->splitter_2->handle(1)->setToolTip(
        tr("Drag to resize the device panel and workspace. Double-click to reset."));
    ui->splitter_2->handle(1)->setAccessibleName(tr("Device panel and workspace divider"));
    ui->splitter_2->handle(1)->installEventFilter(this);
    connect(ui->splitter_2, &QSplitter::splitterMoved, this,
            [this](int, int) {
        const auto sizes = ui->splitter_2->sizes();
        if (!ui->DeviceTabManagerWidget->isHidden() && sizes.size() == 2 && sizes[0] > 0) {
            m_preferredDeviceShare = double(sizes[0]) / (sizes[0] + sizes[1]);
            QSettings().setValue(deviceShareKey, m_preferredDeviceShare);
        }
        updateModuleTabLabels();
    });

    ui->twModule->installEventFilter(this);

    auto* handle = ui->splitter_2->handle(1);
    auto* handleLayout = new QVBoxLayout(handle);
    handleLayout->setContentsMargins(0, 0, 0, 0);
    m_deviceDockToggle = new QToolButton(handle);
    m_deviceDockToggle->setObjectName(QStringLiteral("deviceDockToggle"));
    m_deviceDockToggle->setAutoRaise(true);
    m_deviceDockToggle->setFocusPolicy(Qt::StrongFocus);
    m_deviceDockToggle->setCursor(Qt::PointingHandCursor);
    m_deviceDockToggle->setFixedSize(workspaceHandleWidth, 44);
    handleLayout->addWidget(m_deviceDockToggle, 0, Qt::AlignCenter);

    connect(m_deviceDockToggle, &QToolButton::clicked, this, [this]() {
        setDeviceDockVisible(ui->DeviceTabManagerWidget->isHidden(), true);
    });
    connect(ui->twModule, &QTabWidget::currentChanged, this,
            [this](int) { updateResponsiveLayout(); });

    updateShellToggleState();
    ui->splitter_2->installEventFilter(this);
}

void RobotWindow::updateResponsiveLayout()
{
    if (!ui || !ui->twModule)
        return;

    // Keep manual controls reachable when a project opens on a laptop.
    const bool compactWorkspace = width() < compactWindowWidth &&
                                  !m_activeInventoryId.startsWith(QStringLiteral("robot"));
    if (!m_deviceDockUserOverride)
        setDeviceDockVisible(!compactWorkspace);

    updateShellToggleState();
}

void RobotWindow::setDeviceDockVisible(bool visible, bool userInitiated)
{
    if (userInitiated)
        m_deviceDockUserOverride = true;

    if (visible == !ui->DeviceTabManagerWidget->isHidden()) {
        updateShellToggleState();
        return;
    }

    ui->splitter_2->widget(0)->setMaximumWidth(visible ? QWIDGETSIZE_MAX : 0);
    ui->DeviceTabManagerWidget->setVisible(visible);
    applyWorkspaceSplit();
    updateModuleTabLabels();
    updateShellToggleState();
}

void RobotWindow::applyWorkspaceSplit()
{
    if (!ui || !ui->splitter_2)
        return;

    const int available = qMax(0, ui->splitter_2->width() - ui->splitter_2->handleWidth());
    const double share = m_preferredDeviceShare > 0.0 ? m_preferredDeviceShare
        : defaultDeviceShare;
    const int deviceWidth = ui->DeviceTabManagerWidget->isHidden() ? 0 : qRound(available * share);
    ui->splitter_2->setSizes({deviceWidth, available - deviceWidth});
    updateModuleTabLabels();
}


void RobotWindow::updateShellToggleState()
{
    if (m_deviceDockToggle) {
        const bool visible = !ui->DeviceTabManagerWidget->isHidden();
        const QString action = visible ? tr("Hide device panel") : tr("Show device panel");
        m_deviceDockToggle->setArrowType(visible ? Qt::LeftArrow : Qt::RightArrow);
        m_deviceDockToggle->setToolTip(action);
        m_deviceDockToggle->setAccessibleName(action);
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
    auto applyExpandedState = [contentWidgets](bool expanded) {
        for (const QPointer<QWidget>& widget : contentWidgets) {
            if (widget)
                widget->setVisible(expanded);
        }
    };
    connect(group, &QGroupBox::toggled, this, applyExpandedState);
    group->setChecked(initiallyExpanded);
    applyExpandedState(initiallyExpanded);
}

void RobotWindow::setupPointToolWorkspace()
{
    if (!ui || !ui->fPointTool || m_geometryPages)
        return;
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
    ui->label_239->setText(tr("Source X"));
    ui->label_240->setText(tr("Source Y"));
    ui->label_223->setText(tr("Apply transform"));
    ui->label_222->setText(tr("Transform variable"));
    ui->label_241->setText(QString::fromUtf8("\xE2\x86\x92"));
    ui->label_221->setText(tr("Target X"));
    ui->label_214->setText(tr("Target Y"));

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
    ui->leTestPointX->setPlaceholderText(tr("Source X"));
    ui->leTestPointY->setPlaceholderText(tr("Source Y"));
    ui->leTargetTestPointX->setPlaceholderText(tr("Target X"));
    ui->leTargetTestPointY->setPlaceholderText(tr("Target Y"));
    ui->leCloudTestInputX->setPlaceholderText(tr("Image X px"));
    ui->leCloudTestInputY->setPlaceholderText(tr("Image Y px"));
    ui->leCloudTestOutputX->setPlaceholderText(tr("Robot X mm"));
    ui->leCloudTestOutputY->setPlaceholderText(tr("Robot Y mm"));
    buildGeometryPages();
}

void RobotWindow::setupProgressiveDisclosure()
{
    makeCollapsibleGroup(ui->gbObjectManagement, false);

    setupPointToolWorkspace();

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

QString RobotWindow::GetRealNameWidget(QString name)
{
    QMapIterator<QString, QString> i(ParseNames);
    while (i.hasNext()) {
        i.next();
        if (i.key() == name)
            return i.value();
    }

    return "";
}

QString RobotWindow::GetRedefineNameWidget(QString name)
{
    QMapIterator<QString, QString> i(ParseNames);
    while (i.hasNext()) {
        i.next();
        if (i.key() == name)
            return i.key();
    }

    return "";
}

QStringList RobotWindow::GetShareDisplayWidgetNames()
{
    QStringList list;
    list.append("CameraWidget");

    return list;
}

void RobotWindow::ActivateButtonByName(const QString &buttonName)
{
    QPushButton *button = findChild<QPushButton*>(buttonName);
    if (button) {
        button->click();
    }
}

void RobotWindow::ActiveWidgetByName(QString type, QString name, QString action)
{
    // An already-open Web Control page can still send the former widget IDs.
    if (type == "QToolButton" || type == "QPushButton") {
        static const QHash<QString, QString> legacyStepButtons = {
            {"pbLeft", "tbStepXMinus"}, {"pbRight", "tbStepXPlus"},
            {"pbBackward", "tbStepYMinus"}, {"pbForward", "tbStepYPlus"},
            {"pbDown", "tbStepZMinus"}, {"pbUp", "tbStepZPlus"},
        };
        name = legacyStepButtons.value(name, name);
    }
    logProjectActivity(QString("ActiveWidgetByName called: %1 %2 %3").arg(type).arg(name).arg(action));
    qDebug() << "ActiveWidgetByName called:" << type << name << action;
    
    bool buttonFound = false;
    
    if (type == "QPushButton")
    {
        QPushButton *button = findChild<QPushButton*>(name);
        if (button && action == "click")
        {
            qDebug() << "Clicking QPushButton:" << name;
            logProjectActivity(QString("Successfully clicked QPushButton: %1").arg(name));
            button->click();
            buttonFound = true;
        }
        else
        {
            qDebug() << "QPushButton not found or invalid action:" << name << action;
            // Try as QToolButton fallback
            QToolButton *toolButton = findChild<QToolButton*>(name);
            if (toolButton && action == "click")
            {
                qDebug() << "Fallback: Clicking as QToolButton:" << name;
                logProjectActivity(QString("Fallback: Successfully clicked QToolButton: %1").arg(name));
                toolButton->click();
                buttonFound = true;
            }
        }
    }
    else if (type == "QToolButton")
    {
        QToolButton *button = findChild<QToolButton*>(name);
        if (button && action == "click")
        {
            qDebug() << "Clicking QToolButton:" << name;
            logProjectActivity(QString("Successfully clicked QToolButton: %1").arg(name));
            button->click();
            buttonFound = true;
        }
        else if (button && action == "toggle")
        {
            qDebug() << "Toggling QToolButton:" << name;
            logProjectActivity(QString("Successfully toggled QToolButton: %1").arg(name));
            button->setChecked(!button->isChecked());
            buttonFound = true;
        }
        else
        {
            qDebug() << "QToolButton not found or invalid action:" << name << action;
            // Try as QPushButton fallback
            QPushButton *pushButton = findChild<QPushButton*>(name);
            if (pushButton && action == "click")
            {
                qDebug() << "Fallback: Clicking as QPushButton:" << name;
                logProjectActivity(QString("Fallback: Successfully clicked QPushButton: %1").arg(name));
                pushButton->click();
                buttonFound = true;
            }
        }
    }
    else if (type == "QRadioButton")
    {
        QRadioButton *button = findChild<QRadioButton*>(name);
        if (button && action == "toggle")
        {
            qDebug() << "Toggling QRadioButton:" << name;
            logProjectActivity(QString("Successfully toggled QRadioButton: %1").arg(name));
            button->toggle();
            buttonFound = true;
        }
        else if (button && action == "check")
        {
            qDebug() << "Checking QRadioButton:" << name;
            logProjectActivity(QString("Successfully checked QRadioButton: %1").arg(name));
            if (RobotJogControls::isPreset(*ui, button)) {
                // A displayed hold preset may not be the stored step. Honor
                // an explicit browser selection even when it looks selected.
                RobotJogControls::displayStep(*ui, RobotParameters[RbID].Step);
            }
            button->setChecked(true);
            buttonFound = true;
        }
        else
        {
            qDebug() << "QRadioButton not found or invalid action:" << name << action;
        }
    }
    else if (type == "QCheckBox")
    {
        QCheckBox *checkBox = findChild<QCheckBox*>(name);
        if (checkBox && action == "toggle")
        {
            qDebug() << "Toggling QCheckBox:" << name;
            checkBox->toggle();
        }
        else if (checkBox && (action == "true" || action == "false"))
        {
            qDebug() << "Setting QCheckBox:" << name << "to" << action;
            checkBox->setChecked(action == "true");
        }
        else
        {
            qDebug() << "QCheckBox not found or invalid action:" << name << action;
        }
    }
    else if (type == "QLineEdit")
    {
        QLineEdit *lineEdit = findChild<QLineEdit*>(name);
        if (lineEdit)
        {
            qDebug() << "Setting QLineEdit:" << name << "to" << action;
            lineEdit->setText(action);
            emit lineEdit->returnPressed();
        }
        else
        {
            qDebug() << "QLineEdit not found:" << name;
        }
    }
    else if (type == "QComboBox")
    {
        QComboBox *comboBox = findChild<QComboBox*>(name);
        if (comboBox)
        {
            // Try to set by text first
            int index = comboBox->findText(action);
            if (index >= 0)
            {
                qDebug() << "Setting QComboBox:" << name << "to text:" << action;
                comboBox->setCurrentIndex(index);
            }
            else
            {
                // Try to set by index
                bool ok;
                int indexValue = action.toInt(&ok);
                if (ok && indexValue >= 0 && indexValue < comboBox->count())
                {
                    qDebug() << "Setting QComboBox:" << name << "to index:" << indexValue;
                    comboBox->setCurrentIndex(indexValue);
        }
                else
                {
                    qDebug() << "QComboBox invalid value:" << name << action;
                }
            }
        }
        else
        {
            qDebug() << "QComboBox not found:" << name;
        }
    }
    else if (type == "QSpinBox")
    {
        QSpinBox *spinBox = findChild<QSpinBox*>(name);
        if (spinBox)
        {
            bool ok;
            int value = action.toInt(&ok);
            if (ok)
            {
                qDebug() << "Setting QSpinBox:" << name << "to" << value;
                spinBox->setValue(value);
            }
            else
            {
                qDebug() << "QSpinBox invalid value:" << name << action;
            }
        }
        else
        {
            qDebug() << "QSpinBox not found:" << name;
        }
    }
    else if (type == "QDoubleSpinBox")
    {
        QDoubleSpinBox *doubleSpinBox = findChild<QDoubleSpinBox*>(name);
        if (doubleSpinBox)
        {
            bool ok;
            double value = action.toDouble(&ok);
            if (ok)
            {
                qDebug() << "Setting QDoubleSpinBox:" << name << "to" << value;
                doubleSpinBox->setValue(value);
            }
            else
            {
                qDebug() << "QDoubleSpinBox invalid value:" << name << action;
            }
        }
        else
        {
            qDebug() << "QDoubleSpinBox not found:" << name;
        }
    }
    else if (type == "QSlider")
    {
        QSlider *slider = findChild<QSlider*>(name);
        if (slider)
        {
            bool ok;
            int value = action.toInt(&ok);
            if (ok)
            {
                qDebug() << "Setting QSlider:" << name << "to" << value;
                slider->setValue(value);
            }
            else
            {
                qDebug() << "QSlider invalid value:" << name << action;
            }
        }
        else
        {
            qDebug() << "QSlider not found:" << name;
        }
    }
    else
    {
        qDebug() << "Unsupported widget type:" << type;
        logProjectActivity(QString("Unsupported widget type: %1 %2 %3").arg(type).arg(name).arg(action));
    }
    
    // Log if no button was found
    if (!buttonFound && (type == "QPushButton" || type == "QToolButton"))
    {
        logProjectActivity(QString("ERROR: Button not found: %1 %2 %3").arg(type).arg(name).arg(action));
    }
}

void RobotWindow::GetDeviceInfo(QString json)
{
    CloseLoadingPopup();
    QJsonDocument jsonDocument = QJsonDocument::fromJson(json.toUtf8());
    QJsonObject jsonObject = jsonDocument.object();

    int id = jsonObject.value("id").toInt();
    QString device = jsonObject.value("device").toString();
    QString com_name = jsonObject.value("com_name").toString();
    QString state = jsonObject.value("state").toString();
    QString response = jsonObject.value("response").toString();
    QString gcode = jsonObject.value("gcode").toString();

    const QString transportDevice = device.toLower() + QString::number(id);
    const bool recoveryConnect = gcode == QStringLiteral("connect") && m_reconnectingRobot == transportDevice;
    if (gcode == QStringLiteral("connect") && !m_scanningConveyors.contains(transportDevice))
        m_openingInventoryDevices.remove(transportDevice);
    if (m_removedSerialDevices.contains(transportDevice)) {
        if (state == QStringLiteral("open"))
            emit ChangeDeviceState(transportDevice, false, {});
        return;
    }
    const bool wasOnline = m_onlineDevices.contains(transportDevice);
    const bool portChanged = m_inventoryPorts.value(transportDevice) != com_name;
    if (state == QStringLiteral("open") || state == QStringLiteral("close")) {
        if (state == QStringLiteral("open")) {
            m_onlineDevices.insert(transportDevice);
            addInventoryDevice(transportDevice);
        } else {
            m_onlineDevices.remove(transportDevice);
            m_confirmedVacuum.remove(transportDevice);
        }
        if (!wasOnline && state == QStringLiteral("open")) {
            emit ActivityLog::instance().resolved(ProjectName, transportDevice, -1);
            recordActivity({tr("Connected"), ProjectName, transportDevice});
        }
        if (wasOnline && state == QStringLiteral("close") && gcode == QStringLiteral("disconnect")) {
            const auto reason = jsonObject.value("connection_error").toString();
            if (reason.isEmpty())
                recordActivity({tr("Disconnected"), ProjectName, transportDevice});
            else
                recordDeviceError(transportDevice, reason);
        }
        if (wasOnline != m_onlineDevices.contains(transportDevice) || portChanged) {
            m_inventoryPorts.insert(transportDevice, com_name);
            refreshDeviceInventory();
        }
    }
    if (state == QStringLiteral("open")) {
        // GetInfo is also emitted for ordinary position/settings updates. Only
        // a new transport session can restore response correlation after Stop.
        if (!m_connectedBrokerTransports.contains(transportDevice)) {
            if (m_deviceCommandBroker &&
                m_deviceCommandBroker->ResetDeviceCommunication(transportDevice)) {
                m_connectedBrokerTransports.insert(transportDevice);
                if (device == "conveyor")
                    readConveyorMode(transportDevice);
            }
        }
    } else if (state == QStringLiteral("close")) {
        m_connectedBrokerTransports.remove(transportDevice);
        if (m_localJogDevice == transportDevice) m_localJogDevice.clear();
        if (m_deviceCommandBroker)
            m_deviceCommandBroker->HandleDeviceUnavailable(
                transportDevice, jsonObject.value("connection_error").toString());
    }

    if (gcode == QStringLiteral("connect")) {
        if (recoveryConnect) {
            if (state == QStringLiteral("open")) {
                m_recoveryPositionRequest = m_deviceCommandBroker->Submit(
                    "recovery/robot", transportDevice, "Position", DeviceCommandBroker::Origin::Recovery,
                    true, manualCommandTimeoutMs(transportDevice, "Position"));
                if (!m_recoveryPositionRequest)
                    finishRobotRecovery(tr("The robot position check could not start. Retry recovery."));
            } else {
                const QString error = jsonObject.value("connection_error").toString();
                finishRobotRecovery(error.isEmpty() ? tr("Could not open the robot connection.") : error);
            }
        }
        const int baudrate = jsonObject.value("baudrate").toInt();
        if (state == QStringLiteral("open") && baudrate > 0) {
            VariableManager::instance().updateVarScoped(ProjectName, transportDevice + ".COM.Baudrate", baudrate);
            VariableManager::instance().scheduleSave();
            rememberSerialPort(transportDevice, com_name, jsonObject.value("serial_identity").toString());
        } else if (state == QStringLiteral("close")) {
            const auto error = jsonObject.value("connection_error").toString();
            recordDeviceError(transportDevice, error.isEmpty() ? tr("Connection failed") : error);
        }
    }

            QString devicePrefix = getDevicePrefix(device, id);
        QHash<QString, QVariant> deviceUpdates;
        deviceUpdates["COM.Name"] = com_name;
        deviceUpdates["COM.State"] = state;
        batchUpdateVariables(devicePrefix, deviceUpdates);

    QHash<QString, QVariant> runtimeDeviceState;
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("Connected"), state == QStringLiteral("open"));
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("State"), state);
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("LastResponse"), response);
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("LastCommand"), gcode);
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("UpdatedAt"),
                              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (device == QStringLiteral("robot")) {
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.X"), jsonObject.value("x").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.Y"), jsonObject.value("y").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.Z"), jsonObject.value("z").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.W"), jsonObject.value("w").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.U"), jsonObject.value("u").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.V"), jsonObject.value("v").toDouble());
    }
    VariableManager::instance().updateBatchScoped(
        ProjectName, runtimeDeviceState, VariableManager::Persistence::Runtime);

    if (portChanged || gcode == QStringLiteral("connect"))
        updateConnectionSummary(transportDevice, com_name);
    QString prefix = devicePrefix;

    if (device == "robot" && id == ui->cbSelectedRobot->currentIndex())
    {
        m_selectedRobotConnected = state == QStringLiteral("open");
        updateHomeAvailability();

        float x = jsonObject.value("x").toDouble();
        float y = jsonObject.value("y").toDouble();
        float z = jsonObject.value("z").toDouble();
        float w = jsonObject.value("w").toDouble();
        float u = jsonObject.value("u").toDouble();
        float v = jsonObject.value("v").toDouble();

        float home_x = jsonObject.value("home_x").toDouble();
        float home_y = jsonObject.value("home_y").toDouble();
        float home_z = jsonObject.value("home_z").toDouble();
        float home_w = jsonObject.value("home_w").toDouble();
        float home_u = jsonObject.value("home_u").toDouble();
        float home_v = jsonObject.value("home_v").toDouble();

        ReceiveHomePosition(home_x, home_y, home_z, home_w, home_u, home_v);

        RobotParameters[RbID].X = x;
        RobotParameters[RbID].Y = y;
        RobotParameters[RbID].Z = z;
        RobotParameters[RbID].W = w;
        RobotParameters[RbID].U = u;
        RobotParameters[RbID].V = v;

        if (state == "open")
        {
            ui->pbConnectRobot->setText("Disconnect");
            ui->pbConnectRobot->setEnabled(true);
        }
        else
        {
            ui->pbConnectRobot->setText("Connect");
            ui->pbConnectRobot->setEnabled(true);
        }


        if (!wasOnline && state == QStringLiteral("open") && gcode == QStringLiteral("connect") &&
            !recoveryConnect)
        {
            emit Send(DeviceManager::ROBOT, "Position");
        }



//        VariableManager::instance().updateVar(prefix + "Port", com_name);
//        VariableManager::instance().updateVar(prefix + "State", state);
    }

    else if (device == "device" && id == getIDfromName(ui->cbSelectedDevice->currentText()))
    {
        if (state == "open")
        {
            ui->pbExternalControllerConnect->setText("Disconnect");
        }
        else
        {
            ui->pbExternalControllerConnect->setText("Connect");
        }


    }

    else if (device == "conveyor" && id == getIDfromName(ui->cbSelectedConveyor->currentText()))
    {
        updateConveyorConnectionButton();

        updateConveyorControls();
    }

    else if (device == "encoder" && id == getIDfromName(ui->cbSelectedEncoder->currentText()))
    {
        if (state == "open")
        {
            ui->pbConnectEncoder->setText("Disconnect");
        }
        else
        {
            ui->pbConnectEncoder->setText("Connect");
        }

    }

    else if (device == "slider" && id == getIDfromName(ui->cbSelectedSlider->currentText()))
    {
        if (state == "open")
        {
            ui->pbSlidingConnect->setText("Disconnect");
        }
        else
        {
            ui->pbSlidingConnect->setText("Connect");
        }

    }
}

void RobotWindow::GetDeviceResponse(QString idName, QString response)
{
    UpdateTermite(idName, response, 0);

    const auto reply = response.trimmed();
    const bool controllerStopped = idName.startsWith("robot") &&
        (reply.startsWith("Delta:EStop", Qt::CaseInsensitive) ||
         reply.compare("Delta:Stop", Qt::CaseInsensitive) == 0 ||
         reply.compare("Delta:Pause", Qt::CaseInsensitive) == 0);
    if (controllerStopped || reply.startsWith("error", Qt::CaseInsensitive))
        recordDeviceError(idName, reply);
    if (controllerStopped && m_cellSupervisor &&
        m_cellSupervisor->state() != CellSupervisor::State::Faulted)
        m_cellSupervisor->ReportFault(tr("%1 · %2").arg(idName, reply));

    QHash<QString, QVariant> responseState;
    responseState.insert(idName + QStringLiteral(".LastResponse"), response);
    responseState.insert(idName + QStringLiteral(".LastResponseAt"),
                         QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    responseState.insert(idName + QStringLiteral(".HasError"),
                         controllerStopped || response.contains(QStringLiteral("error"), Qt::CaseInsensitive));
    VariableManager::instance().updateBatchScoped(
        ProjectName, responseState, VariableManager::Persistence::Runtime);

    static QTime previousEncoderUITime = QTime::currentTime();
    int timeDiff = previousEncoderUITime.msecsTo(QTime::currentTime());
    if (timeDiff < 500)
        return;
    previousEncoderUITime = QTime::currentTime();

    if (idName.contains("device"))
    {
        DisplayTextFromExternalMCU(response);
    }

}

void RobotWindow::UpdateVarToView(QString fullKey, QVariant value)
{
    QStandardItem *parent = VarViewModel.invisibleRootItem();
    UnityTool::UpdateVarToModel(parent, fullKey, value);
}

void RobotWindow::UpdateObjectsToView()
{
    const int target = detectorTrackingTarget();
    if (target == m_objectsTrackingTarget)
        return;
    m_objectsTrackingTarget = target;
    ObjectModel->setObjectInfoList({});
    updateTrackedObjectsView(target >= 0
        ? TrackingManagerInstance->Trackings.at(target)->getTrackedObjectsCopy()
        : QVector<ObjectInfo>{});
}

void RobotWindow::updateTrackedObjectsView(const QVector<ObjectInfo>& objects)
{
    ObjectModel->setObjectInfoList(objects);
    if (conveyorViz) {
        auto* tracking = TrackingManagerInstance->Trackings.value(detectorTrackingTarget());
        const auto bounds = tracking ? tracking->TrackingBounds() : QRectF();
        conveyorViz->setConveyorDirection(tracking ? tracking->BeltDirection() : QVector3D{});
        if (bounds.isValid())
            conveyorViz->setConveyorBounds(bounds.left(), bounds.right(), bounds.top(), bounds.bottom());
        conveyorViz->updateObjects(objects);
    }
    ui->lblObjectCount->setText(tr("%n tracked", nullptr, objects.size()));
    ui->pbClearDetectObjects->setEnabled(!objects.isEmpty() && !m_detectorTracking && cameraEditsAllowed());
}

void RobotWindow::Load3DComponents()
{
    m_scene = new CellScene(ProjectName, ui->twModule);
    if (showCell3DWorkspace)
        ui->twModule->insertTab(4, m_scene, tr("Cell 3D")); // Before plugins.
    else
        m_scene->hide(); // Keep saved poses and Detector/Tracking integration active.
    // Scene selection edits poses. Only explicit navigation in Devices changes the control target.
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, m_scene,
            [this](const QStringList& owners){m_scene->setApplyLocked(!owners.isEmpty());});
    m_scene->setApplyLocked(!m_cellSupervisor->activeOwners().isEmpty());
    connect(m_scene, &CellScene::poseApplied, this, [this](const QString& id) {
        if (id.startsWith("conveyor") || id == QStringLiteral("robot0"))
            refreshSceneTracking();
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, this,
            [this](const QStringList& owners) {
        refreshSceneTrackingSelector();
        if (owners.isEmpty())
            refreshSceneTracking();
    });
    m_trackingConveyor = new QComboBox(ui->fTrackingManager);
    m_trackingConveyor->setObjectName("trackingSceneConveyor");
    m_trackingConveyor->setToolTip(tr("Choose how Tracking determines the conveyor direction."));
    auto* label = new QLabel(tr("Conveyor direction"), ui->fTrackingManager);
    label->setBuddy(m_trackingConveyor);
    const int row = ui->gridLayout_16->rowCount();
    ui->gridLayout_16->addWidget(label, row, 0);
    ui->gridLayout_16->addWidget(m_trackingConveyor, row, 1, 1, 2);
    connect(m_trackingConveyor, qOverload<int>(&QComboBox::activated), this, [this](int n) {
        if (!cameraEditsAllowed() || m_detectorTracking)
            return;
        auto& vars=VariableManager::instance();
        vars.updateVarScoped(ProjectName, QString("tracking%1.CellConveyor")
            .arg(ui->cbSelectedTracking->currentIndex()), m_trackingConveyor->itemData(n));
        vars.scheduleSave();
        refreshSceneTracking();
    });
    auto* calibrate = new QPushButton(tr("Calibrate belt…"), ui->fTrackingManager);
    calibrate->setObjectName(QStringLiteral("trackingCalibrateBelt"));
    ui->gridLayout_16->addWidget(calibrate, row + 1, 1, 1, 2);
    connect(calibrate, &QPushButton::clicked, this,
            [this] { openBeltCalibration(ui->cbSelectedTracking->currentIndex()); });
    connect(m_imagePipelineController,&ImagePipelineController::detectorImageReady,
            m_scene,[this](const QPixmap& image) {
        if (!m_detectorFault.isEmpty()) {
            m_detectorFault.clear();
            refreshDetectorControls();
        }
        const QSize previous = m_sceneImageSize;
        m_sceneImageSize = image.size();
        const QString key = sceneVisionKey();
        if (key.isEmpty()) return;
        const auto saved = VariableManager::instance().getVarScoped(ProjectName,key+".Size").toList();
        if (previous != m_sceneImageSize && saved.size() == 2 &&
            QSize(saved[0].toInt(),saved[1].toInt()) != m_sceneImageSize)
            m_imagePipelineController->invalidateMapping(tr("Processing image size changed. Recalibrate the detector input."));
    });
    refreshDeviceInventory();
    refreshDetectorCameraRouting();
}

void RobotWindow::industrialSceneConnection(bool connected, QString name)
{
    const auto previous=m_liveIndustrialCamera;
    const bool explicitSetup = m_deviceNavigation && m_cameraDevicePage &&
        m_deviceNavigation->currentWidget() == m_cameraDevicePage &&
        m_cameraDeviceId == QStringLiteral("industrialSetup");
    m_liveIndustrialCamera = connected && !name.isEmpty() ? CellScene::rememberCamera(ProjectName,
        "industrial:"+name, name, explicitSetup) : QString();
    if (explicitSetup && !m_liveIndustrialCamera.isEmpty()) {
        m_activeInventoryId = m_liveIndustrialCamera;
        m_cameraDeviceId = m_liveIndustrialCamera;
    }
    auto& vars=VariableManager::instance();
    if (!previous.isEmpty() && previous!=m_liveIndustrialCamera)
        vars.updateVarScoped(ProjectName,previous+".Connected",false,VariableManager::Persistence::Runtime);
    if (!m_liveIndustrialCamera.isEmpty())
        vars.updateVarScoped(ProjectName,m_liveIndustrialCamera+".Connected",true,VariableManager::Persistence::Runtime);
    refreshDeviceInventory();
    if (explicitSetup)
        selectFirstCameraIfUnset(m_liveIndustrialCamera);
    refreshDetectorCameraRouting();
}

void RobotWindow::industrialSceneSources(QStringList names)
{
    for (const auto& name : names)
        if (!name.isEmpty())
            CellScene::rememberCamera(ProjectName,"industrial:"+name,name);
    refreshDeviceInventory();
}

void RobotWindow::refreshSceneTrackingSelector()
{
    if (!m_trackingConveyor)
        return;
    const QSignalBlocker block(m_trackingConveyor);
    const auto selected = VariableManager::instance().getVarScoped(ProjectName,
        QString("tracking%1.CellConveyor").arg(ui->cbSelectedTracking->currentIndex())).toString();
    m_trackingConveyor->clear();
    m_trackingConveyor->addItem(tr("Automatic"), QString());
    const auto measuredKey = QStringLiteral("tracking%1.Belt.Direction").arg(ui->cbSelectedTracking->currentIndex());
    if (VariableManager::instance().getVarScoped(ProjectName, measuredKey).isValid())
        m_trackingConveyor->addItem(tr("Measured belt"), QStringLiteral("measured"));
    m_trackingConveyor->addItem(tr("Direction-vector variable"), QStringLiteral("manual"));
    for (const QString& id : std::as_const(m_inventoryIds)) {
        if (id.startsWith("conveyor") && (showCell3DWorkspace || id == selected)) {
            m_trackingConveyor->addItem(
                (showCell3DWorkspace ? tr("Conveyor %1 · Cell 3D") : tr("Conveyor %1 · Saved pose"))
                    .arg(getIDfromName(id) + 1), id);
        }
    }
    if (!selected.isEmpty() && m_trackingConveyor->findData(selected) < 0)
        m_trackingConveyor->addItem(tr("%1 (unavailable)").arg(selected), selected);
    m_trackingConveyor->setCurrentIndex(selected.isEmpty() ? 0 : m_trackingConveyor->findData(selected));
    m_trackingConveyor->setEnabled(cameraEditsAllowed() && !m_detectorTracking);
    ui->cbReverseEncoderValue->setEnabled(cameraEditsAllowed() && !m_detectorTracking &&
                                         !usesCameraMotion(ui->cbSelectedTracking->currentIndex()) &&
                                         selected != QStringLiteral("measured"));
}

void RobotWindow::refreshSceneTracking()
{
    if (!m_scene || !TrackingManagerInstance)
        return;
    const bool editable = cameraEditsAllowed();
    auto& vars=VariableManager::instance();
    QStringList conveyors;
    for (const auto& id : std::as_const(m_inventoryIds))
        if (id.startsWith("conveyor")) conveyors.append(id);
    const auto robot=m_scene->appliedTransform("robot0");
    for (Tracking* tracking : std::as_const(TrackingManagerInstance->Trackings)) {
        const QString prefix=QString("tracking%1.").arg(tracking->ID);
        const QString encoder=vars.getVarScoped(ProjectName,prefix+"EncoderSource","encoder0").toString();
        if (encoder == Tracking::cameraMotionSource())
            continue;
        const int type=vars.getVarScoped(ProjectName,encoder+".EncoderType",0).toInt();
        const bool linked=vars.getVarScoped(ProjectName,encoder+".ConveyorLinkToEncoder",0).toInt()==Qt::Checked;
        const QString route=(type==ui->cbEncoderType->findText("Sub Encoder") ||
                            (type==ui->cbEncoderType->findText("X Encoder") && linked))
            ? vars.getVarScoped(ProjectName,encoder+".ConveyorSource","conveyor0").toString() : QString();
        const QString choice = vars.getVarScoped(ProjectName, prefix + "CellConveyor").toString();
        const bool measured = choice == QStringLiteral("measured");
        const QString conveyor = measured ? QString() : CellCalibration::trackingConveyor(conveyors, choice, route);
        QVector3D direction;
        if (m_scene->hasAppliedPose(conveyor))
            direction=CellCalibration::trackingDirection(m_scene->appliedTransform(conveyor),robot);
        bool reverse = false;
        const QVector3D measuredDirection = measured ? measuredBeltDirection(tracking->ID, &reverse) : QVector3D{};
        if (!editable && (!measured || !measuredDirection.isNull()))
            continue;
        QMetaObject::invokeMethod(tracking, [tracking, direction, measured, measuredDirection, reverse] {
            tracking->SetSceneDirection(direction);
            tracking->SetMeasuredBelt(measured, measuredDirection, reverse);
        }, Qt::QueuedConnection);
    }
    refreshDetectorControls();
}

QString RobotWindow::sceneVisionKey() const
{
    const auto id=detectorInput();
    if (id.isEmpty()) return {};
    return QStringLiteral("Cell.Vision.%1.%2").arg(ui->cbSelectedDetecting->currentText(),id);
}

void RobotWindow::refreshSceneVision()
{
    if (!m_scene)
        return;
    const auto key=sceneVisionKey();
    if (key.isEmpty()) {
        m_scene->setVisionFootprint({}, {}, {});
        return;
    }
    auto& vars=VariableManager::instance();
    const QString id=key.section('.',-1);
    const auto points=vars.getVarScoped(ProjectName,key+".Points").value<QPolygonF>();
    auto method=vars.getVarScoped(ProjectName,key+".Method").toString();
    const auto camera=vars.getVarScoped(ProjectName,id+".DisplayName").toString();
    if (!camera.isEmpty())
        method+=QStringLiteral(" · ")+camera;
    const bool valid=vars.getVarScoped(ProjectName,key+".Valid").toBool();
    m_scene->setVisionFootprint(valid?points:QPolygonF(),method,QStringLiteral("robot0"));
}

bool RobotWindow::storeSceneVision(const QTransform& matrix, bool negativeY, const QString& method,
                                   SceneMappingKind kind, bool flipImageY)
{
    if (!m_scene || !m_sceneImageSize.isValid() || sceneVisionKey().isEmpty())
        return false; // Startup restores the pipeline before any processed image.
    const auto points=CellCalibration::footprint(matrix,m_sceneImageSize,negativeY);
    if (points.isEmpty()) {
        statusBar()->showMessage(tr("No finite calibrated coverage for this image."),6000);
        return false;
    }
    const auto key=sceneVisionKey();
    const bool projective = kind == SceneMappingKind::Homography;
    const auto mappingKind = projective ? QStringLiteral("projective") :
        kind == SceneMappingKind::Similarity ? QStringLiteral("similarity") : QStringLiteral("affine");
    QHash<QString,QVariant> fields{
        {key+".Points",QVariant::fromValue(points)}, {key+".Method",method},
        {key+".Size",QVariantList{m_sceneImageSize.width(),m_sceneImageSize.height()}},
        {key+".Valid",true}, {key+".MappingValid",true},
        {key+".NegativeY",negativeY},
        {key+".MappingKind",mappingKind},
        {key+(projective ? ".ProjectiveMapping" : ".Mapping"),QVariant::fromValue(matrix)}
    };
    if (kind == SceneMappingKind::Similarity)
        fields.insert(key+".SimilarityFlipY", flipImageY);
    if (!m_calibrationFrame.empty())
        fields.insert(key+".RawSize",QVariantList{m_calibrationFrame.cols,m_calibrationFrame.rows});
    auto& vars=VariableManager::instance();
    vars.updateBatchScoped(ProjectName,fields);
    vars.scheduleSave();
    refreshSceneVision();
    return true;
}

void RobotWindow::invalidateSceneVision()
{
    if (!m_scene || sceneVisionKey().isEmpty())
        return;
    const auto key=sceneVisionKey();
    auto& vars=VariableManager::instance();
    if (vars.getVarScoped(ProjectName,key+".Valid").toBool() ||
        vars.getVarScoped(ProjectName,key+".MappingValid").toBool()) {
        vars.updateBatchScoped(ProjectName,{{key+".Valid",false},{key+".MappingValid",false}});
        vars.scheduleSave();
    }
    refreshSceneVision();
}

int RobotWindow::savedSerialBaudrate(const QString& device) const
{
    const int baudrate = VariableManager::instance()
        .getVarScoped(ProjectName, device + ".COM.Baudrate", DefaultBaudrate).toInt();
    return baudrate > 0 ? baudrate : DEFAULT_BAUDRATE;
}

int RobotWindow::promptSerialBaudrate(const QString& device)
{
    bool accepted = false;
    const QString text = QInputDialog::getText(this, tr("Select Baudrate"), tr("Baudrate:"),
        QLineEdit::Normal, QString::number(savedSerialBaudrate(device)), &accepted);
    if (!accepted)
        return 0;
    bool valid = false;
    const int baudrate = text.toInt(&valid);
    if (!valid || baudrate <= 0) {
        QMessageBox::warning(this, tr("Connection Error"), tr("Invalid baudrate value."));
        return 0;
    }
    return baudrate;
}

void RobotWindow::ConnectRobot()
{
    if (m_reconnectingRobot == selectedDeviceName(DeviceManager::ROBOT))
        return;
    try {
    if (ui->tbAutoScanRobot->isChecked() == true)
    {
        OpenLoadingPopup();
            const auto robot = ui->cbSelectedRobot->currentText();
            emit ChangeDeviceState(robot, ui->pbConnectRobot->text() == "Connect", "auto", savedSerialBaudrate(robot));
        return;
    }

        if (ui->pbConnectRobot->text() != "Connect")
    {
        emit ChangeDeviceState(ui->cbSelectedRobot->currentText(), false, "");
        return;
    }

    // Choose connection type for Robot
    {
        QStringList connectionItems; connectionItems << "Serial" << "Socket";
        bool ok = false;
        QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok, Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);
        if (!ok || connectionType.isEmpty()) return;
        if (connectionType == "Socket")
        {
            bool ok2 = false;
            QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "127.0.0.1:8855", &ok2, Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);
            if (ok2 && !address.isEmpty())
            {
                emit ChangeDeviceState(ui->cbSelectedRobot->currentText(), true, address);
            }
            return;
        }
    }

        const QString robot = ui->cbSelectedRobot->currentText();
        const QString comName = promptSerialPortPath(tr("Serial Connection"), robot);
        if (comName.isEmpty())
        {
            return;
        }

        const int baudrateValue = promptSerialBaudrate(robot);
        if (baudrateValue == 0)
            return;

        // Disable button during connection attempt
        ui->pbConnectRobot->setEnabled(false);
        ui->pbConnectRobot->setText("Connecting...");

        emit ChangeDeviceState(robot, true, comName, baudrateValue);

        // Re-enable button after a timeout (will be updated by device response)
        QTimer::singleShot(5000, this, [this]() {
            if (ui->pbConnectRobot->text() == "Connecting...")
            {
                ui->pbConnectRobot->setEnabled(true);
                ui->pbConnectRobot->setText("Connect");
                QMessageBox::warning(this, tr("Connection Timeout"), 
                                    tr("Connection attempt timed out. Please try again."));
        }
        });
    }
    catch (const std::exception& e)
    {
        QMessageBox::critical(this, tr("Connection Error"), 
                             tr("An error occurred while connecting: %1").arg(e.what()));
        ui->pbConnectRobot->setEnabled(true);
        ui->pbConnectRobot->setText("Connect");
    }
    catch (...)
    {
        QMessageBox::critical(this, tr("Connection Error"), 
                             tr("An unknown error occurred while connecting."));
        ui->pbConnectRobot->setEnabled(true);
        ui->pbConnectRobot->setText("Connect");
    }
}

void RobotWindow::SelectImageProviderOption(int option)
{
    if (m_detectorCamera)
        return; // The legacy provider combo is hidden; stable camera IDs own routing.
    ui->fImageSource->setHidden(true);
    ui->fWebcamSource->setHidden(true);

    QString text = ui->cbSourceForImageProvider->itemText(option);

    // Release the old source before queuing a source change. In particular a
    // phone session must not leave acquisition running against a closed server.
    QString previousSource;
    QMetaObject::invokeMethod(CameraInstance,[&]{previousSource=CameraInstance->Source;},Qt::BlockingQueuedConnection);
    if(previousSource!=text && (isCameraLoaded || isCameraOpenPending || CameraTimer.isActive()))
        StopCapture();

    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    UpdateVariable(prefix + "ImageSource", text);
    m_sceneImageSize = QSize();
    refreshSceneVision();
//    VariableManager::instance().updateVar(prefix + "ImageSource",text);

    QString cameraSource = QStringLiteral("Other");
    if (text == "Webcam" || text == "Phone Camera")
    {
        ui->fWebcamSource->setHidden(false);
        cameraSource = text;
    }
    else if (text == "Industrial Camera")
    {
        ui->fWebcamSource->setHidden(true);
        if (industrialCameraBackendAvailable) {
            cameraSource = QStringLiteral("Industrial Camera");
        } else {
            cameraSource = QStringLiteral("Unavailable");
            const QString reason = industrialCameraBackendStatus.isEmpty()
                ? QStringLiteral("Industrial camera runtime is unavailable")
                : industrialCameraBackendStatus;
            logProjectActivity(QStringLiteral("Industrial camera disabled: %1").arg(reason));
            if (statusBar())
                statusBar()->showMessage(reason, 8000);
        }
    }
    else if (text == "Images")
    {
        ui->fImageSource->setHidden(false);
        ui->fWebcamSource->setHidden(true);
        cameraSource = QStringLiteral("Images");

    }
    else
    {
        ui->fImageSource->setHidden(true);
        ui->fWebcamSource->setHidden(true);
    }
    QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, cameraSource]() {
        camera->SetSource(cameraSource);
    }, Qt::QueuedConnection);
}

void RobotWindow::RunSmartEditor()
{
	
}

void RobotWindow::StandardFormatEditor()
{
    // Safety check for UI widget
    if (!ui || !ui->pteGcodeArea) {
        QMessageBox::warning(this, "Error", "G-code editor is not available.");
        return;
    }
    
    auto captureCurrentFont = [this]() {
        QTextCharFormat fmt = ui->pteGcodeArea->currentCharFormat();
        QFont font = fmt.font();
        if (font.pointSizeF() <= 0) {
            font = ui->pteGcodeArea->font();
        }
        if (font.pointSizeF() <= 0) {
            font = ui->pteGcodeArea->document()->defaultFont();
        }
        if (font.pointSizeF() <= 0) {
            font.setPointSizeF(baseFontSize);
        }
        return font;
    };
    
    const QFont preservedFont = captureCurrentFont();
    QTextCharFormat preservedFormat;
    
    // ---- Clean Rich Text First -----
    // Get plain text to ensure no rich formatting remains
    QString editorText = ui->pteGcodeArea->toPlainText();
    
    // Clear the editor completely and set plain text to ensure clean state
    ui->pteGcodeArea->clear();
    ui->pteGcodeArea->setPlainText(editorText);
    ui->pteGcodeArea->setFont(preservedFont);
    ui->pteGcodeArea->document()->setDefaultFont(preservedFont);
    
    // Reset text formatting to ensure clean state
    QTextCursor cursor = ui->pteGcodeArea->textCursor();
    cursor.select(QTextCursor::Document);
    QTextCharFormat format = preservedFormat;
    format.clearForeground();
    cursor.setCharFormat(format);
    cursor.clearSelection();
    ui->pteGcodeArea->setTextCursor(cursor);

    // ---- Number -----
    editorText = ui->pteGcodeArea->toPlainText();

    // X�a c�c d�ng tr?ng kh�ng c� k� t?
    editorText.replace(QRegularExpression("(\\n[ \\t]*){3,}"), "\n\n");

    // G?p c�c k� t? tr?ng li�n ti?p th�nh m?t k� t? tr?ng
    editorText.replace(QRegularExpression("[\\t ]+"), " ");

    QList<QString> lines = editorText.split('\n');
    QList<QString> oldGcodes;
    QMap<int,int> lineRemap;  // old N -> new N

    QString oldNumber = "";

    if (lines.size() > 4000)
    {
        QMessageBox::information(this, "Warning", "Too many g-code lines ( > 4000 ) will take time to format. You should divide the program into multiple files and use M98 F[filename] to execute each files.");
        return;
    }
    
    // Additional safety check for extremely large content
    if (editorText.length() > 1000000) { // 1MB limit
        QMessageBox::warning(this, "Error", "G-code content is too large to format safely. Please reduce file size.");
        return;
    }

    editorText = "";

    int i = 0;
    const int lineIncrement = 5;  // Make increment configurable
    int actualGcodeLines = 0;     // Track actual G-code lines
    int controlStructureLines = 0; // Track control structure lines (FOR, IF, WHILE, etc.)

    foreach(QString line, lines)
    {
        line = line.trimmed();
        
        // Safety check for empty lines
        if (line.isEmpty()) {
            editorText += "\n";
            continue;
        }
//        line = line.replace("  ", " ");
//        oldNumber = "";
//        while (1)
//        {
//            if (line[0] == ' ')
//            {
//                line.replace(" ", "");
//            }
//            else
//            {
//                break;
//            }
//        }

        // Safe bounds checking before accessing line[0]
        if (!line.isEmpty() && line[0] == 'N')
        {
            int spacePos = line.indexOf(' ');
            if (spacePos > 0 && spacePos < line.length()) {
                // Pattern: N<number> <rest>
                QString mS = line.mid(0, spacePos + 1);
                oldNumber = line.mid(1, spacePos - 1);
                line.replace(mS, "");
                line = line.trimmed();
            } else {
                // Pattern: label-only line like "N123"
                // Extract digits after 'N' and clear content so we re-number cleanly
                bool ok = false;
                int lbl = line.mid(1).toInt(&ok);
                if (ok) {
                    oldNumber = QString::number(lbl);
                    line = ""; // no content after label
                } else {
                    oldNumber.clear();
                }
            }
        }

//        while (1)
//        {
//            if (line[0] == ' ')
//            {
//                line.replace(" ", "");
//            }
//            else
//            {
//                break;
//            }
//        }

        if (!line.isEmpty())
        {
            // Safe bounds checking before accessing line[0]
            if (!line.isEmpty() && line[0] != ';')
            {
                // Skip lines that are only whitespace or special characters
                QString trimmedCheck = line.trimmed().toUpper();
                // Detect subprogram declaration like O2000
                bool isSubprogramLine = QRegularExpression("^O\\d+\\b").match(trimmedCheck).hasMatch();
                if (!trimmedCheck.isEmpty() && 
                    !trimmedCheck.startsWith("(") &&    // Skip parentheses comments
                    !trimmedCheck.startsWith("%") &&    // Skip program markers
                    !trimmedCheck.startsWith("FOR") &&    // Skip FOR loops
                    !trimmedCheck.startsWith("ENDFOR") && // Skip ENDFOR statements
                    !trimmedCheck.startsWith("IF") &&     // Skip IF statements
                    !trimmedCheck.startsWith("ELSE") &&   // Skip ELSE statements  
                    !trimmedCheck.startsWith("ENDIF") &&  // Skip ENDIF statements
                    !trimmedCheck.startsWith("WHILE") &&  // Skip WHILE loops
                    !trimmedCheck.startsWith("ENDWHILE") && // Skip ENDWHILE statements
                    !trimmedCheck.startsWith("FUNCTION") && // Skip FUNCTION declarations
                    !trimmedCheck.startsWith("ENDFUNCTION") &&
                    !trimmedCheck.startsWith("RETURN") &&   // Skip RETURN statements
                    !trimmedCheck.startsWith("LABEL") &&    // Skip LABEL lines from numbering
                    !isSubprogramLine)
                {
                    QString numberS = QString("N") + QString::number(i);
                    // Record mapping only if original had a number
                    if (!oldNumber.isEmpty()) {
                        bool ok = false;
                        int oldN = oldNumber.toInt(&ok);
                        if (ok) lineRemap.insert(oldN, i);
                    }
                    line = numberS + " " + line;
                    
                    // Only increment counter for actual G-code lines (not comments)
                    i += lineIncrement;
                    actualGcodeLines++;
                }
                else
                {
                    // Check if this is a control structure line that we're intentionally skipping
                    if (trimmedCheck.startsWith("FOR") || trimmedCheck.startsWith("ENDFOR") ||
                        trimmedCheck.startsWith("IF") || trimmedCheck.startsWith("ELSE") || 
                        trimmedCheck.startsWith("ENDIF") || trimmedCheck.startsWith("WHILE") || 
                        trimmedCheck.startsWith("ENDWHILE") || trimmedCheck.startsWith("FUNCTION") ||
                        trimmedCheck.startsWith("ENDFUNCTION") || trimmedCheck.startsWith("RETURN") ||
                        isSubprogramLine)
                    {
                        controlStructureLines++;
                    }
                }
            }
        }
        else
        {
            // Handle empty lines - don't increment counter
        }

        editorText += line + "\n";
    }

    // Replace GOTO targets using boundary-aware regex
    QRegularExpression gotoRe("\\bGOTO\\s+(\\d+)");
    QRegularExpressionMatchIterator it = gotoRe.globalMatch(editorText);
    QString rebuilt;
    int lastPos = 0;
    int gotoReplacements = 0;
    while (it.hasNext()) {
        QRegularExpressionMatch m = it.next();
        int start = m.capturedStart();
        int end = m.capturedEnd();
        rebuilt += editorText.mid(lastPos, start - lastPos);
        QString numStr = m.captured(1);
        bool ok = false;
        int oldN = numStr.toInt(&ok);
        if (ok && lineRemap.contains(oldN)) {
            rebuilt += QString("GOTO %1").arg(lineRemap.value(oldN));
            gotoReplacements++;
        } else {
            rebuilt += m.captured(0);
        }
        lastPos = end;
    }
    rebuilt += editorText.mid(lastPos);
    editorText = rebuilt;
    
    // Provide user feedback about formatting results
    QString formatSummary = QString("G-code formatting completed:\n")
                          + QString("� Total lines processed: %1\n").arg(lines.size())
                          + QString("� G-code lines numbered: %1\n").arg(actualGcodeLines)
                          + QString("� Control structures skipped: %1\n").arg(controlStructureLines)
                          + QString("� Line increment: %1\n").arg(lineIncrement)
                          + QString("� GOTO targets updated: %1").arg(gotoReplacements);
    
    // Show summary in status bar or as tooltip (non-blocking)
    if (this->statusBar()) {
        this->statusBar()->showMessage(
            QString("Formatted %1 G-code lines (skipped %2 control structures) with increment %3")
            .arg(actualGcodeLines)
            .arg(controlStructureLines)
            .arg(lineIncrement), 
            3000); // Show for 3 seconds
    }

    // Set the formatted text as plain text to ensure clean state
    ui->pteGcodeArea->clear();
    ui->pteGcodeArea->setPlainText(editorText);
    ui->pteGcodeArea->setFont(preservedFont);
    ui->pteGcodeArea->document()->setDefaultFont(preservedFont);

    // Reset document formatting completely to ensure syntax highlighter works properly
    QTextDocument* doc = ui->pteGcodeArea->document();
    QTextCursor docCursor(doc);
    docCursor.select(QTextCursor::Document);
    QTextCharFormat defaultFormat;
    docCursor.setCharFormat(defaultFormat);
    docCursor.clearSelection();

    // Force syntax highlighter to re-highlight the entire document
    if (highlighter) {
        highlighter->rehighlight();
    }
    
    // Move cursor to beginning
    QTextCursor finalCursor = ui->pteGcodeArea->textCursor();
    finalCursor.movePosition(QTextCursor::Start);
    ui->pteGcodeArea->setTextCursor(finalCursor);
}

void RobotWindow::CleanTextFormatting()
{
    // Get current text as plain text
    QString plainText = ui->pteGcodeArea->toPlainText();
    
    // Clear the editor completely and set plain text to ensure clean state
    ui->pteGcodeArea->clear();
    ui->pteGcodeArea->setPlainText(plainText);

    // Reset document formatting completely
    QTextDocument* doc = ui->pteGcodeArea->document();
    QTextCursor docCursor(doc);
    docCursor.select(QTextCursor::Document);
    QTextCharFormat defaultFormat;
    docCursor.setCharFormat(defaultFormat);
    docCursor.clearSelection();
    
    // Force syntax highlighter to re-highlight the entire document
    if (highlighter) {
        highlighter->rehighlight();
    }
    
    // Move cursor to beginning
    QTextCursor finalCursor = ui->pteGcodeArea->textCursor();
    finalCursor.movePosition(QTextCursor::Start);
    ui->pteGcodeArea->setTextCursor(finalCursor);
}

void RobotWindow::OpenGcodeReference()
{
//	GcodeReference* gcodeReferenceWindow = new GcodeReference();
//	gcodeReferenceWindow->show();
    QUrl myUrl("https://docs.deltaxrobot.com/");
    QDesktopServices::openUrl(myUrl);
}

void RobotWindow::ChangeSelectedRobot(int id)
{
    while (RobotParameters.size() <= id)
        RobotParameters.append(RobotPara{});

    QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                              Qt::QueuedConnection,
                              Q_ARG(int, DeviceManager::ROBOT), Q_ARG(int, id));
    RbID = id;
    if (isRobotParametersValid())
        RobotJogControls::displayStep(*ui, RobotParameters[RbID].Step);
    m_selectedRobotConnected = false;
    updateHomeAvailability();
    updateRobotRecoveryControls();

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
    updateHomeAvailability();
    if (m_deviceCommandBroker && ui->cbSelectedRobot->currentIndex() >= 0)
    {
        const QString robot = selectedDeviceName(DeviceManager::ROBOT);
        const QString model = ui->cbRobotModel->currentText();
        m_deviceCommandBroker->setDeltaX2Robot(robot, model == "Delta X 2");
        m_deviceCommandBroker->setRobotStateQuery(robot, model == "Delta X 2" || model == "Delta X 3");
    }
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
    else if (id == 3)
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


void RobotWindow::SaveProgram()
{
    saveProgramDocument(false);
}

bool RobotWindow::saveProgramDocument(bool choosePath)
{
    return saveProgramForWorker(ui->cbProgramThreadID->currentIndex(), choosePath, this);
}

QString RobotWindow::programTextForWorker(int workerIndex) const
{
    if (workerIndex == m_editorProgramWorker)
        return ui->pteGcodeArea->toPlainText();
    const auto draft = m_programDrafts.constFind(workerIndex);
    if (draft != m_programDrafts.cend())
        return draft->text;
    auto* worker = GcodeScripts.value(workerIndex);
    return worker ? worker->GetGcodeScript() : QString();
}

QList<int> RobotWindow::unsavedProgramWorkers() const
{
    QList<int> workers;
    for (int index = 0; index < GcodeScripts.size(); ++index) {
        const auto draft = m_programDrafts.constFind(index);
        if (index == m_editorProgramWorker ? hasUnsavedGcodeText()
                                          : draft != m_programDrafts.cend() && draft->text != draft->clean)
            workers.append(index);
    }
    return workers;
}

bool RobotWindow::confirmCloseWithPrograms(QWidget* parent, const QList<RobotWindow*>& projects,
                                          const QString& title, const QString& closeQuestion, bool saveNow)
{
    struct PendingProgram {
        QPointer<RobotWindow> project;
        int worker;
        QString path;
        QString label;
    };
    QList<PendingProgram> pending;
    QStringList labels;
    for (auto* project : projects) {
        if (!project)
            continue;
        for (const int index : project->unsavedProgramWorkers()) {
            const auto path = project->GcodeScripts.at(index)->GetProgramPath();
            const auto name = path.isEmpty() ? tr("Untitled") : QFileInfo(path).fileName();
            const auto label = tr("%1 / Worker %2: %3").arg(project->ProjectName).arg(index + 1).arg(name);
            pending.append({project, index, path, label});
            labels.append(label);
        }
    }

    if (pending.isEmpty())
        return closeQuestion.isEmpty() ||
               QMessageBox::question(parent, title, closeQuestion, QMessageBox::Yes | QMessageBox::No,
                                     QMessageBox::No) == QMessageBox::Yes;

    if (!saveNow) {
        QMessageBox prompt(QMessageBox::Question, tr("Unsaved programs"), {},
                           QMessageBox::SaveAll | QMessageBox::Discard | QMessageBox::Cancel, parent);
        prompt.setObjectName(QStringLiteral("unsavedProgramsOnClose"));
        prompt.setTextFormat(Qt::PlainText);
        const int visibleCount = 6;
        const auto visible = labels.mid(0, visibleCount);
        prompt.setText(tr("Save changes before closing?") + QStringLiteral("\n\n") +
                       visible.join(QLatin1Char('\n')));
        if (labels.size() > visibleCount)
            prompt.setDetailedText(labels.join(QLatin1Char('\n')));
        prompt.setDefaultButton(QMessageBox::SaveAll);
        prompt.setEscapeButton(QMessageBox::Cancel);
        const int answer = prompt.exec();
        if (answer != QMessageBox::SaveAll)
            return answer == QMessageBox::Discard;
    }

    // Reserve the destinations of all named drafts before opening any save dialog.
    // Two unsaved drafts targeting the same file must be saved as separate files.
    QSet<QString> reservedPaths;
    for (const auto& item : pending) {
        if (!item.project || !item.project->canEditProgramWorker(item.worker)) {
            QMessageBox::warning(parent, tr("Could not save programs"),
                                 tr("Stop this worker before saving: %1").arg(item.label));
            return false;
        }
        if (item.path.isEmpty())
            continue;
        const auto key = programPathKey(item.path);
        if (reservedPaths.contains(key)) {
            QMessageBox::warning(parent, tr("Could not save programs"),
                                 tr("More than one unsaved program uses the same file. Use Save as… "
                                    "to give each program a different file before closing.\n\n%1")
                                     .arg(QDir::toNativeSeparators(item.path)));
            return false;
        }
        reservedPaths.insert(key);
    }
    for (const auto& item : pending) {
        if (!item.project ||
            item.project->GcodeScripts.at(item.worker)->GetProgramPath() != item.path ||
            !item.project->saveProgramForWorker(item.worker, false, parent,
                                                item.path.isEmpty() ? &reservedPaths : nullptr))
            return false;
    }
    return true;
}

bool RobotWindow::saveProgramForWorker(int workerIndex, bool choosePath, QWidget* dialogParent,
                                     QSet<QString>* reservedPaths)
{
    auto* script = GcodeScripts.value(workerIndex);
    if (!canEditProgramWorker(workerIndex))
        return false;
    const QString content = programTextForWorker(workerIndex);
    const QString originalPath = script->GetProgramPath();
    QString savedPath = originalPath;
    if (choosePath || savedPath.isEmpty()) {
        const auto suggested = savedPath.isEmpty()
            ? QDir(ui->leGcodeExplorer->text()).filePath(QStringLiteral("untitled.gcode")) : savedPath;
        const auto title = reservedPaths ? tr("Save program — %1 / Worker %2")
                                               .arg(ProjectName).arg(workerIndex + 1)
                                         : tr("Save program");
        savedPath = QFileDialog::getSaveFileName(dialogParent, title, suggested,
            tr("G-Script programs (*.gcode *.gscript *.nc *.dtgc *.txt);;All files (*)"));
        if (savedPath.isEmpty())
            return false;
    }
    if (!canEditProgramWorker(workerIndex) || script != GcodeScripts.value(workerIndex) ||
        originalPath != script->GetProgramPath() || content != programTextForWorker(workerIndex))
        return false;
    const auto key = reservedPaths ? programPathKey(savedPath) : QString();
    if (reservedPaths && reservedPaths->contains(key)) {
        QMessageBox::warning(dialogParent, tr("Could not save program"),
                             tr("This file is already used by another program in Save All. Choose a different file."));
        return false;
    }
    QSaveFile file(savedPath);
    const QByteArray data = content.toUtf8();
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text) || file.write(data) != data.size() || !file.commit()) {
        QMessageBox::warning(dialogParent, tr("Could not save program"), file.errorString());
        return false;
    }
    if (reservedPaths)
        reservedPaths->insert(key);
    script->SetGcodeScript(content);
    script->SetProgramPath(savedPath);
    ProgramStartPage::rememberFile(ProjectName, savedPath, workerIndex);
    const auto name = QFileInfo(savedPath).fileName();
    if (workerIndex == m_editorProgramWorker) {
        ui->twGcodeEditor->setTabText(0, name);
        markGcodeEditorClean();
    } else {
        auto& draft = m_programDrafts[workerIndex];
        draft.text = draft.clean = content;
        draft.title = name;
    }
    statusBar()->showMessage(tr("Saved %1").arg(name), 3000);
    return true;
}

void RobotWindow::ExecuteProgram()
{
//    SaveProgram();

    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size()) {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) {
            UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("danger"));
            setProgramStatusText(tr("No GScript thread is available"));
        }
        return;
    }
    GcodeScript* currentScript = GcodeScripts.at(threadId);

    // Act on what the button shows, not on its toggled check state: the state
    // updates of a running program re-check it many times a second, so the
    // check state can disagree with the label at the moment of the click.
    if (ui->pbExecuteGcodes->property("stopMode").toBool() ||
        m_pendingGScriptStarts.contains(threadId))
    {
        ui->pbExecuteGcodes->setChecked(true);
        QMetaObject::invokeMethod(currentScript, "StopAfterCurrentCommand", Qt::QueuedConnection);
        return;
    }
    ui->pbExecuteGcodes->setChecked(true);

    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed()) {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) {
            UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("danger"));
            setProgramStatusText(
                tr("Cannot run while cell is %1").arg(m_cellSupervisor->stateName()));
        }
        return;
    }

    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(
        ui->pteGcodeArea->toPlainText());
    recordScriptErrors(threadId, ui->pteGcodeArea->toPlainText(), analysis.diagnostics, true);
    ShowGScriptDiagnostics(analysis.diagnostics);
    if (analysis.hasErrors() || analysis.executableLineCount == 0)
    {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) {
            UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("warning"));
            setProgramStatusText(analysis.hasErrors() ?
                tr("Cannot run: %1 error(s)").arg(analysis.errorCount()) : tr("Nothing to run"));
        }
        if (!analysis.diagnostics.isEmpty())
            ui->pteGcodeArea->goToLine(analysis.diagnostics.first().line);
        return;
    }

    QString error;
    if (!startGScript(threadId, ui->pteGcodeArea->toPlainText(), &error)) {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) setProgramStatusText(error);
    }

}

void RobotWindow::ClickExecuteButton(bool val)
{
    const bool stopMode = ui->pbExecuteGcodes->property("stopMode").toBool();
    if (stopMode != val)
        ui->pbExecuteGcodes->click();
}

void RobotWindow::ImportGcodeFilesFromComputer()
{
	QStringList fileNames = QFileDialog::getOpenFileNames(this, tr("Open G-code Files"), "",	tr("G-code file (*.dtgc);;All Files (*)"));

    foreach (QString fileName, fileNames)
	{
		QFileInfo fileInfo(fileName);
		QString newFullName = QDir::currentPath() + "/" + fileInfo.fileName();

        if (QFile::exists(newFullName) && fileName != newFullName)
		{
			QFile::remove(newFullName);
		}


		if (QFile::copy(fileName, newFullName) == false)
		{
            logProjectActivity(QString("Can't import ") + fileName);
		}
    }

}

void RobotWindow::ExecuteSelectPrograms()
{

}

void RobotWindow::runCurrentProgramLine()
{
    const auto block = ui->pteGcodeArea->textCursor().block();
    ExecuteCurrentLine(block.blockNumber(), block.text());
}

void RobotWindow::ExecuteCurrentLine(int linNumber, QString lineText)
{
    if (linNumber < 0 || lineText.trimmed().isEmpty() || !canEditSelectedProgram())
        return;
    const int worker = ui->cbProgramThreadID->currentIndex();
    const QString defaultRobot = m_programTarget ? m_programTarget->currentText() : QString();
    if (QMessageBox::question(this, tr("Run current line"),
        tr("Run line %1 on Worker %2?\n\n%3\n\nDefault robot: %4")
            .arg(linNumber + 1).arg(worker + 1).arg(lineText, defaultRobot),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes ||
        worker != ui->cbProgramThreadID->currentIndex())
        return;
    QString error;
    const QString source = QString(linNumber, QLatin1Char('\n')) + lineText;
    if (!startGScript(worker, source, &error, true, false, true))
        setProgramStatusText(error);
}

void RobotWindow::HighLineCurrentLine(int pos)
{
    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size())
        return;
    GcodeScript* scriptThread = qobject_cast<GcodeScript*>(sender());
    if (scriptThread != GcodeScripts.at(threadId))
        return;

    ui->pteGcodeArea->setExecutionLine(pos + 1);
    ui->pteGcodeArea->goToLine(pos + 1);
}

void RobotWindow::OnEditorTextChanged()
{
    if (m_loadingProgramDraft)
        return;
    // Drawing, plugins and remote editor imports can supply a document too.
    if (m_programEditorStack && m_programEditorStack->currentIndex() == 0 &&
        !ui->pteGcodeArea->document()->isEmpty())
        m_programEditorStack->setCurrentIndex(1);
    if (gscriptValidationTimer)
        gscriptValidationTimer->start();
    updateProgramTitle();

    if (ConnectionManager)
    {
        ConnectionManager->updateLatestGscript(ui->pteGcodeArea->toPlainText());
    }
}

bool RobotWindow::hasUnsavedGcodeText() const
{
    // QTextDocument::isModified() also becomes true for presentation-only
    // changes such as editor zoom and character formatting. Compare plain
    // text at the decision point so a stale signal cannot trigger a prompt.
    return ui->pteGcodeArea->toPlainText() != m_cleanGcodeText;
}

void RobotWindow::markGcodeEditorClean()
{
    m_cleanGcodeText = ui->pteGcodeArea->toPlainText();
    ui->pteGcodeArea->document()->setModified(false);
    updateProgramTitle();
}

void RobotWindow::updateProgramTitle()
{
    if (!m_programTitle)
        return;
    QString title = ui->twGcodeEditor->tabText(0);
    if (title == tr("Main Program") || title.isEmpty())
        title = tr("Untitled");
    m_programTitle->setText(hasUnsavedGcodeText() ? title + QStringLiteral(" *") : title);
    auto* worker = GcodeScripts.value(ui->cbProgramThreadID->currentIndex());
    const auto path = worker ? worker->GetProgramPath() : QString();
    m_programTitle->setToolTip(path.isEmpty() ? title : path);
}

void RobotWindow::logProjectActivity(const QString& message)
{
    recordActivity({message, ProjectName});
}

void RobotWindow::recordDeviceError(const QString& device, const QString& message)
{
    ActivityEntry event{message, ProjectName, device};
    event.error = true;
    recordActivity(event);
}

void RobotWindow::recordScriptErrors(int worker, const QString& source, const QList<GScriptDiagnostic>& diagnostics, bool validation)
{
    auto* script = GcodeScripts.value(worker);
    if (!script) return;
    if (validation) {
        QStringList errors;
        for (const auto& d : diagnostics)
            if (d.severity == GScriptDiagnostic::Error)
                errors << script->GetProgramPath() << QString::number(d.line) << d.message << source.section('\n', d.line - 1, d.line - 1);
        if (errors == m_activityValidationErrors.value(worker)) return;
        m_activityValidationErrors.insert(worker, errors);
        emit ActivityLog::instance().resolved(ProjectName, {}, worker, true);
        if (errors.isEmpty()) return;
    }
    const auto lines = source.split('\n');
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.severity != GScriptDiagnostic::Error) continue;
        ActivityEntry event{diagnostic.message, ProjectName};
        event.error = true;
        event.worker = worker;
        event.validation = validation;
        event.file = script->GetProgramPath();
        if (diagnostic.line > 0 && diagnostic.line <= lines.size()) {
            event.line = diagnostic.line;
            event.sourceLine = lines.at(diagnostic.line - 1);
        }
        recordActivity(event);
    }
}

QString RobotWindow::openActivityTarget(const ActivityEntry& entry)
{
    if (entry.project != ProjectName) return tr("This event belongs to another project.");
    if (!entry.device.isEmpty()) {
        if (!m_devicePills || m_devicePills->indexOfDevice(entry.device) < 0)
            return tr("This device is no longer in the project.");
        setDeviceDockVisible(true, true);
        selectInventoryDevice(entry.device);
        return {};
    }
    auto* worker = GcodeScripts.value(entry.worker);
    if (!worker || entry.line <= 0 || worker->GetProgramPath() != entry.file)
        return tr("The original program is no longer open in this worker.");
    ui->twModule->setCurrentWidget(m_programPage ? m_programPage : ui->tGcodeEditor);
    if (m_programModes) m_programModes->setCurrentIndex(0);
    ui->cbProgramThreadID->setCurrentIndex(entry.worker);
    if (m_programEditorStack) m_programEditorStack->setCurrentIndex(1);
    auto* editor = ui->pteGcodeArea;
    const auto lines = editor->toPlainText().split('\n');
    int line = entry.line;
    if (line > lines.size() || lines.at(line - 1) != entry.sourceLine) {
        if (entry.sourceLine.trimmed().isEmpty() || lines.count(entry.sourceLine) != 1)
            return tr("The source has changed. Check the current Problems list.");
        line = lines.indexOf(entry.sourceLine) + 1;
    }
    editor->goToLine(line);
    editor->setFocus();
    return {};
}

void RobotWindow::ValidateGScriptNow()
{
    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(
        ui->pteGcodeArea->toPlainText());
    recordScriptErrors(ui->cbProgramThreadID->currentIndex(), ui->pteGcodeArea->toPlainText(), analysis.diagnostics, true);
    ShowGScriptDiagnostics(analysis.diagnostics);
    if (!gscriptValidationLabel)
        return;

    if (analysis.hasErrors()) {
        UiTheme::setStatusRole(gscriptValidationLabel, QStringLiteral("danger"));
        gscriptValidationLabel->setText(
            tr("%1 error(s), %2 warning(s)")
                .arg(analysis.errorCount()).arg(analysis.warningCount()));
    } else if (analysis.warningCount() > 0) {
        UiTheme::setStatusRole(gscriptValidationLabel, QStringLiteral("warning"));
        gscriptValidationLabel->setText(tr("Syntax: %1 warning(s)").arg(analysis.warningCount()));
    } else {
        UiTheme::setStatusRole(gscriptValidationLabel, QStringLiteral("success"));
        gscriptValidationLabel->setText(analysis.executableLineCount > 0 ?
            tr("Syntax OK") : tr("Empty program"));
    }
}

void RobotWindow::ShowGScriptDiagnostics(QList<GScriptDiagnostic> diagnostics)
{
    gscriptDiagnostics = diagnostics;
    if (!gscriptProblemsTable)
        return;

    gscriptProblemsTable->setRowCount(diagnostics.size());
    QHash<int, int> diagnosticLines;
    for (int row = 0; row < diagnostics.size(); ++row) {
        const GScriptDiagnostic& diagnostic = diagnostics.at(row);
        diagnosticLines[diagnostic.line] = qMax(
            diagnosticLines.value(diagnostic.line, 0), int(diagnostic.severity));
        const QString severityRole = diagnostic.severity == GScriptDiagnostic::Error
            ? QStringLiteral("danger") : diagnostic.severity == GScriptDiagnostic::Warning
            ? QStringLiteral("warning") : QStringLiteral("info");
        auto* severityItem = UiTheme::statusItem(diagnostic.severityName(), severityRole);
        QTableWidgetItem* messageItem = new QTableWidgetItem(diagnostic.message);
        messageItem->setToolTip(diagnostic.hint.isEmpty()
                                    ? diagnostic.message
                                    : diagnostic.message + "\n" + diagnostic.hint);
        gscriptProblemsTable->setItem(row, 0, severityItem);
        gscriptProblemsTable->setItem(row, 1,
            new QTableWidgetItem(QString::number(diagnostic.line)));
        gscriptProblemsTable->setItem(row, 2,
            new QTableWidgetItem(diagnostic.code));
        gscriptProblemsTable->setItem(row, 3, messageItem);
    }
    ui->pteGcodeArea->setDiagnosticLines(diagnosticLines);
    gscriptProblemsTable->setVisible(true);
    if (gscriptInspectionTabs) {
        const int problemTab = gscriptInspectionTabs->indexOf(
            gscriptProblemsTable->parentWidget());
        if (problemTab >= 0) {
            gscriptInspectionTabs->setTabText(
                problemTab, tr("Problems (%1)").arg(diagnostics.size()));
            const auto errors = std::count_if(diagnostics.cbegin(), diagnostics.cend(),
                [](const GScriptDiagnostic& diagnostic) {
                    return diagnostic.severity == GScriptDiagnostic::Error;
                });
            // Flag errors on the Inspect button instead of opening the panel:
            // the status row and the marked lines already show where they are,
            // and the editor keeps its height.
            if (errors > 0)
                gscriptInspectionTabs->setCurrentIndex(problemTab);
            if (gscriptDetailsButton) {
                gscriptDetailsButton->setText(errors > 0 ? tr("Inspect (%1)").arg(errors) : tr("Inspect"));
                gscriptDetailsButton->setToolTip(errors > 0
                    ? tr("%n error(s). Show problems, watched variables, threads and the device console", nullptr,
                         int(errors))
                    : tr("Show problems, watched variables, threads and the device console"));
                UiTheme::setStatusRole(gscriptDetailsButton, errors > 0 ? QStringLiteral("danger") : QString());
            }
        }
    }
}

void RobotWindow::setProgramStatusText(const QString& text)
{
    if (!gscriptStatusLabel)
        return;
    gscriptStatusLabel->setText(text);
    formatCellState(cellStateLabel, gscriptStatusLabel);
}

void RobotWindow::UpdateGScriptExecutionState(GcodeScript::ExecutionState state,
                                               QString message)
{
    if (!gscriptStatusLabel)
        return;
    QString stateName;
    QString statusRole;
    switch (state) {
    case GcodeScript::ExecutionState::Validating: stateName = tr("Validating"); break;
    case GcodeScript::ExecutionState::Running: stateName = tr("Running"); statusRole = QStringLiteral("success"); break;
    case GcodeScript::ExecutionState::WaitingForDevice: stateName = tr("Waiting"); statusRole = QStringLiteral("info"); break;
    case GcodeScript::ExecutionState::WaitingForTimer: stateName = tr("Delay"); statusRole = QStringLiteral("info"); break;
    case GcodeScript::ExecutionState::WaitingForCondition: stateName = tr("Waiting condition"); statusRole = QStringLiteral("info"); break;
    case GcodeScript::ExecutionState::Stopping: stateName = tr("Stopping"); statusRole = QStringLiteral("warning"); break;
    case GcodeScript::ExecutionState::Completed: stateName = tr("Completed"); statusRole = QStringLiteral("success"); break;
    case GcodeScript::ExecutionState::Faulted: stateName = tr("Faulted"); statusRole = QStringLiteral("danger"); break;
    case GcodeScript::ExecutionState::Failed: stateName = tr("Program stopped"); statusRole = QStringLiteral("warning"); break;
    default: stateName = tr("Ready"); break;
    }
    UiTheme::setStatusRole(gscriptStatusLabel, statusRole);
    setProgramStatusText(message.isEmpty() ? stateName : stateName + " · " + message);
    const bool active = state == GcodeScript::ExecutionState::Validating ||
                        state == GcodeScript::ExecutionState::Running ||
                        state == GcodeScript::ExecutionState::WaitingForDevice ||
                        state == GcodeScript::ExecutionState::WaitingForTimer ||
                        state == GcodeScript::ExecutionState::WaitingForCondition ||
                        state == GcodeScript::ExecutionState::Stopping;
    ui->pteGcodeArea->setReadOnly(active);
    ui->pbExecuteGcodes->setChecked(active);
    ui->pbExecuteGcodes->setProperty("stopMode", active);
    ui->pbExecuteGcodes->setText(active ? tr("Stop") : tr("Run"));
    if (!active)
        ui->pteGcodeArea->setExecutionLine(-1);
    ui->pbExecuteGcodes->setIcon(style()->standardIcon(active ? QStyle::SP_MediaStop : QStyle::SP_MediaPlay));
    UiTheme::setControlRole(ui->pbExecuteGcodes, active ? QStringLiteral("danger") : QStringLiteral("primary"));
    ui->pbExecuteGcodes->setToolTip(active ? tr("Stop the selected worker") : tr("Validate and run this program"));
    if (m_programTarget)
        m_programTarget->setEnabled(!active);
    refreshProgramRunSummary();
}

void RobotWindow::changeFontSize(int)
{
    QString text = ui->cbGScriptEditorZoom->currentText();
    text.chop(1);
    bool ok = false;
    const int percentage = text.toInt(&ok);
    if (!ok || percentage <= 0)
        return;
    auto* editor = ui->pteGcodeArea;
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSizeF(baseFontSize * percentage / 100.0);
    // Qt can repolish the editor after the Program workspace reparents it.
    // Keep the editor size in the stylesheet as well as in the document.
    editor->setStyleSheet(QStringLiteral("CodeEditor#pteGcodeArea { font-size: %1pt; }")
                              .arg(font.pointSizeF()));
    editor->setFont(font);
    editor->document()->setDefaultFont(font);
    if (highlighter)
        highlighter->setEditorFont(font);
    editor->setTabWidth(4);
    editor->updateLineNumberAreaWidth(0);
    QSettings().setValue(QStringLiteral("ProgramEditor/Zoom/") + ProjectName, percentage);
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
    if (m_remoteControl && m_remoteControl->ownsJog(selectedDeviceName(DeviceManager::ROBOT)))
        return;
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

void RobotWindow::DoADemo()
{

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

void RobotWindow::updateVacuumControls()
{
    const QString robot = selectedDeviceName(DeviceManager::ROBOT);
    const bool available = m_selectedRobotConnected && m_deviceCommandBroker &&
        m_deviceCommandBroker->cellState() == "Ready" && m_reconnectingRobot != robot &&
        !m_deviceCommandBroker->needsReconnect(robot) && !m_deviceCommandBroker->pendingCommandCount(robot);
    const bool on = m_confirmedVacuum.value(robot);
    for (auto* button : {ui->pbPump, ui->pbPumpX3}) {
        button->setChecked(on);
        button->setEnabled(available);
        button->setToolTip(!m_confirmedVacuum.contains(robot) ? tr("Vacuum: no confirmed command") :
                           on ? tr("Last confirmed vacuum command: ON") : tr("Last confirmed vacuum command: OFF"));
    }
}

void RobotWindow::SetPump(bool value)
{
    if (m_selectedRobotConnected && m_deviceCommandBroker)
        m_deviceCommandBroker->requestRobotVacuum(selectedDeviceName(DeviceManager::ROBOT), value);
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

int RobotWindow::conveyorProfile(const QString& conveyor) const
{
    const auto& variables = VariableManager::instance();
    const QVariant legacy = variables.getVarScoped(
        ProjectName, "Conveyor_" + conveyor + ".ConveyorType", ConveyorProtocol::Desktop);
    return qBound(int(ConveyorProtocol::Desktop),
                  variables.getVarScoped(ProjectName, conveyor + ".ConveyorType", legacy).toInt(),
                  int(ConveyorProtocol::Custom));
}

void RobotWindow::readConveyorMode(const QString& conveyor)
{
    const int profile = conveyorProfile(conveyor);
    m_deviceCommandBroker->setConveyorProfile(conveyor, profile);
    if (ConveyorProtocol::hasModeQuery(profile))
        m_deviceCommandBroker->Submit(QStringLiteral("manual/conveyor-mode"), conveyor, QStringLiteral("M315"),
                                      DeviceCommandBroker::Origin::Manual, true, 2500);
}

void RobotWindow::ChangeConveyorType(int index)
{
    using namespace ConveyorProtocol;
    const QString conveyor = ui->cbSelectedConveyor->currentText();
    if (conveyor.isEmpty() || index < Desktop)
        return;
    if (sender() == ui->cbConveyorType) {
        auto& variables = VariableManager::instance();
        variables.updateVarScoped(ProjectName, conveyor + ".ConveyorType", index);
        variables.scheduleSave();
        for (int id = 0; id < 20; ++id) {
            const QString encoder = QStringLiteral("encoder%1").arg(id);
            if (variables.containsSubKey(ProjectName + "." + encoder) &&
                variables.getVarScoped(ProjectName, encoder + ".ConveyorSource", "conveyor0").toString() == conveyor)
                applyEncoderRoute(encoder);
        }
        updateEncoderChannelControl();
        if (m_onlineDevices.contains(conveyor))
            readConveyorMode(conveyor);
    }
    m_deviceCommandBroker->setConveyorProfile(conveyor, index);
    ui->fConveyorX->setVisible(index == Desktop || index == XConveyor);
    ui->fConveyorXHub->setVisible(index == Hub);
    ui->fConveyorCustom->setVisible(index == Custom);
    ui->cbConveyorMode->setItemText(Local, tr("Potentiometer"));
    ui->cbConveyorMode->setItemData(Local, tr("Use the onboard speed knob."), Qt::ToolTipRole);
    if (auto* model = qobject_cast<QStandardItemModel*>(ui->cbConveyorMode->model()))
        model->item(Outputs)->setEnabled(index != Desktop);
    const int mode = m_deviceCommandBroker->conveyorMode(conveyor);
    const QSignalBlocker blocker(ui->cbConveyorMode);
    if (mode >= 0 && hasModeQuery(index))
        ui->cbConveyorMode->setCurrentIndex(Outputs - mode);
    else if (index == Desktop && ui->cbConveyorMode->currentIndex() == Outputs)
        ui->cbConveyorMode->setCurrentIndex(Local);
    updateConveyorControls();
}

void RobotWindow::updateConveyorControls()
{
    using namespace ConveyorProtocol;
    const int profile = ui->cbConveyorType->currentIndex();
    const int selected = ui->cbConveyorMode->currentIndex();
    const QString conveyor = ui->cbSelectedConveyor->currentText();
    const bool connected = m_onlineDevices.contains(conveyor);
    const int actual = m_deviceCommandBroker->conveyorMode(conveyor);
    const bool applied = connected && (profile == Desktop ||
        (actual >= 0 && actual == firmwareMode(profile, selected)));
    const bool available = applied && !m_deviceCommandBroker->hasActiveCommand(conveyor);
    const bool position = selected == Position;
    const bool velocity = selected == Velocity;
    const bool canStopVelocity = connected && (hasModeQuery(profile)
        ? actual == firmwareMode(profile, Velocity) : velocity);
    const bool positionActive = m_deviceCommandBroker->conveyorPositionMoveActive(conveyor);
    const bool changeMode = m_deviceCommandBroker->conveyorPositionNeedsModeChange(conveyor);
    const bool resetting = m_deviceCommandBroker->conveyorPositionResetActive(conveyor);

    const bool opening = m_openingInventoryDevices.contains(conveyor);
    ui->cbAutoScanConveyor->setVisible(profile == XConveyor);
    ui->cbAutoScanConveyor->setEnabled(!opening);
    ui->cbConveyorType->setEnabled(!opening &&
                                   !m_deviceCommandBroker->hasActiveCommand(conveyor));
    ui->cbConveyorMode->setEnabled(!positionActive && !resetting);
    ui->pbSetConveyorMode->setEnabled(connected && !m_deviceCommandBroker->hasActiveCommand(conveyor));
    ui->pbSetConveyorMode->setToolTip(hasModeQuery(profile)
        ? tr("Apply the selected mode. A mode change stops motion and resets the motor position to zero.")
        : tr("Apply the selected control mode."));
    ui->leConveyorXSpeed->setVisible(velocity || position);
    ui->lbSpeedOfPositionMode->setVisible(velocity || position);
    ui->pbSetConveyorSpeed->setVisible(velocity || position);
    ui->pbSetConveyorSpeed->setText(position ? tr("Set Move Speed") : tr("Run at Speed"));
    ui->leConveyorXSpeed->setEnabled(available);
    ui->pbSetConveyorSpeed->setEnabled(available);
    for (auto* jog : {ui->pbForwardConveyor, ui->pbBackwardConveyor}) {
        jog->setVisible(velocity);
        jog->setEnabled(applied);
        jog->setToolTip(tr("Hold to jog. Release to stop."));
    }
    ui->pbStopConveyor->setVisible(canStopVelocity || velocity || (position && hasModeQuery(profile)));
    ui->pbStopConveyor->setEnabled(!resetting && (canStopVelocity || (positionActive && hasModeQuery(profile))));
    ui->pbStopConveyor->setToolTip(positionActive && hasModeQuery(profile)
        ? tr("Stop this move. Use Reset Position Origin before starting another move.")
        : tr("Stop the conveyor."));
    ui->pbResetConveyorOrigin->setVisible(connected && hasModeQuery(profile) && changeMode);
    ui->pbResetConveyorOrigin->setEnabled(connected && changeMode &&
        !m_deviceCommandBroker->hasActiveCommand(conveyor) && m_deviceCommandBroker->cellState() == "Ready");
    ui->pbResetConveyorOrigin->setText(resetting ? tr("Resetting Origin…") : tr("Reset Position Origin"));
    for (QWidget* w : QList<QWidget*>{ui->leConveyorXPosition, ui->lbUnitOfConveyorMoving, ui->pbMoveConveyorByDistance}) {
        w->setVisible(position && profile == Desktop);
        w->setEnabled(available);
    }
    for (QWidget* w : QList<QWidget*>{ui->leConveyorXAbsolutePosition, ui->lbUnitOfConveyorMoving2, ui->pbMoveConveyorPosition}) {
        w->setVisible(position && hasModeQuery(profile));
        w->setEnabled(available && !changeMode);
        w->setToolTip(changeMode
            ? tr("Use Reset Position Origin to re-enable position moves.")
            : tr("Absolute motor position from startup or the last mode change."));
    }
    ui->fConveyorMotorPins->setVisible(selected == Outputs && hasModeQuery(profile));
    ui->fConveyorMotorPins->setEnabled(available);
}

void RobotWindow::updateEncoderChannelControl()
{
    ui->frame_40->setVisible(!ui->pbConnectEncoder->isHidden());
    const QString type = ui->cbEncoderType->currentText();
    const bool linked = type == "Sub Encoder" || (type == "X Encoder" && ui->cbLinkToConveyorX->isChecked());
    ui->sbConveyorEncoderChannel->setVisible(linked &&
        !ConveyorProtocol::hasModeQuery(conveyorProfile(ui->cbConveyorLinkToEncoder->currentText())));
}

void RobotWindow::ChangeSelectedConveyor(int id)
{
    loadConveyorSettings();
    updateConveyorConnectionButton();

    QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                              Qt::QueuedConnection,
                              Q_ARG(int, DeviceManager::CONVEYOR), Q_ARG(int, id));

    QMetaObject::invokeMethod(DeviceManagerInstance, "RequestDeviceInfo", Qt::QueuedConnection, Q_ARG(int, DeviceManager::CONVEYOR));
}

void RobotWindow::ConnectEncoder()
{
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

    const QString device = ui->cbSelectedEncoder->currentText();
    const QString comName = promptSerialPortPath(tr("Serial Connection"), device);
    if (!comName.isEmpty())
    {
        if (const int baudrate = promptSerialBaudrate(device))
            emit ChangeDeviceState(device, true, comName, baudrate);
    }
}

void RobotWindow::ReadEncoder()
{
    if (ui->cbEncoderType->currentText() != "Virtual Encoder")
        emit Send(DeviceManager::ENCODER, QStringLiteral("M317"));
    if (ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        const QString source = ui->cbSelectedEncoder->currentText();
        for (auto* tracking : std::as_const(TrackingManagerInstance->Trackings)) {
            if (tracking->GetEncoderName() == source) {
                QMetaObject::invokeMethod(tracking, "GetVirtualEncoderPosition", Qt::QueuedConnection);
                break;
            }
        }
    }
}

void RobotWindow::SetEncoderAutoRead()
{
    const QString encoder = ui->cbSelectedEncoder->currentText();
    int interval = ui->leEncoderInterval->text().toInt();
    const int id = getIDfromName(encoder);
    UpdateVariable(ProjectName + "." + encoder + ".Interval", interval);

    if (ui->cbEncoderType->currentText() != "Virtual Encoder")
        emit Send(DeviceManager::ENCODER, QStringLiteral("M317 T%1").arg(qBound(0, interval, 65535)));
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
    if (!cameraEditsAllowed() || m_detectorTracking) {
        statusBar()->showMessage(tr("Stop tracking and the active program before resetting the encoder."), 6000);
        return;
    }
    const QString encoder = ui->cbSelectedEncoder->currentText();
    m_encoderLastSampleEpochMs.remove(getIDfromName(encoder));
    for (auto* tracking : std::as_const(TrackingManagerInstance->Trackings)) {
        if (tracking->GetEncoderName() == encoder)
            QMetaObject::invokeMethod(tracking, [tracking] { tracking->ResetEncoderReference(); },
                                      Qt::QueuedConnection);
    }
    if (ui->cbEncoderType->currentText() != "Virtual Encoder")
        emit Send(DeviceManager::ENCODER, QStringLiteral("M317 R"));
    if (ui->cbEncoderType->currentText() == "Virtual Encoder")
    {
        for (auto* tracking : std::as_const(TrackingManagerInstance->Trackings)) {
            if (tracking->GetEncoderName() == encoder)
                QMetaObject::invokeMethod(tracking, "ResetVirtualEncoder", Qt::QueuedConnection);
        }
    }
}

void RobotWindow::SetEncoderVelocity()
{
    QString prefix = ProjectName + "." + ui->cbSelectedEncoder->currentText() + ".";
    UpdateVariable(prefix + "Velocity", ui->leEncoderVelocity->text());
    const QString encoder = ui->cbSelectedEncoder->currentText();
    for (auto* tracking : std::as_const(TrackingManagerInstance->Trackings)) {
        if (tracking->GetEncoderName() == encoder) {
            QMetaObject::invokeMethod(tracking, "SetVirtualEncoderVelocity", Qt::QueuedConnection,
                                      Q_ARG(float, ui->leEncoderVelocity->text().toFloat()));
        }
    }
}

void RobotWindow::CalibrateEncoder()
{
    if (!cameraEditsAllowed() || m_detectorTracking) {
        statusBar()->showMessage(tr("Stop tracking and the active program before calibrating the encoder."), 6000);
        return;
    }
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
    if (dialog.exec() != QDialog::Accepted || !cameraEditsAllowed() || m_detectorTracking)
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
    values.insert(prefix + QStringLiteral("Route"), beltEncoderRoute(ui->cbSelectedEncoder->currentText()));
    values.insert(prefix + QStringLiteral("UpdatedAt"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    VariableManager::instance().updateBatchScoped(ProjectName, values);
    QMetaObject::invokeMethod(TrackingManagerInstance, "ReloadEncoderCalibration",
                              Qt::QueuedConnection, Q_ARG(int, id));
    VariableManager::instance().scheduleSave();
    refreshSceneTracking();
    statusBar()->showMessage(
        tr("%1 calibrated: %2 mm/raw-unit").arg(ui->cbSelectedEncoder->currentText())
            .arg(scale, 0, 'g', 10), 7000);
    logProjectActivity(tr("Encoder %1 calibration saved (scale=%2 mm/raw-unit)").arg(id).arg(scale, 0, 'g', 10));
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
    if (isScheduledEncoder &&
        qAbs(calibrated - scheduledStartEncoderValue) > ui->leScheduledDistance->text().toFloat()) {
        submitManualDeviceCommand(ui->leScheduledGcode->text(), QStringLiteral("manual/scheduled-encoder"));
        isScheduledEncoder = false;
        ui->pbStartScheduledEncoder->setText("Start");
    }
    ui->leEncoderCurrentPosition->setText(QString::number(calibrated, 'f', 4));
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

void RobotWindow::StartContinuousCapture(bool isCheck)
{
    if (m_detectorTracking)
        stopDetectorTracking();
    m_detectorFault.clear();
    if (isCheck) {
        if (m_detectorCamera && (m_detectorBackend == "Offline" || m_detectorBackend.isEmpty())) {
            refreshDetectorControls();
            return;
        }
        ui->lbCameraState->setEnabled(true);
        int interval = ui->leCaptureInterval->text().toInt();
        if (interval < 10 || interval > 10000) {
            interval = 500;
            ui->leCaptureInterval->setText(QString::number(interval));
        }
        CameraTimer.start(interval);
        showTrackedObjectList(false);
        logProjectActivity(QStringLiteral("Preview started (%1 ms)").arg(interval));
    } else {
        CameraTimer.stop();
        CameraInstance->cancelPeriodicCaptures();
        m_imagePipelineController->cancelPreview();
        logProjectActivity(QStringLiteral("Preview paused"));
    }
    VariableManager::instance().updateVarScoped(ProjectName,
        ui->cbSelectedDetecting->currentText() + ".IsOpen", isCheck, VariableManager::Persistence::Runtime);
    refreshDetectorControls();
}

void RobotWindow::ChangeOutputDisplay(QString outputName)
{
    if (outputName == "Detecting")
    {
        ui->gvImageViewer->TurnOnTool(false);
//        ui->gvImageViewer->TurnOnObjects(true);
    }

    if (outputName == "Original")
    {
        ui->gvImageViewer->TurnOnTool(false);
//        ui->gvImageViewer->TurnOnObjects(false);
    }
}

void RobotWindow::LoadWebcam()
{
    connectCameraDevice();
}

void RobotWindow::LoadImages()
{
    loadVisionMedia(QFileDialog::getOpenFileNames(this, tr("Open Image/Video"), "", tr("Image Files (*.png *.jpg *.bmp *.avi *.mp4)")));
}

bool RobotWindow::loadVisionMedia(const QStringList& imageNames)
{
    if (imageNames.isEmpty() || !cameraEditsAllowed() || detectorInput()!=QStringLiteral("media"))
        return false;
    const auto suffix = QFileInfo(imageNames.first()).suffix().toLower();
    if (suffix == "avi" || suffix == "mp4")
    {
        bool opened = false;
        const QString videoPath = imageNames.first();
        const int requestedWidth = ui->leImageWidth->text().toInt();
        const int requestedHeight = ui->leImageHeight->text().toInt();
        QMetaObject::invokeMethod(CameraInstance,
                                  [camera = CameraInstance, videoPath, requestedWidth,
                                  requestedHeight, &opened]() {
            opened = camera->OpenVideoFile(videoPath, requestedWidth, requestedHeight);
        }, Qt::BlockingQueuedConnection);
        if (!opened) {
            logProjectActivity(QStringLiteral("Cannot open video file: %1").arg(videoPath));
            return false;
        }
        m_detectorUsesVideo=true;
        m_detectorBackend.clear();
        invalidateSceneVision();
        refreshDetectorCameraRouting();
        StartContinuousCapture(true);
    }
    else
    {
//        if (imageName.isEmpty())
//        {
//            qDebug() << "Kh�ng ch?n ?nh";
//            return;
//        }

        // Add safety check for CameraInstance
        if (!CameraInstance) {
            qDebug() << "Warning: CameraInstance is null, cannot load images";
            return false;
        }

        QList<cv::Mat> loadedImages;
        for (const QString &imageName : imageNames) {
            QImage qImage(imageName);
            if (!qImage.isNull()) {
                try {
                    cv::Mat convertedMat = ImageTool::QImageToCvMat(qImage, true);
                    if (!convertedMat.empty()) {
                        loadedImages.append(convertedMat.clone());
                    }
                } catch (...) {
                    qDebug() << "Warning: Failed to convert image:" << imageName;
                    continue;
                }
            }
        }

        if (!loadedImages.isEmpty()) {
            QMetaObject::invokeMethod(CameraInstance,
                                      [camera = CameraInstance, loadedImages]() {
                camera->SetImages(loadedImages);
            }, Qt::BlockingQueuedConnection);
            m_detectorUsesVideo=false;
            m_detectorBackend.clear();
            invalidateSceneVision();
            refreshDetectorCameraRouting();
        } else {
            qDebug() << "Warning: No valid images loaded, CaptureImage remains empty";
            return false;
        }

//        QImage qImage(imageName);

//        if (qImage.isNull())
//        {
//            qDebug() << "Kh�ng th? d?c ?nh";
//            return;
//        }

//        CameraInstance->CaptureImage = ImageTool::QImageToCvMat(qImage, true);
        QMetaObject::invokeMethod(CameraInstance, &Camera::GeneralCapture, Qt::QueuedConnection);
        StartContinuousCapture(true);
    }
    return true;
}

void RobotWindow::StopCapture()
{
    if (!m_liveVisionCamera.isEmpty() || (!m_detectorCamera && isCameraLoaded))
        disconnectLocalCamera();
    else if (!m_detectorCamera) {
        CameraTimer.stop();
    }
}

void RobotWindow::OpenColorFilterWindow()
{
    if (ui->cbDetectingAlgorithm->currentText() == QLatin1String(DetectorTools::Mode)) {
        openDetectorTools();
        return;
    }
    const auto key = sceneVisionKey();
    const auto epoch = m_cameraInputEpoch;
    const auto available = [this, key, epoch] {
        return !key.isEmpty() && key == sceneVisionKey() && epoch == m_cameraInputEpoch &&
               !m_detectorBackend.isEmpty() && m_detectorBackend != QStringLiteral("Offline") &&
               !usesExternalVision(ui->cbDetectingAlgorithm->currentText()) &&
               cameraEditsAllowed() && !m_detectorTracking;
    };
    if (!ParameterPanel || !m_imagePipelineController || !available()) {
        statusBar()->showMessage(tr("Select an available source and a local detector before editing Filter."), 6000);
        return;
    }
    const bool resumePreview = CameraTimer.isActive();
    if (resumePreview)
        StartContinuousCapture(false);

    ParameterPanel->SetProfile(ui->cbSelectedDetecting->currentText());
    ParameterPanel->ResetDraft();
    ParameterPanel->SetAvailable(true);
    quint64 request = 0, snapshotRevision = 0;
    QObject session;
    QTimer timeout;
    timeout.setSingleShot(true);
    const auto captureFailed = [&](const QString& reason) {
        request = 0;
        timeout.stop();
        ParameterPanel->CaptureFailed(reason);
    };
    const auto capture = [&] {
        if (!available()) {
            ParameterPanel->SetAvailable(false);
            return;
        }
        request = nextVisionSnapshotRequest();
        ParameterPanel->BeginCapture();
        timeout.start(6500);
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, ticket = request] {
            camera->CaptureCalibration(ticket);
        }, Qt::QueuedConnection);
    };
    connect(ParameterPanel, &FilterWindow::captureRequested, &session, capture);
    connect(&timeout, &QTimer::timeout, &session, [&] {
        captureFailed(tr("No image received. Check the selected source and try again."));
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, &session, [&] {
        ParameterPanel->SetAvailable(available());
    });
    connect(CameraInstance, &Camera::CaptureFailed, &session, [&](int target, quint64 ticket, const QString& reason) {
        if (target == VisionFrame::CalibrationSnapshot && request && ticket == request)
            captureFailed(reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, &session,
            [&](quint64 ticket, const QString& reason) {
        if (request && ticket == request)
            captureFailed(reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, &session,
            [&](quint64 ticket, const QPixmap& frame) {
        if (!request || ticket != request)
            return;
        request = 0;
        timeout.stop();
        if (!available()) {
            ParameterPanel->SetAvailable(false);
            return;
        }
        snapshotRevision = m_imagePipelineController->revision();
        ParameterPanel->SetImage(ImageTool::QImageToCvMat(frame.toImage()));
    });
    capture();
    const auto answer = ParameterPanel->exec();
    if (answer == QDialog::Accepted) {
        if (available() && snapshotRevision == m_imagePipelineController->revision()) {
            ParameterPanel->Commit();
            statusBar()->showMessage(tr("Object filter applied to the selected detector."), 4500);
        } else {
            statusBar()->showMessage(tr("Detector changed. Reopen Filter before applying."), 6000);
        }
    }
    ParameterPanel->ResetDraft();
    if (resumePreview && available())
        StartContinuousCapture(true);
}

void RobotWindow::onMappingMatrixUpdated(QMatrix matrix)
{
    QString detectingKey = ui->cbSelectedDetecting->currentText();
    if (detectingKey.isEmpty())
        detectingKey = "tracking0";

    m_mappingMatrices[detectingKey] = matrix;
    if (m_restoringCameraMapping)
        return;
    // Persist to VariableManager for external uses
    QString prefix = ProjectName + "." + detectingKey + ".";
    VariableManager::instance().updateVar(prefix + "ImageToRealWorldMatrix", matrix);
    VariableManager::instance().updateVar(prefix + "ImageToRealWorldMatrixString",
                                          QString("%1,%2,%3,%4,%5,%6")
                                          .arg(matrix.m11())
                                          .arg(matrix.m12())
                                          .arg(matrix.m21())
                                          .arg(matrix.m22())
                                          .arg(matrix.dx())
                                          .arg(matrix.dy()));
    VariableManager::instance().updateVar(
        prefix + QStringLiteral("Calibration.Mapping.IsValid"), true);
    storeSceneVision(matrix, true, tr("Calibrated detector area"));

    logProjectActivity(QString("Mapping matrix updated for %1").arg(detectingKey));
}

void RobotWindow::SelectObjectDetectingAlgorithm(int algorithm)
{
    ui->fBlobPanel->setHidden(true);
    ui->fExternalScriptPanel->setHidden(true);
    ui->fCirclePanel->setHidden(true);

    QString text = ui->cbDetectingAlgorithm->itemText(algorithm);

    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    if (!m_restoringCameraMapping)
        VariableManager::instance().updateVar(prefix + "DetectAlgorithm", text);

    if (m_imagePipelineController)
    {
        m_imagePipelineController->configureAlgorithm(text, ConnectionManager);
    }
    if (text == QLatin1String(DetectorTools::Mode))
        refreshDetectorToolProfile();

    if (text == "Find Blobs")
    {
        ui->fBlobPanel->setHidden(false);
    }
    if (text == "Find Circles")
    {
        ui->fCirclePanel->setHidden(false);

        // Apply current circle parameters
        UpdateCircleParameters();
    }
    if (m_yoloPanel) {
        const bool yolo = text == "YOLO";
        if (yolo && ui->pbRunExternalScript->isChecked())
            ui->pbRunExternalScript->click();
        const auto job = yolo ? ui->cbSelectedDetecting->currentText() : QString();
        QJsonObject rules;
        if (yolo) {
            const auto& vars = VariableManager::instance();
            const auto saved = vars.getVarScoped(ProjectName, job + ".YOLO.PickRules", QString()).toString();
            rules = QJsonDocument::fromJson(saved.toUtf8()).object();
            if (saved.isEmpty() && vars.getVarScoped(ProjectName, job + ".YOLO.RectangleEdges", false).toBool())
                rules.insert("default", "rectangle");
        }
        m_imagePipelineController->setYoloPickRules(rules);
        m_yoloPanel->selectJob(job, yolo ? VariableManager::instance().getVar(
            prefix + "YOLO.Model", QString()).toString() : QString(),
            yolo ? VariableManager::instance().getVar(prefix + "YOLO.ConfidencePercent", 25).toInt() : 25, rules);
    }
    if (text == "External Script")
    {
        ui->fExternalScriptPanel->setHidden(false);
    }
    refreshDetectorControls();
}

void RobotWindow::UpdateCircleParameters()
{
    if (!ImageProcessingInstance || !ImageProcessingInstance->GetNode("FindCirclesNode"))
        return;

    int edgeThreshold = ui->leEdgeThreshold->text().toInt();
    int centerThreshold = ui->leCenterThreshold->text().toInt();
    int minRadius = ui->leMinRadius->text().toInt(); 
    int maxRadius = ui->leMaxRadius->text().toInt();

    // Validate parameters
    if (edgeThreshold <= 0) edgeThreshold = 100;
    if (centerThreshold <= 0) centerThreshold = 30;
    if (minRadius <= 0) minRadius = 10;
    if (maxRadius <= minRadius) maxRadius = minRadius + 50;

    m_imagePipelineController->inputCircleParameters(edgeThreshold, centerThreshold, minRadius, maxRadius);
    
    // Save parameters to variables
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    VariableManager::instance().updateVar(prefix + "EdgeThreshold", edgeThreshold);
    VariableManager::instance().updateVar(prefix + "CenterThreshold", centerThreshold);
    VariableManager::instance().updateVar(prefix + "MinRadius", minRadius);
    VariableManager::instance().updateVar(prefix + "MaxRadius", maxRadius);
}

void RobotWindow::GetObjectSizeFromImage(QRectF rect)
{
    Object obj;

    int length = rect.height();
    int width = rect.width();

    if (rect.height() < rect.width())
    {
        length = rect.height();
        width = rect.width();
    }

    ui->leWRec->setText(QString::number(width));
    ui->leLRec->setText(QString::number(length));

    obj.RangeLength.Min.Image = length * ui->leMinLRec->text().toFloat();
    obj.RangeLength.Max.Image = length * ui->leMaxLRec->text().toFloat();
    obj.RangeWidth.Min.Image = width * ui->leMinWRec->text().toFloat();
    obj.RangeWidth.Max.Image = width * ui->leMaxWRec->text().toFloat();

    emit GotOjectFilterInfo(obj);
}

void RobotWindow::GetNewImageSize()
{
    QLineEdit *leSender = qobject_cast<QLineEdit*>(sender());

    if (leSender == ui->leImageWidth)
    {
        int newW = ui->leImageWidth->text().toInt();

        QSize imageSize = ImageProcessingInstance->GetNode("GetImageNode")->GetImageSize();

        int newH = ImageTool::Map(newW, imageSize.width(), imageSize.height());

        ui->leImageHeight->setText(QString::number(newH));

        emit GotResizePara(cv::Size(newW, newH));
    }
    else
    {
        int newH = ui->leImageHeight->text().toInt();

        QSize imageSize = ImageProcessingInstance->GetNode("GetImageNode")->GetImageSize();

        int newW = ImageTool::Map(newH, imageSize.height(), imageSize.width());

        ui->leImageWidth->setText(QString::number(newW));

        emit GotResizePara(cv::Size(newW, newH));
    }
}

void RobotWindow::UnselectToolButtons()
{
    const QSignalBlocker blockSize(ui->pbGetSizeTool);
    ui->pbGetSizeTool->setChecked(false);
    ui->pbMappingPointTool->setChecked(false);
    clearReadXYPoint();
}

//void RobotWindow::UpdateObjectsToImageViewer(QList<Object> objects)
//{
//    QList<QPolygonF> polys;
//    QMap<QString, QPointF> texts;

//    try
//    {
//        int counter = 0;

//        foreach(Object obj, objects)
//        {
//            counter++;
//            if (counter > 100)
//                return;
//            polys.append(obj.ToPolygon());
//            texts.insert(QString::number(counter - 1), QPointF(obj.X.Image, obj.Y.Image));
//        }
//    }
//    catch(const std::exception& e)
//    {
//        std::cerr << e.what() << '\n';
//    }

//    ui->gvImageViewer->DrawPolygons(polys);
//    ui->gvImageViewer->DrawTexts(texts);
//}

//void RobotWindow::UpdateObjectsToImageViewer(QList<QSharedPointer<Object>> objects)
//{
//    QList<QPolygonF> polys;
//    QMap<QString, QPointF> texts;

//    try
//    {
//        int counter = 0;

//        foreach(const QSharedPointer<Object>& obj, objects) {
//            counter++;
//            if (counter > 100)
//                return;
//            polys.append(obj->ToPolygon());
//            texts.insert(QString::number(counter - 1), QPointF(obj->X.Image, obj->Y.Image));
//        }
//    }
//    catch(const std::exception& e)
//    {
//        std::cerr << e.what() << '\n';
//    }

//    ui->gvImageViewer->DrawPolygons(polys);
//    ui->gvImageViewer->DrawTexts(texts);
//}

//void RobotWindow::UpdateObjectsToImageViewer(QList<QPolygonF> polys)
//{
//    QList<QPolygonF> pls;
//    QMap<QString, QPointF> texts;

//    try
//    {
//        int counter = 0;

//        foreach(QPolygonF poly, polys) {
//            counter++;
//            if (counter > 100)
//                return;
//            pls.append(poly);
//            // T�m t�m c?a poly
//            QPointF center = PointTool::GetCenterOfPolygon(poly);
//            texts.insert(QString::number(counter - 1), QPointF(center.x(), center.y()));
//        }
//    }
//    catch(const std::exception& e)
//    {
//        std::cerr << e.what() << '\n';
//    }

//    ui->gvImageViewer->DrawPolygons(pls);
//    ui->gvImageViewer->DrawTexts(texts);
//}

void RobotWindow::EditImage(bool isWarp, bool isCropTool)
{
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";

    if (!m_restoringCameraMapping)
        VariableManager::instance().updateVar(prefix + "CropEnable", isCropTool);

    TaskNode* cropImageNode = ImageProcessingInstance->GetNode("CropImageNode");
    TaskNode* warpImageNode = ImageProcessingInstance->GetNode("WarpImageNode");

    if (m_imagePipelineController)
    {
        m_imagePipelineController->configureWarpCrop(isWarp, isCropTool);
    }
    else
    {
        // Fallback to previous behaviour if controller is unavailable
        if (isWarp == false && isCropTool == true)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
        }
        else if (isWarp == true && isCropTool == true)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
        }
        else if (isWarp == false && isCropTool == false)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
        }
        else if (isWarp == true && isCropTool == false)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
        }
    }

    if (isWarp == false && isCropTool == true)
    {
        ui->gvImageViewer->SelectNoTool();
        ui->gvImageViewer->TurnOnObjects(true);
    }
    else if (isWarp == true && isCropTool == true)
    {
        ui->gvImageViewer->SelectNoTool();
        ui->gvImageViewer->TurnOnObjects(true);
    }
    else if (isWarp == false && isCropTool == false)
    {
        UnselectToolButtons();
        ui->gvImageViewer->SelectAreaTool();

        ui->gvImageViewer->TurnOnObjects(false);
    }
    else if (isWarp == true && isCropTool == false)
    {
        UnselectToolButtons();
        ui->gvImageViewer->SelectAreaTool();

        ui->gvImageViewer->TurnOnObjects(false);
    }

    if (!m_restoringCameraMapping)
        ui->pbCapture->click();
}

void RobotWindow::SendImageToExternalScript(cv::Mat input)
{
    if (ui->cbDetectingAlgorithm->currentText() != "External Script")
        return;

    for (QTcpSocket* client : ConnectionManager->clients) {
        if (client->objectName() == "ImageClient") {

            if (client == NULL || input.empty())
                return;

            int paras[3];
            paras[0] = input.cols;
            paras[1] = input.rows;
            paras[2] = input.channels();

            int len = 3 * sizeof(int);

            client->write((char*)paras, len);

            int colByte = input.cols*input.channels() * sizeof(uchar);
            for (int i = 0; i < input.rows; i++)
            {
                char* data = (char*)input.ptr<uchar>(i); //first Socket Address of the i-th line
                int sedNum = 0;
                char buf[1024] = { 0 };

                while (sedNum < colByte)
                {
                    int sed = (1024 < colByte - sedNum) ? 1024 : (colByte - sedNum);
                    memcpy(buf, &data[sedNum], sed);
                    int SendSize = client->write(buf, sed);

                    if (SendSize == -1)
                        return;
                    sedNum += SendSize;
                }
            }
        }
    }

}

void RobotWindow::ConnectConveyor()
{
    const QString conveyor = ui->cbSelectedConveyor->currentText();
    if (m_scanningConveyors.contains(conveyor)) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "CancelConveyorSerialScan",
                                  Qt::QueuedConnection, Q_ARG(QString, conveyor));
        return;
    }
    if (m_onlineDevices.contains(conveyor)) {
        emit ChangeDeviceState(conveyor, false, {});
        return;
    }

    const bool xConveyor = conveyorProfile(conveyor) == ConveyorProtocol::XConveyor;
    if (xConveyor && ui->cbAutoScanConveyor->isChecked()) {
        startConveyorSerialScan(conveyor);
        return;
    }
    const QString socket = tr("Socket");
    bool accepted = false;
    const QString connectionType = QInputDialog::getItem(this, tr("Connection"), tr("Type"),
        {tr("Serial"), socket}, 0, false, &accepted);
    if (!accepted)
        return;
    if (connectionType == socket) {
        const QString saved = VariableManager::instance().getVarScoped(ProjectName, conveyor + ".COM.Name").toString();
        const QString initial = Device::IsTcpAddress(saved) ? saved :
            (xConveyor ? QString() : QStringLiteral("127.0.0.1:8856"));
        const QString address = QInputDialog::getText(this, tr("Socket Address"), tr("Controller IP:port"),
            QLineEdit::Normal, initial, &accepted).trimmed();
        if (accepted && !address.isEmpty())
            emit ChangeDeviceState(conveyor, true, address);
        return;
    }

    const QString port = promptSerialPortPath(tr("Serial Connection"), conveyor);
    if (!port.isEmpty()) {
        if (const int baudrate = promptSerialBaudrate(conveyor))
            emit ChangeDeviceState(conveyor, true, port, baudrate);
    }
}

void RobotWindow::updateConveyorConnectionButton()
{
    const QString conveyor = ui->cbSelectedConveyor->currentText();
    const bool scanning = m_scanningConveyors.contains(conveyor);
    const bool opening = m_openingInventoryDevices.contains(conveyor);
    ui->pbConveyorConnect->setText(scanning ? tr("Cancel Scan") :
        (opening ? tr("Connecting…") : (m_onlineDevices.contains(conveyor) ? tr("Disconnect") : tr("Connect"))));
    ui->pbConveyorConnect->setEnabled(scanning || !opening);
    updateConveyorControls();
}

void RobotWindow::startConveyorSerialScan(const QString& conveyor)
{
    if (conveyorProfile(conveyor) != ConveyorProtocol::XConveyor || m_removedSerialDevices.contains(conveyor)) {
        statusBar()->showMessage(tr("Select X Conveyor to scan by serial."), 5000);
        return;
    }
    if (m_onlineDevices.contains(conveyor) || m_openingInventoryDevices.contains(conveyor))
        return;
    if (!m_scanningConveyors.isEmpty()) {
        statusBar()->showMessage(tr("A conveyor scan is already running."), 5000);
        return;
    }

    const auto& variables = VariableManager::instance();
    const QString saved = variables.getVarScoped(ProjectName, conveyor + ".COM.LastSerialPort",
        variables.getVarScoped(ProjectName, conveyor + ".COM.Name")).toString();
    const QString identity = variables.getVarScoped(ProjectName, conveyor + ".COM.SerialIdentity").toString();
    QStringList portsInUse;
    for (const auto& device : m_onlineDevices) {
        const QString port = m_inventoryPorts.value(device);
        if (!port.isEmpty() && !Device::IsTcpAddress(port))
            portsInUse.append(port);
    }
    m_openingInventoryDevices.insert(conveyor);
    m_scanningConveyors.insert(conveyor);
    updateConveyorConnectionButton();
    statusBar()->showMessage(tr("Scanning for X Conveyor…"), 3000);
    QMetaObject::invokeMethod(DeviceManagerInstance, "ScanConveyorSerial", Qt::QueuedConnection,
                              Q_ARG(QString, conveyor), Q_ARG(QString, saved),
                              Q_ARG(QString, identity), Q_ARG(QStringList, portsInUse));
}

void RobotWindow::SetConveyorMode(int mode)
{
    const QString conveyor = ui->cbSelectedConveyor->currentText();
    if (!m_onlineDevices.contains(conveyor) || mode < 0)
        return;
    const QString command = QStringLiteral("M310 %1").arg(
        ConveyorProtocol::firmwareMode(ui->cbConveyorType->currentIndex(), mode));
    if (m_deviceCommandBroker->Submit(QStringLiteral("manual/ui"), conveyor, command,
                                      DeviceCommandBroker::Origin::Manual, true, 5000))
        UpdateVariable(ProjectName + "." + conveyor + ".ConveyorMode", mode);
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
    using namespace ConveyorProtocol;
    const int profile = ui->cbConveyorType->currentIndex();
    if (hasModeQuery(profile) || profile == Desktop)
    {
        const int mode = ui->cbConveyorMode->currentIndex();
        if (mode != Velocity && mode != Position)
            return;
        bool ok = false;
        double speed = ui->leConveyorXSpeed->text().toDouble(&ok);
        if (!ok || !qIsFinite(speed) || (mode == Position && qFuzzyIsNull(speed))) {
            statusBar()->showMessage(tr("Enter a valid conveyor speed."), 5000);
            return;
        }
        if (mode == Position)
            speed = qAbs(speed);
        const QString value = QString::number(speed, 'f', 6);
        const QString conveyor = ui->cbSelectedConveyor->currentText();
        const QString command = (mode == Velocity ? QStringLiteral("M311 ") : QStringLiteral("M313 ")) + value;
        if (m_deviceCommandBroker->Submit(QStringLiteral("manual/ui"), conveyor, command,
                                          DeviceCommandBroker::Origin::Manual, true, 5000)) {
            UpdateVariable(ProjectName + "." + conveyor + ".ConveyorSpeed", QString::number(speed));
            if (mode == Velocity && ui->cbLinkToConveyorX->isChecked() &&
                ui->cbEncoderType->currentText() == "Virtual Encoder" &&
                ui->cbConveyorLinkToEncoder->currentText() == conveyor) {
                ui->leEncoderVelocity->setText(QString::number(speed));
                ui->pbSetEncoderVelocity->click();
            }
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
    using namespace ConveyorProtocol;
    const QString conveyor = ui->cbSelectedConveyor->currentText();
    const int profile = ui->cbConveyorType->currentIndex();
    if (m_deviceCommandBroker->conveyorPositionMoveActive(conveyor) && hasModeQuery(profile)) {
        emit Send(DeviceManager::CONVEYOR, QStringLiteral("M315 P"));
        return;
    }
    if (hasModeQuery(profile)
        ? m_deviceCommandBroker->conveyorMode(conveyor) != firmwareMode(profile, Velocity)
        : ui->cbConveyorMode->currentIndex() != Velocity)
        return;
    if (m_deviceCommandBroker->Submit(QStringLiteral("manual/ui"), conveyor, QStringLiteral("M311 0"),
                                      DeviceCommandBroker::Origin::Manual, true, 5000) &&
        ui->cbLinkToConveyorX->isChecked() && ui->cbEncoderType->currentText() == "Virtual Encoder" &&
        ui->cbConveyorLinkToEncoder->currentText() == conveyor) {
        ui->leEncoderVelocity->setText("0");
        ui->pbSetEncoderVelocity->click();
    }
}

void RobotWindow::ForwardConveyor()
{
    bool valid = false;
    double speed = ui->leConveyorXSpeed->text().toDouble(&valid);
    if (!valid || !qIsFinite(speed)) {
        statusBar()->showMessage(tr("Enter a valid conveyor speed."), 5000);
        return;
    }
    if (speed == 0)
    {
        speed = 50;
    }

    ui->leConveyorXSpeed->setText(QString::number(qAbs(speed)));

    SetConveyorSpeed();
}

void RobotWindow::BackwardConveyor()
{
    bool valid = false;
    double speed = ui->leConveyorXSpeed->text().toDouble(&valid);
    if (!valid || !qIsFinite(speed)) {
        statusBar()->showMessage(tr("Enter a valid conveyor speed."), 5000);
        return;
    }
    if (speed == 0)
    {
        speed = 50;
    }

    ui->leConveyorXSpeed->setText(QString::number(-qAbs(speed)));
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

    if (ui->cbConveyorType->currentIndex() == ConveyorProtocol::Desktop)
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
    bool ok = false;
    const double target = ui->leConveyorXAbsolutePosition->text().toDouble(&ok);
    if (!ok || !qIsFinite(target)) {
        statusBar()->showMessage(tr("Enter a valid target position."), 5000);
        return;
    }
    UpdateVariable(ProjectName + "." + ui->cbSelectedConveyor->currentText() + ".ConveyorAbsolutePosition",
                   QString::number(target));
    emit Send(DeviceManager::CONVEYOR, QStringLiteral("M312 ") + QString::number(target, 'f', 6));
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
    const QString encoder = ui->cbSelectedEncoder->currentText();
    if (!encoder.startsWith("encoder") || m_removedSerialDevices.contains(encoder))
        return;
    VariableManager::instance().updateVarScoped(ProjectName, encoder + ".EncoderType", index);
    applyEncoderRoute(encoder);

    const QString type = ui->cbEncoderType->currentText();
    const bool standalone = type == "X Encoder";
    const bool virtualEncoder = type == "Virtual Encoder";
    ui->pbConnectEncoder->setVisible(standalone && !ui->cbLinkToConveyorX->isChecked());
    ui->pbSetEncoderVelocity->setVisible(virtualEncoder);
    ui->cbLinkToConveyorX->setVisible(standalone || virtualEncoder);
    ui->cbConveyorLinkToEncoder->setVisible(!type.isEmpty());
    updateEncoderChannelControl();

    if (TrackingManagerInstance) {
        for (auto* tracking : TrackingManagerInstance->Trackings) {
            if (tracking->GetEncoderName() == encoder)
                QMetaObject::invokeMethod(tracking, "SetEncoderSourceType", Qt::QueuedConnection,
                                          Q_ARG(QString, type));
        }
    }
}

void RobotWindow::ChangeConveyorLinkToEncoder(int state)
{
    const QString encoder = ui->cbSelectedEncoder->currentText();
    if (!encoder.startsWith("encoder"))
        return;
    VariableManager::instance().updateVarScoped(ProjectName, encoder + ".ConveyorLinkToEncoder", state);
    applyEncoderRoute(encoder);
    if (ui->cbEncoderType->currentText() == "X Encoder") {
        ui->pbConnectEncoder->setVisible(state != Qt::Checked);
    }
    updateEncoderChannelControl();
}

/*!
After software send image to external script. AI will detect objects and send info back to software
 */

void RobotWindow::AddDisplayObjectFromExternalScript(QString msg)
{
    if (msg == "\n")
        return;

    QStringList objectInfos = msg.split(";");

    QVector<Object> Objects;

    foreach(QString objectInfo, objectInfos)
    {
        if (objectInfo.trimmed().isEmpty())
            continue;

        Object object;

        QStringList paras = objectInfo.split(",");
        if (paras.count() >= 6)
        {
            bool valuesValid = true;
            const auto parseFinite = [&valuesValid](const QString& value) {
                bool ok = false;
                const float parsed = value.trimmed().toFloat(&ok);
                valuesValid = valuesValid && ok && std::isfinite(parsed);
                return parsed;
            };
            object.X.Image = parseFinite(paras[1]);
            object.Y.Image = parseFinite(paras[2]);
            object.Length.Image = parseFinite(paras[3]);
            object.Width.Image = parseFinite(paras[4]);
            object.Angle.Image = parseFinite(paras[5]);

            if (!valuesValid)
                continue;

            object.Type = paras[0];

            object.ToPoints();

            Objects.append(object);

        }
    }

    emit GotObjects(Objects);
}

void RobotWindow::ChangeSelectedTracking(int id)
{
    if (ui->cbSelectedTracking->currentText() == "+")
    {
        QStandardItemModel *model = qobject_cast<QStandardItemModel*>(ui->cbSelectedTracking->model());
        QStandardItem *item = model->item(id);
        item->setText(QString::number(id));

        AddTrackingThread();

        ui->cbSelectedTracking->addItem("+");
    }

    LoadTrackingThread();

    // Reflect selected tracking thresholds to UI
    if (TrackingManagerInstance && id >= 0 && id < TrackingManagerInstance->Trackings.count())
    {
        ui->leIoUThreshold->setText(
            QString::number(TrackingManagerInstance->Trackings.at(id)->GetIoUThreshold()));
        ui->leDistanceThreshold->setText(
            QString::number(TrackingManagerInstance->Trackings.at(id)->GetDistanceThreshold()));
    }

    // Sync detecting list name and image processing target with selected tracking
    if (TrackingManagerInstance && id >= 0 && id < TrackingManagerInstance->Trackings.count())
    {
        const QString listName = TrackingManagerInstance->Trackings.at(id)->GetListName();
        if (ui && ui->leDetectingObjectListName)
        {
            ui->leDetectingObjectListName->setText(listName);
        }
        if (ImageProcessingInstance)
        {
            QMetaObject::invokeMethod(
                ImageProcessingInstance, "SetObjectsName", Qt::QueuedConnection,
                Q_ARG(QString, listName));
        }
    }
}

void RobotWindow::ChangeSelectedTrackingEncoder(int id)
{
    const auto source = ui->cbTrackingEncoderSource->itemData(id);
    setTrackingEncoder(ui->cbSelectedTracking->currentIndex(),
                       source.isValid() ? source.toString() : ui->cbTrackingEncoderSource->itemText(id));
}

void RobotWindow::SaveTrackingManager()
{
    const int selectedEncoderID = ui->cbSelectedTracking->currentIndex();
    if (!TrackingManagerInstance || selectedEncoderID < 0 ||
        selectedEncoderID >= TrackingManagerInstance->Trackings.count())
        return;

    Tracking* tracking = TrackingManagerInstance->Trackings.at(selectedEncoderID);
    const QString vectorName = ui->leVelocityVector->text().trimmed();
    auto& variables = VariableManager::instance();
    const QVector3D velocityVector = variables.getVarScoped(ProjectName, vectorName).value<QVector3D>();
    const QString listName = ui->leSelectedTrackingObjectList->text().trimmed();
    const int publishMs = ui->sbTrackingPublishInterval->value();
    const int visionStaleMs = ui->sbTrackingVisionStale->value();
    const int encoderStaleMs = ui->sbTrackingEncoderStale->value();
    const int frameTimeoutMs = ui->sbTrackingFrameTimeout->value();
    const int maxFrames = ui->sbTrackingMaxFrames->value();
    const int maxEncoderReads = ui->sbTrackingMaxEncoderReads->value();
    const int confirmationFrames = ui->sbTrackingConfirmationFrames->value();
    const double duplicateRadiusMm = ui->sbTrackingDuplicateRadius->value();

    QMetaObject::invokeMethod(tracking,
        [tracking, velocityVector, vectorName, listName,
         publishMs, visionStaleMs, encoderStaleMs, frameTimeoutMs,
         maxFrames, maxEncoderReads, confirmationFrames, duplicateRadiusMm]() {
            tracking->SetLegacyDirection(velocityVector);
            tracking->SetVectorName(vectorName);
            if (!listName.isEmpty())
                tracking->SetListName(listName);
            tracking->ConfigureRealtime(publishMs, visionStaleMs, encoderStaleMs,
                                        frameTimeoutMs, maxFrames, maxEncoderReads);
            tracking->ConfigureAdmission(confirmationFrames, duplicateRadiusMm);
        }, Qt::QueuedConnection);

    const QString prefix = QString("tracking%1.Realtime.").arg(selectedEncoderID);
    variables.updateBatchScoped(ProjectName, {
        {QStringLiteral("tracking%1.DirectionVariable").arg(selectedEncoderID), vectorName},
        {prefix + "PublishIntervalMs", publishMs},
        {prefix + "VisionStaleMs", visionStaleMs},
        {prefix + "EncoderStaleMs", encoderStaleMs},
        {prefix + "FrameTimeoutMs", frameTimeoutMs},
        {prefix + "MaxPendingFrames", maxFrames},
        {prefix + "MaxPendingEncoderReads", maxEncoderReads},
        {prefix + "ConfirmationFrames", confirmationFrames},
        {prefix + "DuplicateRadiusMm", duplicateRadiusMm}
    }, VariableManager::Persistence::Persistent);
    VariableManager::instance().scheduleSave();
}

void RobotWindow::CalculateMappingMatrixTool()
{
    ui->pbAddMappingMatrix->setEnabled(m_pointToolController && m_pointToolController->calculateMappingMatrix());
}

void RobotWindow::CalibrateCameraIntrinsics()
{
    const QString lensKey=calibrationLensKey();
    if (!CameraInstance || !m_imagePipelineController || lensKey.isEmpty() || !cameraEditsAllowed()) {
        QMessageBox::warning(this, tr("Lens calibration"), tr("Camera pipeline is not available."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Camera lens calibration"));
    dialog.setMinimumWidth(560);
    QVBoxLayout* root = new QVBoxLayout(&dialog);
    QLabel* instructions = new QLabel(
        tr("Use a flat chessboard. Columns and rows are INNER corners, not squares. "
           "Capture at least 8 diverse views: center, all corners, different distances and tilts."),
        &dialog);
    instructions->setWordWrap(true);
    root->addWidget(instructions);

    QFormLayout* settings = new QFormLayout;
    QSpinBox* columns = new QSpinBox(&dialog);
    columns->setRange(3, 30);
    columns->setValue(9);
    QSpinBox* rows = new QSpinBox(&dialog);
    rows->setRange(3, 30);
    rows->setValue(6);
    QDoubleSpinBox* squareSize = new QDoubleSpinBox(&dialog);
    squareSize->setRange(0.001, 1000.0);
    squareSize->setDecimals(3);
    squareSize->setValue(25.0);
    squareSize->setSuffix(tr(" mm"));
    settings->addRow(tr("Inner corner columns"), columns);
    settings->addRow(tr("Inner corner rows"), rows);
    settings->addRow(tr("Square size"), squareSize);
    root->addLayout(settings);

    QLabel* liveStatus = new QLabel(tr("Waiting for a camera frame..."), &dialog);
    QLabel* sampleStatus = new QLabel(tr("Accepted samples: 0 / 8 minimum"), &dialog);
    QLabel* profileStatus = new QLabel(&dialog);
    CameraCalibration::Profile existingProfile;
    if (CameraCalibration::loadFromVariables(ProjectName, lensKey,
                                             existingProfile)) {
        profileStatus->setText(
            tr("Current profile: READY — %1x%2, RMS %3 px, %4 samples")
                .arg(existingProfile.imageSize.width()).arg(existingProfile.imageSize.height())
                .arg(existingProfile.rmsErrorPx, 0, 'f', 3).arg(existingProfile.sampleCount));
        UiTheme::setStatusRole(profileStatus, QStringLiteral("success"));
    } else {
        profileStatus->setText(tr("Current profile: NOT CALIBRATED"));
        UiTheme::setStatusRole(profileStatus, QStringLiteral("warning"));
    }
    root->addWidget(liveStatus);
    root->addWidget(sampleStatus);
    root->addWidget(profileStatus);

    QHBoxLayout* actions = new QHBoxLayout;
    QPushButton* capture = new QPushButton(tr("Capture sample"), &dialog);
    QPushButton* removeLast = new QPushButton(tr("Remove last"), &dialog);
    QPushButton* clear = new QPushButton(tr("Clear samples"), &dialog);
    QPushButton* calculate = new QPushButton(tr("Calculate and apply"), &dialog);
    calculate->setEnabled(false);
    removeLast->setEnabled(false);
    clear->setEnabled(false);
    actions->addWidget(capture);
    actions->addWidget(removeLast);
    actions->addWidget(clear);
    actions->addStretch();
    actions->addWidget(calculate);
    root->addLayout(actions);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(buttons);

    cv::Mat latestFrame;
    QList<cv::Mat> calibrationImages;
    QVector<QVector3D> viewDescriptors;
    const QMetaObject::Connection frameConnection = connect(
        CameraInstance, &Camera::FrameCaptured, &dialog,
        [this,&latestFrame, liveStatus,lensKey](const VisionFrame& frame) {
        if (frame.inputEpoch!=m_cameraInputEpoch || calibrationLensKey()!=lensKey) return;
        latestFrame = frame.image.clone();
        liveStatus->setText(QObject::tr("Live frame: %1 x %2")
                                .arg(latestFrame.cols).arg(latestFrame.rows));
        UiTheme::setStatusRole(liveStatus, QStringLiteral("info"));
    });
    if (!m_calibrationFrame.empty()) {
        latestFrame = m_calibrationFrame.clone();
        liveStatus->setText(tr("Current frame: %1 x %2").arg(latestFrame.cols).arg(latestFrame.rows));
    }

    auto refreshSampleState = [=, &calibrationImages]() {
        sampleStatus->setText(QObject::tr("Accepted samples: %1 / 8 minimum")
                                  .arg(calibrationImages.size()));
        const bool hasSamples = !calibrationImages.isEmpty();
        removeLast->setEnabled(hasSamples);
        clear->setEnabled(hasSamples);
        calculate->setEnabled(calibrationImages.size() >= 8);
        columns->setEnabled(!hasSamples);
        rows->setEnabled(!hasSamples);
        squareSize->setEnabled(!hasSamples);
    };

    connect(capture, &QPushButton::clicked, &dialog,
            [&, refreshSampleState]() {
        if (latestFrame.empty()) {
            QMessageBox::warning(&dialog, tr("Lens calibration"),
                                 tr("No camera frame is available. Start camera capture first."));
            return;
        }
        cv::Mat gray;
        if (latestFrame.channels() == 1)
            gray = latestFrame;
        else if (latestFrame.channels() == 4)
            cv::cvtColor(latestFrame, gray, cv::COLOR_BGRA2GRAY);
        else
            cv::cvtColor(latestFrame, gray, cv::COLOR_BGR2GRAY);
        std::vector<cv::Point2f> corners;
        const cv::Size board(columns->value(), rows->value());
        const bool found = cv::findChessboardCorners(
            gray, board, corners,
            cv::CALIB_CB_ADAPTIVE_THRESH | cv::CALIB_CB_NORMALIZE_IMAGE | cv::CALIB_CB_FAST_CHECK);
        if (!found) {
            liveStatus->setText(tr("Chessboard not found — improve lighting/focus and show the full board"));
            UiTheme::setStatusRole(liveStatus, QStringLiteral("danger"));
            return;
        }

        const cv::Rect bounds = cv::boundingRect(corners);
        const QVector3D descriptor(
            (bounds.x + bounds.width * 0.5f) / latestFrame.cols,
            (bounds.y + bounds.height * 0.5f) / latestFrame.rows,
            static_cast<float>(bounds.area()) / (latestFrame.cols * latestFrame.rows));
        for (const QVector3D& existing : viewDescriptors) {
            if ((existing - descriptor).length() < 0.015f) {
                liveStatus->setText(tr("View is too similar to an existing sample — move or tilt the board"));
                UiTheme::setStatusRole(liveStatus, QStringLiteral("warning"));
                return;
            }
        }
        calibrationImages.append(latestFrame.clone());
        viewDescriptors.append(descriptor);
        liveStatus->setText(tr("Chessboard accepted (%1 corners)")
                                .arg(static_cast<qulonglong>(corners.size())));
        UiTheme::setStatusRole(liveStatus, QStringLiteral("success"));
        refreshSampleState();
    });
    connect(removeLast, &QPushButton::clicked, &dialog, [&, refreshSampleState]() {
        if (!calibrationImages.isEmpty()) {
            calibrationImages.removeLast();
            viewDescriptors.removeLast();
            refreshSampleState();
        }
    });
    connect(clear, &QPushButton::clicked, &dialog, [&, refreshSampleState]() {
        calibrationImages.clear();
        viewDescriptors.clear();
        refreshSampleState();
    });
    connect(calculate, &QPushButton::clicked, &dialog, [&]() {
        if (calibrationLensKey()!=lensKey || m_detectorBackend=="Offline" || !cameraEditsAllowed()) {
            dialog.reject();
            return;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const CameraCalibration::Result result = CameraCalibration::calibrate(
            calibrationImages, QSize(columns->value(), rows->value()), squareSize->value());
        QApplication::restoreOverrideCursor();
        if (!result.isValid) {
            QMessageBox::warning(&dialog, tr("Lens calibration"), result.errorMessage);
            return;
        }
        if (!CameraCalibration::saveToVariables(ProjectName, lensKey,
                                                result.profile)) {
            QMessageBox::critical(&dialog, tr("Lens calibration"),
                                  tr("Calibration succeeded but the profile could not be saved."));
            return;
        }
        m_imagePipelineController->setIntrinsicCalibration(result.profile);
        VariableManager::instance().updateVarScoped(
            ProjectName, lensKey+QStringLiteral(".IsValid"), true);
        VariableManager::instance().updateVarScoped(
            ProjectName, lensKey+QStringLiteral(".RmsErrorPx"), result.profile.rmsErrorPx);
        VariableManager::instance().updateVarScoped(
            ProjectName, lensKey+QStringLiteral(".MaximumViewErrorPx"),
            result.profile.maximumViewErrorPx);
        dialog.accept();
        QMessageBox::information(
            this, tr("Lens calibration"),
            tr("Profile applied successfully. RMS: %1 px; worst view: %2 px.\n\n"
               "Image-to-world mapping is now invalid and must be calibrated again.")
                .arg(result.profile.rmsErrorPx, 0, 'f', 3)
                .arg(result.profile.maximumViewErrorPx, 0, 'f', 3));
    });

    dialog.exec();
    disconnect(frameConnection);
}

void RobotWindow::CalculateTestPoint()
{
    ui->leTargetTestPointX->clear();
    ui->leTargetTestPointY->clear();
    if (m_pointToolController) {
        m_pointToolController->calculateTestPoint();
    }
}

void RobotWindow::CalculateVector()
{
    ui->pbAddVector->setEnabled(m_pointToolController && m_pointToolController->calculateVector());
}

void RobotWindow::UpdateTestPoint(QVector3D testPoint)
{
    if (m_pointToolController) {
        m_pointToolController->updateTestPoint(testPoint);
    }
}

void RobotWindow::MoveTestTrackingPoint()
{
    if (m_pointToolController) {
        m_pointToolController->moveTestTrackingPoint();
    }
}

void RobotWindow::ClearDetectObjects()
{
    const int id = detectorTrackingTarget();
    if (id < 0 || m_detectorTracking || !cameraEditsAllowed())
        return;
    auto* tracking = TrackingManagerInstance->Trackings[id];
    QMetaObject::invokeMethod(tracking, &Tracking::ClearTrackedObjects, Qt::QueuedConnection);
}

void RobotWindow::ProcessProximitySensorValue(int value)
{

}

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

    const QString device = ui->cbSelectedSlider->currentText();
    const QString comName = promptSerialPortPath(tr("Serial Connection"), device);
    if (!comName.isEmpty())
    {
        if (const int baudrate = promptSerialBaudrate(device))
            emit ChangeDeviceState(device, true, comName, baudrate);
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

    const QString device = ui->cbSelectedDevice->currentText();
    const QString comName = promptSerialPortPath(tr("Serial Connection"), device);
    if (!comName.isEmpty())
    {
        if (const int baudrate = promptSerialBaudrate(device))
            emit ChangeDeviceState(device, true, comName, baudrate);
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

void RobotWindow::RunExternalScript()
{
    if (ui->pbRunExternalScript->isChecked()) {
        runPythonFile(ui->lePythonUrl->text());
        return;
    }
    if (!process || process->state() == QProcess::NotRunning)
        return;
    ui->pbRunExternalScript->setEnabled(false);
    setExternalVisionStatus(QStringLiteral("STOPPING SCRIPT"), {}, QStringLiteral("warning"));
    process->terminate();
    QTimer::singleShot(3000, process, [child = process]() {
        if (child->state() != QProcess::NotRunning)
            child->kill();
    });
}

void RobotWindow::OpenExternalScriptFolder()
{
    QString current = ui->lePythonUrl->text().trimmed();
    const QString resolved = resolveExternalVisionFile(current);
    if (!resolved.isEmpty())
        current = resolved;
    const QString selected = QFileDialog::getOpenFileName(
        this, tr("Select External Vision detector script"),
        QFileInfo(current).absolutePath(),
        tr("Python scripts (*.py);;All files (*)"));
    if (selected.isEmpty())
        return;
    ui->lePythonUrl->setText(QDir::toNativeSeparators(selected));
    QString detectingKey = ui->cbSelectedDetecting->currentText();
    if (detectingKey.isEmpty())
        detectingKey = QStringLiteral("tracking0");
    VariableManager::instance().updateVarScoped(
        ProjectName, detectingKey + QStringLiteral(".ExternalVision.Script"), selected);
}

QString RobotWindow::resolveExternalVisionFile(const QString& relativePath) const
{
    const QFileInfo provided(relativePath);
    if (provided.isAbsolute() && provided.exists())
        return provided.absoluteFilePath();

    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir::current().absoluteFilePath(relativePath),
        QDir(appDir).absoluteFilePath(relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../") + relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../Resources/") + relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../") + relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../../") + relativePath)
    };
    for (const QString& candidate : candidates) {
        const QFileInfo info(QDir::cleanPath(candidate));
        if (info.exists())
            return info.absoluteFilePath();
    }
    return QString();
}

void RobotWindow::OpenExternalVisionGuide()
{
    QFile guide(QStringLiteral(":/docs/external-vision.md"));
    if (!guide.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("External Vision"),
                             tr("The embedded External Vision guide is unavailable."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("External Vision — Setup and DXV2 protocol"));
    dialog.resize(920, 720);
    QVBoxLayout* layout = new QVBoxLayout(&dialog);
    QTextBrowser* browser = new QTextBrowser(&dialog);
    browser->setOpenExternalLinks(true);
    browser->setMarkdown(QString::fromUtf8(guide.readAll()));
    layout->addWidget(browser);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton* examplesButton = buttons->addButton(tr("Open examples"),
                                                      QDialogButtonBox::ActionRole);
    connect(examplesButton, &QPushButton::clicked,
            this, &RobotWindow::OpenExternalVisionExample);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void RobotWindow::OpenExternalVisionExample()
{
    const QString example = resolveExternalVisionFile(
        QStringLiteral("script-example/receive_image_json.py"));
    if (example.isEmpty()) {
        QMessageBox::warning(
            this, tr("External Vision"),
            tr("The DXV2 example folder was not found. Reinstall the script-example component."));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(example).absolutePath()));
}

QString RobotWindow::boldKey(QString key, QString htmlText)
{
	int keyOrder = htmlText.indexOf(key);

	if (keyOrder > -1)
	{
		htmlText = htmlText.replace(key, QString("<span style = \" font-weight:600;\">") + key + "</span>");
	}

	return htmlText;
}

QString RobotWindow::boldPlusKey(QString key, QString plus, QString htmlText)
{
	int keyOrder = htmlText.indexOf(key);

	if (keyOrder > -1)
	{
		htmlText = htmlText.replace(key, QString("<span style = \" font-weight:600;") + plus + "\">" + key + "</span>");
	}

	return htmlText;
}

QString RobotWindow::italyKey(QString key, QString htmlText)
{
	int keyOrder = htmlText.indexOf(key);

	if (keyOrder > -1)
	{
		htmlText = htmlText.replace(key, QString("<span style=\" font - style:italic; \">") + key + "</span>");
	}

	return htmlText;
}

QString RobotWindow::replaceHtmlSection(QString start, int offset, int maxlen, QString finish, QString beforeSection, QString afterSection, QString htmlText)
{
	int beginKey = -1;
	int endKey = 0;

	beginKey = htmlText.indexOf(start);

	while (beginKey > -1)
	{
		if (finish != "&&&")
		{
			endKey = htmlText.indexOf(finish, beginKey);
		}
		else
		{
			endKey = beginKey + 1;
			while (htmlText.at(endKey).isLetterOrNumber())
			{
				endKey++;
			}
		}

		QString cmtSentence = htmlText.mid(beginKey + offset, endKey - beginKey - offset);
		QString cmtSentenceAfter = beforeSection + cmtSentence + afterSection;
		if (cmtSentence.length() < maxlen)
			htmlText = htmlText.replace(beginKey + offset, endKey - beginKey - offset, cmtSentenceAfter);
		int panOrder = htmlText.indexOf("</p>", beginKey + cmtSentenceAfter.length());
		beginKey = htmlText.indexOf(start, panOrder);
	}
	return htmlText;
}

bool RobotWindow::openConnectionDialog(QSerialPort * comPort, QTcpSocket* socket, QPushButton* connectButton, QLabel* comNameInfo)
{
    if (comPort == NULL)
        return false;

	if (connectButton->text() == "Disconnect")
	{
		if (comPort->isOpen())
		{
			comPort->close();
		}
		if (socket->isOpen())
		{
			socket->close();
		}

		connectButton->setText("Connect");
        comNameInfo->setText("");
		return false;
	}

	QStringList connectionItems;
	connectionItems.append("COM");
	connectionItems.append("WIFI");
	bool ok;

	QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok);

	if (ok)
	{
		if (connectionType == "Socket")
		{
			bool ok2;
			QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "192.168.1.12:80", &ok2);

			if (address.indexOf(':') > -1)
			{
				QString ip = address.split(':').at(0);
				QString Port = address.split(':').at(1);
				socket->connectToHost(QHostAddress(ip), Port.toInt());

				if (socket->open((QIODevice::ReadWrite)) == true)
				{
					connectButton->setText("Disconnect");
					return true;
				}
			}
			
		}
		else if (connectionType == "COM")
		{
			QStringList items;

			Q_FOREACH(QSerialPortInfo portInfo, QSerialPortInfo::availablePorts())
			{
                QSerialPort serial(portInfo);
                if(serial.open(QIODevice::ReadWrite))
                {
                    items << portInfo.portName() + " - " + portInfo.description();
                    serial.close();
                }
			}

			bool ok;
			QString item = QInputDialog::getItem(nullptr, tr("Serial Connection"), tr("Serial Ports:"), items, 0, false, &ok);
            QString comName = item.mid(0, item.indexOf(" - "));

			if (ok && !item.isEmpty())
			{
				bool ok2;
				QString baudrate = QInputDialog::getText(nullptr, tr("Select Baudrate"), tr("Baudrate:"), QLineEdit::Normal, "115200", &ok2);
				if (ok2 && !baudrate.isEmpty())
				{
                    comPort->setPortName(comName);
					comPort->setBaudRate(baudrate.toInt());

					if (comPort->open((QIODevice::ReadWrite)) == true)
					{
						//QMessageBox::information(this, "Noti", "Connected");

						connectButton->setText("Disconnect");

                        comNameInfo->setText(comName);

						return true;
					}
				}
			}
		}
	}

	return false;
}

void RobotWindow::UpdateTermite(QString device, QString mess, int direction)
{
    QString selectedTermite = ui->cbDeviceSender->currentText().toLower();
    if (!selectedTermite.contains("software") && !device.contains(selectedTermite))
        return;

    QString msg = "";

    if (direction == 0)
        msg = QString("%1 << %2").arg(device).arg(mess);
    else
        msg = QString("%1 >> %2").arg(device).arg(mess);

    if (!msg.endsWith(QLatin1Char('\n')))
        msg += QLatin1Char('\n');

    UpdateTermite(msg);
}

void RobotWindow::UpdateTermite(QString mess)
{
    if (ui->teDebug->document()->blockCount() > 200)
        ui->teDebug->setText("");

    ui->teDebug->moveCursor (QTextCursor::End);
    ui->teDebug->insertPlainText(mess);
    ui->teDebug->moveCursor(QTextCursor::End);
}

void RobotWindow::interpolateCircle()
{
	float r = 120;
	int resolution = 120;
	float raMinAngle;
	int xO = 0;
	int yO = 0;
	int x;
	int y;
	float raAngle;
	QString gcode;

	raMinAngle = qDegreesToRadians(360.0f / resolution);

	for (int i = 0; i < resolution; i++)
	{
		raAngle = raMinAngle * i;
		x = xO + r * qCos(raAngle);
		y = yO + r * qSin(raAngle);
		gcode += QString("G01 X") + QString::number(x) + " Y" + QString::number(y) + "\n";
	}

	ui->pteGcodeArea->setPlainText(gcode);
}

void RobotWindow::makeEffectExample()
{
	QCursor cursorTarget = QCursor(QPixmap("icon/Zoom In_16px.png"));
    ui->lbDrawingArea->setCursor(cursorTarget);
}

QString RobotWindow::checkAndCreateDir(const QString &path)
{
    QString appDirPath = QCoreApplication::applicationDirPath();
    QDir imagesDir(appDirPath + "/Images");

    if (imagesDir.exists()) {
    return imagesDir.absolutePath();  // Return absolute path if it exists
    }

    // The directory doesn't exist, create it.
    bool success = imagesDir.mkdir(".");
    if (!success) {
    return QString(); // Return an empty string if creation fails
    }

    return imagesDir.absolutePath();  // Return absolute path after creation

}

bool RobotWindow::saveImageWithUniqueName(const cv::Mat &image, const QString &dirPath) {
  // Check if the directory exists, create if not.
  if (!QDir(dirPath).exists()) {
    QDir().mkdir(dirPath);
  }

  // Generate a unique filename with increasing number.
  int count = 1;
  QString fileName;
  do {
    fileName = QString("%1/%2.png").arg(dirPath).arg(count);
    count++;
  } while (QFile::exists(fileName));

  // Save the image.
  bool success = cv::imwrite(fileName.toStdString(), image);


  QListWidgetItem* item = new QListWidgetItem(ui->lwImageList);
  // T�ch t�n ?nh t? fileName
    QString imageName = QFileInfo(fileName).fileName();
  item->setText(imageName);
  item->setData(Qt::UserRole, fileName);
  QPixmap pixmap(fileName);
  item->setIcon(pixmap.scaled(QSize(64, 64), Qt::KeepAspectRatio));

  return success;
}

void RobotWindow::loadImages(const QString &dirPath, QListWidget *lwImageList)
{
    if (!QDir(dirPath).exists()) {
    return;
    }

    lwImageList->clear();

      QDir dir(dirPath);
      foreach (const QFileInfo& fileInfo, dir.entryInfoList()) {
        if (!fileInfo.isDir()) {
          QListWidgetItem* item = new QListWidgetItem(lwImageList);

          QString fileName = fileInfo.fileName();

          item->setText(fileName);

          item->setData(Qt::UserRole, fileInfo.absoluteFilePath());

           QPixmap pixmap(fileInfo.absoluteFilePath());
           item->setIcon(pixmap.scaled(QSize(64, 64), Qt::KeepAspectRatio));
        }
      }
}

void RobotWindow::onImageItemClicked(QListWidgetItem *item)
{
    QString imagePath = item->data(Qt::UserRole).toString();

    // Hi?n th? ?nh t? imagePath tr�n c?a s? ImageLabel, 
    // khi ngu?i d�ng ch?n m?t ?nh kh�c th� ?nh du?c load v�o c?a s? d�
    // Khi ngu?i d�ng t?t th� x�a c?a s? d�


    if (ImageLabel == NULL)
    {
        ImageLabel = new QLabel();
        ImageLabel->setWindowTitle("Image Viewer");
        ImageLabel->setAttribute(Qt::WA_DeleteOnClose);
        ImageLabel->show();
    }

    ImageLabel->hide();

    ImageLabel->setPixmap(QPixmap(imagePath));
    // Ch?nh c?a s? ImageLabel sao cho v?a v?i ?nh
    ImageLabel->adjustSize();
    //Hi?n th? c?a s? ImageLabel (QLabel) tr�n c?a s? ch�nh
    ImageLabel->show();;
}

void RobotWindow::pastePointValues(QLineEdit *leX, QLineEdit *leY, QLineEdit *leZ)
{
    QClipboard *clipboard = QApplication::clipboard();
    QString data = clipboard->text();
    // data = "%1, %2, %3"
    QStringList list = data.split(", ");

    if (list.count() < 2)
        return;

    if (list.count() == 2 || leZ == NULL )
    {
        QString x = list[0];
        QString y = list[1];

        leX->setText(QString::number(x.toFloat()));
        leY->setText(QString::number(y.toFloat()));
    }
    else if (leZ != NULL)
    {
        QString x = list[0];
        QString y = list[1];
        QString z = list[2];

        leX->setText(QString::number(x.toFloat()));
        leY->setText(QString::number(y.toFloat()));
        leZ->setText(QString::number(z.toFloat()));
    }
}

void RobotWindow::pastePointValues(QLineEdit *lePoint)
{
    QString x = ui->leX->text();
    QString y = ui->leY->text();
    QString z = ui->leZ->text();

    // convert x, y z to text "x,y,z"
    QString pointText = QString("%1, %2, %3").arg(x).arg(y).arg(z);
    lePoint->setText(pointText);
}

void RobotWindow::sendGcode(QString prefix, QString para1, QString para2)
{
    if (para1 != "")
        prefix += " ";
    if (para2 != "")
        para1 += " ";

    emit Send(DeviceManager::ROBOT, prefix + para1 + para2);
}

QObject* RobotWindow::getObjectByName(QObject* parent, QString name)
{
    QObjectList objList = parent->children();

    Q_FOREACH(QObject* obj, objList)
    {
        if (obj->objectName() == name)
            return obj;
    }

    return NULL;
}

void RobotWindow::initInputValueLabels()
{
    lbInputValues = new QList<QLabel*>();

    lbInputValues->append(ui->lbI0Value);
    lbInputValues->append(ui->lbI1Value);
    lbInputValues->append(ui->lbI2Value);
    lbInputValues->append(ui->lbI3Value);
    lbInputValues->append(ui->lbIxValue);

    lbInputValues->append(ui->lbA0Value);
    lbInputValues->append(ui->lbA1Value);
    lbInputValues->append(ui->lbAxValue);
}

void RobotWindow::openPositionVariableDialog()
{
    if (!ui) {
        return;
    }

    QDialog dialog;
    dialog.setWindowTitle(tr("Position Variable"));
    dialog.setModal(true);
    dialog.setWindowModality(Qt::ApplicationModal);

    QVBoxLayout* mainLayout = new QVBoxLayout(&dialog);

    QLineEdit* nameEdit = new QLineEdit(&dialog);
    nameEdit->setPlaceholderText("#PickPoint");
    if (!m_lastPositionVariableName.isEmpty()) {
        nameEdit->setText(m_lastPositionVariableName);
    }
    mainLayout->addWidget(nameEdit);

    auto createSpinBox = [&dialog]() {
        QDoubleSpinBox* sb = new QDoubleSpinBox(&dialog);
        sb->setDecimals(3);
        sb->setRange(-10000.0, 10000.0);
        sb->setSingleStep(1.0);
        return sb;
    };

    QDoubleSpinBox* xSpin = createSpinBox();
    QDoubleSpinBox* ySpin = createSpinBox();
    QDoubleSpinBox* zSpin = createSpinBox();

    QGridLayout* coordsLayout = new QGridLayout();
    coordsLayout->addWidget(new QLabel("X", &dialog), 0, 0);
    coordsLayout->addWidget(xSpin, 0, 1);
    coordsLayout->addWidget(new QLabel("Y", &dialog), 1, 0);
    coordsLayout->addWidget(ySpin, 1, 1);
    coordsLayout->addWidget(new QLabel("Z", &dialog), 2, 0);
    coordsLayout->addWidget(zSpin, 2, 1);
    mainLayout->addLayout(coordsLayout);

    QHBoxLayout* buttonLayout = new QHBoxLayout();
    QPushButton* useCurrentButton = new QPushButton(tr("Use Current"), &dialog);
    QPushButton* loadButton = new QPushButton(tr("Load"), &dialog);
    QPushButton* saveButton = new QPushButton(tr("Save"), &dialog);
    QPushButton* cancelButton = new QPushButton(tr("Cancel"), &dialog);
    buttonLayout->addWidget(useCurrentButton);
    buttonLayout->addWidget(loadButton);
    buttonLayout->addStretch();
    buttonLayout->addWidget(saveButton);
    buttonLayout->addWidget(cancelButton);
    mainLayout->addLayout(buttonLayout);

    auto captureRobotPosition = [this, xSpin, ySpin, zSpin]() {
        if (!isRobotParametersValid()) {
            QMessageBox::warning(this, tr("Robot Position"),
                                 tr("Robot position is not available yet."));
            return;
        }
        RobotPara params = getSafeRobotParameters();
        xSpin->setValue(params.X);
        ySpin->setValue(params.Y);
        zSpin->setValue(params.Z);
    };

    auto loadVariable = [this, nameEdit, xSpin, ySpin, zSpin]() {
        const QString varName = normalizePositionVariableName(nameEdit->text());
        if (varName.isEmpty()) {
            QMessageBox::warning(this, tr("Position Variable"),
                                 tr("Please enter a variable name."));
            return;
        }
        QVariant value = VariableManager::instance().getVarScoped(ProjectName, varName, QVariant());
        QVector3D vector;
        if (!tryConvertVariantToVector3D(value, vector)) {
            QMessageBox::warning(this, tr("Position Variable"),
                                 tr("Variable \"%1\" is missing or is not a 3D position.").arg(varName));
            return;
        }
        xSpin->setValue(vector.x());
        ySpin->setValue(vector.y());
        zSpin->setValue(vector.z());
    };

    auto saveVariable = [this, &dialog, nameEdit, xSpin, ySpin, zSpin]() {
        const QString varName = normalizePositionVariableName(nameEdit->text());
        if (varName.isEmpty()) {
            QMessageBox::warning(&dialog, tr("Position Variable"),
                                 tr("Please enter a variable name."));
            return;
        }
        QVector3D vector(xSpin->value(), ySpin->value(), zSpin->value());
        VariableManager::instance().updateVarScoped(ProjectName, varName, QVariant::fromValue(vector));
        VariableManager::instance().scheduleSave();
        insertOrUpdatePositionDeclaration(varName, vector);
        m_lastPositionVariableName = varName;
        logProjectActivity(QString("Saved %1 = (%2, %3, %4)")
                        .arg(varName)
                        .arg(vector.x(), 0, 'f', 3)
                        .arg(vector.y(), 0, 'f', 3)
                        .arg(vector.z(), 0, 'f', 3));
        dialog.accept();
    };

    connect(useCurrentButton, &QPushButton::clicked, this, captureRobotPosition);
    connect(loadButton, &QPushButton::clicked, this, loadVariable);
    connect(saveButton, &QPushButton::clicked, this, saveVariable);
    connect(cancelButton, &QPushButton::clicked, &dialog, &QDialog::reject);

    dialog.exec();
}

QString RobotWindow::normalizePositionVariableName(const QString &rawName) const
{
    QString name = rawName;
    name.replace(" ", "");
    return name.trimmed();
}

bool RobotWindow::tryConvertVariantToVector3D(const QVariant &value, QVector3D &out) const
{
    if (!value.isValid()) {
        return false;
    }

    if (value.canConvert<QVector3D>()) {
        out = value.value<QVector3D>();
        return true;
    }

    if (value.canConvert<QString>()) {
        QString text = value.toString().trimmed();
        if (text.isEmpty()) {
            return false;
        }
        const QStringList parts = text.split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
        if (parts.size() < 3) {
            return false;
        }

        bool okX = false, okY = false, okZ = false;
        double x = parts[0].toDouble(&okX);
        double y = parts[1].toDouble(&okY);
        double z = parts[2].toDouble(&okZ);
        if (okX && okY && okZ) {
            out = QVector3D(x, y, z);
            return true;
        }
    }

    return false;
}

void RobotWindow::insertOrUpdatePositionDeclaration(const QString &varName, const QVector3D &vector)
{
    if (!ui || varName.isEmpty()) {
        return;
    }

    QString text = ui->pteGcodeArea->toPlainText();
    QStringList lines = text.split('\n');
    QString declaration = QString("%1 = (%2, %3, %4)")
        .arg(varName)
        .arg(vector.x(), 0, 'f', 3)
        .arg(vector.y(), 0, 'f', 3)
        .arg(vector.z(), 0, 'f', 3);

    bool found = false;
    int insertIndex = 0;

    static const QRegularExpression lineNumberRegex("^N\\d+\\s*",
                                                    QRegularExpression::CaseInsensitiveOption);

    for (int i = 0; i < lines.size(); ++i) {
        QString trimmed = lines[i].trimmed();
        if (trimmed.isEmpty()) {
            if (insertIndex == i) {
                insertIndex = i + 1;
            }
            continue;
        }
        QString numberPrefix;
        QString content = trimmed;
        QRegularExpressionMatch match = lineNumberRegex.match(content);
        if (match.hasMatch()) {
            int prefixLen = match.capturedLength();
            numberPrefix = content.left(prefixLen).trimmed();
            content.remove(0, prefixLen);
            content = content.trimmed();
        }
        if (content.startsWith("#")) {
            insertIndex = i + 1;
            if (content.startsWith(varName)) {
                QString linePrefix = numberPrefix.isEmpty() ? QString() : numberPrefix + " ";
                lines[i] = linePrefix + declaration;
                found = true;
                break;
            }
            continue;
        }
        break;
    }

    if (!found) {
        lines.insert(insertIndex, declaration);
    }

    QString newText = lines.join("\n");
    if (newText == text) {
        return;
    }

    QScrollBar* vBar = ui->pteGcodeArea->verticalScrollBar();
    int oldValue = vBar ? vBar->value() : 0;

    ui->pteGcodeArea->setPlainText(newText);

    if (vBar) {
        vBar->setValue(qMin(oldValue, vBar->maximum()));
    }
}

void RobotWindow::plugValue(QLineEdit *le, float value)
{
    le->setText(QString::number(le->text().toFloat() + value));
}

bool RobotWindow::isItemExit(QListWidget *lw, QString item)
{
    bool itemExists = false;
    for (int i = 0; i < lw->count(); ++i) {
        if (lw->item(i)->text() == item) {
            itemExists = true;
            break;
        }
    }

    return itemExists;
}

int RobotWindow::getIDfromName(QString fullName)
{
    QStringList idParts = fullName.split(QRegularExpression("[^\\d]+"), Qt::SkipEmptyParts);
    QString id = idParts.isEmpty() ? QString() : idParts.last();
    return id.toInt();
}

void RobotWindow::runPythonFile(QString filePath)
{
    filePath = filePath.trimmed();
    if (!QFileInfo(filePath).isAbsolute())
        filePath = resolveExternalVisionFile(filePath);
    const QFileInfo fileInfo(filePath);
    if (filePath.isEmpty() || !fileInfo.isFile()) {
        ui->pbRunExternalScript->setChecked(false);
        setExternalVisionStatus(QStringLiteral("SCRIPT NOT FOUND"),
                                ui->lePythonUrl->text().trimmed(),
                                QStringLiteral("danger"));
        QMessageBox::warning(this, tr("External Vision"),
                             tr("Detector script not found:\n%1")
                                 .arg(ui->lePythonUrl->text().trimmed()));
        return;
    }

    const QString pythonExePath = externalVisionPythonEdit
        ? externalVisionPythonEdit->text().trimmed()
        : QSettings().value(QStringLiteral("ExternalVision/PythonExecutable"),
                            QStringLiteral("python")).toString();
    const QString host = ConnectionManager->hostAddress;
    const QString port = QString::number(ConnectionManager->Server->serverPort());
    const QStringList arguments = {
        QStringLiteral("-B"),  // Bundled detector modules live inside the signed application.
        fileInfo.absoluteFilePath(),
        QStringLiteral("--host"), host,
        QStringLiteral("--port"), port
    };

    if (process && process->state() != QProcess::NotRunning)
        return;
    if (!ConnectionManager->Server->isListening()) {
        ui->pbRunExternalScript->setChecked(false);
        setExternalVisionStatus(QStringLiteral("SCRIPT ERROR"), tr("Start the socket server first."),
                                QStringLiteral("danger"));
        return;
    }
    process = new QProcess(this);
    QProcess* launchedProcess = process;
    launchedProcess->setWorkingDirectory(fileInfo.absolutePath());
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("DELTAX_PROJECT"), ProjectName);
    environment.insert(QStringLiteral("DELTAX_IMAGE_SOURCE"), QStringLiteral("Processed Image"));
    const QString sdk = resolveExternalVisionFile(QStringLiteral("script-example/deltax_vision.py"));
    if (!sdk.isEmpty()) {
        QString modulePath = QFileInfo(sdk).absolutePath();
        const QString existing = environment.value(QStringLiteral("PYTHONPATH"));
        if (!existing.isEmpty())
            modulePath += QDir::listSeparator() + existing;
        environment.insert(QStringLiteral("PYTHONPATH"), modulePath);
    }
    if (environment.value(QStringLiteral("DELTAX_MODEL_PATH")).isEmpty()) {
        const QString model = getModelPath();
        if (!model.isEmpty())
            environment.insert(QStringLiteral("DELTAX_MODEL_PATH"), model);
    }
    environment.insert(QStringLiteral("DELTAX_OBJECT_WIDTH"), ui->leWRec->text());
    environment.insert(QStringLiteral("DELTAX_OBJECT_HEIGHT"), ui->leLRec->text());
    launchedProcess->setProcessEnvironment(environment);

    connect(launchedProcess, &QProcess::started, this, [this, launchedProcess, fileInfo]() {
        if (!ui->pbRunExternalScript->isChecked()) {
            launchedProcess->terminate();
            return;
        }
        setExternalVisionStatus(QStringLiteral("SCRIPT RUNNING"), fileInfo.fileName(),
                                QStringLiteral("info"));
        logProjectActivity(QStringLiteral("External Vision script started: ") +
                    fileInfo.absoluteFilePath());
    });
    connect(launchedProcess, &QProcess::readyReadStandardOutput, this,
            [this, launchedProcess]() {
        const QString output = QString::fromUtf8(launchedProcess->readAllStandardOutput()).trimmed();
        if (!output.isEmpty())
            logProjectActivity(QStringLiteral("External Vision: ") + output);
    });
    connect(launchedProcess, &QProcess::readyReadStandardError, this,
            [this, launchedProcess]() {
        const QString output = QString::fromUtf8(launchedProcess->readAllStandardError()).trimmed();
        if (!output.isEmpty())
            logProjectActivity(QStringLiteral("External Vision stderr: ") + output);
    });
    connect(launchedProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, launchedProcess](int exitCode, QProcess::ExitStatus exitStatus) {
        const bool stopping = !ui->pbRunExternalScript->isEnabled();
        ui->pbRunExternalScript->setEnabled(true);
        const QString detail = tr("Exit code %1 (%2)")
            .arg(exitCode)
            .arg(exitStatus == QProcess::NormalExit ? tr("normal") : tr("crashed"));
        setExternalVisionStatus(QStringLiteral("SCRIPT STOPPED"), stopping ? QString() : detail,
                                stopping || exitCode == 0 ? QStringLiteral("warning")
                                              : QStringLiteral("danger"));
        ui->pbRunExternalScript->setChecked(false);
        if (process == launchedProcess)
            process = nullptr;
        launchedProcess->deleteLater();
    });
    connect(launchedProcess, &QProcess::errorOccurred, this,
            [this, launchedProcess](QProcess::ProcessError processError) {
        if (processError == QProcess::Crashed && !ui->pbRunExternalScript->isEnabled())
            return;
        setExternalVisionStatus(QStringLiteral("SCRIPT ERROR"),
                                launchedProcess->errorString(),
                                QStringLiteral("danger"));
        ui->pbRunExternalScript->setChecked(false);
        if (processError == QProcess::FailedToStart) {
            ui->pbRunExternalScript->setEnabled(true);
            if (process == launchedProcess)
                process = nullptr;
            launchedProcess->deleteLater();
        }
    });

    setExternalVisionStatus(QStringLiteral("STARTING SCRIPT"), fileInfo.fileName(),
                            QStringLiteral("info"));
    launchedProcess->start(pythonExePath, arguments);
}

QString RobotWindow::getModelPath()
{
    const QString saved = QSettings().value(QStringLiteral("ExternalScript/ModelPath")).toString();
    if (QFileInfo(saved).isFile())
        return QFileInfo(saved).absoluteFilePath();
    for (const auto& path : {"models/best.pt", "models/yolov8n.pt", "models/model.pt",
                             "script-example/best.pt", "script-example/yolov8n.pt", "best.pt"}) {
        const QString model = resolveExternalVisionFile(QString::fromLatin1(path));
        if (QFileInfo(model).isFile())
            return model;
    }
    return {};
}

void RobotWindow::OpenLoadingPopup()
{    
    lbLoadingPopup->show();
    mvLoadingPopup->start();
}

void RobotWindow::CloseLoadingPopup()
{
    lbLoadingPopup->hide();
    mvLoadingPopup->stop();
}

#ifdef Q_OS_WIN
    #ifdef JOY_STICK

void RobotWindow::ProcessJoystickButton(const QJoystickButtonEvent& event)
{
//    logProjectActivity(QString::number(event.button) + ": " + ((event.pressed == true)?"1":"0") + "\n");

    if (event.pressed == true)
    {
        int index = ui->cbDivision->currentIndex();

        switch (event.button)
        {
            case 1:
                ui->cbD0->click();
                break;
            case 2:
                ui->cbDx->click();
                break;
            case 9:
                ui->pbHome->click();
                break;
            case 4:
                ui->tbStepZPlus->click();
                break;

            case 5:
                index++;
                if (index == ui->cbDivision->count())
                    index = 0;
                ui->cbDivision->setCurrentIndex(index);
                break;

            case 6:
                ui->tbStepZMinus->click();
                break;

            case 7:
                index = ui->cbDivision->currentIndex();
                index--;
                if (index < 0)
                        index = ui->cbDivision->count();
                ui->cbDivision->setCurrentIndex(index);
                break;
            case 10:
//                AddGcodeLine();
                break;
        }
    }
}

void RobotWindow::ProcessJoystickAxis(const QJoystickAxisEvent &event)
{
    if (abs(event.value) < 0.2f)
        return;
    logProjectActivity(QString::number(event.axis) + ": " + QString::number(event.value) + "\n");

    switch(event.axis)
    {
        case 0:
            MoveRobot("X", event.value);
            break;
        case 1:
            MoveRobot("Y", -event.value);
            break;
        case 2:
            break;
        case 3:
            MoveRobot("Z", -event.value);
            break;
    }

}

void RobotWindow::ProcessJoystickPOV(const QJoystickPOVEvent &event)
{
//    logProjectActivity(QString::number(event.pov) + ": " + QString::number(event.angle) + "\n");

    switch (event.angle)
    {
        case 0:
            ui->tbStepYPlus->click();
            break;
        case 90:
            ui->tbStepXPlus->click();
            break;
        case 180:
            ui->tbStepYMinus->click();
            break;
        case 270:
            ui->tbStepXMinus->click();
            break;
    }
}

void RobotWindow::CheckSettingsSpeed()
{
    QElapsedTimer elapse;
    elapse.start();

    QVector<Object> objects;

    for (int counter = 0; counter < 1000; counter++)
    {
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.X").arg(counter), 12);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.Y").arg(counter), 143);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.W").arg(counter), 21);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.L").arg(counter), 33);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.A").arg(counter), 100);

        Object object;
        object.X.Real = 34;
        object.Y.Real =33;
        object.Height.Real = 34;
        object.Width.Real = 34;
        object.Angle.Real = 21;

        objects.append(object);
    }

//    qDebug() << "var" << elapse.elapsed();
}
    #endif
#endif

void RobotWindow::MaximizeTab(int index)
{
    QTabWidget* selectedTabWidget = qobject_cast<QTabWidget*>(sender());

    bool isFull = false;

    if (FullDisplayLayout->count() > 0)
    {
        isFull = true;
    }

    if (isFull == false)
    {
        FullDisplayLayout->addWidget(selectedTabWidget);
        MainWindowStackedWidget->setCurrentWidget(FullDisplayPage);
    }
    else
    {
        if (selectedTabWidget == ui->twModule)
        {
            ui->ModuleTabManagerLayout->addWidget(selectedTabWidget);
        }

        MainWindowStackedWidget->setCurrentWidget(MainWindowPage);
    }
}

void RobotWindow::OpenCameraWindow()
{
    if (ImageViewerWindow == NULL)
    {
        ImageViewerWindow = new QWidget();
    }
    ui->fImageViewer->setParent(ImageViewerWindow);
    ImageViewerWindow->show();
}

void RobotWindow::ProcessUIEvent()
{
    if (ImageViewerWindow != NULL && ImageViewerWindow->isHidden() && ui->fImageViewer->parent() == ImageViewerWindow)
    {
        ui->vlImageViewer->addWidget(ui->fImageViewer);
    }

}

bool RobotWindow::isRobotParametersValid() const
{
    return !RobotParameters.isEmpty() && RbID >= 0 && RbID < RobotParameters.size();
}

RobotPara RobotWindow::getSafeRobotParameters() const
{
    if (isRobotParametersValid()) {
        return RobotParameters[RbID];
    }
    return RobotPara(); // Return default-constructed RobotPara if not valid
}

void RobotWindow::updateCameraInfoDisplay()
{
    const auto size = ui->gvImageViewer->GetImageSize();
    ui->lbMatSize->setText(size.isEmpty() ? QString()
        : QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
    ui->lbDisplayRatio->setText(QStringLiteral("%1%").arg(qRound(ui->gvImageViewer->GetRatio() * 100)));
}



void RobotWindow::handleLogMessage(QString message)
{
    // Display log message in software log with GScript prefix
    QString logEntry = QString("[GScript] %1").arg(message);
    logProjectActivity(logEntry);
}

void RobotWindow::paintEvent(QPaintEvent *event)
{
    QMainWindow::paintEvent(event); // G?i h�m co b?n

//    int elapsed = performanceTimer.elapsed(); // L?y th?i gian d� tr�i qua t? l?n cu?i
//    qDebug() << "Th?i gian gi?a hai l?n g?i paintEvent:" << elapsed << "milliseconds";
//    performanceTimer.restart(); // Kh?i d?ng l?i timer cho l?n g?i k? ti?p
}

void RobotWindow::SaveDetectingUI()
{
    QString prefix = getSelectedDevicePrefix("Detecting");
    QHash<QString, QVariant> updates;
    updates["ResizeWidth"] = ui->leImageWidth->text();
    updates["ResizeHeight"] = ui->leImageHeight->text();
    
    batchUpdateVariables(prefix, updates);
}

void RobotWindow::updateIndustrialCameraAvailability()
{
    industrialCameraBackendAvailable = false;
    industrialCameraBackendStatus = QStringLiteral(
        "GigE/USB3 Vision unavailable: industrial camera plugin is not installed");

    if (industrialCameraPlugin) {
        const QVariant availableProperty =
            industrialCameraPlugin->property("cameraBackendAvailable");
        industrialCameraBackendAvailable = availableProperty.isValid()
            ? availableProperty.toBool() : true;
        const QString pluginStatus =
            industrialCameraPlugin->property("cameraBackendStatus").toString();
        if (!pluginStatus.isEmpty())
            industrialCameraBackendStatus = pluginStatus;
        else if (industrialCameraBackendAvailable)
            industrialCameraBackendStatus = QStringLiteral(
                "GigE/USB3 Vision backend is ready");
    }

    const int industrialIndex =
        ui->cbSourceForImageProvider->findText(QStringLiteral("Industrial Camera"));
    const int webcamIndex =
        ui->cbSourceForImageProvider->findText(QStringLiteral("Webcam"));
    if (webcamIndex >= 0) {
        ui->cbSourceForImageProvider->setItemData(
            webcamIndex,
            QStringLiteral("USB/USB3 UVC camera via Media Foundation/DirectShow; no vendor SDK required"),
            Qt::ToolTipRole);
    }
    if (industrialIndex >= 0) {
        ui->cbSourceForImageProvider->setItemData(
            industrialIndex, industrialCameraBackendStatus, Qt::ToolTipRole);
        if (auto* model = qobject_cast<QStandardItemModel*>(
                ui->cbSourceForImageProvider->model())) {
            if (QStandardItem* item = model->item(industrialIndex))
                item->setEnabled(industrialCameraBackendAvailable);
        }

        if (!industrialCameraBackendAvailable &&
            ui->cbSourceForImageProvider->currentIndex() == industrialIndex) {
            if (webcamIndex >= 0)
                ui->cbSourceForImageProvider->setCurrentIndex(webcamIndex);
        }
    }

    QHash<QString, QVariant> backendState;
    backendState.insert(QStringLiteral("Camera.Backends.UvcUsb.Available"), true);
    backendState.insert(QStringLiteral("Camera.Backends.Industrial.Available"),
                        industrialCameraBackendAvailable);
    backendState.insert(QStringLiteral("Camera.Backends.Industrial.Status"),
                        industrialCameraBackendStatus);
    VariableManager::instance().updateBatchScoped(ProjectName, backendState);

    logProjectActivity(QStringLiteral("Camera backend: %1")
                    .arg(industrialCameraBackendStatus));
}

void RobotWindow::connectPluginSignals(DeltaXPlugin* plugin)
{
    if (!plugin) {
        qWarning() << "Cannot connect signals for null plugin";
        return;
    }
    
    QString pluginName = plugin->GetName();
    qDebug() << "Connecting signals for plugin:" << pluginName;

    bool providesCameraCapture = false;
    if (m_pluginManager) {
        const QVector<PluginDescriptor> descriptors =
            m_pluginManager->descriptors();
        for (const PluginDescriptor& descriptor : descriptors) {
            if (m_pluginManager->legacyPlugin(descriptor.id) == plugin &&
                descriptor.hasCapability(QStringLiteral("camera.capture"))) {
                providesCameraCapture = true;
                break;
            }
        }
    }
    
    try {
        // The capability drives v2 integration. The name fallback preserves
        // API v1 industrial-camera binaries that predate capabilities.
        if (providesCameraCapture || pluginName == "industrialcamera") {
            industrialCameraPlugin = plugin;
            if (plugin->metaObject()->indexOfSignal("sceneConnectionChanged(bool,QString)") >= 0)
                connect(plugin, SIGNAL(sceneConnectionChanged(bool,QString)), this,
                        SLOT(industrialSceneConnection(bool,QString)), Qt::UniqueConnection);
            if (plugin->metaObject()->indexOfSignal("sceneCameraListChanged(QStringList)") >= 0)
                connect(plugin,SIGNAL(sceneCameraListChanged(QStringList)),this,
                        SLOT(industrialSceneSources(QStringList)),Qt::UniqueConnection);
            
            // Connect plugin to camera system
            connect(plugin, &DeltaXPlugin::CapturedImage, 
                    CameraInstance, &Camera::GetImageFromExternal);
            connect(plugin, &DeltaXPlugin::CaptureError,
                    CameraInstance, &Camera::OnExternalCaptureFailed);
            connect(CameraInstance, &Camera::RequestCapture, 
                    plugin, &DeltaXPlugin::RequestCapture);
            
            qDebug() << "Connected IndustrialCamera plugin signals";
            logProjectActivity("Plugin System: Connected IndustrialCamera plugin signals");
        }
        // Add other plugin connections here as needed
        
    } catch (const std::exception& e) {
        qWarning() << "Exception connecting signals for plugin" << pluginName << ":" << e.what();
    } catch (...) {
        qWarning() << "Unknown exception connecting signals for plugin" << pluginName;
    }
}

// ? Find plugin by name safely
DeltaXPlugin* RobotWindow::findPluginByName(const QString& name)
{
    if (!m_pluginManager || name.isEmpty())
        return nullptr;
    if (DeltaXPlugin* exact = m_pluginManager->legacyPlugin(name))
        return exact;
    for (const QString& id : m_pluginManager->loadedPluginIds()) {
        DeltaXPlugin* plugin = m_pluginManager->legacyPlugin(id);
        if (plugin &&
            plugin->GetName().compare(name, Qt::CaseInsensitive) == 0) {
            return plugin;
        }
    }
    return nullptr;
}

// ===========================================
// OPTIMIZED VARIABLE MANAGEMENT METHODS
// ===========================================

QString RobotWindow::getDevicePrefix(const QString& deviceType, int id) const
{
    QString key = deviceType + QString::number(id);
    return getCachedPrefix(key);
}

QString RobotWindow::getSelectedDevicePrefix(const QString& deviceType) const
{
    QString deviceName;
    if (deviceType == "Conveyor")
        deviceName = ui->cbSelectedConveyor->currentText();
    else if (deviceType == "Encoder")
        deviceName = ui->cbSelectedEncoder->currentText();
    else if (deviceType == "Detecting")
        deviceName = ui->cbSelectedDetecting->currentText();
    else if (deviceType == "Tracking")
        deviceName = ui->cbSelectedTracking->currentText();
    else
        deviceName = deviceType;

    QString key = deviceType + "_" + deviceName;
    return getCachedPrefix(key);
}

QString RobotWindow::getCachedPrefix(const QString& key) const
{
    if (m_prefixCache.contains(key))
        return m_prefixCache[key];

    QString prefix = ProjectName + "." + key + ".";
    m_prefixCache[key] = prefix;
    return prefix;
}

void RobotWindow::updateVariableOptimized(const QString& key, const QVariant& value)
{
    if (key.isEmpty())
        return;

    // Add to pending updates for batching
    m_pendingUpdates[key] = value;
    scheduleBatchUpdate();
}

void RobotWindow::updateVariablesOptimized(const QHash<QString, QVariant>& variables)
{
    if (variables.isEmpty())
        return;

    // Add all to pending updates
    for (auto it = variables.begin(); it != variables.end(); ++it)
    {
        m_pendingUpdates[it.key()] = it.value();
    }
    scheduleBatchUpdate();
}

void RobotWindow::batchUpdateVariables(const QString& prefix, const QHash<QString, QVariant>& variables)
{
    if (variables.isEmpty())
        return;

    for (auto it = variables.begin(); it != variables.end(); ++it)
    {
        QString fullKey = prefix + it.key();
        m_pendingUpdates[fullKey] = it.value();
    }
    scheduleBatchUpdate();
}

QVariant RobotWindow::getVariableOptimized(const QString& key, const QVariant& defaultValue) const
{
    if (key.isEmpty())
        return defaultValue;

    return m_variableManager->getVarScoped(ProjectName, key, defaultValue);
}

void RobotWindow::scheduleBatchUpdate()
{
    if (!m_batchUpdateTimer->isActive())
        m_batchUpdateTimer->start();
}

void RobotWindow::processBatchUpdates()
{
    if (m_pendingUpdates.isEmpty())
        return;

    // Commit the whole UI/device change with one lock acquisition.
    m_variableManager->updateBatchScoped(ProjectName, m_pendingUpdates);
    m_pendingUpdates.clear();
}

void RobotWindow::flushPendingUpdates()
{
    if (m_batchUpdateTimer->isActive())
        m_batchUpdateTimer->stop();
    processBatchUpdates();
}



// ===========================================
// OBJECT TABLE CONTEXT MENU METHODS
// ===========================================

void RobotWindow::initObjectTableContextMenu()
{
    // Set context menu policy for table view
    ui->tvObjectTable->setContextMenuPolicy(Qt::CustomContextMenu);
    
    // Connect context menu signal
    connect(ui->tvObjectTable, &QTableView::customContextMenuRequested, 
            this, &RobotWindow::showObjectTableContextMenu);
    connect(ui->tvObjectTable->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex& current) { contextMenuIndex = current; });
    connect(ui->tvObjectTable, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        contextMenuIndex = index;
        showObjectDetails();
    });
    
    // Create context menu actions
    actionCopyCellValue = new QAction("Copy Cell Value", this);
    actionCopyCellValue->setShortcut(QKeySequence::Copy);
    connect(actionCopyCellValue, &QAction::triggered, this, &RobotWindow::copyCellValue);
    
    actionCopyRowData = new QAction("Copy Row Data", this);
    actionCopyRowData->setShortcut(QKeySequence("Ctrl+Shift+C"));
    connect(actionCopyRowData, &QAction::triggered, this, &RobotWindow::copyRowData);
    
    actionGoToObject = new QAction("Go to Object", this);
    actionGoToObject->setShortcut(QKeySequence("Ctrl+G"));
    connect(actionGoToObject, &QAction::triggered, this, &RobotWindow::goToObject);
    
    actionTogglePickedStatus = new QAction("Toggle Picked Status", this);
    actionTogglePickedStatus->setShortcut(QKeySequence("Ctrl+P"));
    connect(actionTogglePickedStatus, &QAction::triggered, this, &RobotWindow::togglePickedStatus);
    
    actionDeleteObject = new QAction("Delete Object", this);
    actionDeleteObject->setShortcut(QKeySequence::Delete);
    connect(actionDeleteObject, &QAction::triggered, this, &RobotWindow::deleteObject);
    
    actionShowObjectDetails = new QAction("Show Details", this);
    actionShowObjectDetails->setShortcut(QKeySequence("Ctrl+I"));
    connect(actionShowObjectDetails, &QAction::triggered, this, &RobotWindow::showObjectDetails);
    
    actionExportObjectData = new QAction("Export Object Data", this);
    actionExportObjectData->setShortcut(QKeySequence("Ctrl+E"));
    connect(actionExportObjectData, &QAction::triggered, this, &RobotWindow::exportObjectData);
    
    // Add actions to table view for keyboard shortcuts
    for (auto* action : {actionCopyCellValue, actionCopyRowData, actionGoToObject, actionTogglePickedStatus,
                         actionDeleteObject, actionShowObjectDetails, actionExportObjectData}) {
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        ui->tvObjectTable->addAction(action);
    }
}

void RobotWindow::showObjectTableContextMenu(const QPoint& pos)
{
    QModelIndex index = ui->tvObjectTable->indexAt(pos);
    if (!index.isValid())
        return;
    
    // Store the context menu index for use in actions
    contextMenuIndex = index;
    
    // Create and show context menu
    QMenu contextMenu(this);
    
    // Add actions to menu
    contextMenu.addAction(actionCopyCellValue);
    contextMenu.addAction(actionCopyRowData);
    contextMenu.addSeparator();
    contextMenu.addAction(actionGoToObject);
    contextMenu.addAction(actionTogglePickedStatus);
    contextMenu.addSeparator();
    contextMenu.addAction(actionDeleteObject);
    contextMenu.addSeparator();
    contextMenu.addAction(actionShowObjectDetails);
    contextMenu.addAction(actionExportObjectData);
    
    // Update action states based on selection
    bool hasSelection = index.isValid();
    actionCopyCellValue->setEnabled(hasSelection);
    actionCopyRowData->setEnabled(hasSelection);
    actionGoToObject->setEnabled(hasSelection);
    actionTogglePickedStatus->setEnabled(hasSelection);
    actionDeleteObject->setEnabled(hasSelection);
    actionShowObjectDetails->setEnabled(hasSelection);
    actionExportObjectData->setEnabled(hasSelection);
    
    // Show context menu
    contextMenu.exec(ui->tvObjectTable->mapToGlobal(pos));
}

void RobotWindow::copyCellValue()
{
    if (!contextMenuIndex.isValid())
        return;
    
    QVariant data = ObjectModel->data(contextMenuIndex);
    QString text = data.toString();
    
    QApplication::clipboard()->setText(text);
    
    // Show status message
    UpdateTermite(QString("Copied cell value: %1").arg(text));
}

void RobotWindow::copyRowData()
{
    if (!contextMenuIndex.isValid())
        return;
    
    int row = contextMenuIndex.row();
    QStringList rowData;
    
    // Get data from all columns in the row
    for (int col = 0; col < ObjectInfoModel::LegacyColumnCount; ++col)
    {
        QModelIndex index = ObjectModel->index(row, col);
        QVariant data = ObjectModel->data(index);
        rowData << data.toString();
    }
    
    // Create formatted string
    QString text = rowData.join("\t"); // Tab-separated for easy pasting into spreadsheet
    
    QApplication::clipboard()->setText(text);
    
    // Show status message
    UpdateTermite(QString("Copied row data: %1 values").arg(rowData.size()));
}

void RobotWindow::goToObject()
{
    if (!contextMenuIndex.isValid())
        return;
    
    int row = contextMenuIndex.row();
    
    // Get object coordinates
    QModelIndex xIndex = ObjectModel->index(row, 2); // X column
    QModelIndex yIndex = ObjectModel->index(row, 3); // Y column
    QModelIndex angleIndex = ObjectModel->index(row, 7); // Angle column
    
    if (!xIndex.isValid() || !yIndex.isValid() || !angleIndex.isValid())
        return;
    
    float x = ObjectModel->data(xIndex).toFloat();
    float y = ObjectModel->data(yIndex).toFloat();
    float angle = ObjectModel->data(angleIndex).toFloat();
    
    // Move robot to object position
    MoveRobotFollowObject(x, y, angle);
    
    // Show status message
    UpdateTermite(QString("Moving to object at position: X=%1, Y=%2, Angle=%3").arg(x).arg(y).arg(angle));
}

void RobotWindow::togglePickedStatus()
{
    if (!contextMenuIndex.isValid())
        return;
    
    int row = contextMenuIndex.row();
    QModelIndex pickedIndex = ObjectModel->index(row, 8); // Is Picked column
    
    if (!pickedIndex.isValid())
        return;
    
    bool currentStatus = ObjectModel->data(pickedIndex).toBool();
    bool newStatus = !currentStatus;
    
    // Update the model (assuming ObjectInfoModel has a method to update picked status)
    // This would require adding a method to ObjectInfoModel to modify data
    // For now, we'll just show a message
    
    QString statusText = newStatus ? "Picked" : "Not Picked";
    UpdateTermite(QString("Object %1 status changed to: %2").arg(row).arg(statusText));
    
    // TODO: Implement actual status update in ObjectInfoModel
    // ObjectModel->setData(pickedIndex, newStatus);
}

void RobotWindow::deleteObject()
{
    if (!contextMenuIndex.isValid())
        return;
    
    int row = contextMenuIndex.row();
    
    // Show confirmation dialog
    QMessageBox msgBox;
    msgBox.setIcon(QMessageBox::Question);
    msgBox.setWindowTitle("Delete Object");
    msgBox.setText(QString("Are you sure you want to delete object at row %1?").arg(row + 1));
    msgBox.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    msgBox.setDefaultButton(QMessageBox::No);
    
    if (msgBox.exec() == QMessageBox::Yes)
    {
        // Emit signal to delete object
        emit RequestDeleteObject(row);
        
        UpdateTermite(QString("Object %1 deleted").arg(row + 1));
    }
}

void RobotWindow::showObjectDetails()
{
    if (!contextMenuIndex.isValid())
        return;
    
    int row = contextMenuIndex.row();
    
    // Get all object data
    QStringList details;
    QStringList headers;
    
    // Get headers
    for (int col = 0; col < ObjectModel->columnCount(); ++col)
    {
        headers << ObjectModel->headerData(col, Qt::Horizontal).toString();
    }
    
    // Get row data
    for (int col = 0; col < ObjectModel->columnCount(); ++col)
    {
        QModelIndex index = ObjectModel->index(row, col);
        QVariant data = ObjectModel->data(index);
        details << QString("%1: %2").arg(headers[col]).arg(data.toString());
    }
    
    // Show details dialog
    QMessageBox msgBox;
    msgBox.setIcon(QMessageBox::Information);
    msgBox.setWindowTitle(QString("Object Details - Row %1").arg(row + 1));
    msgBox.setText(details.join("\n"));
    msgBox.setStandardButtons(QMessageBox::Ok);
    msgBox.exec();
}

void RobotWindow::exportObjectData()
{
    if (!contextMenuIndex.isValid())
        return;
    
    // Get save file path
    QString fileName = QFileDialog::getSaveFileName(this, 
        "Export Object Data", 
        QString("object_data_%1.csv").arg(QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss")),
        "CSV Files (*.csv);;Text Files (*.txt)");
    
    if (fileName.isEmpty())
        return;
    
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        QMessageBox::warning(this, "Export Error", "Could not open file for writing.");
        return;
    }
    
    QTextStream stream(&file);
    
    // Write headers
    QStringList headers;
    for (int col = 0; col < ObjectInfoModel::LegacyColumnCount; ++col)
    {
        headers << ObjectModel->headerData(col, Qt::Horizontal, ObjectInfoModel::ExportHeaderRole).toString();
    }
    stream << headers.join(",") << "\n";
    
    // Write all rows
    for (int row = 0; row < ObjectModel->rowCount(); ++row)
    {
        QStringList rowData;
        for (int col = 0; col < ObjectInfoModel::LegacyColumnCount; ++col)
        {
            QModelIndex index = ObjectModel->index(row, col);
            QVariant data = ObjectModel->data(index);
            rowData << data.toString();
        }
        stream << rowData.join(",") << "\n";
    }
    
    file.close();
    
    UpdateTermite(QString("Object data exported to: %1").arg(fileName));
}

void RobotWindow::Jogging(QChar axis, float increment)
{
    if (!m_deviceCommandBroker) return;
    const bool stopping = increment == 0;
    const QString device = stopping ? m_localJogDevice : selectedDeviceName(DeviceManager::ROBOT);
    if (device.isEmpty() || (!stopping && m_remoteControl && m_remoteControl->ownsJog(device))) return;
    const QString command = QStringLiteral("jogging (%1, %2, %3)")
        .arg(axis == 'X' ? increment : 0).arg(axis == 'Y' ? increment : 0).arg(axis == 'Z' ? increment : 0);
    if (stopping) m_localJogDevice.clear();
    else m_localJogDevice = device;
    m_deviceCommandBroker->Submit(QStringLiteral("manual/ui"), device, command,
                                  DeviceCommandBroker::Origin::Manual, true, manualCommandTimeoutMs(device, command));
}

// ========== CONVEYOR VISUALIZATION IMPLEMENTATION ==========

void RobotWindow::setupConveyorVisualization()
{
    auto* canvasLayout = new QVBoxLayout(ui->wConveyorCanvas);
    canvasLayout->setContentsMargins(0, 0, 0, 0);
    conveyorViz = new ConveyorVisualization(ui->wConveyorCanvas);
    conveyorViz->setObjectName(QStringLiteral("detectorConveyorMap"));
    canvasLayout->addWidget(conveyorViz);
    
    // Configure visualization bounds with (0,0) at center
    // X-axis: ±400mm (vertical in real world), Y-axis: ±800mm (horizontal conveyor)
    conveyorViz->setConveyorBounds(-400, 400, -800, 800);
    
    
    logProjectActivity("Conveyor visualization setup completed");
}

// ========== OBJECT MANAGEMENT IMPLEMENTATIONS ==========

void RobotWindow::AddObjectAtPosition()
{
    logProjectActivity("AddObjectAtPosition() called");
    
    // Check if TrackingManager is available
    if (!TrackingManagerInstance) {
        logProjectActivity("Error: TrackingManagerInstance is null");
        return;
    }
    
    if (TrackingManagerInstance->Trackings.isEmpty()) {
        logProjectActivity("Error: No tracking instances available");
        return;
    }
    
    // Get input values from the new UI controls
    float x = ui->leAddObjectX->text().isEmpty() ? 0.0f : ui->leAddObjectX->text().toFloat();
    float y = ui->leAddObjectY->text().isEmpty() ? 0.0f : ui->leAddObjectY->text().toFloat();
    float width = ui->leAddObjectWidth->text().toFloat();
    float height = ui->leAddObjectHeight->text().toFloat();
    
    // Validate inputs
    if (width <= 0) width = 20.0f;
    if (height <= 0) height = 40.0f;
    
    logProjectActivity(QString("Input values: x=%1, y=%2, w=%3, h=%4").arg(x).arg(y).arg(width).arg(height));
    
    const int selectedEncoderID = detectorTrackingTarget();
    if (selectedEncoderID < 0) {
        statusBar()->showMessage(tr("Select a tracking target in Track."), 4000);
        return;
    }
    
    // Create object at specified position
    QVector3D position(x, y, 0); // Z = 0 for 2D tracking
    
    // Random angle for variety
    std::random_device rd;
    std::default_random_engine generator(rd());
    std::uniform_int_distribution<int> distribution(-180, 180);
    int angle = distribution(generator);
    
    ObjectInfo object(-1, 0, position, width, height, angle); // UID will be assigned automatically
    
    // Add object to tracking instance
    QString listName = TrackingManagerInstance->Trackings.at(selectedEncoderID)->GetListName();
    logProjectActivity(QString("Adding object to tracking list: %1").arg(listName));
    
    TrackingManagerInstance->AddObjectToTracking(listName, object);
    
    logProjectActivity(QString("Object added at position (%1, %2) with size %3x%4mm to list '%5'")
                .arg(x).arg(y).arg(width).arg(height).arg(listName));
}

void RobotWindow::AddRandomObject()
{
    logProjectActivity("AddRandomObject() called - starting random object generation");
    
    // Check if TrackingManager is available
    if (!TrackingManagerInstance) {
        logProjectActivity("Error: TrackingManagerInstance is null");
        return;
    }
    
    if (TrackingManagerInstance->Trackings.isEmpty()) {
        logProjectActivity("Error: No tracking instances available");
        return;
    }
    
    // Generate random position within conveyor bounds
    std::random_device rd;  // Better seed
    std::default_random_engine generator(rd());
    std::uniform_real_distribution<float> xDist(-200, 200);  // X range
    std::uniform_real_distribution<float> yDist(-200, 200);  // Y range
    std::uniform_real_distribution<float> sizeDist(15, 50);  // Size range
    std::uniform_int_distribution<int> angleDist(-180, 180);
    
    float x = xDist(generator);
    float y = yDist(generator);
    float width = sizeDist(generator);
    float height = sizeDist(generator);
    int angle = angleDist(generator);
    
    logProjectActivity(QString("Generated random values: x=%1, y=%2, w=%3, h=%4, angle=%5")
                .arg(x, 0, 'f', 1).arg(y, 0, 'f', 1).arg(width, 0, 'f', 1).arg(height, 0, 'f', 1).arg(angle));
    
    // Update UI fields to show generated values
    ui->leAddObjectX->setText(QString::number(x, 'f', 1));
    ui->leAddObjectY->setText(QString::number(y, 'f', 1));
    ui->leAddObjectWidth->setText(QString::number(width, 'f', 1));
    ui->leAddObjectHeight->setText(QString::number(height, 'f', 1));
    
    const int selectedEncoderID = detectorTrackingTarget();
    if (selectedEncoderID < 0) {
        statusBar()->showMessage(tr("Select a tracking target in Track."), 4000);
        return;
    }
    
    // Create and add object
    QVector3D position(x, y, 0);
    ObjectInfo object(-1, 0, position, width, height, angle);
    
    QString listName = TrackingManagerInstance->Trackings.at(selectedEncoderID)->GetListName();
    logProjectActivity(QString("Adding object to tracking list: %1").arg(listName));
    
    TrackingManagerInstance->AddObjectToTracking(listName, object);
    
    logProjectActivity(QString("Random object added at (%1, %2) with size %3x%4mm to list '%5'")
                .arg(x, 0, 'f', 1).arg(y, 0, 'f', 1).arg(width, 0, 'f', 1).arg(height, 0, 'f', 1).arg(listName));
}

void RobotWindow::ClearAllTrackedObjects()
{
    // Clear objects from all tracking instances
    for (int i = 0; i < TrackingManagerInstance->Trackings.count(); i++) {
        QString listName = TrackingManagerInstance->Trackings.at(i)->GetListName();
        TrackingManagerInstance->ClearObjects(listName);
    }
    
    // Clear input fields
    ui->leAddObjectX->clear();
    ui->leAddObjectY->clear();
    
    logProjectActivity("All tracked objects cleared");
}
