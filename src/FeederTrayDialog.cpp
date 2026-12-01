#include "FeederTrayDialog.h"
#include "VisionGeometry.h"
#include "AutomationCalibration.h"
#include "AutomationCalibrationPanel.h"
#include "CellSimulation.h"
#include "CustomerWorkspace.h"
#include "MainWindow.h"
#include "MultiCameraVisionWorkspace.h"
#include "RobotWindow.h"
#include "UiTheme.h"
#include "VariableManager.h"
#include "VisionCameraSession.h"
#include "VisionScriptBridge.h"
#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>

namespace
{
class SceneView final : public QWidget
{
  public:
    std::shared_ptr<CellSimulation> model;
    std::function<Automation::Recipe()> configuration;
    bool liveScene = false;
    explicit SceneView(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(400, 270);
        setAccessibleName("Virtual feeder, robot and tray");
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor("#111923"));
        QJsonObject state;
        QRectF bounds(-160, -100, 320, 200), feed(-140, -85, 125, 170), tray(15, -85, 140, 170);
        if (model) {
            state = model->snapshot();
            if (liveScene && state["conveyorPacking"].toBool()) {
                bounds = QRectF(-160,-140,320,250); feed=QRectF(-140,-125,125,225); tray=QRectF(15,-125,140,225);
            }
        }
        else if (configuration)
        {
            auto r = configuration();
            QJsonArray pockets;
            for (int row = 0; row < r.destinationGrid.rows; ++row)
                for (int col = 0; col < r.destinationGrid.columns; ++col)
                {
                    const auto b = r.destinationGrid.basis;
                    pockets.append(QJsonObject{
                        {"x", r.destination.x + b[0].toDouble() * col * r.destinationGrid.dx +
                                  b[1].toDouble() * row * r.destinationGrid.dy},
                        {"y", r.destination.y + b[3].toDouble() * col * r.destinationGrid.dx +
                                  b[4].toDouble() * row * r.destinationGrid.dy},
                        {"occupied", false}});
                }
            state["pockets"] = pockets;
            feed = QRectF(QPointF(r.sourceZone.minX, r.sourceZone.minY),
                          QPointF(r.sourceZone.maxX, r.sourceZone.maxY))
                       .normalized();
            tray = QRectF(r.destination.x - 10, r.destination.y - 10, 20, 20);
            for (auto value : pockets)
            {
                auto pocket = value.toObject();
                tray = tray.united(
                    QRectF(pocket["x"].toDouble() - 10, pocket["y"].toDouble() - 10, 20, 20));
            }
            bounds = feed.united(tray).adjusted(-15, -15, 15, 15);
        }
        else
            return;
        const double scale = qMin((width() - 60) / qMax(1., bounds.width()),
                                  (height() - 65) / qMax(1., bounds.height()));
        const auto point = [&](double x, double y)
        {
            return QPointF(width() / 2. + (x - bounds.center().x()) * scale,
                           height() / 2. + 25 - (y - bounds.center().y()) * scale);
        };
        p.setPen(QColor("#71869f"));
        p.drawText(20, 25, state["conveyorPacking"].toBool() ? "CAKES ↑" : "FEEDER");
        p.drawText(width() / 2. + 30, 25, state["conveyorPacking"].toBool() ? QString("BOX · %1").arg(state["boxPresent"].toBool() ? "PRESENT" : "WAITING") : "TRAY");
        p.setBrush(QColor("#192736"));
        p.setPen(QColor("#30455a"));
        p.drawRoundedRect(
            QRectF(point(feed.left(), feed.top()), point(feed.right(), feed.bottom())).normalized(),
            12, 12);
        p.drawRoundedRect(
            QRectF(point(tray.left(), tray.top()), point(tray.right(), tray.bottom())).normalized(),
            12, 12);
        for (const auto& value : state["parts"].toArray())
        {
            auto o = value.toObject();
            if (!o["available"].toBool())
                continue;
            p.setBrush(QColor("#cbd9e8"));
            p.setPen(Qt::NoPen);
            const auto pos = point(o["x"].toDouble(), o["y"].toDouble());
            p.drawRoundedRect(
                QRectF(pos - QPointF(7 * scale, 4 * scale), QSizeF(14 * scale, 8 * scale)), 3, 3);
        }
        const bool movingScene = state["conveyorPacking"].toBool();
        const double boxOffset = liveScene && movingScene && (!state["boxPhysical"].toBool() || state["boxSpeed"].toDouble() > 0) ? state["boxPosition"].toDouble() : 0;
        if (movingScene) {
            p.setPen(QPen(state["boxPresent"].toBool() ? QColor("#55d2a0") : QColor("#ffcf7e"), 2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(point(25, -45 + boxOffset), point(115, 15 + boxOffset)).normalized(), 5, 5);
            p.setPen(QColor("#9bb0c5"));
            p.drawText(20, 44, QString("%1 mm/s · Encoder %2 mm").arg(state["cakeSpeed"].toDouble(),0,'f',1).arg(state["encoder"].toDouble(),0,'f',1));
        }
        int i = 0;
        for (const auto& value : state["pockets"].toArray())
        {
            auto o = value.toObject();
            const auto pos = point(o["x"].toDouble(), o["y"].toDouble() + boxOffset);
            p.setPen(QColor("#4d718c"));
            p.setBrush(o["occupied"].toBool() ? QColor("#55d2a0") : QColor("#0d1723"));
            p.drawRoundedRect(
                QRectF(pos - QPointF(7 * scale, 5 * scale), QSizeF(14 * scale, 10 * scale)), 3, 3);
            p.setPen(QColor("#7e9db5"));
            p.drawText(pos + QPointF(-4, 18 * scale), QString::number(++i));
        }
        if (!model)
            return;
        const auto robot = point(state["x"].toDouble(), state["y"].toDouble());
        p.setPen(QPen(QColor("#7f9cff"), 2));
        p.setBrush(QColor("#24334e"));
        p.drawEllipse(robot, 9, 9);
        p.drawLine(robot - QPointF(15, 0), robot + QPointF(15, 0));
        p.drawLine(robot - QPointF(0, 15), robot + QPointF(0, 15));
        if (state["held"].toBool())
        {
            p.setBrush(QColor("#ffcf7e"));
            p.drawEllipse(robot, 4, 4);
        }
        p.setPen(QColor("#9bb0c5"));
        p.drawText(16, height() - 12,
                   QString("Z %1 mm · %2")
                       .arg(state["z"].toDouble(), 0, 'f', 1)
                       .arg(state["lastCommand"].toString()));
    }
};
QJsonObject measuredRecord(const Automation::Calibration::Task& t)
{
    QJsonArray fit, check;
    if (t.method == "point")
    {
        fit.append(t.binding["pose"].toArray());
        check = QJsonArray{t.binding["pose"], t.binding["pose"]};
    }
    else if (t.method == "check")
    {
        for (auto e : t.binding["expected"].toArray())
            check.append(QJsonArray{e, e});
    }
    else if (t.method == "tool")
    {
        const auto tip = t.binding["tip"].toArray();
        for (int i = 0; i < 5; ++i)
        {
            QJsonArray row{i * 10,
                           0,
                           -250,
                           0,
                           0,
                           0,
                           i * 10 + tip[0].toDouble(),
                           tip[1],
                           -250 + tip[2].toDouble()};
            if (i < 3)
                fit.append(row);
            else
                check.append(row);
        }
    }
    else if (t.method == "camera")
    {
        const QVector<QPointF> points{{60, 60},   {300, 60},  {60, 420},
                                      {300, 420}, {160, 180}, {200, 320}};
        for (int i = 0; i < points.size(); ++i)
        {
            const auto p = points[i];
            QPointF xy(p.x()*.4-140,p.y()*.4-96);
            if(t.columns.size()==5) VisionGeometry::mapPoint(t.binding["camera"].toObject()["geometry"].toObject()["mapping"].toObject(),{640,480},p,&xy);
            QJsonArray row{p.x(),p.y(),xy.x(),xy.y()};
            if(t.columns.size()==5) row.append(t.binding["workZ"].toDouble()+.12*xy.x()+.08*xy.y());
            if (i < 4)
                fit.append(row);
            else
                check.append(row);
        }
    }
    else if (t.method == "frame")
    {
        const auto origin = t.binding["pose"].toObject();
        const QVector<QPointF> points{{0, 0}, {30, 0}, {0, 30}, {30, 30}, {10, 20}, {20, 10}};
        for (int i = 0; i < points.size(); ++i)
        {
            auto p = points[i];
            double x=p.x(),y=p.y(),z=0;
            if(t.binding["tiltedPlane"].toBool()) {
                const cv::Vec3d nx=cv::normalize(cv::Vec3d(1,0,.12)), normal=cv::normalize(cv::Vec3d(-.12,-.08,1));
                const auto ny=normal.cross(nx); const auto v=nx*p.x()+ny*p.y(); x=v[0]; y=v[1]; z=v[2];
            }
            QJsonArray row{p.x(),
                           p.y(),
                           0,
                           x + origin["x"].toDouble(),
                           y + origin["y"].toDouble(),
                           z + origin["z"].toDouble()};
            if (i < 4)
                fit.append(row);
            else
                check.append(row);
        }
    }
    else if (t.method == "belt") {
        fit = {QJsonArray{0, -80, -60}, QJsonArray{30, -80, -30}, QJsonArray{60, -80, 0}};
        check = {QJsonArray{15, -80, -45}, QJsonArray{45, -80, -15}};
        if(t.columns.size()==4) {
            fit={}; check={};
            for(int i=0;i<5;++i) {
                double raw=i<3?i*30:15+(i-3)*30, y=-60+raw/std::hypot(1.,.08);
                QJsonArray row{raw,-80,y,-250-.12*80+.08*y};
                if(i<3) fit.append(row); else check.append(row);
            }
        }
    }
    else if (t.method == "latency") {
        fit = {QJsonArray{5, 0}, QJsonArray{10, 0}, QJsonArray{20, 0}};
        check = {QJsonArray{8, 0}, QJsonArray{15, 0}};
    }
    else if (t.method == "trial")
    {
        check = {QJsonArray{-105, -60, -250, -105, -60, -250},
                 QJsonArray{40, -30, -250, 40, -30, -250}, QJsonArray{100, 0, -250, 100, 0, -250}};
    }
    return {{"fit", fit}, {"check", check}, {"tolerance", t.tolerance}, {"simulation", true}};
}
} // namespace
struct FeederTrayDialog::Impl
{
    FeederTrayDialog* q;
    RobotWindow* cell;
    Automation::Recipe r;
    std::shared_ptr<CellSimulation> model;
    MultiCameraVisionWorkspace* vision;
    QStackedWidget* pages;
    QLabel *message, *cameraImage, *cameraStatus, *progress, *calibrationStatus;
    QLabel* mode = nullptr;
    QLabel* runCamera = nullptr;
    SceneView *scene, *runScene;
    AutomationCalibrationPanel* calibration;
    QVector<QPushButton*> steps;
    QPushButton *back, *next, *start, *create, *reset, *stop, *operate, *faultToggle;
    QPointer<VisionCameraSession> observedCamera;
    QMetaObject::Connection frameConnection;
    QPlainTextEdit* program;
    QTimer timer;
    int worker = -1;
    bool applying = false, wasBusy = false;
    QString failure;
    QSpinBox *rows, *columns, *cycles, *threshold, *gripperOutput, *feederOutput, *pulse, *settle;
    QComboBox *cameraChoice, *robotChoice;
    QLineEdit* feedback;
    bool packing = false;
    QSpinBox *cakeDevice = nullptr, *boxDevice = nullptr, *trackingId = nullptr;
    QDoubleSpinBox *cakeSpeed = nullptr, *boxSpeed = nullptr;
    QLineEdit* boxSensor = nullptr;
    QCheckBox* tiltedPlane = nullptr;
    QDoubleSpinBox *pitchX, *pitchY, *originX, *originY, *pickZ, *placeZ, *safeZ, *minX, *maxX,
        *minY, *maxY;
    QComboBox* algorithm;
    Impl(FeederTrayDialog* owner, RobotWindow* window)
        : q(owner), cell(window), model(cell->DeviceManagerInstance->simulation()),
          vision(cell->findChild<MultiCameraVisionWorkspace*>())
    {
        r = Automation::defaults(Automation::Kind::Pack);
        r.name = "Feeder to tray";
        r.camera = "feeder";
        r.sourceZone = {-135, -15, -80, 80};
        r.destination = {40, -30, -250, 0, 0, 0};
        r.destinationGrid = {2, 3, 1, 30, 30, 10};
        r.tools[0] = {"M03 D0", "M05 D0", "Sim.Grip", 0, 0, 0};
        r.feederEnabled = true;
        r.timeoutMs = 2500;
        const auto saved = VariableManager::instance().automationDraft(cell->ProjectName);
        packing = model ? model->snapshot()["conveyorPacking"].toBool() : saved["indexedBoxes"].toBool();
        if (packing) {
            r.kind = Automation::Kind::MovingPick; r.indexedBoxes = true; r.feederEnabled = false;
            r.name = "Conveyor to box"; r.cycles = 3; r.attempts = 20;
            r.sourceZone = {-110, -45, -75, 65};
            r.boxSensor = model ? "Sim.BoxPresent" : "robot0.Input0";
        }
        QString error;
        if ((packing && saved["indexedBoxes"].toBool()) || (!packing && saved["name"].toString() == r.name))
            Automation::Recipe::fromJson(saved, &r, &error);
        if (!model && r.tools[0].feedback == "Sim.Grip")
            r.tools[0].feedback.clear();
        q->setWindowTitle(packing ? "Conveyor → Box" : "Feeder → Tray");
        q->setObjectName("feederTrayDialog");
        q->resize(980, 720);
        q->setMinimumSize(800, 600);
        auto* root = new QVBoxLayout(q);
        root->setContentsMargins(20, 18, 20, 18);
        root->setSpacing(14);
        auto* heading = new QHBoxLayout;
        auto* title = new QLabel(q->windowTitle());
        auto font = title->font();
        font.setPointSize(22);
        font.setBold(true);
        title->setFont(font);
        heading->addWidget(title);
        heading->addStretch();
        if (!model) {
            auto* flow = new QComboBox; flow->setObjectName("guidedWorkflow");
            flow->addItems({"Feeder → Tray", "Conveyor → Box"}); flow->setCurrentIndex(packing ? 1 : 0);
            heading->addWidget(flow);
            QObject::connect(flow, qOverload<int>(&QComboBox::activated), q, [this](int index) {
                if (busy()) return;
                auto candidate = read(); candidate.indexedBoxes = index == 1;
                candidate.kind = index == 1 ? Automation::Kind::MovingPick : Automation::Kind::Pack;
                candidate.name = index == 1 ? "Conveyor to box" : "Feeder to tray";
                candidate.feederEnabled = index == 0; candidate.cycles = index == 1 ? 3 : 6;
                candidate.boxSensor = "robot0.Input0"; candidate.attempts = index == 1 ? 20 : 3;
                VariableManager::instance().setAutomationDraft(cell->ProjectName, candidate.toJson());
                auto* target = cell; q->close();
                QTimer::singleShot(0, target, [target] { target->ShowFeederTraySetup(); });
            });
        }
        mode = new QLabel(model ? "SIMULATION" : "SETUP");
        mode->setObjectName("feederMode");
        mode->setToolTip(
            model
                ? "Virtual devices only. Camera pixels are processed by Object Detector and "
                  "G-Script sends commands through the real broker. No physical connection is made."
                : "Configure and measure the actual cell before running motion.");
        mode->setProperty("statusRole", "warning");
        heading->addWidget(mode);
        root->addLayout(heading);
        auto* navigation = new QHBoxLayout;
        auto* stepGroup = new QButtonGroup(q);
        stepGroup->setExclusive(true);
        const QStringList names{"1  Camera", packing ? "2  Devices" : "2  Tool", packing ? "3  Box" : "3  Tray", "4  Calibrate", "5  Run"};
        for (int i = 0; i < names.size(); ++i)
        {
            auto* b = new QPushButton(names[i]);
            b->setObjectName("feederStep" + QString::number(i));
            b->setCheckable(true);
            stepGroup->addButton(b, i);
            b->setMinimumHeight(38);
            navigation->addWidget(b, 1);
            steps.append(b);
            QObject::connect(b, &QPushButton::toggled, q,
                             [this, i](bool checked)
                             {
                                 if (checked && pages->currentIndex() != i)
                                     show(i);
                             });
        }
        root->addLayout(navigation);
        pages = new QStackedWidget;
        root->addWidget(pages, 1);
        auto page = [&]
        {
            auto* w = new QWidget;
            pages->addWidget(w);
            return new QVBoxLayout(w);
        };
        auto* camera = page();
        cameraImage = new QLabel("Waiting for camera…");
        cameraImage->setObjectName("feederCameraPreview");
        cameraImage->setAlignment(Qt::AlignCenter);
        cameraImage->setMinimumSize(480, 280);
        cameraImage->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        camera->addWidget(cameraImage, 1);
        auto* cameraRow = new QHBoxLayout;
        cameraStatus = new QLabel;
        cameraStatus->setObjectName("feederCameraStatus");
        cameraRow->addWidget(cameraStatus, 1);
        cameraChoice = new QComboBox;
        cameraChoice->setObjectName("feederCameraChoice");
        for (auto* s : vision->findChildren<VisionCameraSession*>())
            cameraChoice->addItem(s->config().name, s->config().id);
        cameraChoice->setCurrentIndex(cameraChoice->findData(r.camera));
        if (cameraChoice->currentIndex() < 0 && cameraChoice->count() > 0)
            cameraChoice->setCurrentIndex(0);
        cameraRow->addWidget(cameraChoice);
        cameraRow->addWidget(new QLabel("Threshold"));
        threshold = new QSpinBox;
        threshold->setRange(0, 255);
        threshold->setValue(128);
        threshold->setObjectName("feederThreshold");
        cameraRow->addWidget(threshold);
        auto* detector = new QPushButton("Detector…");
        detector->setObjectName("feederDetector");
        detector->setToolTip("Open camera setup and detection algorithms. Use Workflow to return to this step with your measurements preserved.");
        cameraRow->addWidget(detector);
        camera->addLayout(cameraRow);
        auto* pickupToggle = new QPushButton("Pickup region…");
        pickupToggle->setCheckable(true);
        camera->addWidget(pickupToggle, 0, Qt::AlignLeft);
        auto* pickupSettings = new QWidget;
        auto* pickupForm = new QFormLayout(pickupSettings);
        auto* bounds = new QHBoxLayout;
        auto bound = [&](double v, const QString& name)
        {
            auto* w = new QDoubleSpinBox;
            w->setRange(-10000, 10000);
            w->setDecimals(1);
            w->setValue(v);
            w->setObjectName(name);
            bounds->addWidget(w);
            QObject::connect(w, qOverload<double>(&QDoubleSpinBox::valueChanged), q,
                             [this] { invalidate(); });
            return w;
        };
        minX = bound(r.sourceZone.minX, "feederMinX");
        maxX = bound(r.sourceZone.maxX, "feederMaxX");
        minY = bound(r.sourceZone.minY, "feederMinY");
        maxY = bound(r.sourceZone.maxY, "feederMaxY");
        pickupForm->addRow("X min / max · Y min / max", bounds);
        algorithm = new QComboBox;
        algorithm->setObjectName("feederAlgorithm");
        algorithm->addItems({"Blob", "Circle", "Template", "YOLO", "QR", "External"});
        algorithm->setCurrentText(r.algorithm);
        pickupForm->addRow("Detector", algorithm);
        QObject::connect(algorithm, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this] { invalidate(); });
        pickupSettings->hide();
        camera->addWidget(pickupSettings);
        QObject::connect(pickupToggle, &QPushButton::toggled, pickupSettings, &QWidget::setVisible);
        QObject::connect(detector, &QPushButton::clicked, q,
                         [this]
                         {
                             persist();
                             q->hide();
                             cell->openCustomerSetup("cameras");
                         });
        QObject::connect(threshold, qOverload<int>(&QSpinBox::valueChanged), q,
                         [this](int value)
                         {
                             if (applying)
                                 return;
                             if (auto* s = session())
                             {
                                 auto c = s->config();
                                 c.threshold = value;
                                 vision->setCameraConfiguration(c);
                             }
                             invalidate();
                         });
        auto* tool = page();
        auto* form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto* deviceColumns = new QHBoxLayout;
        deviceColumns->addLayout(form, 1); deviceColumns->setSpacing(28);
        tool->addLayout(deviceColumns);
        robotChoice = new QComboBox;
        robotChoice->setObjectName("feederRobotChoice");
        for (int i = 0; i < cell->DeviceManagerInstance->Robots.size(); ++i)
            robotChoice->addItem(QString("robot%1").arg(i), i);
        robotChoice->setCurrentIndex(r.robot);
        robotChoice->setEnabled(!model);
        form->addRow("Robot", robotChoice);
        auto channel = [](QString command)
        {
            auto m = QRegularExpression("D([0-9]+)").match(command);
            return m.hasMatch() ? m.captured(1).toInt() : 0;
        };
        gripperOutput =
            integer(form, "Gripper output", channel(r.tools[0].on), 0, 63, "feederGripperOutput");
        gripperOutput->setPrefix("D");
        gripperOutput->setEnabled(!model);
        feederOutput = integer(form, "Feeder output", channel(r.feederOn), 0, 63, "feederOutput");
        feederOutput->setPrefix("D");
        feederOutput->setEnabled(!model);
        feedback = new QLineEdit(r.tools[0].feedback);
        feedback->setObjectName("feederGripFeedback");
        feedback->setPlaceholderText("Feedback variable");
        feedback->setToolTip("G-Script variable: 1 when a part is held, 0 when released. An empty "
                             "value requires enabling timed grip in Advanced; timed evidence "
                             "cannot prove a successful grip.");
        feedback->setReadOnly(bool(model));
        form->addRow("Grip feedback", feedback);
        pulse = integer(form, "Feeder pulse (ms)", r.feederPulseMs, 20, 10000, "feederPulse");
        settle = integer(form, "Settle (ms)", r.feederSettleMs, 50, 10000, "feederSettle");
        if (packing) {
            form->setRowVisible(feederOutput, false); form->setRowVisible(pulse, false); form->setRowVisible(settle, false);
            auto* belts = new QWidget;
            auto* bf = new QFormLayout(belts); bf->setContentsMargins(0,0,0,0);
            cakeDevice = integer(bf, "Cake conveyor", r.cakeConveyor, 0, 31, "packingCakeDevice"); cakeDevice->setPrefix("conveyor");
            boxDevice = integer(bf, "Box conveyor", r.boxConveyor, 0, 31, "packingBoxDevice"); boxDevice->setPrefix("conveyor");
            trackingId = integer(bf, "Encoder tracking", r.inputBelt.tracking, 0, 31, "packingTracking"); trackingId->setPrefix("tracking");
            cakeSpeed = number(bf, "Cake speed (mm/s)", r.cakeSpeed, .1, 500, "packingCakeSpeed");
            boxSpeed = number(bf, "Box speed (mm/s)", r.boxSpeed, .1, 500, "packingBoxSpeed");
            boxSensor = new QLineEdit(r.boxSensor); boxSensor->setObjectName("packingBoxSensor");
            boxSensor->setToolTip("Presence input: 1 at the registered box station, 0 after departure. Boxes must arrive empty and stop at the taught position.");
            bf->addRow("Box sensor", boxSensor);
            QObject::connect(boxSensor, &QLineEdit::textEdited, q, [this] { invalidate(); });
            cakeDevice->setEnabled(!model); boxDevice->setEnabled(!model); trackingId->setEnabled(!model); boxSensor->setReadOnly(bool(model));
            deviceColumns->addWidget(belts, 1);
        }
        QObject::connect(robotChoice, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this] { invalidate(); });
        QObject::connect(feedback, &QLineEdit::textEdited, q, [this] { invalidate(); });
        pickZ = number(form, "Pick Z (mm)", r.source.z, model ? -300 : -10000, model ? -220 : 10000,
                       "feederPickZ");
        placeZ = number(form, "Place Z (mm)", r.destination.z, model ? -300 : -10000,
                        model ? -220 : 10000, "feederPlaceZ");
        safeZ = number(form, "Safe Z (mm)", r.safeZ, model ? -210 : -10000, model ? -180 : 10000,
                       "feederSafeZ");
        tiltedPlane=new QCheckBox("Tilted work plane"); tiltedPlane->setObjectName("feederTiltedPlane");
        tiltedPlane->setChecked(r.tiltedPlane);
        tiltedPlane->setToolTip("Teach camera XYZ on the product contact plane and encoder XYZ. Local approach/retract follows the normal; W/U/V remain taught joint angles. In simulation this tilts the belt and makes the camera oblique.");
        form->addRow(tiltedPlane);
        QObject::connect(tiltedPlane,&QCheckBox::toggled,q,[this](bool enabled){
            if(model) {
                QString error;
                if(!model->setInclined(enabled,&error)) { QSignalBlocker guard(tiltedPlane); tiltedPlane->setChecked(!enabled); failure=error; return; }
                vision->setCameraConfiguration(CellSimulation::cameraConfig(cell->ProjectName));
                r.calibration={};
            }
            invalidate();
        });
        if(model && r.tiltedPlane) { model->setInclined(true); }
        safeZ->setToolTip("Height used for horizontal travel. Verify clearance above the feeder, "
                          "tray and gripper before hardware motion.");
        tool->addStretch();
        auto* tray = page();
        auto* trayTop = new QHBoxLayout;
        auto* trayForm = new QFormLayout;
        trayTop->addLayout(trayForm);
        rows = integer(trayForm, "Rows", r.destinationGrid.rows, 1, model ? 10 : 100, "feederRows");
        columns = integer(trayForm, "Columns", r.destinationGrid.columns, 1, model ? 10 : 100,
                          "feederColumns");
        pitchX = number(trayForm, "Pitch X (mm)", r.destinationGrid.dx, model ? 15 : .01, 10000,
                        "feederPitchX");
        pitchY = number(trayForm, "Pitch Y (mm)", r.destinationGrid.dy, model ? 15 : .01, 10000,
                        "feederPitchY");
        originX = number(trayForm, "First pocket X", r.destination.x, model ? 15 : -10000,
                         model ? 155 : 10000, "feederOriginX");
        originY = number(trayForm, "First pocket Y", r.destination.y, model ? -85 : -10000,
                         model ? 85 : 10000, "feederOriginY");
        cycles = integer(trayForm, packing ? "Boxes" : "Parts", r.cycles, 1, model ? 100 : 10000, "feederParts");
        scene = new SceneView(q);
        scene->model = model;
        scene->configuration = [this] { return read(); };
        trayTop->addWidget(scene, 1);
        tray->addLayout(trayTop, 1);
        auto* cal = page();
        calibrationStatus = new QLabel;
        calibrationStatus->setObjectName("feederCalibrationStatus");
        auto* calRow = new QHBoxLayout;
        calRow->addWidget(calibrationStatus, 1);
        auto* virtualSamples = new QPushButton("Use simulation measurements");
        virtualSamples->setObjectName("feederSimulationCalibrate");
        virtualSamples->setToolTip(
            "Solve known virtual camera, tool, contact and tray measurements, with independent "
            "checks. These records are restricted to this simulation cell.");
        virtualSamples->setVisible(bool(model));
        calRow->addWidget(virtualSamples);
        cal->addLayout(calRow);
        calibration = new AutomationCalibrationPanel(
            [this] { return read(); },
            [this](Automation::Recipe candidate, const QJsonObject& effects, QString* error)
            {
                if (busy())
                {
                    if (error)
                        *error = "Stop the job before changing calibration";
                    return false;
                }
                if (effects.contains("camera"))
                {
                    auto e = effects["camera"].toObject();
                    if (!vision->applyCalibrationGeometry(e["id"].toString(),
                                                          e["geometry"].toObject(), error))
                        return false;
                }
                if (effects.contains("encoder")) {
                    const auto e = effects["encoder"].toObject(); const auto profile = e["profile"].toObject();
                    QHash<QString,QVariant> values;
                    for (auto it = profile.begin(); it != profile.end(); ++it) values[e["id"].toString()+".Calibration."+it.key()] = it.value().toVariant();
                    VariableManager::instance().updateBatchScoped(cell->ProjectName, values);
                    QMetaObject::invokeMethod(cell->TrackingManagerInstance, "ReloadEncoderCalibration", Qt::BlockingQueuedConnection, Q_ARG(int, e["id"].toString().mid(7).toInt()));
                }
                r = candidate;
                r.calibrationContext = cell->automationCalibrationContext();
                persist();
                refresh();
                return true;
            },
            [this]
            {
                QJsonObject robots;
                for (int i = 0; i < cell->DeviceManagerInstance->Robots.size(); ++i)
                {
                    QJsonArray pose;
                    bool complete = true;
                    for (auto axis : {"X", "Y", "Z", "W", "U", "V"})
                    {
                        bool ok = false;
                        auto n = VariableManager::instance()
                                     .getVarScoped(cell->ProjectName,
                                                   QString("robot%1.%2").arg(i).arg(axis))
                                     .toDouble(&ok);
                        if (QString("XYZ").contains(axis) && !ok)
                            complete = false;
                        pose.append(ok ? QJsonValue(n) : QJsonValue());
                    }
                    if (complete)
                        robots[QString::number(i)] = pose;
                }
                return QJsonObject{{"robots", robots}};
            },
            q);
        calibration->setCameraFrameProvider([this](const QString& id) { return vision->calibrationFrame(id); });
        cal->addWidget(calibration, 1);
        QObject::connect(virtualSamples, &QPushButton::clicked, q,
                         [this]
                         {
                             QString error;
                             if (!q->calibrateSimulation(&error))
                                 failure = error;
                             else
                                 failure.clear();
                             refresh();
                         });
        auto* run = page();
        auto* controls = new QHBoxLayout;
        progress = new QLabel;
        progress->setObjectName("feederProgress");
        progress->setWordWrap(true);
        controls->addWidget(progress, 1);
        create = new QPushButton("Create program");
        create->setObjectName("feederCreate");
        start = new QPushButton("Run simulation");
        start->setObjectName("feederRun");
        start->setVisible(bool(model));
        UiTheme::setControlRole(start, "success");
        stop = new QPushButton("Stop");
        stop->setObjectName("feederStop");
        UiTheme::setControlRole(stop, "danger");
        reset = new QPushButton("Reset scene");
        reset->setObjectName("feederReset");
        reset->setToolTip("Load a fresh virtual batch or recover an interrupted simulation.");
        reset->setVisible(bool(model));
        controls->addWidget(create);
        controls->addWidget(start);
        controls->addWidget(stop);
        controls->addWidget(reset);
        run->addLayout(controls);
        runScene = new SceneView(q);
        runScene->model = model; runScene->liveScene = true;
        auto* runViews = new QHBoxLayout;
        runViews->addWidget(runScene, 2);
        runCamera = new QLabel("Waiting for camera…");
        runCamera->setObjectName("packingLiveCamera"); runCamera->setAlignment(Qt::AlignCenter);
        runCamera->setMinimumSize(230,160); runCamera->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Expanding);
        runCamera->hide(); runViews->addWidget(runCamera, 1);
        run->addLayout(runViews, 1);
        runScene->setVisible(bool(model));
        auto* sourceToggle = new QPushButton("G-Script");
        sourceToggle->setCheckable(true);
        sourceToggle->setObjectName("feederShowSource");
        auto* viewControls = new QHBoxLayout; viewControls->addWidget(sourceToggle);
        auto* cameraToggle = new QPushButton("Live camera"); cameraToggle->setCheckable(true); cameraToggle->setObjectName("packingShowCamera");
        viewControls->addWidget(cameraToggle);
        viewControls->addStretch();
        faultToggle = new QPushButton("Test faults");
        faultToggle->setObjectName("feederShowFaults");
        faultToggle->setCheckable(true);
        faultToggle->setVisible(bool(model));
        viewControls->addWidget(faultToggle);
        run->addLayout(viewControls);
        QObject::connect(cameraToggle,&QPushButton::toggled,runCamera,&QWidget::setVisible);
        program = new QPlainTextEdit;
        program->setObjectName("feederProgramPreview");
        program->setReadOnly(true);
        program->setPlaceholderText(
            "Create a program after checking camera, tool, tray and calibration.");
        program->hide();
        run->addWidget(program, 1);
        QObject::connect(sourceToggle, &QPushButton::toggled, program, &QWidget::setVisible);
        auto* faults = new QHBoxLayout;
        faults->setContentsMargins(0, 0, 0, 0);
        auto faultItems = packing ? QList<QPair<QString,QString>>{{"Miss grip", "grip"}, {"Camera", "camera"}, {"Encoder", "encoder"}, {"Sensor stuck", "sensor"}, {"No boxes", "boxes"}} : QList<QPair<QString, QString>>{{"Miss next grip", "grip"},
                                                               {"Camera offline", "camera"},
                                                               {"Empty feeder", "empty"},
                                                               {"Jam feeder", "jam"}};
        for (const auto& item : faultItems) {
            auto* b = new QPushButton(item.first);
            b->setObjectName("feederFault_" + item.second);
            b->setCheckable(item.second == "camera" || item.second == "jam" || item.second == "encoder" || item.second == "sensor" || item.second == "boxes");
            faults->addWidget(b);
            if (b->isCheckable())
                QObject::connect(b, &QPushButton::toggled, q,
                                 [this, name = item.second](bool checked)
                                 {
                                     if (model)
                                     {
                                         model->fault(name, checked);
                                         refresh();
                                     }
                                 });
            else
                QObject::connect(b, &QPushButton::clicked, q,
                                 [this, name = item.second]
                                 {
                                     if (model)
                                     {
                                         model->fault(name);
                                         refresh();
                                     }
                                 });
        }
        faults->addStretch();
        auto* faultsWidget = new QWidget;
        faultsWidget->setLayout(faults);
        faultsWidget->hide();
        QObject::connect(faultToggle, &QPushButton::toggled, faultsWidget, &QWidget::setVisible);
        QObject::connect(faultToggle, &QPushButton::toggled, q, [this] { refresh(); });
        run->addWidget(faultsWidget);
        QObject::connect(create, &QPushButton::clicked, q,
                         [this]
                         {
                             QString error;
                             if (!q->createProgram(&error))
                                 failure = error;
                             else
                                 failure.clear();
                             refresh();
                         });
        QObject::connect(start, &QPushButton::clicked, q,
                         [this]
                         {
                             QString error;
                             if (!q->runProgram(&error))
                                 failure = error;
                             else
                                 failure.clear();
                             refresh();
                         });
        QObject::connect(stop, &QPushButton::clicked, q,
                         [this]
                         {
                             cell->stopCustomerCell();
                             refresh();
                         });
        QObject::connect(
            reset, &QPushButton::clicked, q,
            [this]
            {
                const bool needsReview = cell->recoveryStatus()["required"].toBool() ||
                                         (model && model->snapshot()["held"].toBool());
                if (needsReview &&
                    QMessageBox::question(q, "Reset simulation",
                                          packing ? "Return any held virtual cake, clear the box station and resolve the interrupted simulation cycle?" : "Return the held virtual part, empty the virtual tray and resolve the interrupted simulation cycle?",
                                          QMessageBox::Yes | QMessageBox::Cancel,
                                          QMessageBox::Cancel) != QMessageBox::Yes)
                    return;
                QString error;
                if (!q->resetSimulation(needsReview, &error))
                    failure = error;
                refresh();
            });
        message = new QLabel;
        message->setObjectName("feederIssue");
        message->setWordWrap(true);
        root->addWidget(message);
        auto* footer = new QHBoxLayout;
        auto* advanced = new QPushButton("Advanced…");
        advanced->setObjectName("feederAdvanced");
        advanced->setToolTip(packing ? "Edit box debounce, settle time, exchange timeout, belt direction and detailed recipe settings." : "Open the complete automation recipe editor for pattern packing with a stationary pickup.");
        footer->addWidget(advanced);
        footer->addStretch();
        back = new QPushButton("Back");
        back->setObjectName("feederBack");
        next = new QPushButton("Next");
        next->setObjectName("feederNext");
        UiTheme::setControlRole(next, "primary");
        operate = new QPushButton("Open Operate");
        operate->setObjectName("feederOpenOperate");
        footer->addWidget(back);
        footer->addWidget(next);
        footer->addWidget(operate);
        root->addLayout(footer);
        QObject::connect(operate, &QPushButton::clicked, q, [this] {
            if (busy())
                return;
            if (auto* main = qobject_cast<MainWindow*>(cell->window())) {
                if (auto* workspace = main->findChild<CustomerWorkspace*>())
                    workspace->selectCell(cell->ProjectName);
                main->SetDefaultPage(MainWindow::PAGE_OPERATOR);
                q->accept();
            }
        });
        QObject::connect(advanced, &QPushButton::clicked, q,
                         [this]
                         {
                             persist();
                             q->close();
                             cell->ShowAutomationSetup();
                         });
        QObject::connect(back, &QPushButton::clicked, q,
                         [this] { show(pages->currentIndex() - 1); });
        QObject::connect(next, &QPushButton::clicked, q,
                         [this] { show(pages->currentIndex() + 1); });
        bindCamera();
        QObject::connect(cameraChoice, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this]
                         {
                             if (applying)
                                 return;
                             bindCamera();
                             invalidate();
                         });
        for (auto* button : q->findChildren<QPushButton*>())
            button->setAutoDefault(false);
        persist();
        auto restored = read();
        restored.dryRun = false;
        const auto built = Automation::compile(restored);
        if (built.valid())
            for (int i = 0; i < cell->GcodeScripts.size(); ++i)
                if (cell->GcodeScripts[i]->GetGcodeScript() == built.programs.first().source)
                {
                    worker = i;
                    program->setPlainText(built.programs.first().source);
                    break;
                }
        timer.setInterval(100);
        QObject::connect(&timer, &QTimer::timeout, q, [this] { refresh(); });
        timer.start();
        show(worker >= 0 || cell->recoveryStatus()["required"].toBool() ? 4 : 0);
        refresh();
    }
    bool busy() const
    {
        return cell->customerStatus()["runningPrograms"].toInt() > 0;
    }
    VisionCameraSession* session() const
    {
        for (auto* s : vision->findChildren<VisionCameraSession*>())
            if (s->config().id == r.camera)
                return s;
        return nullptr;
    }
    void bindCamera()
    {
        r.camera = cameraChoice->currentData().toString();
        auto* camera = session();
        if (!camera || observedCamera != camera) {
            QObject::disconnect(frameConnection);
            observedCamera = camera;
            cameraImage->setText("Waiting for camera…");
            runCamera->setText("Waiting for camera…");
            if (camera) {
                frameConnection = QObject::connect(camera, &VisionCameraSession::resultReady, q,
                    [this](const MultiVision::Result& result) {
                        if (result.cameraId != r.camera || result.image.isNull())
                            return;
                        QImage image = result.image;
                        QPainter painter(&image);
                        painter.setPen(QPen(QColor("#50d99b"), 2));
                        for (const auto& object : result.tracks) {
                            painter.drawRect(object.box);
                            painter.drawText(object.box.topLeft() - QPointF(0, 4),
                                             QString::number(object.uid));
                        }
                        painter.end();
                        const auto frame = QPixmap::fromImage(image);
                        cameraImage->setPixmap(frame.scaled(cameraImage->size(), Qt::KeepAspectRatio,
                                                            Qt::SmoothTransformation));
                        if (runCamera->isVisible())
                            runCamera->setPixmap(frame.scaled(runCamera->size(), Qt::KeepAspectRatio,
                                                             Qt::SmoothTransformation));
                    });
            }
        }
        if (camera) {
            const QSignalBlocker blocker(threshold);
            threshold->setValue(camera->config().threshold);
            if (!camera->running())
                camera->start();
        }
    }
    QSpinBox* integer(QFormLayout* form, const QString& label, int value, int low, int high,
                      const QString& name)
    {
        auto* w = new QSpinBox;
        w->setRange(low, high);
        w->setValue(value);
        w->setObjectName(name);
        form->addRow(label, w);
        QObject::connect(w, qOverload<int>(&QSpinBox::valueChanged), q, [this] { invalidate(); });
        return w;
    }
    QDoubleSpinBox* number(QFormLayout* form, const QString& label, double value, double low,
                           double high, const QString& name)
    {
        auto* w = new QDoubleSpinBox;
        w->setRange(low, high);
        w->setDecimals(2);
        w->setValue(value);
        w->setObjectName(name);
        form->addRow(label, w);
        QObject::connect(w, qOverload<double>(&QDoubleSpinBox::valueChanged), q,
                         [this] { invalidate(); });
        return w;
    }
    Automation::Recipe read()
    {
        auto value = r;
        value.sourceZone = {minX->value(), maxX->value(), minY->value(), maxY->value()};
        value.algorithm = algorithm->currentText();
        value.safeZ = safeZ->value();
        value.tiltedPlane=tiltedPlane && tiltedPlane->isChecked();
        value.camera = cameraChoice->currentData().toString();
        value.robot = robotChoice->currentData().toInt();
        value.tools[0].on = QString("M03 D%1").arg(gripperOutput->value());
        value.tools[0].off = QString("M05 D%1").arg(gripperOutput->value());
        value.tools[0].feedback = feedback->text().trimmed();
        value.feederEnabled = !packing;
        if (packing && boxSensor) {
            value.indexedBoxes = true; value.cakeConveyor = cakeDevice->value(); value.boxConveyor = boxDevice->value();
            value.inputBelt.tracking = trackingId->value(); value.cakeSpeed = cakeSpeed->value(); value.boxSpeed = boxSpeed->value();
            value.boxSensor = boxSensor->text().trimmed();
        }
        value.feederOn = QString("M03 D%1").arg(feederOutput->value());
        value.feederOff = QString("M05 D%1").arg(feederOutput->value());
        value.feederPulseMs = pulse->value();
        value.feederSettleMs = settle->value();
        value.source.z = pickZ->value();
        value.destination.z = placeZ->value();
        value.destination.x = originX->value();
        value.destination.y = originY->value();
        value.destinationGrid.rows = rows->value();
        value.destinationGrid.columns = columns->value();
        value.destinationGrid.dx = pitchX->value();
        value.destinationGrid.dy = pitchY->value();
        value.cycles = cycles->value();
        value.calibrationContext = cell->automationCalibrationContext();
        return value;
    }
    void persist()
    {
        r = read();
        VariableManager::instance().setAutomationDraft(cell->ProjectName, r.toJson());
    }
    void invalidate()
    {
        if (applying)
            return;
        worker = -1;
        persist();
        failure.clear();
        refresh();
    }
    void show(int index)
    {
        index = qBound(0, index, 4);
        if (index != pages->currentIndex())
            failure.clear();
        pages->setCurrentIndex(index);
        for (int i = 0; i < steps.size(); ++i)
            steps[i]->setChecked(i == index);
        if (index == 3)
            calibration->refresh();
        refresh();
    }
    QString issue(int index)
    {
        auto value = read();
        if (index == 0 || index == 4)
        {
            auto* s = session();
            if (!s)
                return "Add a camera in Detector…";
            auto status = vision->scriptBridge()->cameraStatus(value.camera);
            if (!status["Ready"].toBool())
                return status["Reason"].toString();
            auto c = s->config();
            const bool enabled = value.algorithm == "Blob"       ? c.blobs
                                 : value.algorithm == "Circle"   ? c.circles
                                 : value.algorithm == "Template" ? c.templates
                                 : value.algorithm == "YOLO"     ? c.yolo
                                                                 : value.algorithm == "External" ? c.external.value("enabled").toBool() : c.qr;
            if (!enabled)
                return "Enable " + value.algorithm + " in Detector…";
            if (value.sourceZone.minX >= value.sourceZone.maxX ||
                value.sourceZone.minY >= value.sourceZone.maxY)
                return "Set a valid pickup region";
        }
        if (index >= 1 && packing && value.cakeConveyor == value.boxConveyor) return "Choose separate cake and box conveyors";
        if (index >= 1 && packing && value.boxSensor.isEmpty()) return "Bind the box presence input";
        if (index >= 1 && !packing && value.tools[0].on == value.feederOn)
            return "Select separate gripper and feeder outputs";
        if (index >= 1 && value.tools[0].feedback.isEmpty() && !value.allowTimedGrip)
            return "Enter grip feedback, or explicitly enable timed grip in Advanced…";
        if (index >= 2)
        {
            QString error;
            if (!packing && value.cycles > value.destinationGrid.rows * value.destinationGrid.columns)
                return "Parts exceed tray capacity";
            if (model && !busy() && !model->configureTray(value, &error))
                return error;
        }
        if (index >= 3)
        {
            auto missing = Automation::Calibration::pending(value);
            if (!missing.isEmpty())
                return QString("%1 calibration checks remaining").arg(missing.size());
        }
        return {};
    }
    void refresh()
    {
        const bool running = busy();
        const int step = pages->currentIndex();
        const auto snapshot = model ? model->snapshot() : QJsonObject{};
        const bool recovery = cell->recoveryStatus()["required"].toBool();
        const bool ready = cell->cellStateName() == "Ready";
        const bool needsReset = model && (recovery || snapshot["held"].toBool() ||
                                          snapshot["totalPlaced"].toInt() > 0 || !ready);
        const auto value = read();
        const auto status = vision->scriptBridge()->cameraStatus(value.camera);
        cameraStatus->setText(QString("%1 · %2 tracked parts")
                                  .arg(status["State"].toString())
                                  .arg(status["Count"].toInt()));
        cameraStatus->setToolTip(status["Reason"].toString());
        const auto remaining = Automation::Calibration::pending(value);
        calibrationStatus->setText(remaining.isEmpty()
                                       ? "Calibration checked"
                                       : QString("%1 checks remaining").arg(remaining.size()));
        const auto runIssue = running ? QString() : issue(4);
        const auto stepIssue = step == 4 ? runIssue : issue(step);
        QString problem = failure.isEmpty() ? stepIssue : failure;
        if (recovery && step == 4) {
            const auto reason = cell->cellFaultReason();
            problem = (reason.isEmpty() ? QString("Interrupted simulation") : reason) + " · Recover scene to restart";
        }
        if (!running && step == 4 && problem.isEmpty() && !ready) {
            problem = cell->cellFaultReason();
            if (problem.isEmpty()) problem = "Cell stopped";
            problem += model ? " · Reset scene to restart" : " · Check the cell status in Operate";
        }
        if (wasBusy && !running)
        {
            const auto state = worker >= 0 && worker < cell->GcodeScripts.size()
                                   ? cell->GcodeScripts[worker]->State()
                                   : GcodeScript::ExecutionState::Idle;
            if (state == GcodeScript::ExecutionState::Faulted)
                failure = cell->cellFaultReason();
        }
        wasBusy = running;
        message->setText(step == 3 && problem.endsWith("calibration checks remaining") ? QString() : problem);
        message->setToolTip(problem);
        message->setProperty("statusRole", problem.isEmpty() ? "success" : "warning");
        next->setVisible(step < 4);
        next->setEnabled(!running && stepIssue.isEmpty());
        back->setEnabled(!running && step > 0);
        operate->setVisible(step == 4 && qobject_cast<MainWindow*>(cell->window()));
        operate->setEnabled(!running);
        create->setEnabled(!running && remaining.isEmpty() && runIssue.isEmpty());
        create->setText(worker >= 0 ? "Update program" : "Create program");
        start->setEnabled(!running && runIssue.isEmpty() && ready && worker >= 0 && !needsReset);
        start->setVisible(model && !needsReset);
        q->findChild<QPushButton*>("feederAdvanced")->setEnabled(!running);
        stop->setVisible(running);
        stop->setEnabled(running);
        reset->setVisible(model && !running && (needsReset || faultToggle->isChecked()));
        reset->setEnabled(!running);
        reset->setText(recovery || snapshot["held"].toBool() ? "Recover scene" : "Reset scene");
        start->setToolTip(packing ? "Run the saved program with moving cakes, encoder tracking and sensor-indexed boxes. Reset the scene before starting a new batch." : "Run the saved G-Script against virtual devices. Reset the scene to load an empty tray for another batch.");
        if (!running && !start->isEnabled()) {
            if (!problem.isEmpty()) start->setToolTip(problem);
            else if (worker < 0) start->setToolTip("Create and save the program first");
            else start->setToolTip("Reset the scene to load an empty tray or a new box batch");
        }
        for (int i = 0; i < 4; ++i)
        {
            steps[i]->setEnabled(!running);
            pages->widget(i)->setEnabled(!running);
        }
        if (model)
        {
            mode->setText(value.tiltedPlane ? "SIMULATION · TILTED" : "SIMULATION");
            progress->setText(
                QString("%1 / %2 placed%3")
                    .arg(snapshot["placed"].toInt())
                    .arg(value.cycles)
                    .arg(running ? " · Running"
                                 : (snapshot["placed"].toInt() >= value.cycles
                                        ? " · Complete"
                                        : (worker >= 0 ? " · Saved" : " · Create program"))));
            if (packing) progress->setText(QString("%1 / %2 boxes · %3 / %4 cakes%5")
                .arg(snapshot["boxesCompleted"].toInt()).arg(value.cycles)
                .arg(snapshot["placed"].toInt()).arg(snapshot["capacity"].toInt())
                .arg(running ? (snapshot["boxSpeed"].toDouble() > 0 ? " · Exchanging" : " · Filling") : snapshot["boxesCompleted"].toInt() >= value.cycles ? " · Complete" : ""));
            if (packing && snapshot["boxesCompleted"].toInt() >= value.cycles && !running)
                progress->setText(QString("%1 / %2 boxes · %3 cakes · Complete").arg(snapshot["boxesCompleted"].toInt()).arg(value.cycles).arg(snapshot["totalPlaced"].toInt()));
            scene->update();
            runScene->update();
        }
        else
        {
            scene->update();
            progress->setText(running
                                  ? "Running"
                                  : (worker >= 0 ? "Saved · ready in Operate" : "Ready to create"));
        }
    }
};
FeederTrayDialog::FeederTrayDialog(RobotWindow* cell)
    : QDialog(cell), d(std::make_unique<Impl>(this, cell))
{
}
FeederTrayDialog::~FeederTrayDialog() = default;
void FeederTrayDialog::resumeSetup()
{
    const auto camera = d->r.camera;
    {
        const QSignalBlocker cameras(d->cameraChoice);
        d->cameraChoice->clear();
        for (auto* session : d->vision->findChildren<VisionCameraSession*>())
            d->cameraChoice->addItem(session->config().name, session->config().id);
        d->cameraChoice->setCurrentIndex(d->cameraChoice->findData(camera));
        if (d->cameraChoice->currentIndex() < 0 && d->cameraChoice->count() > 0)
            d->cameraChoice->setCurrentIndex(0);
    }
    d->bindCamera();
    if (d->r.camera != camera)
        d->invalidate();
    d->calibration->refresh();
    d->refresh();
    show();
    raise();
    activateWindow();
}
void FeederTrayDialog::showRunStep()
{
    d->show(4);
}
Automation::Recipe FeederTrayDialog::recipe() const
{
    return d->read();
}
bool FeederTrayDialog::calibrateSimulation(QString* error)
{
    if (!d->model || d->busy())
    {
        if (error)
            *error = "Stop a simulation cell before loading virtual measurements";
        return false;
    }
    auto r = d->read();
    QString message;
    for (int round = 0; round < 3; ++round)
        for (const auto& task : Automation::Calibration::tasks(r))
        {
            const auto actual = Automation::Calibration::tasks(r);
            Automation::Calibration::Task current;
            for (const auto& t : actual)
                if (t.key == task.key)
                    current = t;
            if (Automation::Calibration::status(current, r.calibration[current.key].toObject()) ==
                "Ready")
                continue;
            QJsonObject effects;
            if (!Automation::Calibration::apply(r, current, measuredRecord(current), &effects,
                                                &message))
            {
                if (error)
                    *error = current.title + ": " + message;
                return false;
            }
            if (effects.contains("camera"))
            {
                auto c = effects["camera"].toObject();
                if (!d->vision->applyCalibrationGeometry(c["id"].toString(),
                                                         c["geometry"].toObject(), &message))
                {
                    if (error)
                        *error = message;
                    return false;
                }
            }
            if (effects.contains("encoder")) {
                const auto e = effects["encoder"].toObject(); const auto profile = e["profile"].toObject();
                QHash<QString,QVariant> values;
                for (auto it = profile.begin(); it != profile.end(); ++it) values[e["id"].toString()+".Calibration."+it.key()] = it.value().toVariant();
                VariableManager::instance().updateBatchScoped(d->cell->ProjectName, values);
                QMetaObject::invokeMethod(d->cell->TrackingManagerInstance, "ReloadEncoderCalibration", Qt::BlockingQueuedConnection, Q_ARG(int, e["id"].toString().mid(7).toInt()));
            }
            r.calibrationContext = d->cell->automationCalibrationContext();
        }
    const auto pending = Automation::Calibration::pending(r);
    if (!pending.isEmpty())
    {
        if (error)
            *error = pending.join("; ");
        return false;
    }
    d->r = r;
    d->persist();
    d->calibration->refresh();
    d->refresh();
    return true;
}
bool FeederTrayDialog::createProgram(QString* error)
{
    if (d->busy())
    {
        if (error)
            *error = "Stop the job before creating a program";
        return false;
    }
    auto r = d->read();
    r.dryRun = false;
    if (!d->issue(4).isEmpty())
    {
        if (error)
            *error = d->issue(4);
        return false;
    }
    const auto build = Automation::compile(r);
    if (!build.valid())
    {
        if (error)
            *error = build.errors.join('\n');
        return false;
    }
    d->worker = d->cell->installAutomationPrograms(build, error);
    if (d->worker < 0)
        return false;
    d->r = r;
    d->persist();
    if (!VariableManager::instance().saveNow(error))
        return false;
    if (auto* operate = d->cell->window()->findChild<CustomerWorkspace*>())
        if (!operate->prepareGeneratedJob(d->cell->ProjectName, d->worker, d->packing ? "Conveyor → Box" : "Feeder → Tray", error))
            return false;
    d->program->setPlainText(build.programs.first().source);
    d->refresh();
    return true;
}
bool FeederTrayDialog::runProgram(QString* error)
{
    if (!d->model || d->worker < 0)
    {
        if (error)
            *error = "Create and save the simulation program first";
        return false;
    }
    if (d->model->snapshot()["totalPlaced"].toInt() > 0)
    {
        if (error)
            *error = d->packing ? "Reset the scene to start a new box batch" : "Reset the scene or load an empty tray before restarting";
        return false;
    }
    return d->cell->startCustomerPrograms({d->worker}, error);
}

bool FeederTrayDialog::resetSimulation(bool confirmRecovery, QString* error)
{
    auto fail = [error](QString text)
    {
        if (error)
            *error = text;
        return false;
    };
    if (!d->model || d->busy())
        return fail("Stop the simulation before resetting the scene");
    const auto recovery = d->cell->recoveryStatus();
    if ((recovery["required"].toBool() || d->model->snapshot()["held"].toBool()) &&
        !confirmRecovery)
        return fail("Confirm recovery of the interrupted virtual cycle");
    if (!recovery["error"].toString().isEmpty())
        return fail("Repair checkpoint storage in Recovery before resetting");
    d->model->fault("release");
    if (!d->model->reset(error))
        return false;
    if (recovery["required"].toBool())
    {
        QJsonObject decisions;
        for (auto row : recovery["pending"].toArray())
            decisions[row.toObject()["id"].toString()] = "removed";
        if (!d->cell->reconcileRecovery(
                qint64(recovery["revision"].toDouble()), decisions, "Simulation operator",
                "Reset virtual feeder and tray; cleared virtual interrupted parts", false, error))
            return false;
    }
    else if (!d->cell->resetCellFault(true, error))
        return false;
    if (d->cell->cellStateName() == "Recovering" && !d->cell->resetCellFault(true, error))
        return false;
    if (d->packing) {
        VariableManager::instance().updateBatchScoped(d->cell->ProjectName, {{"Sim.BoxPresent", 0}, {"Sim.Grip", 0}}, VariableManager::Persistence::Runtime);
        d->vision->scriptBridge()->invalidateEncoder(d->r.inputBelt.tracking);
    }
    if (auto* s = d->session())
        s->resetTracks();
    for (auto* b : findChildren<QPushButton*>())
        if (b->objectName().startsWith("feederFault_"))
            b->setChecked(false);
    d->failure.clear();
    d->refresh();
    return true;
}
