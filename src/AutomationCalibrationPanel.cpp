#include "AutomationCalibrationPanel.h"
#include "AutomationCalibration.h"
#include "SetupCanvas.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <optional>
#include <QApplication>
#include <QClipboard>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>
namespace C = Automation::Calibration;
struct AutomationCalibrationPanel::Impl
{
    AutomationCalibrationPanel* q;
    Read read;
    Write write;
    std::function<QJsonObject()> capture;
    QListWidget* list;
    QLabel* summary;
    QTableWidget *fit, *check;
    QPushButton *get, *pick;
    std::function<QImage(const QString&)> cameraFrame;
    QTabWidget* tabs;
    QDoubleSpinBox *tolerance, *angleTolerance;
    QLabel* result;
    QVector<C::Task> tasks;
    QString key, recipeId;
    QHash<QString, QJsonObject> drafts;
    QJsonObject appliedRecords;
    Impl(AutomationCalibrationPanel* owner, Read r, Write w, std::function<QJsonObject()> cap)
        : q(owner), read(r), write(w), capture(cap)
    {
        auto* root = new QVBoxLayout(q);
        root->setContentsMargins(0, 0, 0, 0);
        auto* split = new QSplitter;
        root->addWidget(split);
        list = new QListWidget;
        list->setObjectName("calibrationTasks");
        list->setMinimumWidth(170);
        split->addWidget(list);
        auto* body = new QWidget;
        auto* v = new QVBoxLayout(body);
        summary = new QLabel;
        summary->setWordWrap(true);
        v->addWidget(summary);
        tabs = new QTabWidget;
        fit = new QTableWidget;
        check = new QTableWidget;
        fit->setObjectName("calibrationFit");
        check->setObjectName("calibrationCheck");
        tabs->addTab(fit, "Teach");
        tabs->addTab(check, "Check");
        v->addWidget(tabs, 1);
        for (auto* t : {fit, check})
        {
            t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
            t->horizontalHeader()->setDefaultSectionSize(85);
            t->setSelectionBehavior(QAbstractItemView::SelectRows);
            t->setAlternatingRowColors(true);
        }
        auto* row = new QHBoxLayout;
        auto button = [&](QString name, QString object, QString help)
        {
            auto* b = new QPushButton(name);
            b->setObjectName(object);
            b->setToolTip(help);
            row->addWidget(b);
            return b;
        };
        auto* add =
            button("+", "calibrationAdd",
                   "Add a sample. Teach fits the model; Check uses independent measurements.");
        auto* remove = button("−", "calibrationRemove", "Remove selected samples.");
        auto* paste = button("Paste", "calibrationPaste",
                             "Paste rows from a spreadsheet (tab or comma separated). Columns "
                             "follow the table headers; no header row. For a camera sample, Shift-click a mark in "
                             "Object Detector, then paste its pixel and enter the measured coordinates.");
        pick = button("Pick marks…", "calibrationPickMarks", "Click reference marks on the camera image and enter their measured coordinates.");
        QObject::connect(pick, &QPushButton::clicked, q, [this] { pickMarks(); });
        get = button("Capture", "calibrationCapture",
                           "Copy the latest reported robot pose into the selected sample. Jog "
                           "using the main window, request position, then capture. Measured "
                           "reference coordinates must be entered independently.");
        v->addLayout(row);
        auto* bottom = new QHBoxLayout;
        tolerance = new QDoubleSpinBox;
        tolerance->setObjectName("calibrationTolerance");
        tolerance->setRange(.001, 100);
        tolerance->setDecimals(3);
        tolerance->setValue(.5);
        tolerance->setToolTip(
            "Maximum allowed position error, including independent check samples. Set this from "
            "the actual process tolerance, not from the observed error.");
        bottom->addWidget(new QLabel("Tolerance"));
        bottom->addWidget(tolerance);
        angleTolerance = new QDoubleSpinBox;
        angleTolerance->setObjectName("calibrationAngleTolerance");
        angleTolerance->setRange(.001, 20);
        angleTolerance->setDecimals(3);
        angleTolerance->setValue(1);
        angleTolerance->setSuffix(" °");
        angleTolerance->setToolTip("Maximum joint-angle error allowed by the process.");
        bottom->addWidget(angleTolerance);
        bottom->addStretch();
        auto* solve = new QPushButton("Solve");
        solve->setObjectName("calibrationSolve");
        auto* apply = new QPushButton("Apply");
        apply->setObjectName("calibrationApply");
        apply->setToolTip(
            "Recompute and check samples, then apply the calibration. Camera mappings / encoder "
            "scales update the selected device; no motion or outputs are sent.");
        bottom->addWidget(solve);
        bottom->addWidget(apply);
        v->addLayout(bottom);
        result = new QLabel;
        result->setObjectName("calibrationResult");
        result->setWordWrap(true);
        v->addWidget(result);
        split->addWidget(body);
        split->setSizes({220, 620});
        QObject::connect(list, &QListWidget::currentRowChanged, q,
                         [this](int i)
                         {
                             stash();
                             select(i);
                         });
        QObject::connect(add, &QPushButton::clicked, q,
                         [this]
                         {
                             auto* t = table();
                             if (t->rowCount() < 200)
                                 t->insertRow(t->rowCount());
                         });
        QObject::connect(remove, &QPushButton::clicked, q,
                         [this]
                         {
                             auto* t = table();
                             if (t->currentRow() >= 0)
                                 t->removeRow(t->currentRow());
                         });
        QObject::connect(paste, &QPushButton::clicked, q,
                         [this]
                         {
                             auto* t = table();
                             const auto* mime = QApplication::clipboard()->mimeData();
                             if (!mime) return;
                             auto lines = mime->text().trimmed().split('\n');
                             const bool pixel = mime->hasFormat("application/x-deltax-camera-pixel");
                             if (pixel)
                             {
                                 const auto source = QJsonDocument::fromJson(mime->data("application/x-deltax-camera-pixel")).object();
                                 const auto task = current();
                                 const auto camera = task.binding["camera"].toObject();
                                 if (task.method != "camera" || task.key != "camera/" + source["camera"].toString() ||
                                     task.binding["cell"] != source["cell"] ||
                                     camera["width"] != source["width"] || camera["height"] != source["height"])
                                 {
                                     result->setText("Select the matching camera, cell and image size");
                                     return;
                                 }
                             }
                             if (lines.size() + t->rowCount() > 200)
                             {
                                 result->setText("Maximum 200 samples");
                                 return;
                             }
                             QVector<QStringList> rows;
                             for (auto line : lines)
                             {
                                 auto values =
                                     line.trimmed().split(line.contains('\t') ? '\t' : ',');
                                 if (values.size() != (pixel ? 2 : t->columnCount()))
                                 {
                                     result->setText("Column count does not match");
                                     return;
                                 }
                                 rows.append(values);
                             }
                             for (auto values : rows)
                             {
                                 int r = t->rowCount();
                                 t->insertRow(r);
                                 for (int c = 0; c < values.size(); ++c)
                                     t->setItem(r, c, new QTableWidgetItem(values[c].trimmed()));
                                 if (pixel)
                                 {
                                     t->setCurrentCell(r, 2);
                                     result->setText("Enter the measured reference coordinates");
                                 }
                             }
                         });
        QObject::connect(
            get, &QPushButton::clicked, q,
            [this]
            {
                auto task = current();
                auto values = capture ? capture() : QJsonObject{};
                auto* t = table();
                int row = t->currentRow();
                if (row < 0)
                {
                    row = t->rowCount();
                    if (row >= 200)
                        return;
                }
                auto put = [&](int col, const QJsonValue& v)
                {
                    if (row == t->rowCount()) t->insertRow(row);
                    t->setItem(row, col,
                               new QTableWidgetItem(v.isDouble()
                                                        ? QString::number(v.toDouble(), 'g', 15)
                                                        : v.toVariant().toString()));
                };
                if (task.method == "check")
                {
                    const auto binding = task.binding["feedback"].toString().isEmpty()
                                             ? task.binding["variable"].toString()
                                             : task.binding["feedback"].toString();
                    auto value = values["variables"].toObject()[binding];
                    if (binding.isEmpty() || value.isUndefined())
                    {
                        result->setText("Enter the observed state");
                        return;
                    }
                    put(1, value);
                    result->setText("Observed state captured");
                    return;
                }
                if (task.method != "point" && task.method != "tool" && task.method != "frame" &&
                    task.method != "camera" && task.method != "belt")
                {
                    result->setText("Enter measured references in this table");
                    return;
                }
                if(task.binding["sharedConveyor"].toBool() && (task.method=="camera" || task.method=="belt")) {
                    result->setText("Enter measured conveyor coordinates; robot coordinates use another frame");
                    return;
                }
                const int robot = task.binding["robot"].toInt();
                auto pose = values["robots"].toObject()[QString::number(robot)].toArray();
                if (pose.size() != 6)
                {
                    result->setText("Robot position unavailable");
                    return;
                }
                int axes = task.binding["axes"].toInt(read().axes);
                for (auto worker : read().workers)
                    if (read().kind == Automation::Kind::MultiRobot && worker.robot == robot)
                        axes = worker.axes;
                for (int i = 0; i < 6; ++i)
                {
                    if (i < axes && !pose[i].isDouble())
                    {
                        result->setText("Request a complete robot position first");
                        return;
                    }
                    if (i >= axes)
                        pose[i] = 0;
                }
                if (task.method != "tool")
                {
                    auto r = read();
                    QJsonArray tip{r.tools.value(0).dx, r.tools.value(0).dy, r.tools.value(0).dz};
                    if (r.kind == Automation::Kind::MultiRobot)
                        tip = r.calibration[QString("tool/%1/0").arg(robot)]
                                  .toObject()["values"]
                                  .toObject()["tip"]
                                  .toArray();
                    for (auto requirement : C::tasks(r))
                        if (requirement.key == QString("tool/%1/0").arg(robot) &&
                            C::status(requirement, r.calibration[requirement.key].toObject()) !=
                                "Ready")
                        {
                            result->setText("Calibrate this tool first");
                            return;
                        }
                    if (tip.size() != 3)
                    {
                        result->setText("Tool calibration unavailable");
                        return;
                    }
                    auto offset = C::toolOffset(r, robot, {pose[3], pose[4], pose[5]}, tip);
                    for (int i = 0; i < 3; ++i)
                        pose[i] = pose[i].toDouble() + offset[i].toDouble();
                }
                if (task.method == "camera")
                {
                    put(2, pose[0]);
                    put(3, pose[1]);
                    if (task.columns.size() == 5) put(4, pose[2]);
                }
                else if (task.method == "frame")
                {
                    for (int i = 0; i < 3; ++i)
                        put(i + 3, pose[i]);
                }
                else if (task.method == "belt")
                {
                    auto raw =
                        values["encoders"]
                            .toObject()[task.binding["encoder"].toObject()["encoder"].toString()];
                    if (!raw.isDouble())
                    {
                        result->setText("Encoder reading unavailable");
                        return;
                    }
                    put(0, raw);
                    put(1, pose[0]);
                    put(2, pose[1]);
                    if (task.columns.size() == 4) put(3, pose[2]);
                }
                else
                    for (int i = 0; i < 6; ++i)
                        put(i, pose[i]);
                result->setText("Captured · latest reported pose");
            });
        QObject::connect(solve, &QPushButton::clicked, q,
                         [this] { show(C::solve(current(), record())); });
        QObject::connect(apply, &QPushButton::clicked, q,
                         [this]
                         {
                             auto r = read();
                             auto t = current();
                             bool unchanged = false;
                             for (auto latest : C::tasks(r))
                                 if (latest.key == t.key)
                                     unchanged = C::digest(latest.binding) == C::digest(t.binding);
                             if (!unchanged)
                             {
                                 refresh();
                                 result->setText("Configuration changed · review samples");
                                 return;
                             }
                             QJsonObject effects;
                             QString error;
                             auto rec = record();
                             if (!C::apply(r, t, rec, &effects, &error) ||
                                 !write(r, effects, &error))
                             {
                                 result->setText(error);
                                 return;
                             }
                             drafts.remove(key);
                             refresh();
                             result->setText("Applied");
                         });
        for (auto* t : {fit, check}) {
            QObject::connect(t, &QTableWidget::itemChanged, q, [this] { updateCounts(); });
            QObject::connect(t->model(), &QAbstractItemModel::rowsRemoved, q, [this] { updateCounts(); });
        }
        refresh();
    }
    void updateCounts()
    {
        const auto task = current();
        for (auto* t : {fit, check}) {
            int count = 0;
            for (int r = 0; r < t->rowCount(); ++r) {
                bool complete = true;
                for (int c = 0; c < t->columnCount(); ++c) {
                    const auto* item = t->item(r,c);
                    if (!item || item->text().trimmed().isEmpty()) { complete = false; break; }
                }
                if (complete) ++count;
            }
            const int required = t == fit ? task.fitCount : task.checkCount;
            const auto label = t == fit ? QString("Teach") : QString("Check");
            tabs->setTabText(tabs->indexOf(t),required ? QString("%1  %2/%3").arg(label).arg(count).arg(required) : label);
        }
    }
    QTableWidget* table() const
    {
        return tabs->currentIndex() == 0 ? fit : check;
    }
    C::Task current() const
    {
        for (auto t : tasks)
            if (t.key == key)
                return t;
        return {};
    }
    QJsonArray rows(QTableWidget* t) const
    {
        QJsonArray out;
        const bool text = current().method == "check";
        for (int r = 0; r < t->rowCount(); ++r)
        {
            QJsonArray row;
            for (int c = 0; c < t->columnCount(); ++c)
            {
                auto* i = t->item(r, c);
                auto s = i ? i->text().trimmed() : QString();
                bool ok;
                double n = s.toDouble(&ok);
                row.append(text ? QJsonValue(s) : ok ? QJsonValue(n) : QJsonValue());
            }
            out.append(row);
        }
        return out;
    }
    QJsonObject record() const
    {
        return {{"fit", rows(fit)},
                {"check", rows(check)},
                {"tolerance", tolerance->value()},
                {"angleTolerance", angleTolerance->value()}};
    }
    void stash()
    {
        if (!key.isEmpty())
            drafts[key] = record();
    }
    void pickMarks()
    {
        const auto task = current();
        const auto camera = key.mid(QString("camera/").size());
        const auto frame = cameraFrame(camera);
        if (frame.isNull()) {
            result->setText(QString("Start %1 in Object Detector, then pick marks.").arg(camera));
            return;
        }
        auto sameCamera = [&] {
            const auto recipe = read();
            const auto config = recipe.calibrationContext["cameras"].toObject()[camera].toObject();
            return recipe.id == recipeId && key == task.key && config == task.binding["camera"].toObject()
                   && QSize(config["width"].toInt(), config["height"].toInt()) == frame.size();
        };
        if (!sameCamera()) {
            refresh();
            select(list->currentRow());
            result->setText("Camera settings changed. Review the samples, then pick marks again.");
            return;
        }
        for (auto* table : {fit, check}) {
            for (const auto& row : rows(table))
                if (row.toArray().contains(QJsonValue::Null)) {
                    result->setText("Complete or remove the unfinished row before adding more marks.");
                    return;
                }
        }

        QDialog dialog(q);
        dialog.setWindowTitle(QString("Pick marks · %1").arg(camera));
        dialog.resize(700, 560);
        auto* layout = new QVBoxLayout(&dialog);
        auto* instruction = new QLabel;
        instruction->setObjectName("markInstruction");
        layout->addWidget(instruction);
        auto* canvas = new SetupCanvas(&dialog);
        canvas->setObjectName("markImage");
        canvas->setAccessibleName("Reference marks on the camera image");
        canvas->image = frame;
        canvas->escaped = [&dialog] { dialog.reject(); };
        canvas->setToolTip("Click a mark on this frozen frame. Scroll to zoom.");
        layout->addWidget(canvas, 1);
        auto* line = new QHBoxLayout;
        QList<QLineEdit*> fields;
        for (int col = 2; col < task.columns.size(); ++col) {
            auto* field = new QLineEdit(&dialog);
            field->setAccessibleName(task.columns[col]);
            field->setPlaceholderText("mm");
            field->setObjectName(QString("markCoordinate%1").arg(col - 2));
            line->addWidget(new QLabel(task.columns[col]));
            line->addWidget(field);
            fields.append(field);
        }
        layout->addLayout(line);
        auto* actions = new QDialogButtonBox(&dialog);
        auto* close = actions->addButton(QDialogButtonBox::Close);
        auto* add = actions->addButton("Add point", QDialogButtonBox::AcceptRole);
        add->setObjectName("markAdd");
        add->setDefault(true);
        layout->addWidget(actions);
        QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);

        bool checking = tabs->currentWidget() == check || fit->rowCount() >= task.fitCount;
        std::optional<QPointF> pixel;
        auto next = [&] {
            tabs->setCurrentWidget(checking ? check : fit);
            const int target = checking ? task.checkCount : task.fitCount;
            const int number = table()->rowCount() + 1;
            instruction->setText(checking
                ? QString("Check %1 of %2 · Click a different mark.").arg(number).arg(qMax(number,target))
                : QString("Teach %1 of %2 · Click a mark.").arg(number).arg(qMax(number,target)));
            pixel.reset();
            canvas->points.clear();
            for (auto* source : {fit, check})
                for (const auto& row : rows(source)) {
                    const auto xy = row.toArray();
                    canvas->points.append({xy[0].toDouble(),xy[1].toDouble()});
                }
            canvas->selectPoint = true;
            canvas->setCursor(Qt::CrossCursor);
            canvas->update();
            for (auto* field : fields) { field->clear(); field->setEnabled(false); }
            add->setEnabled(false);
        };
        auto validate = [&] {
            bool valid = pixel.has_value();
            for (auto* field : fields) {
                bool ok;
                const double n = field->text().toDouble(&ok);
                valid = valid && ok && std::isfinite(n);
            }
            add->setEnabled(valid);
        };
        for (auto* field : fields)
            QObject::connect(field, &QLineEdit::textChanged, &dialog, validate);
        canvas->pointPicked = [&](QPointF point) {
            canvas->selectPoint = true;
            canvas->setCursor(Qt::CrossCursor);
            if (point.x() >= frame.width() || point.y() >= frame.height()) return;
            const int saved = canvas->points.size() - int(pixel.has_value());
            for (int i = 0; i < saved; ++i) {
                if (QLineF(point, canvas->points[i]).length() < 1.) {
                    instruction->setText("That mark is already recorded. Click a different mark.");
                    if (pixel) canvas->points.removeLast();
                    pixel.reset();
                    canvas->update();
                    for (auto* field : fields) { field->clear(); field->setEnabled(false); }
                    validate();
                    return;
                }
            }
            if (pixel) canvas->points.removeLast();
            pixel = point;
            canvas->points.append(point);
            canvas->update();
            instruction->setText(task.binding["sharedConveyor"].toBool()
                ? "Enter this mark’s measured conveyor position."
                : "Enter the robot tool position at this mark.");
            for (auto* field : fields) field->setEnabled(true);
            fields.first()->setFocus();
            validate();
        };
        QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
            if (!sameCamera()) {
                dialog.reject();
                result->setText("Camera settings changed. Review the samples.");
                return;
            }
            auto* target = table();
            const int row = target->rowCount();
            if (row >= 200) {
                dialog.reject();
                result->setText("Maximum 200 samples");
                return;
            }
            target->insertRow(row);
            target->setItem(row,0,new QTableWidgetItem(QString::number(pixel->x(),'f',3)));
            target->setItem(row,1,new QTableWidgetItem(QString::number(pixel->y(),'f',3)));
            for (int i = 0; i < fields.size(); ++i)
                target->setItem(row,i+2,new QTableWidgetItem(fields[i]->text().trimmed()));
            target->setCurrentCell(row,2);
            if (fit->rowCount() >= task.fitCount && check->rowCount() >= task.checkCount) {
                dialog.accept();
                show(C::solve(task, record()));
                return;
            }
            checking = fit->rowCount() >= task.fitCount;
            next();
        });
        next();
        dialog.exec();
    }
    void select(int i)
    {
        if (i < 0 || i >= tasks.size())
            return;
        const auto& t = tasks[i];
        key = t.key;
        auto r = read();
        auto data = drafts.value(key, r.calibration[key].toObject());
        static const QHash<QString,QString> prompts{
            {"joint","Turn one joint and measure its marker."}, {"tool","Measure the cup tip at each wrist pose."},
            {"point","Jog to the target, read Position, then capture it."}, {"check","Compare the expected state with what you observe."},
            {"frame","Enter the local mark, then capture the robot tip at that mark."},
            {"belt","Measure the same mark at several encoder readings."},
            {"speed","Time a mark between two fixed points on the belt."},
            {"optical","Compare two measured distances with the webcam travel display."},
            {"latency","Measure how far the moving mark leads its image."},
            {"trial","Compare the target with the measured result."}};
        summary->setText(t.method == "camera" ? (cameraFrame ? "Pick marks on the camera image." : "Enter pixel and measured coordinates for each mark.")
            : prompts.value(t.method, t.title));
        const bool robotPose = t.method == "point" || t.method == "tool" || t.method == "frame" ||
                               ((t.method == "camera" || t.method == "belt") && !t.binding["sharedConveyor"].toBool());
        const bool signal = t.method == "check" && (!t.binding["feedback"].toString().isEmpty() ||
                                                    !t.binding["variable"].toString().isEmpty());
        pick->setVisible(t.method == "camera" && bool(cameraFrame));
        get->setEnabled(robotPose || signal);
        summary->setToolTip(t.help);
        tabs->setTabEnabled(0, t.fitCount > 0);
        tabs->setCurrentIndex(t.fitCount ? 0 : 1);
        tolerance->setEnabled(t.method != "check");
        angleTolerance->setVisible(t.method == "point" ||
                                   (t.method == "trial" && t.columns.size() == 12));
        angleTolerance->setValue(data.value("angleTolerance").toDouble(1));
        tolerance->setSuffix(t.method == "scalar" && t.key!="pockets/phase" ? " °" : " mm");
        tolerance->setValue(data.value("tolerance").toDouble(t.tolerance));
        for (auto pair : {qMakePair(fit, QString("fit")), qMakePair(check, QString("check"))})
        {
            pair.first->setColumnCount(t.columns.size());
            pair.first->setHorizontalHeaderLabels(t.columns);
            pair.first->setToolTip(t.help);
            pair.first->setRowCount(0);
            for (auto row : data[pair.second].toArray())
            {
                int n = pair.first->rowCount();
                pair.first->insertRow(n);
                auto a = row.toArray();
                for (int c = 0; c < a.size(); ++c)
                    pair.first->setItem(
                        n, c,
                        new QTableWidgetItem(a[c].isDouble()
                                                 ? QString::number(a[c].toDouble(), 'g', 15)
                                                 : a[c].toString()));
            }
        }
        updateCounts();
        result->setText(C::status(t, r.calibration[key].toObject()));
        result->setToolTip(t.help);
    }
    void show(const C::Result& s)
    {
        result->setText(
            s.valid ? QString("Max %1 · RMS %2").arg(s.maximum, 0, 'f', 3).arg(s.rms, 0, 'f', 3)
                    : s.error);
    }
    void refresh()
    {
        auto r = read();
        if (recipeId != r.id)
        {
            key.clear();
            drafts.clear();
            recipeId = r.id;
        }
        tasks = C::tasks(r);
        bool reloadCurrent=false;
        if(appliedRecords!=r.calibration) {
            for(auto it=r.calibration.begin();it!=r.calibration.end();++it)
                if(appliedRecords[it.key()]!=it.value()){drafts.remove(it.key());if(it.key()==key)reloadCurrent=true;}
            appliedRecords=r.calibration;
        }
        const QString previous = key;
        QSignalBlocker b(list);
        list->clear();
        int selected = 0;
        for (int i = 0; i < tasks.size(); ++i)
        {
            auto t = tasks[i];
            auto state = C::status(t, r.calibration[t.key].toObject());
            auto* item = new QListWidgetItem((state == "Ready" ? "✓ " : "○ ") + t.title, list);
            item->setToolTip(t.help + "\n" + state);
            if (t.key == previous)
                selected = i;
        }
        list->setCurrentRow(selected);
        if (key.isEmpty() || key != tasks.value(selected).key || reloadCurrent)
            select(selected);
    }
};
AutomationCalibrationPanel::AutomationCalibrationPanel(Read r, Write w,
                                                       std::function<QJsonObject()> c, QWidget* p)
    : QWidget(p), d(std::make_unique<Impl>(this, r, w, c))
{
}
AutomationCalibrationPanel::~AutomationCalibrationPanel() = default;
void AutomationCalibrationPanel::refresh()
{
    d->refresh();
}

void AutomationCalibrationPanel::selectFirstPending()
{
    const auto recipe = d->read();
    for (int i = 0; i < d->tasks.size(); ++i) {
        const auto& task = d->tasks[i];
        if (C::status(task, recipe.calibration[task.key].toObject()) != "Ready") {
            d->list->setCurrentRow(i);
            break;
        }
    }
}

void AutomationCalibrationPanel::setCameraFrameProvider(std::function<QImage(const QString&)> provider)
{
    d->cameraFrame = std::move(provider);
    d->pick->setVisible(d->current().method == "camera" && bool(d->cameraFrame));
}
