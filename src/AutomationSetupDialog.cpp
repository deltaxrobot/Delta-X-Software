#include "AutomationSetupDialog.h"
#include "VariableManager.h"
#include "AutomationCalibration.h"
#include "AutomationCalibrationPanel.h"
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
QJsonValue at(const QJsonObject& o, const QString& path)
{
    const int dot = path.indexOf('.');
    return dot < 0 ? o[path] : at(o[path.left(dot)].toObject(), path.mid(dot + 1));
}
void put(QJsonObject& o, const QString& path, const QJsonValue& value)
{
    const int dot = path.indexOf('.');
    if (dot < 0)
    {
        o[path] = value;
        return;
    }
    auto nested = o[path.left(dot)].toObject();
    put(nested, path.mid(dot + 1), value);
    o[path.left(dot)] = nested;
}
struct Column
{
    QString key, label;
    bool number = false, integer = false;
    double minimum = -1000000, maximum = 1000000;
};
} // namespace
struct AutomationSetupDialog::Impl
{
    AutomationSetupDialog* q;
    QString project;
    QJsonArray cameras;
    QStringList variables;
    Automation::Recipe current = Automation::defaults(Automation::Kind::Fixed);
    Automation::Build built;
    QMap<int, Automation::Recipe> drafts;
    bool applying = false;
    QListWidget* catalog;
    QTabWidget* tabs;
    QLabel* description;
    QPlainTextEdit* issues;
    QPlainTextEdit* preview;
    QComboBox* program;
    QComboBox* workerView;
    QWidget* sidebar;
    QPushButton *allWorkflows, *measure;
    QPushButton* generate;
    QTimer timer;
    AutomationCalibrationPanel* calibrationPanel = nullptr;
    std::function<QJsonObject()> liveContext, measurements;
    std::function<bool(const QJsonObject&, QString*)> applyHardware;
    QMap<QString, QWidget*> fields;
    QMap<QString, QFormLayout*> forms;
    QMap<QString, QWidget*> groups;
    QMap<QString, QTableWidget*> tables;
    QMap<QString, QVector<Column>> columns;
    QMap<QString, int> pages;

    Impl(AutomationSetupDialog* owner, const QString& p, const QJsonArray& c,
         const QStringList& vars)
        : q(owner), project(p), cameras(c), variables(vars)
    {
        q->setWindowTitle("Automation Setup");
        q->setObjectName("automationSetupDialog");
        q->resize(1120, 790);
        q->setMinimumSize(880, 620);
        auto* root = new QVBoxLayout(q);
        auto* toolbar = new QHBoxLayout;
        auto* title = new QLabel("Automation Setup", q);
        QFont font = title->font();
        font.setPointSize(font.pointSize() + 4);
        font.setBold(true);
        title->setFont(font);
        toolbar->addWidget(title);
        toolbar->addStretch();
        allWorkflows = new QPushButton("All workflows",q);
        allWorkflows->hide();
        toolbar->addWidget(allWorkflows);
        auto* load = new QPushButton("Open", q);
        auto* save = new QPushButton("Save", q);
        load->setObjectName("automationOpenRecipe");
        save->setObjectName("automationSaveRecipe");
        load->setToolTip("Open a recipe JSON. Imports always enable Logic preview.");
        save->setToolTip("Save this recipe, calibration measurements and results as JSON.");
        toolbar->addWidget(load);
        toolbar->addWidget(save);
        root->addLayout(toolbar);
        auto* splitter = new QSplitter(q);
        root->addWidget(splitter, 1);
        sidebar = new QWidget(splitter);
        auto* side = new QVBoxLayout(sidebar);
        side->setContentsMargins(0, 0, 8, 0);
        auto* search = new QLineEdit(sidebar);
        search->setPlaceholderText("Find a workflow…");
        side->addWidget(search);
        QObject::connect(allWorkflows,&QPushButton::clicked,q,[this,search] {
            sidebar->show();
            allWorkflows->hide();
            measure->hide();
            generate->setText("Create programs");
            search->setFocus();
        });
        catalog = new QListWidget(sidebar);
        catalog->setObjectName("automationCatalog");
        for (const auto& entry : Automation::catalog())
            catalog->addItem(entry.name);
        side->addWidget(catalog);
        sidebar->setMinimumWidth(230);
        auto* detail = new QWidget(splitter);
        auto* body = new QVBoxLayout(detail);
        body->setContentsMargins(0, 0, 0, 0);
        description = new QLabel(detail);
        description->setWordWrap(true);
        body->addWidget(description);
        tabs = new QTabWidget(detail);
        body->addWidget(tabs, 1);
        auto page = [&](const QString& key, const QString& title)
        {
            auto* content = new QWidget;
            auto* layout = new QVBoxLayout(content);
            layout->setAlignment(Qt::AlignTop);
            auto* scroll = new QScrollArea;
            scroll->setWidgetResizable(true);
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidget(content);
            pages[key] = tabs->addTab(scroll, title);
            return layout;
        };
        auto group = [&](QVBoxLayout* layout, const QString& key, const QString& title)
        {
            auto* box = new QGroupBox(title);
            auto* form = new QFormLayout(box);
            form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            layout->addWidget(box);
            groups[key] = box;
            forms[key] = form;
        };
        auto* cell = page("cell", "Cell");
        group(cell, "cell", "Program");
        text("cell", "name", "Recipe name");
        integer("cell", "robot", "Robot ID", 0, 999);
        integer("cell", "axes", "Axes", 3, 6);
        integer("cell", "cycles", "Cycles / parts", 1, 10000);
        number("cell", "safeZ", "Safe Z (mm)");
        boolean("cell", "tiltedPlane", "Tilted work plane");
        fields["tiltedPlane"]->setToolTip("Teach camera XYZ and encoder XYZ on the product contact plane. Approach and retract follow the plane normal. W/U/V remain taught joint angles; this does not solve tool orientation.");
        number("cell", "approachMm", "Approach (mm)");
        number("cell", "travelFeed", "Travel feed", 1, 1000000);
        number("cell", "processFeed", "Process feed", 1, 1000000);
        integer("cell", "attempts", "Attempts", 1, 20);
        integer("cell", "timeoutMs", "Timeout (ms)", 20, 120000);
        integer("cell", "settleMs", "Tool settle (ms)", 0, 10000);
        boolean("cell", "dryRun", "Logic preview");

        boolean("cell", "allowTimedGrip", "Timed grip");
        auto* input = page("input", "Pickup");
        group(input, "source", "Pickup pose");
        poseFields("source", "source");
        group(input, "sourceGrid", "Input grid");
        gridFields("sourceGrid", "sourceGrid");
        group(input, "sourceVision", "Object Detector");
        camera("sourceVision", "camera", "Camera");
        combo("sourceVision", "algorithm", "Algorithm", {"Blob", "Circle", "Template", "YOLO", "QR", "External"});
        integer("sourceVision", "classId", "Class (-1 = any)", -1, 10000);
        number("sourceVision", "confidence", "Minimum confidence", 0, 1);
        zoneFields("sourceVision", "sourceZone");
        group(input,"indexedBoxes","Box indexing");
        boolean("indexedBoxes","indexedBoxes","Pack indexed boxes");
        integer("indexedBoxes","cakeConveyor","Cake conveyor",0,31);
        integer("indexedBoxes","boxConveyor","Box conveyor",0,31);
        number("indexedBoxes","cakeSpeed","Cake speed (mm/s)");
        number("indexedBoxes","boxSpeed","Box speed (mm/s)");
        text("indexedBoxes","boxSensor","Box sensor variable");
        integer("indexedBoxes","boxDebounceMs","Debounce (ms)",20,1000);
        integer("indexedBoxes","boxSettleMs","Stop settle (ms)",0,5000);
        integer("indexedBoxes","boxTimeoutMs","Exchange timeout (ms)",200,120000);
        group(input,"feeder","Vibratory feeder");
        boolean("feeder","feederEnabled","Refill when empty");
        text("feeder","feederOn","Feeder ON");
        text("feeder","feederOff","Feeder OFF");
        integer("feeder","feederPulseMs","Pulse (ms)",20,10000);
        integer("feeder","feederSettleMs","Settle (ms)",50,10000);
        group(input, "inputBelt", "Input conveyor");
        beltFields("inputBelt", "inputBelt");
        auto* output = page("output", "Output");
        group(output, "destination", "Place pose");
        poseFields("destination", "destination");
        group(output, "destinationGrid", "Output pattern");
        gridFields("destinationGrid", "destinationGrid");
        group(output, "targetVision", "Moving / detected output slots");
        camera("targetVision", "targetCamera", "Slot camera");
        zoneFields("targetVision", "targetZone");
        group(output,"pockets","Encoder boxes");
        boolean("pockets","movingPockets","Moving fixed-pitch boxes");
        boolean("pockets","runContinuously","Run until stopped");
        fields["runContinuously"]->setToolTip("Workers wait through normal gaps in spoons or boxes. Health faults still stop the cell. Dry-run preview remains limited to Cycles.");
        number("pockets","pocketPitch","Box pitch (mm)",1,100000);
        number("pockets","pocketDatum","Reference encoder (mm)");
        number("pockets","pocketX","Reference X (mm)");number("pockets","pocketY","Reference Y (mm)");
        number("pockets","pocketTravel","Tracked travel (mm)",1,100000);
        number("pockets","outputMaxSpeed","Maximum speed (mm/s)",.1,10000);
        fields["movingPockets"]->setToolTip("One source camera, two independent encoders. One empty box per mechanically fixed pocket, one spoon per box. Teach the output conveyor frame for every robot. Register phase with both belts stopped before each run; missing boxes need an additional presence sensor.");
        fields["pocketDatum"]->setToolTip("Commissioning encoder reading for box 0. Before each run, align an empty reference box at the physical datum and run Register empty box phase; the current stopped encoder reading becomes the run reference without resetting its count.");
        group(output,"beltControls","Belt drives");
        boolean("beltControls","controlBelts","Generate belt controls");
        text("beltControls","inputDriveDevice","Input device");text("beltControls","inputDriveOn","Input ON");text("beltControls","inputDriveOff","Input OFF");
        text("beltControls","outputDriveDevice","Output device");text("beltControls","outputDriveOn","Output ON");text("beltControls","outputDriveOff","Output OFF");
        fields["controlBelts"]->setToolTip("Create Start belts / Stop belts programs. For relay outputs choose robotN with M03 Dn / M05 Dn (or M6 Dn). Belt outputs must be separate from grippers. Cell Stop also turns off these configured belt outputs while retaining a held part.");
        group(output, "outputBelt", "Output conveyor");
        beltFields("outputBelt", "outputBelt");
        group(output, "verification", "Post-place inspection");
        camera("verification", "verifyCamera", "Verification camera");
        auto* io = page("io", "Tool / I/O");
        auto* presets = new QHBoxLayout;
        auto* protocol = new QComboBox;
        protocol->addItems({"UI / legacy: M03 / M05", "Delta X3: M3 / M6"});
        auto* port = new QSpinBox;
        port->setRange(0, 32);
        port->setPrefix("D");
        auto* applyPort = new QPushButton("Set selected channel");
        presets->addWidget(protocol);
        presets->addWidget(port);
        presets->addWidget(applyPort);
        io->addLayout(presets);
        table(io, "tools",
              {{"on", "ON command"},
               {"off", "OFF command"},
               {"feedback", "Grip signal"},
               {"dx", "Offset X", true},
               {"dy", "Offset Y", true},
               {"dz", "Offset Z", true}});
        auto* ioHint = new QLabel("Commands go to the selected robot. Grip signal: 1 = held, 0 = "
                                  "released. Offsets are in the robot frame at fixed orientation.");
        ioHint->setWordWrap(true);
        io->addWidget(ioHint);
        group(io, "handshake", "Station handshakes");
        text("handshake", "inputReady", "Input ready", true);
        text("handshake", "outputReady", "Output ready", true);
        group(io, "machine", "Machine interface");
        text("machine", "machineReady", "Machine ready", true);
        text("machine", "machineDone", "Machine done", true);
        text("machine", "machineDevice", "Device ID");
        text("machine", "machineCommand", "Start command");
        group(io, "angle", "External angle (optional)");
        text("angle", "angleVariable", "Angle in robot frame (°)", true);
        text("angle", "angleUidVariable", "Matching object UID", true);
        for (const auto& key : {"angleVariable", "angleUidVariable"})
            fields[key]->setToolTip("Leave both empty to use the claimed object's Angle. Enable "
                                   "Angle on a Blob/QR camera and measure Angle → W. Blob axes "
                                   "are ambiguous by 180 degrees; use a directed marker/adapter "
                                   "for asymmetric parts.");
        group(io, "barcode", "External code (optional)");
        text("barcode", "barcodeVariable", "Decoded code", true);
        text("barcode", "barcodeUidVariable", "Matching object UID", true);
        for (const auto& key : {"barcodeVariable", "barcodeUidVariable"})
            fields[key]->setToolTip("Leave both empty to route the QR payload attached to the "
                                   "claimed UID. Choose QR in Pickup. External readers must "
                                   "publish both code and matching object UID.");
        auto* rows = page("jobs", "Destinations");
        table(rows, "jobs",
              {{"type", "Class", true, true, -1, 10000},
               {"quantity", "Qty", true, true, 1, 1000},
               {"code", "Code"},
               {"destination.x", "X", true},
               {"destination.y", "Y", true},
               {"destination.z", "Z", true},
               {"destination.w", "W", true},
               {"destination.u", "U", true},
               {"destination.v", "V", true}});
        auto* workerPage = page("workers", "Workers");
        group(workerPage, "workers", "Workspaces");
        boolean("workers", "disjointWorkspaces", "Separate workspaces");
        boolean("workers","sharedConveyor","Upstream camera");
        boolean("workers","orientParts","Align part direction");
        boolean("workers","directedAngle","Distinguish head / handle");
        fields["orientParts"]->setToolTip("Requires at least four axes per robot and Conveyor angle → W calibration. Place W/U/V are taught separately for each robot. An axial Blob angle cannot distinguish a spoon's head from its handle.");
        fields["sharedConveyor"]->setToolTip("Keep parts available after they leave the image. Use a physical encoder, webcam belt markers, or measured speed. Teach each robot's conveyor frame and pick bounds.");
        number("workers","queueTravelMm","Queue travel (mm)",10,100000);
        integer("workers","queueMaxAgeMs","Queue age (ms)",1000,600000);
        number("workers","queueMergeMm","Identity tolerance (mm)",.1,50);
        fields["queueTravelMm"]->setToolTip("Maximum encoder travel since detection. Cover the distance from camera to the last robot, including its pick zone. Older objects expire.");
        fields["queueMergeMm"]->setToolTip("Maximum difference between encoder prediction and a new visual track of the same part. Keep below half the minimum spacing between parts; ambiguous matches are not picked.");
        workerView=new QComboBox;
        workerView->setObjectName("automationWorkerView");
        workerView->addItems({"Pickup","Place","Tool","All"});
        workerView->setToolTip("Show one group of worker settings at a time. Hidden values and calibration are preserved.");
        forms["workers"]->addRow("Worker fields",workerView);
        QObject::connect(workerView,qOverload<int>(&QComboBox::currentIndexChanged),q,[this]{changed();});
        table(workerPage, "workers",
              {{"robot", "Robot", true, true, 0, 999},
               {"camera", "Camera ID"},
               {"inputBelt.tracking", "Encoder (-1 = static)", true, true, -1, 999},
               {"inputBelt.dx", "Belt X", true, false, -1000000, 1000000},
               {"inputBelt.dy", "Belt Y", true, false, -1000000, 1000000},
               {"inputBelt.dz", "Belt Z", true, false, -1000000, 1000000},
               {"axes", "Axes", true, true, 3, 6},
               {"pickZ", "Pick Z", true},
               {"destination.x", "Place X", true},
               {"destination.y", "Place Y", true},
               {"destination.z", "Place Z", true},
               {"destination.w", "W", true},
               {"destination.u", "U", true},
               {"destination.v", "V", true},
               {"on", "ON override"},
               {"off", "OFF override"},
               {"feedback", "Grip override"},
               {"zone.minX", "Min X", true},
               {"zone.maxX", "Max X", true},
               {"zone.minY", "Min Y", true},
               {"zone.maxY", "Max Y", true},
               {"pickLeadMs","Pick lead (ms)",true,true,0,30000},
               {"placeZone.minX","Place min X",true}, {"placeZone.maxX","Place max X",true},
               {"placeZone.minY","Place min Y",true}, {"placeZone.maxY","Place max Y",true},
               {"placeLeadMs","Claim → release (ms)",true,true,0,30000}});
        auto* pathPage = page("path", "Path");
        group(pathPage,"pathOptions","Motion");
        boolean("pathOptions","pathToolEnabled","Activate tool");
        fields["pathToolEnabled"]->setToolTip("Turn this off for positioning only. Joint geometry, TCP, path and trial calibration still apply; no tool ON/OFF is sent.");
        table(pathPage, "path",
              {{"x", "X", true},
               {"y", "Y", true},
               {"z", "Z", true},
               {"w", "W", true},
               {"u", "U", true},
               {"v", "V", true}});
        calibrationPanel = new AutomationCalibrationPanel(
            [this] { return read(); },
            [this](Automation::Recipe r, const QJsonObject& effects, QString* error)
            {
                if (!effects.isEmpty() && (!applyHardware || !applyHardware(effects, error)))
                {
                    if (error && error->isEmpty())
                        *error = "Hardware configuration unavailable";
                    return false;
                }
                if (liveContext)
                    r.calibrationContext = liveContext();
                for (auto t : Automation::Calibration::tasks(r))
                {
                    auto record = r.calibration[t.key].toObject();
                    if (t.key == effects["calibrationKey"].toString())
                    {
                        record["binding"] = Automation::Calibration::digest(t.binding);
                        r.calibration[t.key] = record;
                    }
                }
                apply(r);
                return true;
            },
            [this] { return measurements ? measurements() : QJsonObject{}; }, q);
        pages["calibrate"] = tabs->addTab(calibrationPanel, "Calibrate");
        auto* previewPage = new QWidget;
        auto* pl = new QVBoxLayout(previewPage);
        program = new QComboBox;
        program->setObjectName("automationProgramPreview");
        pl->addWidget(program);
        preview = new QPlainTextEdit;
        preview->setReadOnly(true);
        preview->setObjectName("automationSourcePreview");
        pl->addWidget(preview);
        pages["preview"] = tabs->addTab(previewPage, "G-Script");
        issues = new QPlainTextEdit;
        issues->setReadOnly(true);
        issues->setMaximumHeight(52);
        issues->setObjectName("automationValidation");
        body->addWidget(issues);
        auto* footer = new QHBoxLayout;
        auto* compose=new QPushButton("Compose…");compose->setObjectName("automationCompose");
        compose->setToolTip("Use this recipe as a reusable operation, then add branches, waits, loops, procedures and workers.");
        footer->addWidget(compose);
        QObject::connect(compose,&QPushButton::clicked,q,[this]{emit q->composeRequested(read());});
        auto* cancel = new QPushButton("Close");
        generate = new QPushButton("Create programs");
        generate->setObjectName("automationCreatePrograms");
        generate->setToolTip("Validate and create G-Script programs. Does not run devices.");
        footer->addStretch();
        measure = new QPushButton("Start calibration");
        measure->setObjectName("automationStartCalibration");
        measure->hide();
        footer->addWidget(measure);
        QObject::connect(measure, &QPushButton::clicked, q, [this] {
            rebuild();
            tabs->setCurrentIndex(pages["calibrate"]);
            calibrationPanel->selectFirstPending();
        });
        QObject::connect(tabs, &QTabWidget::currentChanged, q, [this](int index) {
            measure->setVisible(!allWorkflows->isHidden() && index != pages["calibrate"]);
        });
        footer->addWidget(cancel);
        footer->addWidget(generate);
        root->addLayout(footer);
        splitter->setSizes({255, 820});
        timer.setSingleShot(true);
        timer.setInterval(180);
        QObject::connect(&timer, &QTimer::timeout, q, [this] { rebuild(); });
        QObject::connect(search, &QLineEdit::textChanged, q,
                         [this](const QString& value)
                         {
                             for (int i = 0; i < catalog->count(); ++i)
                                 catalog->item(i)->setHidden(!catalog->item(i)->text().contains(
                                     value, Qt::CaseInsensitive));
                         });
        QObject::connect(
            catalog, &QListWidget::currentRowChanged, q,
            [this](int row)
            {
                if (applying || row < 0)
                    return;
                drafts[int(current.kind)] = read();
                apply(drafts.value(row + 1, Automation::defaults(Automation::Kind(row + 1))));
            });
        QObject::connect(program, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this](int i)
                         {
                             if (i >= 0 && i < built.programs.size())
                                 showSource(i);
                         });
        QObject::connect(q, &QDialog::finished, q, [this] {
            VariableManager::instance().setAutomationDraft(project,read().toJson());
        });
        QObject::connect(cancel, &QPushButton::clicked, q, &QDialog::reject);
        QObject::connect(generate, &QPushButton::clicked, q,
                         [this]
                         {
                             rebuild();
                             if (!built.valid())
                                 return;
                             current = read();
                             VariableManager::instance().setAutomationDraft(project,current.toJson());
                             QString error;
                             if(!VariableManager::instance().saveNow(&error)) { QMessageBox::warning(q,"Save recipe",error);return; }
                             q->accept();
                         });
        QObject::connect(save, &QPushButton::clicked, q,
                         [this]
                         {
                             auto r = read();
                             const QString path = QFileDialog::getSaveFileName(
                                 q, "Save automation recipe", r.name + ".json", "Recipe (*.json)");
                             if (path.isEmpty())
                                 return;
                             QString error;
                             if (!Automation::save(path, r, &error))
                                 QMessageBox::warning(q, "Save recipe", error);
                         });
        QObject::connect(load, &QPushButton::clicked, q,
                         [this]
                         {
                             const QString path = QFileDialog::getOpenFileName(
                                 q, "Open automation recipe", {}, "Recipe (*.json)");
                             if (path.isEmpty())
                                 return;
                             Automation::Recipe r;
                             QString error;
                             if (Automation::load(path, &r, &error))
                                 apply(r);
                             else
                                 QMessageBox::warning(q, "Open recipe", error);
                         });
        QObject::connect(applyPort, &QPushButton::clicked, q,
                         [this, protocol, port]
                         {
                             auto* t = tables["tools"];
                             const int row = qMax(0, t->currentRow());
                             if (row >= t->rowCount())
                                 return;
                             auto* on = qobject_cast<QLineEdit*>(t->cellWidget(row, 0));
                             auto* off = qobject_cast<QLineEdit*>(t->cellWidget(row, 1));
                             on->setText((protocol->currentIndex() == 0 ? "M03 D" : "M3 D") +
                                         QString::number(port->value()));
                             off->setText((protocol->currentIndex() == 0 ? "M05 D" : "M6 D") +
                                          QString::number(port->value()));
                         });
        const QJsonDocument stored(VariableManager::instance().automationDraft(project));
        Automation::Recipe initial = current;
        QString ignored;
        if (stored.isObject())
            Automation::Recipe::fromJson(stored.object(), &initial, &ignored);
        apply(initial);
    }
    void changed()
    {
        if (!applying)
            timer.start();
    }
    void add(const QString& group, const QString& key, const QString& title, QWidget* widget)
    {
        widget->setObjectName("automation_" + key);
        fields[key] = widget;
        forms[group]->addRow(title, widget);
    }
    void text(const QString& group, const QString& key, const QString& title, bool variable = false)
    {
        auto* w = new QLineEdit;
        if (variable)
        {
            w->setPlaceholderText("Project variable (without #)");
            auto* c = new QCompleter(variables, w);
            c->setCaseSensitivity(Qt::CaseInsensitive);
            w->setCompleter(c);
        }
        add(group, key, title, w);
        QObject::connect(w, &QLineEdit::textChanged, q, [this] { changed(); });
    }
    void integer(const QString& group, const QString& key, const QString& title, int minimum,
                 int maximum)
    {
        auto* w = new QSpinBox;
        w->setRange(minimum, maximum);
        add(group, key, title, w);
        QObject::connect(w, qOverload<int>(&QSpinBox::valueChanged), q, [this] { changed(); });
    }
    void number(const QString& group, const QString& key, const QString& title,
                double minimum = -1000000, double maximum = 1000000)
    {
        auto* w = new QDoubleSpinBox;
        w->setRange(minimum, maximum);
        w->setDecimals(6);
        add(group, key, title, w);
        QObject::connect(w, qOverload<double>(&QDoubleSpinBox::valueChanged), q,
                         [this] { changed(); });
    }
    void boolean(const QString& group, const QString& key, const QString& title)
    {
        auto* w = new QCheckBox(title);
        if (key == "dryRun")
            w->setToolTip("Simulate program logic without camera access, outputs or motion.");
        if (key == "allowTimedGrip")
            w->setToolTip("Use settle time instead of grip feedback. This cannot confirm that a "
                          "part is held.");
        if (key == "disjointWorkspaces")
            w->setToolTip("Robot motion envelopes must be physically separate. "
                          "This is not a collision planner.");
        add(group, key, {}, w);
        QObject::connect(w, &QCheckBox::toggled, q, [this] { changed(); });
    }
    void combo(const QString& group, const QString& key, const QString& title,
               const QStringList& values)
    {
        auto* w = new QComboBox;
        for (auto value : values)
            w->addItem(value, value);
        add(group, key, title, w);
        QObject::connect(w, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this] { changed(); });
    }
    void camera(const QString& group, const QString& key, const QString& title)
    {
        auto* w = new QComboBox;
        w->setEditable(true);
        w->addItem("Select camera", QString());
        for (auto c : cameras)
        {
            auto o = c.toObject();
            w->addItem(o["name"].toString() + " · " + o["id"].toString(), o["id"].toString());
        }
        add(group, key, title, w);
        QObject::connect(w, &QComboBox::currentTextChanged, q, [this] { changed(); });
    }
    void poseFields(const QString& group, const QString& key)
    {
        for (auto axis : {"x", "y", "z", "w", "u", "v"})
            number(group, key + "." + axis, QString(axis).toUpper());
    }
    void gridFields(const QString& group, const QString& key)
    {
        integer(group, key + ".rows", "Rows", 1, 100);
        integer(group, key + ".columns", "Columns", 1, 100);
        integer(group, key + ".layers", "Layers", 1, 100);
        number(group, key + ".dx", "Pitch X (mm)");
        number(group, key + ".dy", "Pitch Y (mm)");
        number(group, key + ".dz", "Pitch Z (mm)");
    }
    void zoneFields(const QString& group, const QString& key)
    {
        for (auto field : {"minX", "maxX", "minY", "maxY"})
            number(group, key + "." + field, QString(field));
    }
    void beltFields(const QString& group, const QString& key)
    {
        integer(group, key + ".tracking", "Tracking / encoder ID", 0, 999);
        number(group, key + ".dx", "Direction X");
        number(group, key + ".dy", "Direction Y");
        number(group, key + ".dz", "Direction Z");
    }
    void table(QVBoxLayout* layout, const QString& key, const QVector<Column>& cols)
    {
        columns[key] = cols;
        auto* w = new QTableWidget(0, cols.size());
        w->setObjectName("automation_" + key);
        tables[key] = w;
        QStringList headers;
        for (auto c : cols)
            headers << c.label;
        w->setHorizontalHeaderLabels(headers);
        w->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        w->horizontalHeader()->setDefaultSectionSize(120);
        w->verticalHeader()->setDefaultSectionSize(36);
        w->setMinimumHeight(180);
        layout->addWidget(w, 1);
        auto* buttons = new QHBoxLayout;
        auto* add = new QPushButton("Add row");
        auto* remove = new QPushButton("Remove row");
        buttons->addWidget(add);
        buttons->addWidget(remove);
        buttons->addStretch();
        layout->addLayout(buttons);
        QObject::connect(
            add, &QPushButton::clicked, q,
            [this, key]
            {
                const int maximum = key == "path" ? 500 : key == "jobs" ? 100 : 8;
                if (tables[key]->rowCount() >= maximum)
                    return;
                QJsonObject row;
                if (key == "tools")
                    row = {{"on", "M03"}, {"off", "M05"}};
                if (key == "jobs")
                    row = {{"type", 0},
                           {"quantity", 1},
                           {"destination", QJsonObject{{"x", 80}, {"z", -250}}}};
                if (key == "workers")
                    row = {
                        {"robot", tables[key]->rowCount()},
                        {"inputBelt",
                         QJsonObject{{"tracking", tables[key]->rowCount()}, {"dx", 0}, {"dy", 1}}},
                        {"axes", 3},
                        {"pickZ", -250},
                        {"destination", QJsonObject{{"x", 80}, {"z", -250}}},
                        {"zone",
                         QJsonObject{
                             {"minX", -180}, {"maxX", 180}, {"minY", -180}, {"maxY", 180}}}};
                if (key == "path")
                    row = {{"z", -250}};
                appendRow(key, row);
                changed();
            });
        QObject::connect(remove, &QPushButton::clicked, q,
                         [this, key]
                         {
                             auto* t = tables[key];
                             if (t->currentRow() >= 0)
                                 t->removeRow(t->currentRow());
                             changed();
                         });
    }
    void appendRow(const QString& key, const QJsonObject& data)
    {
        auto* t = tables[key];
        const int row = t->rowCount();
        t->insertRow(row);
        for (int col = 0; col < columns[key].size(); ++col)
        {
            const auto c = columns[key][col];
            const auto value = at(data, c.key);
            QWidget* widget;
            if (c.integer)
            {
                auto* s = new QSpinBox;
                s->setRange(int(c.minimum), int(c.maximum));
                s->setValue(value.toInt());
                QObject::connect(s, qOverload<int>(&QSpinBox::valueChanged), q,
                                 [this] { changed(); });
                widget = s;
            }
            else if (c.number)
            {
                auto* s = new QDoubleSpinBox;
                s->setRange(c.minimum, c.maximum);
                s->setDecimals(6);
                s->setValue(value.toDouble());
                QObject::connect(s, qOverload<double>(&QDoubleSpinBox::valueChanged), q,
                                 [this] { changed(); });
                widget = s;
            }
            else
            {
                auto* s = new QLineEdit(value.toString());
                QObject::connect(s, &QLineEdit::textChanged, q, [this] { changed(); });
                widget = s;
            }
            widget->setProperty("calibrationRow", data);
            widget->setObjectName("automation_" + key + "_" + QString::number(row) + "_" + c.key);
            t->setCellWidget(row, col, widget);
        }
    }
    QJsonValue value(QWidget* w) const
    {
        if (auto* s = qobject_cast<QSpinBox*>(w))
            return s->value();
        if (auto* s = qobject_cast<QDoubleSpinBox*>(w))
            return s->value();
        if (auto* s = qobject_cast<QCheckBox*>(w))
            return s->isChecked();
        if (auto* s = qobject_cast<QLineEdit*>(w))
            return s->text().trimmed();
        if (auto* s = qobject_cast<QComboBox*>(w))
        {
            const int i = s->currentIndex();
            return i >= 0 && s->currentText() == s->itemText(i) ? s->itemData(i).toString()
                                                                : s->currentText();
        }
        return {};
    }
    Automation::Recipe read() const
    {
        auto data = current.toJson();
        for (auto it = fields.cbegin(); it != fields.cend(); ++it)
            put(data, it.key(), value(it.value()));
        for (auto it = tables.cbegin(); it != tables.cend(); ++it)
        {
            QJsonArray rows;
            for (int row = 0; row < it.value()->rowCount(); ++row)
            {
                QJsonObject item =
                    it.value()->cellWidget(row, 0)->property("calibrationRow").toJsonObject();
                for (int col = 0; col < columns[it.key()].size(); ++col)
                    put(item, columns[it.key()][col].key, value(it.value()->cellWidget(row, col)));
                rows.append(item);
            }
            data[it.key()] = rows;
        }
        Automation::Recipe r;
        QString error;
        Automation::Recipe::fromJson(data, &r, &error);
        r.dryRun = data["dryRun"].toBool(true);
        if (liveContext)
            r.calibrationContext = liveContext();
        r.commissioned = Automation::Calibration::pending(r).isEmpty();
        return r;
    }
    void apply(const Automation::Recipe& r)
    {
        applying = true;
        current = r;
        auto data = r.toJson();
        catalog->setCurrentRow(int(r.kind) - 1);
        for (auto it = fields.begin(); it != fields.end(); ++it)
        {
            auto v = at(data, it.key());
            QWidget* w = it.value();
            if (auto* s = qobject_cast<QSpinBox*>(w))
                s->setValue(v.toInt());
            else if (auto* s = qobject_cast<QDoubleSpinBox*>(w))
                s->setValue(v.toDouble());
            else if (auto* s = qobject_cast<QCheckBox*>(w))
                s->setChecked(v.toBool());
            else if (auto* s = qobject_cast<QLineEdit*>(w))
                s->setText(v.toString());
            else if (auto* s = qobject_cast<QComboBox*>(w))
            {
                int index = s->findData(v.toString());
                if (index >= 0)
                    s->setCurrentIndex(index);
                else if (s->isEditable())
                    s->setEditText(v.toString());
            }
        }
        for (auto it = tables.begin(); it != tables.end(); ++it)
        {
            it.value()->setRowCount(0);
            for (auto row : data[it.key()].toArray())
                appendRow(it.key(), row.toObject());
        }
        applying = false;
        rebuild();
    }
    void showSource(int index)
    {
        QString source = built.programs.value(index).source;
        // Keep the commissioning seal in the installed file. Its encoded recipe can span pages.
        if (source.startsWith("; @calibration "))
            source.remove(0, source.indexOf('\n') + 1);
        preview->setPlainText(source);
    }
    void rebuild()
    {
        current = read();
        VariableManager::instance().setAutomationDraft(project,current.toJson());
        if (liveContext)
        {
            cameras = {};
            const auto configured = current.calibrationContext["cameras"].toObject();
            for (auto it = configured.begin(); it != configured.end(); ++it)
            {
                auto c = it.value().toObject();
                auto m = c["geometry"].toObject()["mapping"].toObject();
                QJsonArray algorithms;
                for (auto pair : {qMakePair("blobs", "Blob"), qMakePair("circles", "Circle"),
                                  qMakePair("templates", "Template"), qMakePair("yolo", "YOLO"),
                                  qMakePair("qr", "QR")})
                    if (c[pair.first].toBool())
                        algorithms.append(pair.second);
                if(c["external"].toObject()["enabled"].toBool())algorithms=QJsonArray{"External"};
                cameras.append(
                    QJsonObject{{"id", it.key()},
                                {"name", it.key()},
                                {"mapped", m["matrix"].toArray().size() == 9},
                                {"target", m["target"]},
                                {"tracking", c["tracking"]},
                                {"algorithms", algorithms},
                                {"inspection", c["inspection"].toObject()["enabled"].toBool()},
                                {"orientation", c["orientation"].toBool()}});
            }
        }
        const auto k = current.kind;
        for(int column=0;column<3;++column)tables["tools"]->setColumnHidden(column,k==Automation::Kind::Path&&!current.pathToolEnabled);
        const auto info = Automation::catalog()[int(k) - 1];
        description->setText(info.summary);
        groups["sourceGrid"]->setVisible(k == Automation::Kind::Tray ||
                                         k == Automation::Kind::Assembly ||
                                         k == Automation::Kind::MultiTool);
        groups["sourceVision"]->setVisible(info.vision);
        groups["indexedBoxes"]->setVisible(k == Automation::Kind::MovingPick);
        groups["feeder"]->setVisible(info.vision&&!info.movingInput&&k!=Automation::Kind::MultiRobot);
        const bool multiRobot = k == Automation::Kind::MultiRobot;
        forms["cell"]->setRowVisible(fields["robot"], !multiRobot);
        forms["cell"]->setRowVisible(fields["axes"], !multiRobot);
        groups["source"]->setVisible(!multiRobot);
        groups["destination"]->setVisible(!multiRobot);
        forms["sourceVision"]->setRowVisible(fields["camera"], !multiRobot || current.sharedConveyor);
        for (const auto& coordinate : {"minX", "maxX", "minY", "maxY"})
            forms["sourceVision"]->setRowVisible(fields[QString("sourceZone.") + coordinate],
                                                 !multiRobot);
        groups["inputBelt"]->setVisible(info.movingInput && (!multiRobot || current.sharedConveyor));
        for(const auto& key:{"queueTravelMm","queueMaxAgeMs","queueMergeMm"})
            forms["workers"]->setRowVisible(fields[key],current.sharedConveyor);
        int maxAxes=3;for(const auto& w:current.workers)maxAxes=qMax(maxAxes,w.axes);
        const int view=workerView->currentIndex();
        groups["pockets"]->setVisible(multiRobot && current.sharedConveyor);
        groups["beltControls"]->setVisible(multiRobot && current.movingPockets);
        for(auto key:{"inputDriveDevice","inputDriveOn","inputDriveOff","outputDriveDevice","outputDriveOn","outputDriveOff"})forms["beltControls"]->setRowVisible(fields[key],current.controlBelts);
        forms["workers"]->setRowVisible(fields["disjointWorkspaces"],current.workers.size()>1);
        forms["workers"]->setRowVisible(fields["orientParts"],current.sharedConveyor);
        forms["workers"]->setRowVisible(fields["directedAngle"],current.sharedConveyor && current.orientParts);
        for(int column=0;column<tables["workers"]->columnCount();++column) {
            bool show=column==0 || column==6 || view==3 ||
                (view==0 && (column<8 || (column>=17 && column<=21))) || (view==1 && ((column>=8 && column<=13) || column>=22)) ||
                (view==2 && column>=14 && column<=16);
            if(current.sharedConveyor && (column==1 || (column>=2 && column<=5) || column==7))show=false;
            if(column==21 && (!current.sharedConveyor || Automation::usesPlannedPick(current)))show=false;
            if(column>=22 && !current.movingPockets)show=false;
            if(column>=11 && column<=13 && maxAxes<column-7)show=false;
            tables["workers"]->setColumnHidden(column,!show);
        }
        tables["workers"]->horizontalHeaderItem(21)->setToolTip("Measured worst-case time from claim to grip. A moving object must stay inside the pick zone throughout this interval; otherwise another downstream robot can take it.");
        groups["destinationGrid"]->setVisible(k == Automation::Kind::Pack ||
                                              k == Automation::Kind::Batch ||
                                              k == Automation::Kind::MultiTool || current.indexedBoxes);
        groups["targetVision"]->setVisible(info.movingOutput || k == Automation::Kind::MultiCamera);
        groups["outputBelt"]->setVisible(info.movingOutput || current.movingPockets);
        groups["verification"]->setVisible(k == Automation::Kind::MultiCamera);
        groups["machine"]->setVisible(k == Automation::Kind::Machine);
        groups["handshake"]->setVisible(k != Automation::Kind::Path);
        groups["angle"]->setVisible(k == Automation::Kind::Orient);
        groups["barcode"]->setVisible(k == Automation::Kind::Trace);
        const bool hasJobs = k == Automation::Kind::Sort || k == Automation::Kind::Inspect ||
                             k == Automation::Kind::Batch || k == Automation::Kind::Kit ||
                             k == Automation::Kind::Machine || k == Automation::Kind::Assembly ||
                             k == Automation::Kind::Trace;
        tabs->setTabVisible(pages["jobs"], hasJobs);
        tabs->setTabVisible(pages["workers"], k == Automation::Kind::MultiRobot);
        tabs->setTabVisible(pages["path"], k == Automation::Kind::Path);
        tabs->setTabVisible(pages["input"], k != Automation::Kind::Path);
        tabs->setTabVisible(pages["output"], k != Automation::Kind::Path && (!multiRobot || current.sharedConveyor));
        for (const auto& group : {QString("source"), QString("destination")})
        {
            forms[group]->setRowVisible(fields[group + ".w"], current.axes >= 4);
            forms[group]->setRowVisible(fields[group + ".u"], current.axes >= 5);
            forms[group]->setRowVisible(fields[group + ".v"], current.axes >= 6);
        }
        built = Automation::compile(current);
        if (!current.dryRun)
        {
            auto cameraCheck =
                [&](const QString& id, int robot, bool needsMap, bool inspection = false)
            {
                QJsonObject selected;
                for (auto c : cameras)
                    if (c.toObject()["id"].toString() == id)
                        selected = c.toObject();
                if (selected.isEmpty())
                    built.errors << "Camera not found in this project: " + id;
                else if (needsMap &&
                         (!selected["mapped"].toBool() || !selected["tracking"].toBool() ||
                          selected["target"].toString() != (current.sharedConveyor && k==Automation::Kind::MultiRobot ? "conveyor"+QString::number(current.inputBelt.tracking) : "robot" + QString::number(robot))))
                    built.errors << QString("Enable tracking and map %1 to %2.").arg(id, current.sharedConveyor && k == Automation::Kind::MultiRobot
                        ? "conveyor" + QString::number(current.inputBelt.tracking) : "robot" + QString::number(robot));
                if (!selected.isEmpty() && needsMap &&
                    !selected["algorithms"].toArray().contains(current.algorithm))
                    built.errors << "Enable " + current.algorithm + " on camera " + id +
                                        " in Object Detector.";
                if (!selected.isEmpty() && needsMap && (k == Automation::Kind::Orient || current.orientParts) &&
                    current.angleVariable.isEmpty() && !selected["orientation"].toBool())
                    built.errors << "Enable Angle on camera " + id + " in Object Detector.";
                if (!selected.isEmpty() && inspection && !selected["inspection"].toBool())
                    built.errors << "Enable OK/NG inspection on camera " + id + ".";
            };
            if (info.vision && k != Automation::Kind::MultiRobot)
                cameraCheck(current.camera, current.robot, true, k == Automation::Kind::Inspect);
            if (info.movingOutput || k == Automation::Kind::MultiCamera)
                cameraCheck(current.targetCamera, current.robot, true);
            if (k == Automation::Kind::MultiCamera)
                cameraCheck(current.verifyCamera, current.robot, false, true);
            if (k == Automation::Kind::MultiRobot)
                for (const auto& w : current.workers)
                    cameraCheck(current.sharedConveyor ? current.camera : w.camera, w.robot, true);
        }
        const int previous = program->currentIndex();
        {
            QSignalBlocker block(program);
            program->clear();
            for (auto p : built.programs)
                program->addItem(p.name);
            program->setCurrentIndex(qBound(0, previous, program->count() - 1));
        }
        showSource(program->currentIndex());
        QStringList messages;
        if (!built.errors.isEmpty())
            messages << "Fix before creating programs:" << built.errors;
        else
            messages << (current.dryRun
                             ? "Logic preview ready — creates programs without device actions."
                             : "Motion programs ready — review them before Run.");
        if (!built.requirements.isEmpty())
            messages << "Cell requirements:" << built.requirements;
        issues->setToolTip(messages.join('\n'));
        const auto missing = Automation::Calibration::pending(current);
        issues->setPlainText(
            !built.errors.isEmpty()
                ? QString("%1 issue(s) · %2").arg(built.errors.size()).arg(built.errors.first())
            : missing.isEmpty()
                ? QString("Calibrated · %1").arg(current.dryRun ? "Logic preview" : "Ready")
                : QString("%1 · Calibrate %2 item(s)")
                      .arg(current.dryRun ? "Logic preview" : "Not ready")
                      .arg(missing.size()));
        generate->setText(allWorkflows->isHidden() ? "Create programs" :
                          current.dryRun ? "Create preview program" : "Create motion program");
        measure->setText(missing.isEmpty() ? "Review calibration" :
                         missing.size() == Automation::Calibration::tasks(current).size() ?
                         "Start calibration" : "Continue calibration");
        generate->setEnabled(built.valid());
        if (calibrationPanel)
            calibrationPanel->refresh();
    }
};
AutomationSetupDialog::AutomationSetupDialog(const QString& project, const QJsonArray& cameras,
                                             const QStringList& variables, QWidget* parent)
    : QDialog(parent), d(std::make_unique<Impl>(this, project, cameras, variables))
{
}
AutomationSetupDialog::~AutomationSetupDialog() = default;
Automation::Recipe AutomationSetupDialog::recipe() const
{
    return d->read();
}
Automation::Build AutomationSetupDialog::result() const
{
    return d->built;
}
void AutomationSetupDialog::openConveyorPick()
{
    const auto kind = Automation::Kind::MultiRobot;
    // Reopening a conveyor setup must keep its worker settings and calibration.
    if (d->current.kind != kind) {
        if (!d->drafts.contains(int(kind))) {
            auto recipe = Automation::defaults(kind);
            recipe.name = "Conveyor pick and place";
            recipe.workers.resize(1);
            recipe.axes = recipe.workers.first().axes = 4;
            recipe.sharedConveyor = recipe.orientParts = recipe.directedAngle = true;
            recipe.inputBelt = {0,1,0,0,0};
            if (d->cameras.size() == 1)
                recipe.camera = d->cameras.first().toObject()["id"].toString();
            d->drafts.insert(int(kind),recipe);
        }
        d->catalog->setCurrentRow(int(kind) - 1);
    }
    d->sidebar->hide();
    d->allWorkflows->show();
    d->tabs->setCurrentIndex(d->pages["workers"]);
    d->measure->show();
    d->rebuild();
}

void AutomationSetupDialog::setRecipe(const Automation::Recipe& recipe)
{
    d->apply(recipe);
}

void AutomationSetupDialog::setCalibrationServices(
    std::function<QJsonObject()> context, std::function<QJsonObject()> measurements,
    std::function<bool(const QJsonObject&, QString*)> applyHardware,
    std::function<QImage(const QString&)> cameraFrame)
{
    d->liveContext = std::move(context);
    d->measurements = std::move(measurements);
    d->calibrationPanel->setCameraFrameProvider(std::move(cameraFrame));
    d->applyHardware = std::move(applyHardware);
    d->rebuild();
}
