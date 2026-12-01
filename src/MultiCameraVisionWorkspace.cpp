#include "MultiCameraVisionWorkspace.h"
#include "CameraSetupPanel.h"
#include "UsbCameraPicker.h"
#include "UiTheme.h"
#include "VariableManager.h"
#include "VisionCameraSession.h"
#include "ExternalDetector.h"
#include <QTextBrowser>
#include "VisionRecipe.h"
#include "VisionScriptBridge.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QMimeData>
#include <QToolTip>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <opencv2/objdetect.hpp>

namespace
{
QStringList sources()
{
    return {"Image / video", "Stream URL", "Orange Pi", "Current camera", "Simulation"};
}
QToolButton* tool(const QString& text, const QString& tip, QWidget* parent)
{
    auto b = new QToolButton(parent);
    b->setText(text);
    b->setToolTip(tip);
    b->setAccessibleName(tip);
    b->setFocusPolicy(Qt::StrongFocus);
    return b;
}
QJsonArray objectJson(const QVector<MultiVision::Object>& objects)
{
    QJsonArray array;
    for (const auto& o : objects)
    {
        QJsonObject object{{"id", QString::number(o.uid)},
                           {"label", o.label},
                           {"algorithm", o.algorithm},
                           {"classId", o.classId},
                           {"confidence", o.confidence},
                           {"x", o.box.x()},
                           {"y", o.box.y()},
                           {"width", o.box.width()},
                           {"height", o.box.height()},
                           {"confirmed", o.confirmed},
                           {"missedFrames", o.missed},
                           {"areaPx", o.areaPx}, {"code", o.code},
                           {"pixelAngle", o.pixelAngle}, {"pixelAngleValid", o.pixelAngleValid},
                           {"worldAngle", o.worldAngle}, {"worldAngleValid", o.worldAngleValid},
                           {"angleAxial", o.angleAxial}};
        const auto anchor=o.pickupPixelValid?o.pickupPixel:o.box.center();
        object["pickupPixelX"]=anchor.x();object["pickupPixelY"]=anchor.y();
        object["worldValid"] = o.worldValid;
        if (o.worldValid)
        {
            object["worldXmm"] = o.worldCenter.x();
            object["worldYmm"] = o.worldCenter.y();
        }
        array.append(object);
    }
    return array;
}
QJsonObject resultJson(const MultiVision::Result& r)
{
    return {{"cameraId", r.cameraId},
            {"frameId", QString::number(r.frameId)},
            {"capturedMonotonicMs", QString::number(r.capturedMs)},
            {"revision", QString::number(r.revision)},
            {"coordinates", "image pixels"},
            {"worldCoordinateTarget", r.coordinateTarget},
            {"detections", objectJson(r.detections)},
            {"tracks", objectJson(r.tracks)},
            {"errors", QJsonArray::fromStringList(r.errors)},
            {"review", r.review},
            {"verdict", r.verdict},
            {"inspectionCount", r.inspectionCount},
            {"counting", QJsonObject{{"state", r.countingState},
                                     {"epoch", r.countEpoch},
                                     {"total", QString::number(r.forwardCount + r.reverseCount)},
                                     {"forward", QString::number(r.forwardCount)},
                                     {"reverse", QString::number(r.reverseCount)},
                                     {"events", r.crossings}}},
            {"mediaFrame", r.mediaFrame},
            {"mediaFrames", r.mediaFrames}};
}
class Preview final : public QWidget
{
  public:
    MultiVision::Result frame;
    bool crop = false, selected = false;
    bool placeLine = false;
    QJsonObject counting;
    bool frozen = false;
    int viewMode = 0; // Overlay, image, mask; all share processed image coordinates.
    quint64 selectedId = 0;
    std::function<void()> choose, focus;
    std::function<void(QImage)> templatePicked;
    std::function<void(double)> linePlaced;
    std::function<void(QPoint)> pixelPicked;
    explicit Preview(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(220, 170);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setAccessibleName("Camera preview");
        setToolTip("Shift-click a reference mark to copy its pixel for calibration.");
        setFocusPolicy(Qt::StrongFocus);
    }
    QRectF imageRect() const
    {
        if (frame.image.isNull())
            return {};
        QSizeF fit = frame.image.size();
        fit.scale(size(), Qt::KeepAspectRatio);
        return {(width() - fit.width()) / 2, (height() - fit.height()) / 2, fit.width(),
                fit.height()};
    }

  protected:
    QPointF from, to;
    bool dragging = false;
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        const auto target = imageRect();
        if (target.isEmpty())
        {
            p.setPen(QColor(160, 170, 180));
            p.drawText(rect(), Qt::AlignCenter, "No preview");
        }
        else
        {
            if (viewMode == 2 && !crop && frame.maskImage.isNull())
            {
                p.setPen(palette().text().color());
                p.drawText(rect(), Qt::AlignCenter, "Enable Blob to see the mask");
            }
            else
                p.drawImage(target, viewMode == 2 && !crop ? frame.maskImage : frame.image);
            p.save();
            p.translate(target.topLeft());
            p.scale(target.width() / frame.image.width(), target.height() / frame.image.height());
            const auto& objects = frame.tracks.isEmpty() ? frame.detections : frame.tracks;
            if (viewMode == 0 && !crop) {
                p.setPen(QPen(QColor(255, 195, 74), 2 * frame.image.width() / target.width()));
                for (const auto& mark : frame.beltMarks)
                    p.drawRect(mark.box);
            }
            if (viewMode == 0 && !crop)
                for (const auto& o : objects)
                {
                    QColor color = o.uid == selectedId && selectedId
                                       ? QColor(255, 214, 80)
                                       : (o.missed ? QColor(150, 160, 175) : QColor(60, 220, 160));
                    QPen pen(color, 2 * frame.image.width() / target.width());
                    if (o.missed)
                        pen.setStyle(Qt::DashLine);
                    p.setPen(pen);
                    p.drawRect(o.box);
                    const auto anchor=o.pickupPixelValid?o.pickupPixel:o.box.center();
                    p.drawLine(anchor-QPointF(4,0),anchor+QPointF(4,0));p.drawLine(anchor-QPointF(0,4),anchor+QPointF(0,4));
                    if(o.pixelAngleValid) {
                        const double radians=o.pixelAngle*std::acos(-1)/180.;const QPointF d(std::cos(radians),std::sin(radians));
                        const QPointF end=anchor+d*20.;p.drawLine(anchor,end);
                        if(!o.angleAxial){const QPointF side(-d.y(),d.x());p.drawLine(end,end-d*5.+side*3.);p.drawLine(end,end-d*5.-side*3.);}
                    }
                    QFont font = p.font();
                    font.setPixelSize(qMax(10, qRound(12 * frame.image.width() / target.width())));
                    p.setFont(font);
                    p.drawText(o.box.topLeft() + QPointF(2, -3),
                               o.uid ? QString("#%1 %2").arg(o.uid).arg(o.label) : o.label);
                }
            p.restore();
            if (counting.value("enabled").toBool() && !crop)
            {
                const bool vertical = counting.value("axis").toString("Vertical") != "Horizontal";
                const double pos = qBound(.05, counting.value("position").toDouble(.5), .95);
                const double x = target.left() + target.width() * pos;
                const double y = target.top() + target.height() * pos;
                p.setPen(QPen(QColor(255, 214, 80), 2, Qt::DashLine));
                if (vertical)
                    p.drawLine(QPointF(x, target.top()), QPointF(x, target.bottom()));
                else
                    p.drawLine(QPointF(target.left(), y), QPointF(target.right(), y));
                const auto direction = counting.value("direction").toString("Both");
                p.drawText(QRectF(target.left() + 8, target.top() + 8, target.width() - 16, 24),
                           Qt::AlignLeft,
                           vertical ? (direction == "Forward"   ? "Count →"
                                       : direction == "Reverse" ? "Count ←"
                                                                : "Count ↔")
                                    : (direction == "Forward"   ? "Count ↓"
                                       : direction == "Reverse" ? "Count ↑"
                                                                : "Count ↕"));
            }
            if (dragging)
            {
                p.setPen(QPen(QColor(255, 214, 80), 2, Qt::DashLine));
                p.drawRect(QRectF(from, to).normalized().intersected(target));
            }
        }
        if (frozen && !frame.image.isNull())
        {
            const QString label = QStringLiteral("Last frame");
            const QRect badge(8, 8, p.fontMetrics().horizontalAdvance(label) + 16, p.fontMetrics().height() + 8);
            p.fillRect(badge, QColor(0, 0, 0, 185));
            p.setPen(Qt::white);
            p.drawText(badge, Qt::AlignCenter, label);
        }
        if (selected)
        {
            p.setPen(QPen(palette().highlight().color(), 3));
            p.drawRect(rect().adjusted(1, 1, -2, -2));
        }
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape)
        {
            crop = dragging = placeLine = false;
            setCursor(Qt::ArrowCursor);
            update();
        }
        else
            QWidget::keyPressEvent(e);
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (choose)
            choose();
        const auto targetRect = imageRect();
        if (pixelPicked && !placeLine && !crop && e->button() == Qt::LeftButton &&
            e->modifiers() == Qt::ShiftModifier && !targetRect.isEmpty() && targetRect.contains(e->position()))
        {
            const auto local = e->position() - targetRect.topLeft();
            const QPoint pixel(qBound(0, int(local.x() * frame.image.width() / targetRect.width()), frame.image.width() - 1),
                               qBound(0, int(local.y() * frame.image.height() / targetRect.height()), frame.image.height() - 1));
            pixelPicked(pixel);
            QToolTip::showText(e->globalPosition().toPoint(),
                               QString("Copied pixel (%1, %2)").arg(pixel.x()).arg(pixel.y()), this);
            return;
        }
        if (placeLine && e->button() == Qt::LeftButton && imageRect().contains(e->position()))
        {
            const auto target = imageRect();
            const bool vertical = counting.value("axis").toString("Vertical") != "Horizontal";
            const double value = vertical ? (e->position().x() - target.x()) / target.width()
                                          : (e->position().y() - target.y()) / target.height();
            placeLine = false;
            setCursor(Qt::ArrowCursor);
            if (linePlaced)
                linePlaced(qBound(.05, value, .95));
            update();
            return;
        }
        if (crop && e->button() == Qt::LeftButton && imageRect().contains(e->position()))
        {
            from = to = e->position();
            dragging = true;
            update();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (dragging)
        {
            to = e->position();
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (!dragging)
            return;
        to = e->position();
        dragging = false;
        const auto target = imageRect();
        const auto region = QRectF(from, to).normalized().intersected(target);
        if (region.width() > 4 && region.height() > 4)
        {
            const double scale = frame.image.width() / target.width();
            const QRect roi(qRound((region.x() - target.x()) * scale),
                            qRound((region.y() - target.y()) * scale),
                            qRound(region.width() * scale), qRound(region.height() * scale));
            if (templatePicked)
                templatePicked(frame.image.copy(roi.intersected(frame.image.rect())));
        }
        crop = false;
        setCursor(Qt::ArrowCursor);
        update();
    }
    void mouseDoubleClickEvent(QMouseEvent*) override
    {
        if (!crop && !placeLine && focus)
            focus();
    }
};
} // namespace
struct MultiCameraVisionWorkspace::Impl
{
    struct Entry
    {
        VisionCameraSession* session;
        QWidget* tile;
        QWidget* device;
        Preview* preview;
        QPushButton* name;
        QLabel* status;
        QLabel* deviceName;
        QLabel* deviceStatus;
        QToolButton* run;
        QToolButton* replace;
        QAction* replaceAction;
        QAction* startupAction;
        MultiVision::Result last;
        QString state = "Stopped";
        qint64 published = 0, arrived = 0;
        double actualFps = 0;
        bool publishedReady = false;
        bool publishedBeltReady = false;
        bool resumeWebcam = false;
        int publishedQueue = -1;
        QString publishedQueueFault;
    };
    MultiCameraVisionWorkspace* q;
    QString project;
    QVector<Entry*> cameras;
    Entry* selected = nullptr;
    std::shared_ptr<VisionFrameMailbox> current = std::make_shared<VisionFrameMailbox>();
    QSplitter* splitter;
    QWidget* gridWidget;
    QGridLayout* grid;
    QScrollArea* gridScroll;
    QWidget* inspector;
    QPointer<QWidget> devicePanel;
    QVBoxLayout* deviceRows;
    QComboBox* cameraChoice;
    QPushButton* focusButton;
    QWidget* webcamPanel;
    QVBoxLayout* webcamRows;
    QLabel* webcamNotice;
    QPushButton* openSelected;
    QList<UsbCameraPicker::Device> webcams;
    bool webcamInventoryKnown = false;
    QTabWidget* tabs;
    CameraSetupPanel* setup;
    VisionScriptBridge* bridge;
    QLineEdit *model, *labels, *classes, *filter;
    QCheckBox* external;QComboBox* externalMode;
    QLineEdit *externalProgram,*externalArguments;QLabel* externalState;
    QJsonObject socketAccess;
    QSpinBox *threshold, *minArea, *maxArea, *inputSize, *misses;
    QDoubleSpinBox *confidence, *distance;
    QCheckBox *blob, *circle, *matching, *yolo, *qr, *orientation, *invert, *tracking, *showMissing;
    QListWidget* patterns;
    QTableWidget* table;
    QLabel *error, *inspectionStatus, *outputHint;
    QPushButton *reviewButton, *stepButton;
    QComboBox *maskMode = nullptr, *morphology = nullptr, *previewMode = nullptr,
              *inspectionAlgorithm = nullptr, *angleDirection = nullptr, *pickPoint = nullptr;
    QHash<QString, QSpinBox*> maskNumbers;
    QFormLayout* maskForm;
    QCheckBox *inspectionEnabled, *requireWorld, *loopVideo;
    QLineEdit* inspectionLabel;
    QSpinBox *minimumCount, *maximumCount;
    QCheckBox *predictMotion, *countEnabled;
    QSpinBox *confirmFrames, *countBand;
    QDoubleSpinBox* countPosition;
    QComboBox *countAxis, *countDirection, *countAlgorithm;
    QLineEdit* countLabel;
    QLabel* countStatus;
    QCheckBox* beltMarkers;
    QSpinBox* beltTracking;
    QDoubleSpinBox *beltLaneY, *beltLaneWidth;
    QLabel* beltStatus;
    QPushButton* zeroBelt;
    QTimer* saveTimer;
    QTimer* editTimer;
    QTimer* tableTimer;
    QTimer* layoutTimer;
    bool loading = false, focused = false, inspectorDirty = false;
    Impl(MultiCameraVisionWorkspace* widget, QString scope) : q(widget), project(std::move(scope))
    {
        bridge = new VisionScriptBridge(q);
        connect(bridge, &VisionScriptBridge::controlRequested, q,
                [this](const QString& id, bool start)
                {
                    for (auto e : cameras)
                        if (e->session->config().id == id)
                        {
                            if (e == selected)
                                apply();
                            const bool wasRunning = e->session->running();
                            if (start && !wasRunning)
                                startCamera(e);
                            if (!start)
                                stopCamera(e);
                            bridge->configure(e->session->config(), e->session->revision());
                            if (!start || !wasRunning)
                                bridge->state(id, e->state);
                            break;
                        }
                });
        build();
        setup = new CameraSetupPanel(q);
        setup->hide();
        connect(setup, &CameraSetupPanel::backRequested, q,
                &MultiCameraVisionWorkspace::devicesRequested);
        connect(setup, &CameraSetupPanel::legacyRequested, q,
                &MultiCameraVisionWorkspace::legacySetupRequested);
        connect(setup, &CameraSetupPanel::cameraSelected, q,
                [this](const QString& id)
                {
                    for (auto e : cameras)
                        if (e->session->config().id == id)
                        {
                            select(e);
                            break;
                        }
                });
        connect(setup, &CameraSetupPanel::runRequested, q,
                [this](const QString& id)
                {
                    for (auto e : cameras)
                        if (e->session->config().id == id)
                        {
                            select(e);
                            apply();
                            toggleCamera(e);
                            break;
                        }
                });
        connect(setup, &CameraSetupPanel::applyRequested, q,
                [this](MultiVision::Config draft)
                {
                    for (auto e : cameras)
                        if (e->session->config().id == draft.id)
                        {
                            if(draft.source=="USB camera" && !draft.cameraDeviceId.isEmpty()) {
                                for(auto other:cameras)if(other!=e && other->session->config().source=="USB camera" && other->session->config().cameraDeviceId==draft.cameraDeviceId) {
                                    setup->showIssue("This webcam is already assigned to another camera.");return;
                                }
                            }
                            apply();
                            // Keep detector edits made while a setup draft was open.
                            auto c = e->session->config();
                            c.name = draft.name;
                            c.source = draft.source;
                            c.address = draft.address;
                            c.cameraIndex = draft.cameraIndex;
                            c.cameraDeviceId = draft.cameraDeviceId;
                            c.fps = draft.fps;
                            c.startOnStartup = draft.startOnStartup;
                            c.geometry = draft.geometry;
                            commitCameraSetup(e, c);
                            break;
                        }
                });
        load();
        refreshWebcams();
        auto* media = new QMediaDevices(q);
        connect(media, &QMediaDevices::videoInputsChanged, q, [this] { refreshWebcams(); });
    }
    ~Impl()
    {
        editTimer->stop();
        tableTimer->stop();
        saveTimer->stop();
        apply();
        save();
        for (auto e : cameras)
        {
            disconnect(e->session, nullptr, q, nullptr);
            e->state = "Stopped";
            e->last = {};
            publish(e, true);
            delete e->session;
            delete e;
        }
        delete devicePanel.data();
    }
    QSpinBox* integer(int lo, int hi)
    {
        auto b = new QSpinBox(q);
        b->setRange(lo, hi);
        connect(b, &QSpinBox::valueChanged, q, [this] { changed(); });
        return b;
    }
    QDoubleSpinBox* decimal(double lo, double hi, int digits)
    {
        auto b = new QDoubleSpinBox(q);
        b->setRange(lo, hi);
        b->setDecimals(digits);
        connect(b, &QDoubleSpinBox::valueChanged, q, [this] { changed(); });
        return b;
    }
    QCheckBox* check(QString text)
    {
        auto b = new QCheckBox(text, q);
        connect(b, &QCheckBox::toggled, q, [this] { changed(); });
        return b;
    }
    QLineEdit* edit()
    {
        auto b = new QLineEdit(q);
        connect(b, &QLineEdit::editingFinished, q,
                [this, b]
                {
                    if (b->isModified())
                    {
                        b->setModified(false);
                        changed();
                    }
                });
        return b;
    }
    void buildDevicePanel()
    {
        devicePanel = new QWidget(q);
        devicePanel->setObjectName("cameraDevices");
        devicePanel->hide();
        auto* root = new QVBoxLayout(devicePanel);
        root->setContentsMargins(8, 8, 8, 8);
        auto toolbar = new QHBoxLayout;
        auto add = new QPushButton("Other source…", devicePanel);
        add->setObjectName("visionAddCamera");
        add->setToolTip("Add a stream, Orange Pi, media file or shared source");
        auto usb = new QPushButton("Open webcam", devicePanel);
        UiTheme::setControlRole(usb, "primary");
        usb->setObjectName("visionUsbCameras");
        usb->setToolTip("Choose connected webcams by name and start them together");
        auto start = new QPushButton("Start all", devicePanel);
        start->setObjectName("visionStartAll");
        auto stop = new QPushButton("Stop all", devicePanel);
        toolbar->addWidget(usb);
        toolbar->addWidget(add);
        root->addLayout(toolbar);
        connect(add, &QPushButton::clicked, q, [this] { addDialog(); });
        buildWebcamPicker(root);
        auto* scroll = new QScrollArea(devicePanel);
        scroll->setWidgetResizable(true);
        auto* list = new QWidget(scroll);
        deviceRows = new QVBoxLayout(list);
        deviceRows->setContentsMargins(0, 2, 0, 2);
        deviceRows->setAlignment(Qt::AlignTop);
        scroll->setWidget(list);
        root->addWidget(scroll, 1);
        auto* bulk = new QHBoxLayout;
        bulk->addWidget(start);
        bulk->addWidget(stop);
        root->addLayout(bulk);
        connect(usb, &QPushButton::clicked, q, [this] {
            if (webcamPanel->isHidden()) showWebcamPicker();
            else webcamPanel->hide();
        });
        connect(start, &QPushButton::clicked, q,
                [this]
                {
                    apply();
                    for (auto e : cameras)
                        if (!e->session->running()) startCamera(e);
                });
        connect(stop, &QPushButton::clicked, q,
                [this]
                {
                    for (auto e : cameras)
                        stopCamera(e);
                });
    }
    void build()
    {
        auto root = new QVBoxLayout(q);
        root->setContentsMargins(8, 8, 8, 8);
        buildDevicePanel();
        auto toolbar = new QHBoxLayout;
        auto devices = new QPushButton("Camera devices", q);
        devices->setObjectName("visionOpenCameraDevices");
        devices->setToolTip("Open Devices to add, start or configure a camera.");
        connect(devices, &QPushButton::clicked, q, &MultiCameraVisionWorkspace::devicesRequested);
        focusButton = new QPushButton("Focus camera", q);
        focusButton->setObjectName("visionFocusCamera");
        focusButton->setCheckable(true);
        focusButton->setEnabled(false);
        connect(focusButton, &QPushButton::toggled, q, [this](bool focus) { setFocused(focus); });
        auto exportButton = tool("⇩", "Export objects from all cameras as JSON", q);
        auto help = tool("?", "Open the Object Detector guide", q);
        help->setObjectName("visionGuide");
        toolbar->addWidget(devices);
        toolbar->addStretch();
        toolbar->addWidget(focusButton);
        toolbar->addWidget(exportButton);
        toolbar->addWidget(help);
        root->addLayout(toolbar);
        connect(exportButton, &QToolButton::clicked, q, [this] { exportObjects(); });
        connect(help, &QToolButton::clicked, q, &MultiCameraVisionWorkspace::guideRequested);
        splitter = new QSplitter(Qt::Horizontal, q);
        root->addWidget(splitter, 1);
        gridScroll = new QScrollArea(splitter);
        gridScroll->setWidgetResizable(true);
        gridWidget = new QWidget;
        grid = new QGridLayout(gridWidget);
        grid->setAlignment(Qt::AlignTop);
        gridScroll->setWidget(gridWidget);
        layoutTimer = new QTimer(q);
        layoutTimer->setSingleShot(true);
        layoutTimer->setInterval(0);
        connect(layoutTimer, &QTimer::timeout, q, [this]{arrange();});
        auto inspectorScroll = new QScrollArea(splitter);
        inspectorScroll->setObjectName("visionInspectorScroll");
        inspectorScroll->setWidgetResizable(true);
        inspector = new QWidget;
        inspector->setMinimumWidth(310);
        inspectorScroll->setWidget(inspector);
        auto side = new QVBoxLayout(inspector);
        side->setContentsMargins(8, 8, 8, 8);
        cameraChoice = new QComboBox(inspector);
        cameraChoice->setObjectName("visionActiveCamera");
        cameraChoice->setAccessibleName("Camera to inspect");
        cameraChoice->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        cameraChoice->setMinimumContentsLength(8);
        cameraChoice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto heading = new QHBoxLayout;
        heading->addWidget(cameraChoice, 1);
        connect(cameraChoice, &QComboBox::activated, q, [this](int index) {
            const auto id = cameraChoice->itemData(index).toString();
            for (auto* entry : cameras)
                if (entry->session->config().id == id) {
                    select(entry);
                    break;
                }
        });
        auto recipes =
            tool("Recipe ▾", "Save or load detector settings for this camera", inspector);
        recipes->setObjectName("visionRecipes");
        auto menu = new QMenu(recipes);
        menu->addAction("Save detector recipe…", q, [this] { saveRecipe(); });
        menu->addAction("Load detector recipe…", q, [this] { loadRecipe(); });
        recipes->setMenu(menu);
        recipes->setPopupMode(QToolButton::InstantPopup);
        heading->addWidget(recipes);
        side->addLayout(heading);
        auto playback = new QHBoxLayout;
        reviewButton = new QPushButton("Review", inspector);
        reviewButton->setObjectName("visionReview");
        reviewButton->setCheckable(true);
        reviewButton->setToolTip("Hold this frame and tune the detector. Review results are not "
                                 "live output. Click again to resume.");
        stepButton = new QPushButton("Next frame", inspector);
        stepButton->setObjectName("visionNextFrame");
        auto snapshot = tool("⇩", "Save displayed image without overlays", inspector);
        snapshot->setObjectName("visionSnapshot");
        playback->addWidget(reviewButton);
        playback->addWidget(stepButton);
        playback->addWidget(snapshot);
        side->addLayout(playback);
        connect(reviewButton, &QPushButton::toggled, q,
                [this](bool hold)
                {
                    if (selected)
                    {
                        apply();
                        selected->session->setPaused(hold);
                        updateStatus(selected);
                    }
                });
        connect(stepButton, &QPushButton::clicked, q,
                [this]
                {
                    if (selected)
                    {
                        apply();
                        selected->session->step();
                    }
                });
        connect(snapshot, &QToolButton::clicked, q,
                [this]
                {
                    if (!selected)
                        return;
                    const auto& preview = *selected->preview;
                    const bool mask = preview.viewMode == 2 && !preview.crop;
                    const QImage image = mask ? preview.frame.maskImage : preview.frame.image;
                    if (image.isNull())
                        return;
                    const auto path = QFileDialog::getSaveFileName(
                        q, "Save displayed image", mask ? "mask.png" : "frame.png", "PNG (*.png)");
                    if (!path.isEmpty() && !image.save(path))
                        QMessageBox::warning(q, "Snapshot", "Could not save image.");
                });
        auto reviewKey = new QShortcut(QKeySequence(Qt::Key_F6), q);
        reviewKey->setContext(Qt::WidgetWithChildrenShortcut);
        connect(reviewKey, &QShortcut::activated, reviewButton, &QPushButton::click);
        auto stepKey = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Right), q);
        stepKey->setContext(Qt::WidgetWithChildrenShortcut);
        connect(stepKey, &QShortcut::activated, stepButton, &QPushButton::click);
        reviewButton->setToolTip(reviewButton->toolTip() + " (F6)");
        stepButton->setToolTip("Advance one frame in a video during Review (Ctrl+Right)");
        auto viewRow = new QHBoxLayout;
        previewMode = new QComboBox;
        previewMode->setObjectName("visionPreviewMode");
        previewMode->addItems({"Overlay", "Image", "Blob mask"});
        previewMode->setToolTip("Overlay, processed image or Blob mask (F7 cycles views)");
        auto viewKey = new QShortcut(QKeySequence(Qt::Key_F7), q);
        viewKey->setContext(Qt::WidgetWithChildrenShortcut);
        connect(viewKey, &QShortcut::activated, q,
                [this] { previewMode->setCurrentIndex((previewMode->currentIndex() + 1) % 3); });
        loopVideo = check("Loop video");
        loopVideo->setObjectName("visionLoopVideo");
        viewRow->addWidget(previewMode, 1);
        viewRow->addWidget(loopVideo);
        side->addLayout(viewRow);
        connect(previewMode, &QComboBox::currentIndexChanged, q,
                [this](int mode)
                {
                    if (selected)
                    {
                        selected->preview->viewMode = mode;
                        selected->preview->update();
                    }
                    if (mode == 2 && selected && selected->last.maskImage.isNull())
                    {
                        error->setText("Enable Blob to see the segmentation mask.");
                        error->show();
                    }
                });

        tabs = new QTabWidget(inspector);
        side->addWidget(tabs, 1);
        auto detect = new QWidget;
        auto dl = new QVBoxLayout(detect);
        auto algos = new QGridLayout;
        blob = check("Blob");
        blob->setObjectName("visionBlobEnabled");
        circle = check("Circle");
        matching = check("Template");
        yolo = check("YOLO");
        qr = check("QR");
        qr->setObjectName("visionQrEnabled");
        qr->setToolTip("Decode QR codes as tracked objects. Code belongs to the returned UID. "
                       "The pick position is the label centre; teach a tool offset if needed.");
        external=check("External");external->setObjectName("visionExternalEnabled");external->setToolTip("Use a custom detector through the authenticated socket. Replaces built-in detectors on this camera; results share mapping, tracking, inspection and G-Script.");
        orientation = check("Angle");
        orientation->setObjectName("visionOrientationEnabled");
        orientation->setToolTip("Blob: long axis, ambiguous by 180 degrees; square/round parts are "
                               "invalid. QR: directed label edge. Robot-frame angle requires XY "
                               "mapping. W is a joint command; use measured Angle → W calibration.");
        algos->addWidget(blob, 0, 0);
        algos->addWidget(circle, 0, 1);
        algos->addWidget(matching, 1, 0);
        algos->addWidget(yolo, 1, 1);
        algos->addWidget(qr, 2, 0);
        algos->addWidget(orientation, 2, 1);
        algos->addWidget(external,3,0,1,2);
        dl->addLayout(algos);
        auto common = new QFormLayout;
        confidence = decimal(.01, 1, 2);
        confidence->setSingleStep(.05);
        confidence->setToolTip("Minimum score for Template, YOLO and External results.");
        common->addRow("Confidence", confidence);
        angleDirection=new QComboBox;angleDirection->setObjectName("visionAngleDirection");angleDirection->addItems({"Axis","Wide end"});
        angleDirection->setToolTip("Blob direction: Axis is ambiguous by 180°. Wide end points toward the larger end of a separated asymmetric silhouette, suitable for a spoon bowl. Similar end areas, overlap or near-round shapes produce no valid angle. Validate all production orientations and lighting.");
        common->addRow("Angle direction",angleDirection);
        pickPoint=new QComboBox;pickPoint->setObjectName("visionPickPoint");pickPoint->addItems({"Centre","Wide end"});
        pickPoint->setToolTip("Blob pick anchor. Wide end uses the centre of the larger end of the silhouette; enable Angle and Wide end direction first. Teach the tool TCP separately, then verify the cup contacts the bowl on actual spoons.");
        common->addRow("Pick at",pickPoint);connect(pickPoint,&QComboBox::currentIndexChanged,q,[this]{changed();});
        connect(angleDirection,&QComboBox::currentIndexChanged,q,[this]{changed();});
        dl->addLayout(common);
        auto details = new QTabWidget;
        details->setObjectName("visionDetectorOptions");
        dl->addWidget(details, 1);
        auto shapes = new QWidget;
        auto sf = new QFormLayout(shapes);
        maskForm = sf;
        maskMode = new QComboBox;
        maskMode->setObjectName("visionMaskMode");
        maskMode->addItems({"Manual", "Otsu", "Adaptive", "HSV"});
        sf->addRow("Separate by", maskMode);
        connect(maskMode, &QComboBox::currentIndexChanged, q,
                [this]
                {
                    maskFields();
                    changed();
                });
        threshold = integer(0, 255);
        minArea = integer(1, 100000000);
        maxArea = integer(1, 100000000);
        invert = check("Invert");
        sf->addRow("Threshold", threshold);
        auto number = [this](QString key, int lo, int hi, int initial)
        {
            auto b = integer(lo, hi);
            b->setValue(initial);
            b->setObjectName("visionMask_" + key);
            maskNumbers[key] = b;
            return b;
        };
        sf->addRow("Neighborhood", number("block", 3, 101, 21));
        maskNumbers["block"]->setSingleStep(2);
        sf->addRow("Offset", number("offset", -50, 50, 5));
        for (auto channel : {QString("h"), QString("s"), QString("v")})
        {
            auto range = new QWidget;
            auto row = new QHBoxLayout(range);
            row->setContentsMargins(0, 0, 0, 0);
            const int high = channel == "h" ? 179 : 255;
            row->addWidget(number(channel + "Min", 0, high, 0));
            row->addWidget(new QLabel("–"));
            row->addWidget(number(channel + "Max", 0, high, high));
            sf->addRow(channel.toUpper() + " range", range);
        }
        maskNumbers["hMin"]->setToolTip(
            "OpenCV hue: 0–179. Min > Max wraps through red (179 → 0).");
        sf->addRow("Blur", number("blur", 1, 31, 1));
        maskNumbers["blur"]->setSingleStep(2);
        morphology = new QComboBox;
        morphology->setObjectName("visionMorphology");
        morphology->addItems({"None", "Open", "Close", "Open + Close"});
        sf->addRow("Clean mask", morphology);
        connect(morphology, &QComboBox::currentIndexChanged, q,
                [this]
                {
                    maskFields();
                    changed();
                });
        sf->addRow("Kernel", number("kernel", 1, 31, 3));
        maskNumbers["kernel"]->setSingleStep(2);
        sf->addRow("Iterations", number("iterations", 1, 5, 1));
        sf->addRow("Min area (px²)", minArea);
        sf->addRow("Max area (px²)", maxArea);
        sf->addRow(invert);
        details->addTab(shapes, "Blob");
        auto circlesPage = new QWidget;
        auto circleForm = new QFormLayout(circlesPage);
        circleForm->addRow("Min radius (px)", number("circleMinRadius", 1, 4096, 3));
        circleForm->addRow("Max radius (px)", number("circleMaxRadius", 0, 4096, 0));
        maskNumbers["circleMaxRadius"]->setSpecialValueText("Auto");
        circleForm->addRow("Spacing (px)", number("circleDistance", 1, 4096, 20));
        circleForm->addRow("Edge threshold", number("circleEdges", 1, 1000, 100));
        circleForm->addRow("Votes", number("circleVotes", 1, 1000, 30));
        details->addTab(circlesPage, "Circle");
        maskFields();
        auto templatePage = new QWidget;
        auto tl = new QVBoxLayout(templatePage);
        auto actions = new QHBoxLayout;
        auto import = tool("+", "Import template image", q);
        auto crop = tool("▣", "Drag a template region on the selected preview", q);
        auto remove = tool("−", "Remove selected template", q);
        actions->addWidget(import);
        actions->addWidget(crop);
        actions->addStretch();
        actions->addWidget(remove);
        tl->addLayout(actions);
        patterns = new QListWidget;
        tl->addWidget(patterns);
        details->addTab(templatePage, "Templates");
        connect(import, &QToolButton::clicked, q,
                [this]
                {
                    if (!selected)
                        return;
                    const auto path = QFileDialog::getOpenFileName(
                        q, "Template image", {}, "Images (*.png *.jpg *.jpeg *.bmp *.webp)");
                    if (!path.isEmpty())
                        addPattern(path, QFileInfo(path).completeBaseName());
                });
        connect(crop, &QToolButton::clicked, q,
                [this]
                {
                    if (selected && !selected->last.image.isNull())
                    {
                        selected->preview->placeLine = false;
                        selected->preview->crop = true;
                        selected->preview->viewMode = 1;
                        selected->preview->setFocus();
                        selected->preview->setCursor(Qt::CrossCursor);
                        QToolTip::showText(QCursor::pos(), "Drag a region to create a template", selected->preview);
                    }
                });
        connect(remove, &QToolButton::clicked, q,
                [this]
                {
                    if (patterns->currentRow() >= 0)
                    {
                        delete patterns->takeItem(patterns->currentRow());
                        changed();
                    }
                });
        connect(patterns, &QListWidget::itemChanged, q, [this] { changed(); });
        auto yp = new QWidget;
        auto yf = new QFormLayout(yp);
        model = edit();
        auto mr = new QWidget;
        auto mh = new QHBoxLayout(mr);
        mh->setContentsMargins(0, 0, 0, 0);
        mh->addWidget(model);
        auto browse = tool("…", "Choose ONNX model", q);
        mh->addWidget(browse);
        connect(browse, &QToolButton::clicked, q,
                [this]
                {
                    const auto path =
                        QFileDialog::getOpenFileName(q, "YOLO model", {}, "ONNX (*.onnx)");
                    if (!path.isEmpty())
                    {
                        model->setText(path);
                        yolo->setChecked(true);
                        changed();
                    }
                });
        labels = edit();
        classes = edit();
        labels->setPlaceholderText("person, bottle, …");
        classes->setPlaceholderText("All, or 0, 2, 5");
        labels->setToolTip("Labels follow class ID order. Leave an empty entry to keep that ID unnamed.");
        classes->setToolTip("Enter All or comma-separated class IDs starting at 0.");
        inputSize = integer(32, 1280);
        inputSize->setSingleStep(32);
        yf->addRow("Model", mr);
        yf->addRow("Input size", inputSize);
        yf->addRow("Labels", labels);
        yf->addRow("Classes", classes);
        details->addTab(yp, "YOLO");
        {
        auto externalPage=new QWidget;auto ef=new QFormLayout(externalPage);
        externalMode=new QComboBox;externalMode->setObjectName("visionExternalMode");externalMode->addItem("Process app images","app");externalMode->addItem("Send own detections","own");
        externalMode->setToolTip("App images: Delta X sends the selected camera's processed image. Own detections: begin a frame before triggering your camera, then return its prepared image and pixel detections within 1 second. Both use the same calibration and tracker.");
        ef->addRow("Mode",externalMode);connect(externalMode,&QComboBox::currentIndexChanged,q,[this]{changed();});
        externalProgram=new QLineEdit;externalProgram->setObjectName("visionExternalProgram");externalProgram->setPlaceholderText("python3 or executable path");
        auto programRow=new QHBoxLayout;programRow->addWidget(externalProgram);auto exe=new QPushButton("…");exe->setToolTip("Choose Python or your C++ / C# detector executable");programRow->addWidget(exe);ef->addRow("Executable",programRow);
        connect(exe,&QPushButton::clicked,q,[this]{auto path=QFileDialog::getOpenFileName(q,"Detector executable");if(!path.isEmpty())externalProgram->setText(path);});
        externalArguments=new QLineEdit;externalArguments->setObjectName("visionExternalArguments");externalArguments->setPlaceholderText("Script path and optional arguments");
        externalArguments->setToolTip("Arguments are passed directly without a shell. Quote paths containing spaces. Host, port, key and camera are supplied in DELTAX_SOCKET_HOST, DELTAX_SOCKET_PORT, DELTAX_SOCKET_KEY and DELTAX_CAMERA. For remote detectors, leave these fields empty and run on the other computer.");
        auto argumentsRow=new QHBoxLayout;argumentsRow->addWidget(externalArguments);auto script=new QPushButton("…");script->setToolTip("Choose a Python detector script");argumentsRow->addWidget(script);ef->addRow("Arguments",argumentsRow);
        connect(script,&QPushButton::clicked,q,[this]{auto path=QFileDialog::getOpenFileName(q,"Detector script",{},"Python (*.py)");if(!path.isEmpty()){if(externalProgram->text().isEmpty())externalProgram->setText("python3");externalArguments->setText('"'+path+'"');}});
        for(auto edit:{externalProgram,externalArguments})connect(edit,&QLineEdit::editingFinished,q,[this]{changed();});
        externalState=new QLabel("Stopped");externalState->setObjectName("visionExternalStatus");externalState->setWordWrap(true);ef->addRow("Status",externalState);
        auto actions=new QHBoxLayout;auto run=new QPushButton("Run");run->setObjectName("visionExternalRun");run->setToolTip("Start the configured local detector. Enable Read / Write or Full control in Socket first. Local processes never auto-start when a project is opened.");
        auto stop=new QPushButton("Stop");stop->setObjectName("visionExternalStop");stop->setToolTip("Stop the local detector and camera; tracking and claims become unavailable.");
        auto connection=new QPushButton("Connection");connection->setObjectName("visionExternalTestConnection");connection->setToolTip("Check that an authenticated detector is bound to this camera.");
        auto test=new QPushButton("Test");test->setObjectName("visionExternalTest");test->setToolTip("Process one reviewed frame. Shows detections and mapped coordinates without permitting robot claims. Resume the camera for production.");
        for(auto b:{run,stop,connection,test})actions->addWidget(b);ef->addRow(actions);
        connect(run,&QPushButton::clicked,q,[this]{
            if(!selected)return;apply();auto s=selected->session;
            if(!s->config().external.value("enabled").toBool()){externalState->setText("Enable External first");return;}
            if(socketAccess["mode"].toString()=="read" || socketAccess["token"].toString().isEmpty()){externalState->setText("Enable Read / Write in Socket");return;}
            if(!s->running())startCamera(selected);
            auto env=QProcessEnvironment::systemEnvironment();env.insert("DELTAX_CAMERA",s->config().id);env.insert("DELTAX_SOCKET_HOST",socketAccess["host"].toString());env.insert("DELTAX_SOCKET_PORT",QString::number(socketAccess["port"].toInt()));env.insert("DELTAX_SOCKET_KEY",socketAccess["token"].toString());
            QString reason;if(!s->externalDetector()->runLocal(externalProgram->text().trimmed(),QProcess::splitCommand(externalArguments->text()),env,&reason))externalState->setText(reason);
        });
        connect(stop,&QPushButton::clicked,q,[this]{if(selected)selected->session->stop();});
        connect(connection,&QPushButton::clicked,q,[this]{if(selected){auto state=selected->session->externalDetector()->status();externalState->setText(state["connected"].toBool()?"Connected":"No detector bound · open Guide");externalState->setToolTip(state["error"].toString()+"\n"+state["log"].toString());}});
        connect(test,&QPushButton::clicked,q,[this]{if(!selected)return;apply();auto s=selected->session;if(!s->config().external.value("enabled").toBool()){externalState->setText("Enable External first");return;}if(!s->running())startCamera(selected);s->setPaused(true);s->step();externalState->setText("Review · waiting for test result");});
        auto links=new QHBoxLayout;auto copy=new QPushButton("Copy setup");copy->setToolTip("Copy camera ID, mode and socket address. Copy the access key separately in Socket.");auto guide=new QPushButton("Guide");auto log=new QPushButton("Log");links->addWidget(copy);links->addWidget(log);links->addWidget(guide);ef->addRow(links);
        connect(copy,&QPushButton::clicked,q,[this]{if(!selected)return;apply();QJsonObject setup{{"camera",selected->session->config().id},{"mode",externalMode->currentData().toString()},{"host",socketAccess["host"]},{"port",socketAccess["port"]}};QApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(setup).toJson()));});
        connect(log,&QPushButton::clicked,q,[this]{if(!selected)return;auto dialog=new QDialog(q);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle("Detector log");dialog->resize(650,400);auto l=new QVBoxLayout(dialog);auto text=new QTextBrowser(dialog);text->setPlainText(selected->session->externalDetector()->status()["log"].toString());l->addWidget(text);dialog->show();});
        connect(guide,&QPushButton::clicked,q,[this]{auto dialog=new QDialog(q);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle("External detector guide");dialog->resize(800,650);auto l=new QVBoxLayout(dialog);auto text=new QTextBrowser(dialog);text->setSearchPaths({":/docs"});QFile file(":/docs/external-detector.md");if(file.open(QIODevice::ReadOnly))text->setMarkdown(QString::fromUtf8(file.readAll()));l->addWidget(text);dialog->show();});
        details->addTab(externalPage,"External");
        }

        const QList<QCheckBox*> options{blob, circle, matching, yolo, external};
        auto updateDetectorOptions = [this, details, common, options] {
            const bool custom = external->isChecked();
            for (auto* box : {blob, circle, matching, yolo, qr, orientation})
                box->setEnabled(!custom);
            common->setRowVisible(confidence, custom || matching->isChecked() || yolo->isChecked());
            const bool blobAngle = !custom && blob->isChecked() && orientation->isChecked();
            common->setRowVisible(angleDirection, blobAngle);
            common->setRowVisible(pickPoint, blobAngle);
            bool any = false;
            for (int i = 0; i < options.size(); ++i) {
                const bool visible = options[i]->isChecked() && (options[i] == external || !custom);
                details->setTabVisible(i, visible);
                any |= visible;
            }
            details->setVisible(any);
        };
        for (int i = 0; i < options.size(); ++i) {
            connect(options[i], &QCheckBox::toggled, q, updateDetectorOptions);
            connect(options[i], &QCheckBox::clicked, details, [details, i](bool active) {
                if (active) details->setCurrentIndex(i);
            });
        }
        connect(orientation, &QCheckBox::toggled, q, updateDetectorOptions);
        updateDetectorOptions();
        tabs->addTab(detect, "Detect");
        auto objects = new QWidget;
        auto ol = new QVBoxLayout(objects);
        filter = new QLineEdit;
        filter->setPlaceholderText("Filter label / algorithm / ID");
        ol->addWidget(filter);
        showMissing = new QCheckBox("Show lost tracks");
        ol->addWidget(showMissing);
        table = new QTableWidget(0, 6);
        table->setObjectName("visionObjects");
        table->setHorizontalHeaderLabels(
            {"ID", "Object", "Score", "State", "Pick px", "Pick mm"});
        table->horizontalHeaderItem(4)->setToolTip("Pickup point in the processed image");
        table->horizontalHeaderItem(5)->setToolTip("Calibrated pickup point in millimetres");
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->verticalHeader()->hide();
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        ol->addWidget(table);
        auto exportCsv = new QPushButton("Export table…", objects);
        exportCsv->setObjectName("visionExportCsv");
        ol->addWidget(exportCsv);
        connect(exportCsv, &QPushButton::clicked, q, [this] { exportTable(); });
        tabs->addTab(objects, "Objects");
        connect(filter, &QLineEdit::textChanged, q, [this] { updateTable(); });
        connect(showMissing, &QCheckBox::toggled, q, [this] { updateTable(); });
        connect(table, &QTableWidget::itemSelectionChanged, q,
                [this]
                {
                    if (!selected)
                        return;
                    const int row = table->currentRow();
                    selected->preview->selectedId =
                        row >= 0 ? table->item(row, 0)->data(Qt::UserRole).toULongLong() : 0;
                    selected->preview->update();
                });
        auto track = new QWidget;
        auto trackLayout = new QVBoxLayout(track);
        auto trackPages = new QTabWidget(track);
        trackPages->setObjectName("visionTrackingPages");
        trackLayout->addWidget(trackPages);
        auto motion = new QWidget;
        auto tf = new QFormLayout(motion);
        trackPages->addTab(motion, "Motion");
        tracking = check("Track objects");
        tracking->setObjectName("visionTrackingEnabled");
        predictMotion = check("Predict motion");
        confirmFrames = integer(1, 30);
        confirmFrames->setObjectName("visionConfirmFrames");
        distance = decimal(1, 1000, 0);
        misses = integer(0, 60);
        auto clear = new QPushButton("Reset tracks / counts", track);
        clear->setObjectName("visionResetCounts");
        clear->setToolTip("Start a new counting run and clear object identities.");
        tf->addRow(tracking);
        tf->addRow(predictMotion);
        tf->addRow("Confirm (frames)", confirmFrames);
        tf->addRow("Match radius (px)", distance);
        tf->addRow("Keep lost (frames)", misses);
        trackLayout->addWidget(clear);
        tabs->addTab(track, "Tracking");
        connect(clear, &QPushButton::clicked, q,
                [this]
                {
                    if (selected)
                    {
                        apply();
                        selected->session->resetCounts();
                        selected->last.forwardCount = selected->last.reverseCount = 0;
                        selected->last.crossings = {};
                        selected->last.countEpoch.clear();
                        selected->last.countingState = "Off";
                        selected->last.verdict = "Off";
                        selected->last.inspectionCount = 0;
                        selected->state = selected->session->running() ? "Opening…" : "Stopped";
                        selected->last.tracks.clear();
                        selected->last.detections.clear();
                        selected->preview->frame = selected->last;
                        selected->preview->selectedId = 0;
                        selected->preview->update();
                        publish(selected, true);
                        updateTable();
                        updateStatus(selected);
                    }
                });
        auto counter = new QWidget(track);
        auto cf = new QFormLayout(counter);
        countEnabled = check("Count crossings");
        countEnabled->setObjectName("visionCountEnabled");
        countEnabled->setToolTip(
            "Counts each confirmed track once. Reset or Start begins a new run.");
        countAxis = new QComboBox;
        countAxis->addItems({"Vertical", "Horizontal"});
        countAxis->setObjectName("visionCountAxis");
        countDirection = new QComboBox;
        countDirection->addItems({"Both", "Forward", "Reverse"});
        countDirection->setToolTip("Forward: left to right / top to bottom. Reverse: opposite.");
        countAlgorithm = new QComboBox;
        countAlgorithm->addItems({"Blob", "Circle", "Template", "YOLO", "QR", "External"});
        countAlgorithm->setToolTip(
            "Count one detector to avoid duplicate detections of the same item.");
        countPosition = decimal(5, 95, 1);
        countPosition->setSuffix(" %");
        countPosition->setObjectName("visionCountPosition");
        countBand = integer(1, 100);
        countBand->setToolTip("Center must move beyond this distance on each side of the line.");
        countLabel = edit();
        countLabel->setPlaceholderText("Any label");
        auto place = new QPushButton("Place line on image", counter);
        place->setObjectName("visionPlaceCountLine");
        place->setToolTip("Click a position on the selected camera image. Esc cancels.");
        connect(place, &QPushButton::clicked, q,
                [this]
                {
                    if (!selected || selected->last.image.isNull())
                        return;
                    countEnabled->setChecked(true);
                    apply();
                    selected->preview->crop = false;
                    selected->preview->placeLine = true;
                    selected->preview->setCursor(Qt::CrossCursor);
                    selected->preview->setFocus();
                });
        for (auto combo : {countAxis, countDirection, countAlgorithm})
            connect(combo, &QComboBox::currentIndexChanged, q, [this] { changed(); });
        cf->addRow(countEnabled);
        cf->addRow("Detector", countAlgorithm);
        cf->addRow("Label", countLabel);
        cf->addRow("Line", countAxis);
        cf->addRow("Position", countPosition);
        cf->addRow(place);
        cf->addRow("Direction", countDirection);
        cf->addRow("Dead band (px)", countBand);
        countStatus = new QLabel("Off");
        countStatus->setObjectName("visionCountStatus");
        countStatus->setWordWrap(true);
        countStatus->setToolTip(
            "Runtime: CountReady, Crossed, Forward, Reverse. Copy the camera prefix in Inspect.");
        cf->addRow(countStatus);
        auto exportCounts = new QPushButton("Export counts…", counter);
        cf->addRow(exportCounts);
        connect(exportCounts, &QPushButton::clicked, q,
                [this]
                {
                    if (!selected)
                        return;
                    auto snapshot = resultJson(selected->last);
                    snapshot["cameraId"] = selected->session->config().id;
                    snapshot["cameraName"] = selected->session->config().name;
                    snapshot["state"] = selected->state;
                    snapshot["configuration"] = selected->session->config().counting;
                    const auto bytes = QJsonDocument(snapshot).toJson();
                    const auto path = QFileDialog::getSaveFileName(q, "Export counts",
                                                                   "counts.json", "JSON (*.json)");
                    if (path.isEmpty())
                        return;
                    QSaveFile file(path);
                    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
                        !file.commit())
                        QMessageBox::warning(q, "Export counts", "Could not save counts.");
                });
        trackPages->addTab(counter, "Counting");
        auto* beltPage = new QWidget;
        auto* beltForm = new QFormLayout(beltPage);
        beltMarkers = check("Track belt markers");
        beltMarkers->setObjectName("visionBeltMarkers");
        beltMarkers->setToolTip("Measure a named USB webcam's BELT-* QR markers in conveyor millimetres.");
        beltTracking = integer(0, 31);
        beltTracking->setObjectName("visionBeltTracking");
        beltTracking->setToolTip("Match the camera's coordinate target, for example conveyor0 for ID 0.");
        beltLaneY = decimal(-10000, 10000, 1);
        beltLaneWidth = decimal(1, 10000, 1);
        beltLaneWidth->setToolTip("Cover the whole label and its margins. Objects overlapping this strip are excluded.");
        beltStatus = new QLabel("Off", beltPage);
        beltStatus->setObjectName("visionBeltStatus");
        beltStatus->setWordWrap(true);
        zeroBelt = new QPushButton("Zero display", beltPage);
        zeroBelt->setToolTip("Zero the display while preserving the pickup position reference.");
        auto* saveMarkers = new QPushButton("Save markers…", beltPage);
        connect(saveMarkers, &QPushButton::clicked, q, [this] { saveBeltMarkers(); });
        connect(zeroBelt, &QPushButton::clicked, q, [this] {
            if (!selected) return;
            bridge->zeroWebcamDisplay(selected->session->config().id);
            publish(selected, true);
            updateBeltStatus();
        });
        beltForm->addRow(beltMarkers);
        beltForm->addRow("Tracking ID", beltTracking);
        beltForm->addRow("Lane Y (mm)", beltLaneY);
        beltForm->addRow("Width (mm)", beltLaneWidth);
        beltForm->addRow(beltStatus);
        auto* beltActions = new QHBoxLayout;
        beltActions->addWidget(zeroBelt);
        beltActions->addWidget(saveMarkers);
        beltForm->addRow(beltActions);
        trackPages->addTab(beltPage, "Belt");
        auto inspect = new QWidget;
        auto inf = new QFormLayout(inspect);
        inspectionEnabled = check("Check object count");
        inspectionEnabled->setObjectName("visionInspectionEnabled");
        inspectionAlgorithm = new QComboBox;
        inspectionAlgorithm->setObjectName("visionInspectionAlgorithm");
        inspectionAlgorithm->addItems({"All detectors", "Blob", "Circle", "Template", "YOLO", "QR", "External"});
        inspectionAlgorithm->setToolTip(
            "Select one detector to avoid counting the same item from overlapping algorithms.");
        connect(inspectionAlgorithm, &QComboBox::currentIndexChanged, q, [this] { changed(); });
        inspectionLabel = edit();
        inspectionLabel->setPlaceholderText("Any label");
        inspectionLabel->setObjectName("visionInspectionLabel");
        minimumCount = integer(0, 300);
        maximumCount = integer(0, 300);
        minimumCount->setObjectName("visionMinimumCount");
        maximumCount->setObjectName("visionMaximumCount");
        connect(minimumCount, &QSpinBox::valueChanged, q,
                [this](int value)
                {
                    if (!loading && maximumCount->value() < value)
                        maximumCount->setValue(value);
                });
        connect(maximumCount, &QSpinBox::valueChanged, q,
                [this](int value)
                {
                    if (!loading && minimumCount->value() > value)
                        minimumCount->setValue(value);
                });
        requireWorld = check("Require mm coordinates");
        requireWorld->setObjectName("visionRequireWorld");
        inf->addRow(inspectionEnabled);
        inf->addRow("Detector", inspectionAlgorithm);
        inf->addRow("Label", inspectionLabel);
        inf->addRow("At least", minimumCount);
        inf->addRow("At most", maximumCount);
        inf->addRow(requireWorld);
        inspectionStatus = new QLabel("Off");
        inspectionStatus->setObjectName("visionInspectionStatus");
        inf->addRow(inspectionStatus);
        outputHint = new QLabel;
        outputHint->setWordWrap(true);
        outputHint->setTextInteractionFlags(Qt::TextSelectableByMouse);
        inf->addRow(outputHint);
        auto copyOutput = new QPushButton("Copy prefix", inspect);
        copyOutput->setObjectName("visionCopyVariablePrefix");
        copyOutput->setToolTip("Copy this camera's G-Script variable prefix. Append .Ready, .Pass, "
                               ".Count or .Objects to read results.");
        inf->addRow(copyOutput);
        connect(copyOutput, &QPushButton::clicked, q,
                [this]
                {
                    if (selected)
                        QApplication::clipboard()->setText(
                            MultiVision::variablePrefix(selected->session->config().id));
                });
        auto copyScript = new QPushButton("Copy G-Script", inspect);
        copyScript->setObjectName("visionCopyGScript");
        copyScript->setToolTip("Copy a camera-specific read loop for Program. No robot motion.");
        inf->addRow(copyScript);
        connect(copyScript, &QPushButton::clicked, q,
                [this]
                {
                    if (selected)
                        QApplication::clipboard()->setText(
                            VisionScriptBridge::readTemplate(selected->session->config().id));
                });
        tabs->addTab(inspect, "Inspect");
        error = new QLabel;
        error->setWordWrap(true);
        error->setProperty("statusRole", "warning");
        side->addWidget(error);
        inspector->setEnabled(false);
        splitter->setSizes({800, 350});
        splitter->setStretchFactor(0, 1);
        splitter->setStretchFactor(1, 0);
        saveTimer = new QTimer(q);
        saveTimer->setSingleShot(true);
        saveTimer->setInterval(300);
        connect(saveTimer, &QTimer::timeout, q, [this] { save(); });
        editTimer = new QTimer(q);
        editTimer->setSingleShot(true);
        editTimer->setInterval(180);
        connect(editTimer, &QTimer::timeout, q, [this] { apply(); });
        tableTimer = new QTimer(q);
        tableTimer->setInterval(200);
        connect(tableTimer, &QTimer::timeout, q, [this] {
            updateTable();
            for (auto e : cameras) {
                const auto status=bridge->cameraStatus(e->session->config().id);
                const bool beltReady = bridge->webcamBeltStatus(e->session->config().id).value("Ready").toBool();
                if (e->publishedReady != status.value("Ready").toBool() || e->publishedQueue!=status.value("QueueCount").toInt() || e->publishedQueueFault!=status.value("QueueFault").toString() || e->publishedBeltReady != beltReady) {
                    publish(e,true);updateStatus(e);
                }
            }
            updateBeltStatus();
        });
        tableTimer->start();
    }
    void maskFields()
    {
        const auto mode = maskMode->currentText();
        maskForm->setRowVisible(1, mode == "Manual");
        maskForm->setRowVisible(2, mode == "Adaptive");
        maskForm->setRowVisible(3, mode == "Adaptive");
        for (int row = 4; row <= 6; ++row)
            maskForm->setRowVisible(row, mode == "HSV");
        if (morphology)
        {
            maskForm->setRowVisible(9, morphology->currentText() != "None");
            maskForm->setRowVisible(10, morphology->currentText() != "None");
        }
    }
    void syncSetup()
    {
        QVector<MultiVision::Config> configs;
        for (auto e : cameras)
            configs.append(e->session->config());
        const auto active = selected ? selected->session->config().id : QString();
        setup->setCameras(configs, active);
        const QSignalBlocker block(cameraChoice);
        if (cameraChoice->count() != configs.size()) {
            cameraChoice->clear();
            for (const auto& config : configs)
                cameraChoice->addItem(config.name, config.id);
        } else {
            for (int i = 0; i < configs.size(); ++i) {
                cameraChoice->setItemText(i, configs[i].name);
                cameraChoice->setItemData(i, configs[i].id);
            }
        }
        cameraChoice->setCurrentIndex(cameraChoice->findData(active));
        focusButton->setEnabled(selected);
    }
    void changed()
    {
        if (!loading && selected)
        {
            inspectorDirty = true;
            editTimer->start();
        }
    }
    void apply()
    {
        editTimer->stop();
        if (!selected || loading || !inspectorDirty)
            return;
        inspectorDirty = false;
        auto c = selected->session->config();
        c.loopVideo = loopVideo->isChecked();
        c.segmentation["mode"] = maskMode->currentText();
        c.segmentation["morphology"] = morphology->currentText();
        for (auto it = maskNumbers.begin(); it != maskNumbers.end(); ++it)
            c.segmentation[it.key()] = it.value()->value();
        c.inspection = {{"enabled", inspectionEnabled->isChecked()},
                        {"algorithm", inspectionAlgorithm->currentIndex() == 0
                                          ? QString()
                                          : inspectionAlgorithm->currentText()},
                        {"label", inspectionLabel->text().trimmed()},
                        {"minCount", minimumCount->value()},
                        {"maxCount", qMax(minimumCount->value(), maximumCount->value())},
                        {"requireWorld", requireWorld->isChecked()}};
        c.external["enabled"]=external->isChecked();c.external["mode"]=externalMode->currentData().toString();c.external["program"]=externalProgram->text().trimmed();c.external["arguments"]=externalArguments->text();c.external["timeoutMs"]=1000;
        if(c.external["enabled"].toBool() && c.external["mode"]=="own") {if(c.source!="External")c.external["appSource"]=c.source;c.source="External";}
        else if(c.source=="External")c.source=c.external["appSource"].toString("Current camera");
        c.blobs = blob->isChecked();
        c.circles = circle->isChecked();
        c.templates = matching->isChecked();
        c.yolo = yolo->isChecked();
        c.qr = qr->isChecked();
        c.orientation = orientation->isChecked();
        c.segmentation["angleDirection"]=angleDirection->currentText();
        c.segmentation["pickPoint"]=pickPoint->currentText();
        c.confidence = confidence->value();
        c.threshold = threshold->value();
        c.minArea = minArea->value();
        c.maxArea = qMax(c.minArea, maxArea->value());
        c.invert = invert->isChecked();
        c.modelPath = model->text();
        c.inputSize = (inputSize->value() / 32) * 32;
        if (inputSize->value() != c.inputSize) {
            const QSignalBlocker block(inputSize);
            inputSize->setValue(c.inputSize);
        }
        c.labels = labels->text().trimmed().isEmpty() ? QStringList{} : labels->text().split(',');
        for (auto& label : c.labels)
            label = label.trimmed();
        c.setClassFilterText(classes->text());
        c.patterns.clear();
        for (int i = 0; i < patterns->count(); ++i)
        {
            auto item = patterns->item(i);
            c.patterns.append({item->text(), item->data(Qt::UserRole).toString(),
                               item->checkState() == Qt::Checked});
        }
        c.tracking = tracking->isChecked();
        c.beltMarkers = beltMarkers->isChecked();
        c.beltTracking = beltTracking->value();
        c.beltLaneY = beltLaneY->value();
        c.beltLaneWidth = beltLaneWidth->value();
        c.predictMotion = predictMotion->isChecked();
        c.confirmFrames = confirmFrames->value();
        c.counting = {{"enabled", countEnabled->isChecked()},
                      {"axis", countAxis->currentText()},
                      {"position", countPosition->value() / 100.},
                      {"band", countBand->value()},
                      {"direction", countDirection->currentText()},
                      {"algorithm", countAlgorithm->currentText()},
                      {"label", countLabel->text().trimmed()}};
        c.matchDistance = distance->value();
        c.maxMisses = misses->value();
        if (c.toJson() != selected->session->config().toJson())
        {
            const auto old = selected->session->config();
            const bool sourceChanged = old.source != c.source || old.address != c.address ||
                                       (old.cameraDeviceId.isEmpty() && c.cameraDeviceId.isEmpty() && old.cameraIndex != c.cameraIndex) || old.cameraDeviceId != c.cameraDeviceId;
            selected->session->setConfig(c);
            if (sourceChanged)
                selected->last = {};
            selected->last.detections.clear();
            selected->last.tracks.clear();
            selected->last.errors.clear();
            selected->last.revision = selected->session->revision();
            selected->last.crossings = {};
            selected->last.countEpoch.clear();
            selected->last.forwardCount = selected->last.reverseCount = 0;
            selected->last.countingState = "Off";
            selected->preview->counting = c.counting;
            selected->preview->frame = selected->last;
            selected->preview->selectedId = 0;
            selected->preview->update();
            selected->state = selected->session->running()
                                  ? (selected->session->paused() ? "Review" : "Opening…")
                                  : "Stopped";
            publish(selected, true);
            saveTimer->start();
            updateStatus(selected);
        }
    }
    void select(Entry* entry, bool force = false)
    {
        if (selected == entry && !force)
            return;
        if (!force)
            apply();
        selected = entry;
        loading = true;
        const auto c = entry->session->config();
        loopVideo->setChecked(c.loopVideo);
        loopVideo->setVisible(c.source == "Image / video");
        previewMode->setCurrentIndex(entry->preview->viewMode);
        maskMode->setCurrentText(c.segmentation.value("mode").toString("Manual"));
        morphology->setCurrentText(c.segmentation.value("morphology").toString("None"));
        QJsonObject defaults{{"block", 21},
                             {"offset", 5},
                             {"hMin", 0},
                             {"hMax", 179},
                             {"sMin", 0},
                             {"sMax", 255},
                             {"vMin", 0},
                             {"vMax", 255},
                             {"blur", 1},
                             {"kernel", 3},
                             {"iterations", 1},
                             {"circleMinRadius", 3},
                             {"circleMaxRadius", 0},
                             {"circleDistance", 20},
                             {"circleEdges", 100},
                             {"circleVotes", 30}};
        for (auto it = maskNumbers.begin(); it != maskNumbers.end(); ++it)
            it.value()->setValue(
                c.segmentation.value(it.key()).toInt(defaults.value(it.key()).toInt()));
        inspectionEnabled->setChecked(c.inspection.value("enabled").toBool());
        inspectionAlgorithm->setCurrentIndex(
            qMax(0, inspectionAlgorithm->findText(c.inspection.value("algorithm").toString())));
        inspectionLabel->setText(c.inspection.value("label").toString());
        minimumCount->setValue(c.inspection.value("minCount").toInt(1));
        maximumCount->setValue(c.inspection.value("maxCount").toInt(1));
        requireWorld->setChecked(c.inspection.value("requireWorld").toBool());
        outputHint->setText("Ready · Count · MatchedCount · Pass · Objects");
        outputHint->setToolTip("Runtime: " + MultiVision::variablePrefix(c.id));
        maskFields();
        external->setChecked(c.external["enabled"].toBool());externalMode->setCurrentIndex(c.external["mode"].toString()=="own"?1:0);externalProgram->setText(c.external["program"].toString());externalArguments->setText(c.external["arguments"].toString());
        const auto ext=entry->session->externalDetector()->status();externalState->setText(ext["connected"].toBool()?"Connected":"Not connected");externalState->setToolTip(ext["error"].toString());
        blob->setChecked(c.blobs);
        circle->setChecked(c.circles);
        matching->setChecked(c.templates);
        yolo->setChecked(c.yolo);
        qr->setChecked(c.qr);
        orientation->setChecked(c.orientation);
        angleDirection->setCurrentText(c.segmentation.value("angleDirection").toString("Axis"));
        pickPoint->setCurrentText(c.segmentation.value("pickPoint").toString("Centre"));
        confidence->setValue(c.confidence);
        threshold->setValue(c.threshold);
        minArea->setValue(c.minArea);
        maxArea->setValue(c.maxArea);
        invert->setChecked(c.invert);
        model->setText(c.modelPath);
        inputSize->setValue(c.inputSize);
        labels->setText(c.labels.join(", "));
        classes->setText(c.classFilterText());
        patterns->clear();
        for (const auto& p : c.patterns)
            appendPattern(p);
        tracking->setChecked(c.tracking);
        beltMarkers->setChecked(c.beltMarkers);
        beltTracking->setValue(c.beltTracking);
        beltLaneY->setValue(c.beltLaneY);
        beltLaneWidth->setValue(c.beltLaneWidth);
        predictMotion->setChecked(c.predictMotion);
        confirmFrames->setValue(c.confirmFrames);
        countEnabled->setChecked(c.counting.value("enabled").toBool());
        countAxis->setCurrentText(c.counting.value("axis").toString("Vertical"));
        countPosition->setValue(c.counting.value("position").toDouble(.5) * 100.);
        countBand->setValue(c.counting.value("band").toInt(3));
        countDirection->setCurrentText(c.counting.value("direction").toString("Both"));
        countAlgorithm->setCurrentText(c.counting.value("algorithm").toString("Blob"));
        countLabel->setText(c.counting.value("label").toString());
        distance->setValue(c.matchDistance);
        misses->setValue(c.maxMisses);
        loading = false;
        inspector->setEnabled(true);
        inspectorDirty = false;
        for (auto e : cameras)
        {
            e->preview->selected = e == entry;
            e->preview->crop = false;
            e->preview->placeLine = false;
            e->preview->setCursor(Qt::ArrowCursor);
            e->preview->update();
        }
        if (focused)
            arrange();
        updateTable();
        updateStatus(entry);
        syncSetup();
    }
    void appendPattern(const MultiVision::Template& p)
    {
        auto item = new QListWidgetItem(p.name, patterns);
        item->setData(Qt::UserRole, p.path);
        item->setToolTip(p.path);
        item->setFlags(item->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
        item->setCheckState(p.enabled ? Qt::Checked : Qt::Unchecked);
    }
    void addPattern(QString path, QString label)
    {
        loading = true;
        appendPattern({label, path, true});
        matching->setChecked(true);
        loading = false;
        inspectorDirty = true;
        apply();
    }
    void cropped(Entry* entry, const QImage& image)
    {
        select(entry);
        const QString folder =
            QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/vision/templates";
        QDir().mkpath(folder);
        const auto path =
            folder + "/" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".png";
        if (image.save(path))
            addPattern(path, QString("Template %1").arg(patterns->count() + 1));
        else
            QMessageBox::warning(q, "Template", "Could not save template image.");
    }
    void startCamera(Entry* entry, bool requestPermission = true)
    {
        entry->resumeWebcam = isNamedWebcam(entry);
        if (!webcamMissing(entry)) {
            entry->state = "Opening…";
            entry->session->start(requestPermission);
        }
        updateStatus(entry);
    }
    void stopCamera(Entry* entry)
    {
        entry->resumeWebcam = false;
        entry->session->stop();
    }
    bool stopAvailable(Entry* entry) const
    {
        return entry->session->running() || (webcamMissing(entry) && entry->resumeWebcam);
    }
    void toggleCamera(Entry* entry)
    {
        if (stopAvailable(entry)) stopCamera(entry);
        else startCamera(entry);
    }
    void commitCameraSetup(Entry* entry, const MultiVision::Config& config)
    {
        const auto old = entry->session->config();
        auto comparable = config;
        comparable.startOnStartup = old.startOnStartup;
        if (old.toJson() == comparable.toJson()) {
            entry->session->setStartOnStartup(config.startOnStartup);
        } else {
            const bool resume = entry->resumeWebcam || entry->session->running();
            entry->session->setConfig(config);
            entry->resumeWebcam = resume && isNamedWebcam(entry);
            if (entry->session->running() && webcamMissing(entry))
                entry->session->stop();
            entry->name->setText(config.name);
            entry->name->setToolTip(config.name);
            entry->deviceName->setText(config.name);
            entry->deviceName->setToolTip(config.name);
            entry->last = {};
            entry->last.cameraId = config.id;
            entry->last.revision = entry->session->revision();
            entry->preview->frame = entry->last;
            entry->preview->update();
            publish(entry, true);
        }
        setup->configCommitted(entry->session->config());
        syncSetup();
        updateStatus(entry);
        saveTimer->start();
    }
    void add(MultiVision::Config config)
    {
        if (!QRegularExpression("^[A-Za-z0-9_-]{1,64}$").match(config.id).hasMatch() ||
            std::any_of(cameras.begin(), cameras.end(),
                        [&](Entry* e) { return e->session->config().id == config.id; }))
            config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (config.name.isEmpty())
            config.name = QString("Camera %1").arg(cameras.size() + 1);
        auto e = new Entry;
        e->session = new VisionCameraSession(config, q, current);
        e->tile = new QGroupBox(gridWidget);
        e->tile->setObjectName("visionCameraTile");
        e->tile->setMinimumWidth(240);
        auto layout = new QVBoxLayout(e->tile);
        layout->setContentsMargins(6, 6, 6, 6);
        auto top = new QHBoxLayout;
        e->name = new QPushButton(config.name, e->tile);
        e->name->setFlat(true);
        e->name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        e->name->setToolTip(config.name);
        top->addWidget(e->name);
        layout->addLayout(top);
        e->preview = new Preview(e->tile);
        layout->addWidget(e->preview, 1);
        e->status = new QLabel("Stopped", e->tile);
        e->status->setObjectName("visionCameraStatus");
        e->status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        layout->addWidget(e->status);

        e->device = new QGroupBox(devicePanel);
        e->device->setObjectName("cameraDeviceCard");
        auto* deviceLayout = new QVBoxLayout(e->device);
        deviceLayout->setContentsMargins(8, 8, 8, 8);
        auto* deviceHeading = new QHBoxLayout;
        e->deviceName = new QLabel(config.name, e->device);
        e->deviceName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        e->deviceName->setToolTip(config.name);
        auto* options = tool("…", "Camera options", e->device);
        options->setObjectName("visionCameraOptions");
        deviceHeading->addWidget(e->deviceName, 1);
        deviceHeading->addWidget(options);
        deviceLayout->addLayout(deviceHeading);
        e->deviceStatus = new QLabel("Stopped", e->device);
        e->deviceStatus->setObjectName("cameraDeviceStatus");
        e->deviceStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        e->deviceStatus->setWordWrap(true);
        deviceLayout->addWidget(e->deviceStatus);
        auto* actions = new QHBoxLayout;
        e->run = tool("Start", "Start / stop this camera", e->device);
        e->run->setObjectName("visionCameraRun");
        auto settings = tool("Setup", "Image, lens and coordinate setup", e->device);
        settings->setObjectName("cameraDeviceSetup");
        auto view = tool("View", "Show this camera in Object Detector", e->device);
        view->setObjectName("cameraDeviceView");
        actions->addWidget(e->run);
        actions->addWidget(settings);
        actions->addWidget(view);
        actions->addStretch();
        deviceLayout->addLayout(actions);
        connect(settings, &QToolButton::clicked, q,
                [this, e]
                {
                    select(e);
                    apply();
                    syncSetup();
                    emit q->setupRequested();
                });
        connect(view, &QToolButton::clicked, q, [this, e] {
            select(e);
            setFocused(true);
            emit q->detectorRequested();
        });
        auto* menu = new QMenu(options);
        options->setMenu(menu);
        options->setPopupMode(QToolButton::InstantPopup);
        e->startupAction = menu->addAction("Start on startup");
        e->startupAction->setObjectName("visionCameraStartup");
        e->startupAction->setCheckable(true);
        e->replaceAction = menu->addAction("Replace camera…");
        e->replaceAction->setObjectName("visionCameraReplaceAction");
        auto* remove = menu->addAction("Remove camera");
        remove->setObjectName("visionCameraRemove");
        e->replace = tool("Replace camera", "Choose a different webcam for this camera", e->device);
        e->replace->setObjectName("visionCameraReplace");
        e->replace->hide();
        deviceLayout->addWidget(e->replace, 0, Qt::AlignLeft);
        deviceRows->addWidget(e->device);
        e->preview->pixelPicked = [this, e](QPoint point) {
            const auto& frame = e->preview->frame;
            auto* mime = new QMimeData;
            mime->setText(QString("%1\t%2").arg(point.x()).arg(point.y()));
            QJsonObject source{{"camera", frame.cameraId}, {"cell", project},
                               {"width", frame.image.width()}, {"height", frame.image.height()}};
            mime->setData("application/x-deltax-camera-pixel", QJsonDocument(source).toJson(QJsonDocument::Compact));
            QApplication::clipboard()->setMimeData(mime);
        };
        e->preview->choose = [this, e] { select(e); };
        e->preview->focus = [this, e]
        {
            select(e);
            setFocused(!focused);
        };
        e->preview->counting = config.counting;
        e->preview->linePlaced = [this, e](double position)
        {
            select(e);
            countPosition->setValue(position * 100.);
            apply();
        };
        e->preview->templatePicked = [this, e](QImage image) { cropped(e, image); };
        connect(e->name, &QPushButton::clicked, q, [this, e] { select(e); });
        connect(e->run, &QToolButton::clicked, q,
                [this, e]
                {
                    select(e);
                    apply();
                    toggleCamera(e);
                });
        connect(e->replace, &QToolButton::clicked, q, [this, e] { replaceWebcam(e); });
        connect(e->replaceAction, &QAction::triggered, q, [this, e] { replaceWebcam(e); });
        connect(e->startupAction, &QAction::triggered, q, [this, e](bool enabled) {
            e->session->setStartOnStartup(enabled);
            setup->setStartOnStartup(e->session->config().id, enabled);
            save();
        });
        connect(remove, &QAction::triggered, q, [this, e] { removeCamera(e); });
        connect(e->session->externalDetector(),&ExternalDetector::changed,q,[this,e]{
            if(e!=selected)return;auto status=e->session->externalDetector()->status();
            externalState->setText(!status["error"].toString().isEmpty()?status["error"].toString():status["connected"].toBool()?QString("Connected · %1 results · %2 ms").arg(status["results"].toString()).arg(status["latencyMs"].toInt()):"Not connected");
            externalState->setToolTip(status["log"].toString());
        });
        connect(e->session, &VisionCameraSession::resultReady, q,
                [this, e](const MultiVision::Result& result)
                {
                    QElapsedTimer timer;
                    timer.start();
                    const auto time = timer.msecsSinceReference();
                    if (e->arrived && time > e->arrived)
                    {
                        const double sample = 1000.0 / (time - e->arrived);
                        e->actualFps = e->actualFps ? e->actualFps * .8 + sample * .2 : sample;
                    }
                    e->arrived = time;
                    const bool countChanged = e->last.countEpoch != result.countEpoch ||
                                              e->last.forwardCount != result.forwardCount ||
                                              e->last.reverseCount != result.reverseCount;
                    e->last = result;
                    bridge->configure(e->session->config(), e->session->revision());
                    bridge->update(result);
                    setup->setFrame(result);
                    e->state = result.review ? "Review" : "Live";
                    if (!e->preview->crop)
                        e->preview->frame = result;
                    e->preview->update();
                    updateStatus(e);
                    publish(e, result.review || countChanged);
                });
        connect(e->session, &VisionCameraSession::stateChanged, q,
                [this, e](const QString& state)
                {
                    e->state = state;
                    bridge->configure(e->session->config(), e->session->revision());
                    bridge->state(e->session->config().id, state);
                    if (!e->session->running() || state.startsWith("Waiting") ||
                        state == "Review" || state == "Opening…")
                    {
                        e->arrived = 0;
                        e->actualFps = 0;
                        // Keep a frozen image available for inspection/template capture.
                        // The object snapshot is empty whenever the source is not live.
                        e->last.detections.clear();
                        e->last.tracks.clear();
                        e->last.errors.clear();
                        e->preview->frame = e->last;
                        e->preview->selectedId = 0;
                        e->preview->update();
                        publish(e, true);
                    }
                    updateStatus(e);
                });
        bridge->configure(e->session->config(), e->session->revision());
        bridge->state(e->session->config().id, "Stopped");
        cameras.append(e);
        arrange();
        select(e);
        saveTimer->start();
    }
    QList<QPointer<VisionCameraSession>> retiringSessions;
    void removeCamera(Entry* e)
    {
        editTimer->stop();
        if (selected == e)
            selected = nullptr;
        disconnect(e->session, nullptr, q, nullptr);
        const auto id = e->session->config().id;
        bridge->remove(id);
        // Keep only the worker's owner until cleanup finishes; the editor and
        // published detections disappear immediately, even if a driver stalls.
        auto* session = e->session;
        retiringSessions.append(session);
        connect(session, &VisionCameraSession::shutdownFinished, q, [this, session] {
            retiringSessions.removeAll(session);
            session->deleteLater();
        });
        session->requestShutdown();
        VariableManager::instance().removeVarScoped(project, "vision." + id);
        VariableManager::instance().removeVarScoped(project, MultiVision::variablePrefix(id));
        cameras.removeOne(e);
        delete e->tile;
        delete e->device;
        delete e;
        setFocused(false);
        if (!cameras.isEmpty())
            select(cameras.first());
        else
        {
            inspector->setEnabled(false);
            table->setRowCount(0);
            error->clear();
        }
        syncSetup();
        save();
    }
    void setFocused(bool focus)
    {
        focused = focus && selected;
        const QSignalBlocker block(focusButton);
        focusButton->setChecked(focused);
        focusButton->setText(focused ? "Show grid" : "Focus camera");
        arrange();
    }
    void arrange()
    {
        while (auto item = grid->takeAt(0))
            delete item;
        const int columns = focused || gridScroll->viewport()->width() < 620 ? 1 : 2;
        int i = 0;
        for (auto e : cameras)
        {
            const bool visible = !focused || e == selected;
            e->tile->setVisible(visible);
            if (visible)
            {
                grid->addWidget(e->tile, i / columns, i % columns);
                ++i;
            }
        }
        for (int col = 0; col < 2; ++col)
            grid->setColumnStretch(col, col < columns ? 1 : 0);
    }
    void updateBeltStatus()
    {
        if (!selected) return;
        const auto status = bridge->webcamBeltStatus(selected->session->config().id);
        const bool ready = status.value("Ready").toBool();
        const auto state = status.value("State").toString();
        const auto text = ready ? QString("%1 mm · %2 mm/s").arg(status.value("TravelMm").toDouble(), 0, 'f', 1)
                            .arg(status.value("SpeedMmS").toDouble(), 0, 'f', 1) : state;
        if (beltStatus->text() != text) beltStatus->setText(text);
        zeroBelt->setEnabled(ready);
    }
    void saveBeltMarkers()
    {
        const auto path = QFileDialog::getSaveFileName(q, "Save belt markers", "belt-markers.png", "PNG (*.png)");
        if (path.isEmpty()) return;
        QImage sheet(840, 1120, QImage::Format_RGB32);
        sheet.fill(Qt::white);
        QPainter painter(&sheet);
        painter.setPen(Qt::black);
        auto font = painter.font();
        font.setPixelSize(20);
        painter.setFont(font);
        auto encoder = cv::QRCodeEncoder::create();
        for (int i = 0; i < 12; ++i) {
            const auto code = QString("BELT-%1").arg(i + 1, 2, 10, QChar('0'));
            cv::Mat qr, withBorder;
            encoder->encode(code.toStdString(), qr);
            cv::copyMakeBorder(qr, withBorder, 4, 4, 4, 4, cv::BORDER_CONSTANT, cv::Scalar(255));
            const QImage image(withBorder.data, withBorder.cols, withBorder.rows, withBorder.step, QImage::Format_Grayscale8);
            const QPoint topLeft((i % 3) * 280 + 25, (i / 3) * 280 + 14);
            painter.drawImage(QRect(topLeft, QSize(230, 230)), image);
            painter.drawText(QRect(topLeft + QPoint(0, 231), QSize(230, 25)), Qt::AlignCenter, code);
        }
        painter.end();
        if (!sheet.save(path)) QMessageBox::warning(q, "Save belt markers", "Could not save the marker sheet.");
    }
    void updateStatus(Entry* e)
    {
        e->preview->counting = e->session->config().counting;
        const bool missing = webcamMissing(e);
        const QString action = stopAvailable(e) ? "Stop" : "Start";
        const auto config = e->session->config();
        if (devicePanel) {
            e->run->setText(action);
            e->replace->setVisible(missing);
            e->replaceAction->setVisible(config.source == "USB camera");
            e->startupAction->setVisible(config.hasStartupSource());
            e->startupAction->setChecked(config.startOnStartup);
            const QString accessible = missing && e->resumeWebcam
                ? QStringLiteral("Cancel automatic webcam reconnect") : action + " " + config.name;
            if (e->run->accessibleName() != accessible) {
                e->run->setAccessibleName(accessible);
                e->run->setToolTip(accessible);
            }
            const auto sourceStatus = missing
                ? (e->resumeWebcam ? QStringLiteral("Waiting for webcam") : QStringLiteral("Offline"))
                : e->state == "Opening…" ? QStringLiteral("Connecting…") : e->state;
            if (e->deviceStatus->text() != sourceStatus) {
                e->deviceStatus->setText(sourceStatus);
                UiTheme::setStatusRole(e->deviceStatus, sourceStatus == "Live" ? "success" :
                    missing ? "warning" : "info");
            }
        }
        const bool frozen = e->state != "Live" && e->state != "Review" && !e->preview->frame.image.isNull();
        if (e->preview->frozen != frozen) {
            e->preview->frozen = frozen;
            e->preview->update();
        }
        QString text = e->state;
        if (e->state == "Live")
            text = config.detectorEnabled() ? QString("Live · %1 objects · %2 fps · %3 ms")
                       .arg(e->last.detections.size())
                       .arg(e->actualFps, 0, 'f', 0)
                       .arg(e->last.processingMs, 0, 'f', 1) : QString("Live · Preview only");
        if (e->state == "Review")
            text = QString("Review · %1 objects").arg(e->last.detections.size());
        if (e->last.mediaFrame >= 0)
            text +=
                QString(" · Frame %1 / %2").arg(e->last.mediaFrame + 1).arg(e->last.mediaFrames);
        if (e->last.verdict == "OK" || e->last.verdict == "NG")
            text += " · " + e->last.verdict;
        if (!e->last.errors.isEmpty())
            text = "⚠ " + e->last.errors.first();
        const auto queue=bridge->cameraStatus(e->session->config().id);
        if(queue.value("QueueCount").toInt()>0) text+=QString(" · Queue %1").arg(queue.value("QueueCount").toInt());
        if(!queue.value("QueueFault").toString().isEmpty()) text="⚠ Queue blocked · "+queue.value("QueueFault").toString();
        if (missing)
            text = e->resumeWebcam ? "Offline · Reconnect the same webcam to resume"
                                   : "Offline · Webcam disconnected";
        const auto label = missing ? QStringLiteral("Offline")
            : text == "Opening…" ? QStringLiteral("Connecting…") : text;
        e->status->setText(label.left(90));
        e->status->setToolTip(text);
        setup->setState(config.id, missing ? QStringLiteral("Offline") : e->state, stopAvailable(e));
        if (e == selected)
        {
            updateBeltStatus();
            {
                QSignalBlocker blocked(reviewButton);
                reviewButton->setChecked(e->session->paused());
            }
            reviewButton->setText(e->session->paused() ? "Resume" : "Review");
            reviewButton->setEnabled(e->session->running() && !e->last.image.isNull());
            stepButton->setEnabled(e->session->running() && e->session->paused() &&
                                   e->last.mediaFrames > 0);
            loopVideo->setVisible(e->session->config().source == "Image / video");
            const auto counting = e->session->config().counting;
            QString countState = e->last.countingState;
            if (!counting.value("enabled").toBool())
                countState = "Off";
            else if (e->state != "Live" && e->state != "Review")
                countState = e->state;
            QString countText = QString("%1 · Total %2\nForward %3 · Reverse %4")
                                    .arg(countState)
                                    .arg(e->last.forwardCount + e->last.reverseCount)
                                    .arg(e->last.forwardCount)
                                    .arg(e->last.reverseCount);
            if (countState == "Error")
                countText += "\nEnable tracking and the selected detector; check camera errors.";
            countStatus->setText(countText);
            QString verdict = e->last.verdict;
            if (e->state != "Live" && e->state != "Review")
                verdict = "No result";
            inspectionStatus->setText((e->last.review ? "Review · " : QString()) + verdict +
                                      (verdict == "OK" || verdict == "NG"
                                           ? QString(" · %1 matching").arg(e->last.inspectionCount)
                                           : QString()));
            const QString role = verdict == "OK"                         ? "success"
                                 : verdict == "NG" || verdict == "Error" ? "danger"
                                                                         : "info";
            if (inspectionStatus->property("statusRole").toString() != role)
                UiTheme::setStatusRole(inspectionStatus, role);
            error->setText(
                e->last.errors.isEmpty()
                    ? (e->state == "Live" || e->state == "Stopped" || e->state == "Review"
                           ? QString()
                           : e->state)
                    : e->last.errors.join('\n'));
            error->setVisible(!error->text().isEmpty());
        }
    }
    void updateTable()
    {
        if (!selected)
            return;
        const auto& r = selected->last;
        const auto& objects = tracking->isChecked() ? r.tracks : r.detections;
        const quint64 selection = selected->preview->selectedId;
        QSignalBlocker blocker(table);
        table->setRowCount(0);
        for (const auto& o : objects)
        {
            if (o.missed && !showMissing->isChecked())
                continue;
            const QString searchable = QString("%1 %2 %3").arg(o.uid).arg(o.label, o.algorithm);
            if (!searchable.contains(filter->text(), Qt::CaseInsensitive))
                continue;
            int row = table->rowCount();
            table->insertRow(row);
            auto id = new QTableWidgetItem(o.uid ? QString::number(o.uid) : "—");
            id->setData(Qt::UserRole, QVariant::fromValue(o.uid));
            table->setItem(row, 0, id);
            auto label = new QTableWidgetItem(o.label);
            label->setToolTip(QString("%1 · [%2, %3] · %4 × %5 px")
                                  .arg(o.algorithm)
                                  .arg(o.box.x())
                                  .arg(o.box.y())
                                  .arg(o.box.width())
                                  .arg(o.box.height()));
            label->setToolTip(label->toolTip() +
                QString("\nAngle: %1 · Code: %2")
                    .arg(o.worldAngleValid ? QString::number(o.worldAngle, 'f', 1) + "°" : "—")
                    .arg(o.code.isEmpty() ? "—" : o.code));
            table->setItem(row, 1, label);
            table->setItem(row, 2,
                           new QTableWidgetItem(QString::number(o.confidence * 100, 'f', 0) + "%"));
            table->setItem(row, 3,
                           new QTableWidgetItem(o.missed      ? "Lost"
                                                : o.confirmed ? "Tracked"
                                                              : "New"));
            table->setItem(row, 4,
                           new QTableWidgetItem(QString("%1, %2")
                                                    .arg((o.pickupPixelValid?o.pickupPixel:o.box.center()).x(), 0, 'f', 1)
                                                    .arg((o.pickupPixelValid?o.pickupPixel:o.box.center()).y(), 0, 'f', 1)));
            table->setItem(row, 5,
                           new QTableWidgetItem(o.worldValid
                                                    ? QString("%1, %2")
                                                          .arg(o.worldCenter.x(), 0, 'f', 2)
                                                          .arg(o.worldCenter.y(), 0, 'f', 2)
                                                    : "—"));
            if (o.uid && o.uid == selection)
                table->selectRow(row);
        }
    }
    void publish(Entry* e, bool force = false)
    {
        bridge->configure(e->session->config(), e->session->revision());
        if (e->state != "Live")
            bridge->state(e->session->config().id, e->state);
        QElapsedTimer time;
        time.start();
        const auto now = time.msecsSinceReference();
        if (!force && now - e->published < 200)
            return;
        e->published = now;
        const auto config = e->session->config();
        const auto bridgeStatus=bridge->cameraStatus(config.id);
        const auto belt = bridge->webcamBeltStatus(config.id);
        e->publishedBeltReady = belt.value("Ready").toBool();
        const bool ready = bridgeStatus.value("Ready").toBool();
        e->publishedReady = ready;
        e->publishedQueue=bridgeStatus.value("QueueCount").toInt();
        e->publishedQueueFault=bridgeStatus.value("QueueFault").toString();
        const bool countReady = ready && e->last.countingState == "Counting";
        auto value = resultJson(e->last);
        if (!ready && e->state != "Review") {
            value["detections"] = QJsonArray{};
            value["tracks"] = QJsonArray{};
            value["inspectionCount"] = 0;
            value["verdict"] = bridgeStatus.value("Verdict").toString();
        }
        value["countReady"] = countReady;
        value["ready"] = ready;
        value["reason"] = bridgeStatus.value("Reason").toString();
        value["cameraId"] = config.id;
        value["state"] = e->state;
        const QHash<QString, QVariant> frame{
            {"Ready", int(ready)}, {"Count", ready ? e->last.detections.size() : 0},
            {"MatchedCount", ready ? e->last.inspectionCount : 0},
            {"Pass", int(ready && e->last.verdict == "OK")},
            {"QueueCount", bridgeStatus.value("QueueCount", 0)},
            {"QueueFault", bridgeStatus.value("QueueFault", "")}, {"CountReady", int(countReady)},
            {"Crossed", qulonglong(e->last.forwardCount + e->last.reverseCount)},
            {"Forward", qulonglong(e->last.forwardCount)}, {"Reverse", qulonglong(e->last.reverseCount)},
            {"BeltReady", int(e->publishedBeltReady)}, {"BeltState", belt.value("State").toString()},
            {"BeltTravelMm", belt.value("TravelMm", 0.)}, {"BeltSpeedMmS", belt.value("SpeedMmS", 0.)},
            {"Objects", QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact))}};
        QHash<QString, QVariant> updates;
        for (const auto& prefix : {"vision." + config.id, MultiVision::variablePrefix(config.id)})
            for (auto field = frame.cbegin(); field != frame.cend(); ++field)
                updates.insert(prefix + "." + field.key(), field.value());
        VariableManager::instance().updateTypedBatchScoped(project, updates, VariableManager::Persistence::Runtime);
    }
    void saveRecipe()
    {
        if (!selected)
            return;
        apply();
        const auto path = QFileDialog::getSaveFileName(q, "Save detector recipe", "detector.json",
                                                       "Detector recipe (*.json)");
        if (path.isEmpty())
            return;
        QString message;
        if (!VisionRecipe::save(path, selected->session->config(), &message))
            QMessageBox::warning(q, "Recipe", message);
    }
    void loadRecipe()
    {
        if (!selected)
            return;
        apply();
        const auto path =
            QFileDialog::getOpenFileName(q, "Load detector recipe", {}, "Detector recipe (*.json)");
        if (path.isEmpty())
            return;
        QString message;
        MultiVision::Config c;
        if (!VisionRecipe::load(path, selected->session->config(),
                                QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                                    "/vision/templates",
                                &c, &message))
        {
            QMessageBox::warning(q, "Recipe", message);
            return;
        }
        auto e = selected;
        e->session->setConfig(c);
        e->last.detections.clear();
        e->last.tracks.clear();
        e->last.verdict = "Off";
        e->last.forwardCount = e->last.reverseCount = 0;
        e->last.crossings = {};
        e->last.countEpoch.clear();
        e->last.countingState = "Off";
        e->preview->frame = e->last;
        e->preview->update();
        e->state =
            e->session->running() ? (e->session->paused() ? "Review" : "Opening…") : "Stopped";
        publish(e, true);
        select(e, true);
        syncSetup();
        saveTimer->start();
    }
    void exportTable()
    {
        if (!selected)
            return;
        updateTable();
        auto quote = [](QString value)
        {
            if (!value.isEmpty() && QString("=+@-").contains(value.front()))
                value.prepend(QChar(39));
            value.replace('"', "\"\"");
            return "\"" + value + "\"";
        };
        QStringList lines;
        QStringList header{quote("Camera"), quote("Mode"), quote("Frame"), quote("Verdict")};
        for (int col = 0; col < table->columnCount(); ++col)
            header.append(quote(table->horizontalHeaderItem(col)->text()));
        lines.append(header.join(','));
        for (int row = 0; row < table->rowCount(); ++row)
        {
            QStringList cells{quote(selected->session->config().name), quote(selected->state),
                              quote(QString::number(selected->last.frameId)),
                              quote(selected->last.verdict)};
            for (int col = 0; col < table->columnCount(); ++col)
                cells.append(
                    quote(table->item(row, col) ? table->item(row, col)->text() : QString()));
            lines.append(cells.join(','));
        }
        const auto path = QFileDialog::getSaveFileName(q, "Export visible object table",
                                                       "objects.csv", "CSV (*.csv)");
        if (path.isEmpty())
            return;
        QSaveFile file(path);
        const auto bytes = (lines.join('\n') + '\n').toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            QMessageBox::warning(q, "Export", "Could not save table.");
    }
    bool isNamedWebcam(Entry* entry) const
    {
        const auto& config = entry->session->config();
        return config.source == "USB camera" && !config.cameraDeviceId.isEmpty();
    }
    bool webcamPresent(Entry* entry) const
    {
        const auto id = entry->session->config().cameraDeviceId;
        return std::any_of(webcams.cbegin(), webcams.cend(),
                           [&id](const auto& device) { return device.id == id; });
    }
    bool webcamMissing(Entry* entry) const
    {
        return webcamInventoryKnown && isNamedWebcam(entry) && !webcamPresent(entry);
    }
    void refreshWebcams()
    {
        bool known = true;
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
        known = qApp->checkPermission(QCameraPermission{}) == Qt::PermissionStatus::Granted;
#endif
        updateWebcamInventory(UsbCameraPicker::detected(), known);
    }
    void updateWebcamInventory(const QList<UsbCameraPicker::Device>& devices, bool known)
    {
        QSet<Entry*> previouslyPresent;
        for (auto* camera : cameras)
            if (isNamedWebcam(camera) && webcamPresent(camera)) previouslyPresent.insert(camera);
        webcams = devices;
        webcamInventoryKnown = known;
        for (auto* camera : cameras) {
            if (webcamMissing(camera) && camera->session->running())
                camera->session->stop(); // Preserve intent until the operator clicks Stop.
            else if (camera->resumeWebcam && !camera->session->running() &&
                     !previouslyPresent.contains(camera) && webcamPresent(camera))
                startCamera(camera, false);
            updateStatus(camera);
        }
        if (webcamPanel->isHidden()) return;

        QSet<QString> selectedIds;
        for (auto* box : webcamPanel->findChildren<QCheckBox*>())
            if (box->isChecked()) selectedIds.insert(box->property("deviceId").toString());
        while (auto* row = webcamRows->takeAt(0)) {
            delete row->widget();
            delete row;
        }
        for (const auto& device : devices) {
            QString name = device.name;
            // Keep a saved tile's label stable when the OS reorders its camera list.
            auto* saved = webcamEntry(device.id);
            if (saved) {
                name = saved->name->text();
            } else if (std::count_if(devices.cbegin(), devices.cend(), [&](const auto& other) {
                           return other.name == device.name;
                       }) > 1) {
                name += " · " + QString::number(device.index + 1);
            }
            auto* box = new QCheckBox(name);
            box->setProperty("deviceId", device.id);
            box->setProperty("deviceIndex", device.index);
            box->setToolTip(device.name);
            box->setChecked(selectedIds.contains(device.id) || devices.size() == 1);
            webcamRows->addWidget(box);
            connect(box, &QCheckBox::toggled, q, [this] { updateWebcamSelection(); });
        }
        QString notice = devices.isEmpty() ? QStringLiteral("No webcams found") : QString();
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
        const auto access = qApp->checkPermission(QCameraPermission{});
        if (access == Qt::PermissionStatus::Denied) notice = "Allow camera access in system settings";
        else if (access == Qt::PermissionStatus::Undetermined) notice = "Allow camera access";
#endif
        webcamNotice->setText(notice);
        webcamNotice->setVisible(!notice.isEmpty());
        updateWebcamSelection();
    }
    void updateWebcamSelection()
    {
        const auto boxes = webcamPanel->findChildren<QCheckBox*>();
        openSelected->setEnabled(std::any_of(boxes.cbegin(), boxes.cend(), [](auto* box) { return box->isChecked(); }));
    }
    Entry* webcamEntry(const QString& id) const
    {
        for (auto* camera : cameras) {
            const auto& config = camera->session->config();
            if (config.source == "USB camera" && config.cameraDeviceId == id) return camera;
        }
        return nullptr;
    }
    void replaceWebcam(Entry* entry)
    {
        const auto currentId = entry->session->config().cameraDeviceId;
        QList<UsbCameraPicker::Device> choices;
        for (const auto& device : webcams)
            if (device.id != currentId && !webcamEntry(device.id)) choices.append(device);
        if (choices.isEmpty()) {
            QMessageBox::information(q, "Replace camera", "Connect an unassigned webcam, then try again.");
            return;
        }

        QDialog dialog(q);
        dialog.setObjectName("visionReplaceCameraDialog");
        dialog.setWindowTitle("Replace camera");
        auto* layout = new QVBoxLayout(&dialog);
        auto* picker = new QComboBox(&dialog);
        picker->setObjectName("visionReplacementDevice");
        picker->setAccessibleName("Replacement webcam");
        picker->setPlaceholderText("Choose webcam");
        for (const auto& device : choices)
            picker->addItem(device.name + " · " + QString::number(device.index + 1));
        picker->setCurrentIndex(-1);
        layout->addWidget(picker);
        auto* warning = new QLabel("Recheck lens and coordinate calibration after replacement.", &dialog);
        warning->setWordWrap(true);
        layout->addWidget(warning);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        auto* confirm = buttons->button(QDialogButtonBox::Ok);
        confirm->setText("Replace");
        confirm->setEnabled(false);
        connect(picker, &QComboBox::currentIndexChanged, confirm, [confirm](int index) {
            confirm->setEnabled(index >= 0);
        });
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        if (dialog.exec() != QDialog::Accepted || picker->currentIndex() < 0 || !cameras.contains(entry))
            return;

        const auto chosenId = choices.at(picker->currentIndex()).id;
        const auto replacement = std::find_if(webcams.cbegin(), webcams.cend(),
            [&chosenId](const auto& device) { return device.id == chosenId; });
        if (replacement == webcams.cend() || webcamEntry(chosenId)) {
            QMessageBox::information(q, "Replace camera", "Webcam is unavailable. Choose another webcam.");
            return;
        }
        select(entry);
        apply();
        auto config = entry->session->config();
        config.cameraDeviceId = replacement->id;
        config.cameraIndex = replacement->index;
        commitCameraSetup(entry, config);
        if (entry->resumeWebcam && !entry->session->running())
            startCamera(entry);
        setup->showIssue("Camera replaced · Check calibration");
    }
    void showWebcamPicker()
    {
        webcamPanel->show();
        refreshWebcams();
        UsbCameraPicker::requestAccess(webcamPanel, [this] {
            refreshWebcams();
            if (auto* box = webcamPanel->findChild<QCheckBox*>()) box->setFocus();
        });
    }
    void buildWebcamPicker(QVBoxLayout* root)
    {
        webcamPanel = new QWidget(devicePanel);
        webcamPanel->setObjectName("visionUsbPanel");
        auto* layout = new QVBoxLayout(webcamPanel);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* scroll = new QScrollArea(webcamPanel);
        scroll->setWidgetResizable(true);
        scroll->setMaximumHeight(108);
        auto* choices = new QWidget(scroll);
        choices->setAccessibleName("Connected webcams");
        webcamRows = new QVBoxLayout(choices);
        webcamRows->setAlignment(Qt::AlignTop);
        scroll->setWidget(choices);
        layout->addWidget(scroll);
        webcamNotice = new QLabel(webcamPanel);
        webcamNotice->setWordWrap(true);
        layout->addWidget(webcamNotice);
        auto* actions = new QHBoxLayout;
        auto* refresh = new QPushButton("Refresh", webcamPanel);
        auto* cancel = new QPushButton("Cancel", webcamPanel);
        openSelected = new QPushButton("Start selected", webcamPanel);
        UiTheme::setControlRole(openSelected, "primary");
        actions->addWidget(refresh);
        actions->addWidget(cancel);
        actions->addWidget(openSelected);
        layout->addLayout(actions);
        root->addWidget(webcamPanel);
        webcamPanel->hide();
        connect(refresh, &QPushButton::clicked, q, [this] { showWebcamPicker(); });
        connect(cancel, &QPushButton::clicked, webcamPanel, &QWidget::hide);
        connect(openSelected, &QPushButton::clicked, q, [this] {
            QList<UsbCameraPicker::Device> devices;
            for (auto* box : webcamPanel->findChildren<QCheckBox*>()) {
                if (box->isChecked())
                    devices.append({box->property("deviceId").toString(), box->text(), box->property("deviceIndex").toInt()});
            }
            openWebcams(devices);
        });
        openSelected->setEnabled(false);
    }
    void openWebcams(const QList<UsbCameraPicker::Device>& devices)
    {
        if (devices.isEmpty()) return;
        apply();
        auto reusable=[](Entry* e) {
            const auto old=e->session->config();
            return old.name.startsWith("Camera ") && (old.source=="Current camera" ||
                (old.source=="USB camera" && old.cameraDeviceId.isEmpty())) &&
                !e->session->running() && e->last.image.isNull() && !old.blobs && !old.circles &&
                !old.templates && !old.yolo && !old.qr && !old.external["enabled"].toBool() &&
                old.geometry.isEmpty() && old.inspection.isEmpty() && old.counting.isEmpty() &&
                old.segmentation.isEmpty() && old.external.isEmpty() && old.patterns.isEmpty();
        };
        int added = 0;
        for (const auto& device : devices)
            if (!webcamEntry(device.id)) ++added;
        const auto placeholders = std::count_if(cameras.cbegin(), cameras.cend(), reusable);
        if (cameras.size() + std::max<qsizetype>(0, added - placeholders) > 16) {
            webcamNotice->setText("Up to 16 cameras are supported");
            webcamNotice->show();
            return;
        }
        Entry* first = nullptr;
        for (const auto& device : devices) {
            auto* entry = webcamEntry(device.id);
            if (!entry) {
                MultiVision::Config config;
                config.source = "USB camera";
                config.cameraDeviceId = device.id;
                config.cameraIndex = device.index;
                config.name = device.name;
                const auto empty = std::find_if(cameras.cbegin(), cameras.cend(), reusable);
                if (empty == cameras.cend()) {
                    add(config);
                    entry = cameras.last();
                } else {
                    entry = *empty;
                    config.id = entry->session->config().id;
                    commitCameraSetup(entry, config);
                    select(entry, true);
                }
            }
            if (!entry->session->running()) startCamera(entry);
            if (!first) first = entry;
        }
        webcamPanel->hide();
        select(first);
        gridScroll->ensureWidgetVisible(first->name);
    }
    void addDialog()
    {
        if (cameras.size() >= 16)
        {
            QMessageBox::information(q, "Cameras", "Up to 16 camera sessions are supported.");
            return;
        }
        apply();
        QDialog dialog(q);
        dialog.setObjectName("visionAddCameraDialog");
        dialog.setWindowTitle("Add camera");
        auto layout = new QFormLayout(&dialog);
        QLineEdit cameraName(QString("Camera %1").arg(cameras.size() + 1));
        cameraName.setObjectName("visionAddCameraName");
        QComboBox cameraSource;
        cameraSource.addItems(sources());
        QLineEdit url;
        url.setObjectName("visionAddCameraAddress");
        url.setPlaceholderText("File path or stream URL");
        auto row = new QWidget;
        auto horizontal = new QHBoxLayout(row);
        horizontal->setContentsMargins(0, 0, 0, 0);
        horizontal->addWidget(&url);
        auto browse = tool("…", "Choose image or video", &dialog);
        horizontal->addWidget(browse);
        layout->addRow("Name", &cameraName);
        layout->addRow("Source", &cameraSource);
        layout->addRow("Address", row);
        auto fields = [&]
        {
            layout->setRowVisible(row,QStringList{"Image / video","Stream URL","Orange Pi"}.contains(cameraSource.currentText()));
        };
        fields();
        connect(&cameraSource, &QComboBox::currentTextChanged, &dialog, fields);
        connect(browse, &QToolButton::clicked, &dialog,
                [&]
                {
                    auto path = QFileDialog::getOpenFileName(&dialog, "Image or video");
                    if (!path.isEmpty())
                    {
                        url.setText(path);
                        cameraSource.setCurrentText("Image / video");
                    }
                });
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText("Add & start");
        layout->addRow(buttons);
        auto validation = new QLabel;
        validation->setWordWrap(true);
        validation->setProperty("statusRole", "warning");
        layout->addRow(validation);
        connect(buttons, &QDialogButtonBox::accepted, &dialog,
                [&]
                {
                    MultiVision::Config config;
                    config.source = cameraSource.currentText();
                    config.address = url.text().trimmed();
                    const auto issue = config.sourceIssue();
                    if (!issue.isEmpty()) {
                        validation->setText(issue);
                        return;
                    }
                    dialog.accept();
                });
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted)
        {
            MultiVision::Config c;
            c.name = cameraName.text();
            c.source = cameraSource.currentText();
            c.address = url.text().trimmed();
            add(c);
            startCamera(cameras.last());
        }
    }
    void save()
    {
        QJsonArray array;
        for (auto e : cameras)
            array.append(e->session->config().toJson());
        auto& variables = VariableManager::instance();
        const auto value = QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
        if (variables.getVarScoped(project, "Vision.Cameras").toString() != value) {
            variables.updateVarScoped(project, "Vision.Cameras", value);
            variables.scheduleSave();
        }
    }
    void load()
    {
        const auto json =
            VariableManager::instance().getVarScoped(project, "Vision.Cameras").toString();
        const auto array = QJsonDocument::fromJson(json.toUtf8()).array();
        for (const auto& item : array)
        {
            if (cameras.size() >= 16)
                break;
            add(MultiVision::Config::fromJson(item.toObject()));
        }
        if (cameras.isEmpty())
        {
            MultiVision::Config c;
            c.name = "Camera 1";
            add(c);
        }
    }
    void exportObjects()
    {
        const auto path = QFileDialog::getSaveFileName(q, "Export camera objects", "objects.json",
                                                       "JSON (*.json)");
        if (path.isEmpty())
            return;
        QJsonArray array;
        for (auto e : cameras)
        {
            auto value = resultJson(e->last);
            value["cameraId"] = e->session->config().id;
            value["name"] = e->session->config().name;
            value["state"] = e->state;
            array.append(value);
        }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(array).toJson()) < 0 ||
            !file.commit())
            QMessageBox::warning(q, "Export", "Could not save the objects file.");
    }
};
MultiCameraVisionWorkspace::MultiCameraVisionWorkspace(const QString& project, QWidget* parent)
    : QWidget(parent), d(std::make_unique<Impl>(this, project))
{
    setObjectName("multiCameraVisionWorkspace");
    d->gridScroll->viewport()->installEventFilter(this);
}
MultiCameraVisionWorkspace::~MultiCameraVisionWorkspace() = default;
void MultiCameraVisionWorkspace::inputFrame(const cv::Mat& image, qint64 capturedMs)
{
    QMutexLocker lock(&d->current->mutex);
    d->current->image = image.clone();
    d->current->capturedMs = capturedMs;
    ++d->current->sequence;
}
void MultiCameraVisionWorkspace::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    if (d)
        d->layoutTimer->start();
}
bool MultiCameraVisionWorkspace::eventFilter(QObject* watched, QEvent* event)
{
    if (d && watched == d->gridScroll->viewport() && event->type() == QEvent::Resize)
        d->layoutTimer->start();
    return QWidget::eventFilter(watched, event);
}

QWidget* MultiCameraVisionWorkspace::setupWidget() const
{
    return d->setup;
}

QWidget* MultiCameraVisionWorkspace::deviceWidget() const
{
    return d->devicePanel.data();
}

VisionScriptBridge* MultiCameraVisionWorkspace::scriptBridge() const
{
    return d->bridge;
}

QImage MultiCameraVisionWorkspace::calibrationFrame(const QString& camera) const
{
    for (auto* entry : d->cameras) {
        const auto& result = entry->last;
        if (result.cameraId == camera && entry->session->running() &&
            result.revision == entry->session->revision() && result.errors.isEmpty())
            return result.image;
    }
    return {};
}

QJsonObject MultiCameraVisionWorkspace::calibrationContext() const
{
    QJsonObject result;
    for(auto e:d->cameras) {
        auto c=e->session->config();auto value=c.toJson();value.remove("name");
        value.remove("startOnStartup");
        if(!c.cameraDeviceId.isEmpty())value.remove("cameraIndex");
        const auto map=c.geometry.value("mapping").toObject();
        value["width"]=e->last.image.isNull()?map.value("width").toInt():e->last.image.width();
        value["height"]=e->last.image.isNull()?map.value("height").toInt():e->last.image.height();
        result[c.id]=value;
    }
    return result;
}
bool MultiCameraVisionWorkspace::applyCalibrationGeometry(const QString& id,const QJsonObject& geometry,QString* error)
{
    for(auto e:d->cameras)if(e->session->config().id==id) {
        auto c=e->session->config();c.geometry=geometry;e->session->setConfig(c);
        d->bridge->configure(e->session->config(),e->session->revision());
        e->last={};e->last.cameraId=id;e->preview->frame=e->last;e->preview->update();
        d->syncSetup();d->setup->configCommitted(e->session->config());d->save();return true;
    }
    if(error)*error="Camera no longer exists";return false;
}

void MultiCameraVisionWorkspace::startConfiguredCameras()
{
    for (auto* entry : d->cameras) {
        const auto config = entry->session->config();
        if (config.startOnStartup && config.hasStartupSource() && !entry->session->running())
            d->startCamera(entry);
    }
}

void MultiCameraVisionWorkspace::updateWebcamInventory(const QList<UsbCameraPicker::Device>& devices, bool known)
{
    d->updateWebcamInventory(devices, known);
}

void MultiCameraVisionWorkspace::saveConfiguration()
{
    d->apply();
    d->save();
}
void MultiCameraVisionWorkspace::setCameraConfiguration(const MultiVision::Config& c)
{
    d->apply();
    for (auto* entry : d->cameras) {
        if (entry->session->config().id != c.id) continue;
        d->commitCameraSetup(entry, c);
        d->select(entry, true);
        d->save();
        return;
    }
    d->add(c);d->syncSetup();d->save();
}

QList<WorkerQuiescence::Task> MultiCameraVisionWorkspace::shutdownTasks()
{
    QList<WorkerQuiescence::Task> result;
    for (auto* camera : d->cameras) result.append(camera->session->shutdownTask());
    for (const auto& session : d->retiringSessions)
        if (session) result.append(session->shutdownTask());
    return result;
}

QJsonObject MultiCameraVisionWorkspace::externalRequest(const QString& owner,const QString& action,const QJsonObject& params,QString* error) {
    const auto id=params["camera"].toString();
    if(action=="status" && id.isEmpty()){QJsonArray cameras;for(auto e:d->cameras)cameras.append(e->session->externalDetector()->status());return {{"cameras",cameras}};}
    for(auto e:d->cameras)if(e->session->config().id==id)return e->session->externalDetector()->request(owner,action,params,error);
    *error="Unknown camera ID";return {};
}
void MultiCameraVisionWorkspace::cancelExternalOwner(const QString& owner){for(auto e:d->cameras)e->session->externalDetector()->cancelOwner(owner);}
void MultiCameraVisionWorkspace::setExternalAccess(const QJsonObject& access){d->socketAccess=access;}
