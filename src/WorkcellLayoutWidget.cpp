#include "WorkcellLayoutWidget.h"
#include "WorkcellScene.h"
#include <QButtonGroup>
#include <QComboBox>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFormLayout>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cmath>
namespace
{
constexpr auto mime = "application/x-deltax-layout-device";
class Palette final : public QListWidget
{
  public:
    using QListWidget::QListWidget;

  protected:
    void startDrag(Qt::DropActions) override
    {
        if (!currentItem())
            return;
        auto* data = new QMimeData;
        data->setData(mime, currentItem()->data(Qt::UserRole).toString().toUtf8());
        QDrag drag(this);
        drag.setMimeData(data);
        drag.exec(Qt::CopyAction);
    }
};
QPointF layoutPoint(const QJsonObject& m)
{
    return {m["x"].toDouble(), m["y"].toDouble()};
}
QRectF footprint(const QString& id, const QJsonObject& m)
{
    double w = 34, h = 34;
    if (id == "robot0")
    {
        w = 70;
        h = 64;
    }
    if (id == "conveyor0")
    {
        w = m["length"].toDouble();
        h = m["width"].toDouble();
    }
    if (id == "encoder0")
    {
        w = 22;
        h = 22;
    }
    return {-w / 2, -h / 2, w, h};
}
} // namespace
WorkcellCanvas::WorkcellCanvas(QWidget* parent) : QWidget(parent)
{
    setObjectName("workcellCanvas");
    setAccessibleName("Cell layout");
    setMinimumSize(300, 230);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAcceptDrops(true);
    setToolTip(tr("Drag to orbit. Shift-drag, middle-drag or scroll with two fingers to pan. "
                  "Use the wheel or pinch to zoom at the pointer. Double-click to focus. "
                  "In the layout editor, left-drag a device to move it."));
    auto* bar = new QWidget(this);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(3);
    auto* group = new QButtonGroup(bar);
    for (const QString& label : {QString("3D"), QString("Top"), QString("Fit")})
    {
        auto* action = new QToolButton(bar);
        action->setObjectName("view" + label);
        action->setText(label);
        row->addWidget(action);
        if (label == "Fit")
        {
            action->setToolTip("Frame all devices and reset the viewing angle");
            connect(action, &QToolButton::clicked, this, [this] { fit(); });
        }
        else
        {
            const bool use3d = label == "3D";
            action->setCheckable(true);
            action->setChecked(use3d);
            group->addButton(action);
            action->setToolTip(use3d ? "Orbit the 3D workcell" : "Edit positions in the XY plane");
            connect(action, &QToolButton::clicked, this,
                    [this, use3d]
                    {
                        spatial = use3d;
                        drag = Drag::None;
                        dragButton = Qt::NoButton;
                        unsetCursor();
                        update();
                    });
        }
    }
    bar->adjustSize();
    bar->move(10, 10);
    view3d.fit({});
}
double WorkcellCanvas::scale() const
{
    return qMin(width() / span, height() / (span * .72));
}
std::optional<QPointF> WorkcellCanvas::worldAt(QPointF p) const
{
    if (spatial)
        return view3d.beltPoint(p, size());
    return topCenter + QPointF(p.x() - width() / 2., height() / 2. - p.y()) / scale();
}
void WorkcellCanvas::fit()
{
    view3d.fit(layoutData);
    topCenter = {};
    span = 640;
    for (const auto& id : layoutData.keys())
    {
        auto m = layoutData.value(id).toObject();
        auto r = footprint(id, m);
        const double radius = std::hypot(r.width(), r.height()) / 2;
        span = qMax(span, qMax(2.2 * (std::abs(layoutPoint(m).x()) + radius),
                               3.1 * (std::abs(layoutPoint(m).y()) + radius)));
    }
    update();
}
void WorkcellCanvas::place(const QString& id, QPointF p)
{
    if (!editable || !WorkcellScene::deviceIds().contains(id))
        return;
    auto m =
        layoutData.contains(id) ? layoutData.value(id).toObject() : WorkcellScene::defaults(id);
    m["x"] = qBound(-1000., std::round(p.x()), 1000.);
    m["y"] = qBound(-1000., std::round(p.y()), 1000.);
    selected = id;
    updateMount(id, m);
}
void WorkcellCanvas::updateMount(const QString& id, const QJsonObject& mount)
{
    const auto previousBelt = layoutData.value("conveyor0").toObject();
    layoutData[id] = mount;
    if ((id == "conveyor0" || id == "encoder0") && layoutData.contains("conveyor0") &&
        layoutData.contains("encoder0"))
    {
        const auto belt = layoutData.value("conveyor0").toObject();
        auto encoder = layoutData.value("encoder0").toObject();
        const auto frame = (id == "conveyor0" && !previousBelt.isEmpty()) ? previousBelt : belt;
        auto point = WorkcellScene::local(frame, layoutPoint(encoder));
        const double x = belt["length"].toDouble() / 2, y = belt["width"].toDouble() / 2;
        point = WorkcellScene::world(belt, {qBound(-x, point.x(), x), qBound(-y, point.y(), y)});
        encoder["x"] = point.x();
        encoder["y"] = point.y();
        encoder["angle"] = belt["angle"];
        layoutData["encoder0"] = encoder;
    }
    update();
    if (changed)
        changed();
}
void WorkcellCanvas::dragEnterEvent(QDragEnterEvent* e)
{
    if (editable && e->mimeData()->hasFormat(mime))
        e->acceptProposedAction();
}
void WorkcellCanvas::dropEvent(QDropEvent* e)
{
    if (editable && e->mimeData()->hasFormat(mime))
    {
        const auto destination = worldAt(e->position());
        if (!destination) return;
        place(QString::fromUtf8(e->mimeData()->data(mime)), *destination);
        e->acceptProposedAction();
    }
}
void WorkcellCanvas::mousePressEvent(QMouseEvent* e)
{
    if (drag != Drag::None) return;
    const auto button = e->button();
    const auto position = e->position();
    if (button == Qt::MiddleButton ||
        (button == Qt::LeftButton && e->modifiers().testFlag(Qt::ShiftModifier)) ||
        (!spatial && button == Qt::RightButton))
        drag = Drag::Pan;
    else if (spatial && (button == Qt::LeftButton || button == Qt::RightButton))
    {
        drag = Drag::Orbit;
        if (editable && button == Qt::LeftButton)
        {
            selected = view3d.deviceAt(position.toPoint());
            if (!selected.isEmpty())
            {
                // Preserve selection at side elevation while keeping XY edits stable.
                drag = Drag::None;
                if (const auto p = worldAt(position))
                {
                    offset = *p - layoutPoint(layoutData.value(selected).toObject());
                    drag = Drag::Device;
                }
            }
            if (changed) changed();
        }
    }
    else if (editable && button == Qt::LeftButton)
    {
        const auto p = *worldAt(position);
        selected.clear();
        for (const auto& id : QStringList{"encoder0", "camera0", "robot0", "conveyor0"})
        {
            if (!layoutData.contains(id)) continue;
            const auto m = layoutData.value(id).toObject();
            if (footprint(id, m).contains(WorkcellScene::local(m, p)))
            {
                selected = id;
                offset = p - layoutPoint(m);
                drag = Drag::Device;
                break;
            }
        }
        if (changed) changed();
    }
    if (drag != Drag::None)
    {
        dragButton = button;
        previousPointer = position;
        setCursor(drag == Drag::Pan || drag == Drag::Device ? Qt::SizeAllCursor : Qt::ClosedHandCursor);
    }
    update();
}
void WorkcellCanvas::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || e->modifiers().testFlag(Qt::ShiftModifier)) return;
    if (spatial)
    {
        if (!view3d.focus(e->position(), size())) return;
    }
    else
        topCenter = *worldAt(e->position());
    update();
}
void WorkcellCanvas::mouseMoveEvent(QMouseEvent* e)
{
    const auto delta = e->position() - previousPointer;
    previousPointer = e->position();
    if (drag == Drag::Orbit)
    {
        view3d.orbit(delta);
        update();
    }
    else if (drag == Drag::Pan)
        pan(delta);
    else if (drag == Drag::Device && editable)
    {
        if (const auto p = worldAt(e->position())) place(selected, *p - offset);
    }
}
void WorkcellCanvas::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != dragButton) return;
    drag = Drag::None;
    dragButton = Qt::NoButton;
    unsetCursor();
}
void WorkcellCanvas::pan(QPointF delta)
{
    if (spatial)
        view3d.pan(delta, size());
    else
        topCenter += QPointF(-delta.x(), delta.y()) / scale();
    update();
}
void WorkcellCanvas::zoom(double factor, QPointF anchor)
{
    if (spatial)
        view3d.zoom(factor, anchor, size());
    else
    {
        const auto before = *worldAt(anchor);
        span = qBound(40., span * factor, 9800.);
        topCenter += before - *worldAt(anchor);
    }
    update();
}
bool WorkcellCanvas::event(QEvent* e)
{
    if (e->type() == QEvent::NativeGesture)
    {
        auto* gesture = static_cast<QNativeGestureEvent*>(e);
        if (gesture->gestureType() == Qt::ZoomNativeGesture)
        {
            zoom(std::exp(-std::clamp(gesture->value(), -.5, .5)), gesture->position());
            return true;
        }
    }
    return QWidget::event(e);
}
void WorkcellCanvas::wheelEvent(QWheelEvent* e)
{
    if (!e->pixelDelta().isNull())
        pan(e->pixelDelta());
    else if (e->angleDelta().y())
        zoom(std::pow(.84, std::clamp(e->angleDelta().y() / 120., -8., 8.)), e->position());
    else if (e->angleDelta().x())
        pan({e->angleDelta().x() / 4., 0});
    e->accept();
}
void WorkcellCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (spatial)
    {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(rect(), view3d.render(size(), layoutData, state, selected));
        if (layoutData.isEmpty())
        {
            p.setPen(QColor("#c0d1d8"));
            p.drawText(rect(), Qt::AlignCenter, "Drop devices here");
        }
        return;
    }
    p.fillRect(rect(), QColor("#17212b"));
    const double k = scale();
    auto screen = [&](QPointF v) {
        v -= topCenter;
        return QPointF(width() / 2. + v.x() * k, height() / 2. - v.y() * k);
    };
    p.setPen(QColor("#2c3946"));
    const auto origin = screen({});
    const double grid = 50 * k;
    for (double x = std::fmod(origin.x(), grid); x < width(); x += grid)
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
    for (double y = std::fmod(origin.y(), grid); y < height(); y += grid)
        p.drawLine(QPointF(0, y), QPointF(width(), y));
    for (const auto& id : QStringList{"conveyor0", "robot0", "camera0", "encoder0"})
    {
        if (!layoutData.contains(id))
            continue;
        const auto m = layoutData.value(id).toObject();
        p.save();
        p.translate(screen(layoutPoint(m)));
        p.scale(k, -k);
        p.rotate(m["angle"].toDouble());
        auto pen = QPen(selected == id ? QColor("#ffffff") : QColor("#a5c5d4"));
        pen.setCosmetic(true);
        p.setPen(pen);
        const auto r = footprint(id, m);
        if (id == "conveyor0")
        {
            p.setBrush(QColor("#355660"));
            p.drawRoundedRect(r, 6, 6);
            p.setBrush(Qt::NoBrush);
            for (double x = r.left() + 15; x < r.right() - 8; x += 30)
            {
                p.drawLine(QPointF(x, -5), QPointF(x + 5, 0));
                p.drawLine(QPointF(x + 5, 0), QPointF(x, 5));
            }
        }
        else if (id == "camera0")
        {
            auto f = m["fieldWidth"].toDouble();
            p.setBrush(QColor(60, 170, 220, 24));
            p.drawRect(QRectF(-f / 2, -.375 * f, f, .75 * f));
            p.setBrush(QColor("#2589a4"));
            p.drawRoundedRect(r, 4, 4);
            p.drawEllipse(QPointF(), 6, 6);
        }
        else if (id == "robot0")
        {
            p.setBrush(QColor("#565687"));
            p.drawPolygon(QPolygonF{{0, r.top()}, {r.right(), r.bottom()}, {r.left(), r.bottom()}});
            auto tool = QPointF(state["x"].toDouble(), state["y"].toDouble());
            for (auto a : QPolygonF{{0, r.top()}, {r.right(), r.bottom()}, {r.left(), r.bottom()}})
                p.drawLine(a, tool);
            p.drawEllipse(tool, 4, 4);
        }
        else
        {
            p.setBrush(QColor("#b37a34"));
            p.drawEllipse(r);
        }
        p.restore();
        p.setPen(QColor("#ecf4fa"));
        p.drawText(screen(layoutPoint(m)) + QPointF(8, -10),
                   id == "robot0" ? m["model"].toString("Delta X 2") : WorkcellScene::label(id));
    }
    p.setBrush(QColor("#f2ca78"));
    p.setPen(Qt::NoPen);
    const auto belt = layoutData["conveyor0"].toObject();
    for (const auto& value : state["parts"].toArray()) {
        const auto item = value.toObject();
        const auto center = screen(layoutPoint(item));
        if (belt["orientedParts"].toBool()) {
            p.save();
            p.translate(center);
            p.scale(k, -k);
            p.rotate(belt["angle"].toDouble() + item["angle"].toDouble());
            p.drawPolygon(WorkcellScene::paddleOutline.data(), int(WorkcellScene::paddleOutline.size()));
            p.restore();
        } else p.drawEllipse(center, qMax(2., 5 * k), qMax(2., 3 * k));
    }
    p.setPen(QColor("#a7bac7"));
    p.drawText(10, height() - 10, "XY   ·   50 mm grid");
    if (layoutData.isEmpty())
        p.drawText(rect(), Qt::AlignCenter, "Drop devices here");
}
WorkcellLayoutDialog::WorkcellLayoutDialog(const QJsonObject& initial, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Cell builder");
    resize(920, 600);
    auto* root = new QVBoxLayout(this);
    auto* body = new QHBoxLayout;
    root->addLayout(body, 1);
    auto* side = new QVBoxLayout;
    body->addLayout(side);
    auto* palette = new Palette;
    palette->setObjectName("scenePalette");
    palette->setDragEnabled(true);
    palette->setMaximumSize(185, 125);
    side->addWidget(palette);
    for (const auto& id : WorkcellScene::deviceIds())
    {
        auto* item = new QListWidgetItem(WorkcellScene::label(id), palette);
        item->setData(Qt::UserRole, id);
    }
    palette->setCurrentRow(0);
    auto* add = new QPushButton;
    add->setObjectName("sceneAddDevice");
    auto updateAction = [palette, add, this] {
        const auto* item = palette->currentItem();
        if (!item) return;
        const auto id = item->data(Qt::UserRole).toString();
        const auto name = WorkcellScene::label(id);
        add->setText(canvas->layoutData.contains(id) ? tr("Select %1").arg(name)
                                                     : tr("Add %1").arg(name));
    };
    side->addWidget(add);
    auto* starter = new QPushButton("Add all three");
    starter->setObjectName("sceneStarter");
    side->addWidget(starter);
    auto* title = new QLabel;
    side->addWidget(title);
    auto* form = new QFormLayout;
    side->addLayout(form);
    canvas = new WorkcellCanvas;
    canvas->editable = true;
    canvas->layoutData = initial;
    body->addWidget(canvas, 1);
    canvas->fit();
    auto* model = new QComboBox;
    model->setObjectName("layoutRobotModel");
    model->addItems({"Delta X 1", "Delta X 2", "Delta X S", "Delta X S V6", "Delta X S V4"});
    model->setToolTip("Choose the controller timing profile. Delta X S uses the V4/V5 planner.");
    form->addRow("Robot", model);
    connect(model, &QComboBox::currentTextChanged, this,
            [this](const QString& name)
            {
                if (canvas->selected != "robot0")
                    return;
                auto robot = canvas->layoutData.value("robot0").toObject();
                robot["model"] = name;
                canvas->updateMount("robot0", robot);
            });
    QMap<QString, QDoubleSpinBox*> fields;
    for (auto field : QStringList{"x", "y", "angle", "length", "width", "contactZ", "fieldWidth",
                                  "height", "pitch", "tilt", "mmPerCount"})
    {
        auto* edit = new QDoubleSpinBox;
        edit->setObjectName("scene_" + field);
        edit->setKeyboardTracking(false);
        edit->setDecimals(field == "mmPerCount" ? 3 : 1);
        edit->setRange(-1000, 1000);
        QString text = field.toUpper();
        if (field=="pitch" || field=="tilt") {
            const int limit = field=="pitch" ? 20 : 45;
            edit->setRange(-limit,limit);text=field=="pitch" ? "Belt pitch" : "Camera tilt";
            edit->setSuffix(" °");
            edit->setToolTip(field == "pitch" ? "Slope up or down along the belt." : "Tilt away from looking straight down.");
        } else if (field == "angle")
        {
            edit->setRange(-180, 180);
            text = "Direction";
            edit->setToolTip("Heading in the horizontal XY plane. 0° follows +X and 90° follows +Y.");
            edit->setSuffix(" °");
        }
        else
        {
            edit->setSuffix(" mm");
            if (field == "length")
            {
                edit->setRange(100, 1500);
                text = "Length";
            }
            if (field == "width")
            {
                edit->setRange(25, 400);
                text = "Width";
            }
            if (field == "contactZ")
            {
                edit->setRange(-330, -200);
                text = "Pick Z";
            }
            if (field == "fieldWidth")
            {
                edit->setRange(40, 1200);
                text = "View width";
            }
            if (field == "height")
            {
                edit->setRange(60, 600);
                text = "Height";
            }
            if (field == "mmPerCount")
            {
                edit->setRange(.001, 10);
                edit->setSingleStep(.01);
                text = "Per count";
            }
        }
        fields[field] = edit;
        form->addRow(text, edit);
        connect(edit, &QDoubleSpinBox::valueChanged, this,
                [this, field](double value)
                {
                    if (canvas->selected.isEmpty())
                        return;
                    auto m = canvas->layoutData.value(canvas->selected).toObject();
                    m[field] = value;
                    canvas->updateMount(canvas->selected, m);
                });
    }
    auto* continuous = new QCheckBox("Continuous feed");
    auto* randomAngles = new QCheckBox("Random part angles");
    auto* tray = new QCheckBox("Drop tray");
    continuous->setObjectName("sceneContinuousFeed");
    randomAngles->setObjectName("sceneRandomAngles");
    tray->setObjectName("sceneDropTray");
    form->addRow(continuous);
    form->addRow(randomAngles);
    form->addRow(tray);
    for (auto pair : {qMakePair(continuous, QString("continuousFeed")),
                      qMakePair(randomAngles, QString("orientedParts"))}) {
        connect(pair.first, &QCheckBox::clicked, this, [this, key = pair.second](bool checked) {
            auto belt = canvas->layoutData["conveyor0"].toObject();
            if (checked) belt[key] = true;
            else belt.remove(key);
            canvas->updateMount("conveyor0", belt);
        });
    }
    const auto defaultStand = WorkcellScene::inclinedStarter()["robot0"].toObject()["placeStand"].toArray();
    connect(tray, &QCheckBox::clicked, this, [this, defaultStand](bool checked) {
        auto robot = canvas->layoutData["robot0"].toObject();
        if (checked) robot["placeStand"] = defaultStand;
        else robot.remove("placeStand");
        canvas->updateMount("robot0", robot);
    });
    QList<QDoubleSpinBox*> trayFields;
    for (const auto& axis : QStringList{"X", "Y", "Z"}) {
        auto* field = new QDoubleSpinBox;
        field->setObjectName("sceneTray" + axis);
        field->setKeyboardTracking(false);
        field->setRange(-1000, 1000);
        field->setSuffix(" mm");
        field->setToolTip("Tray centre in robot coordinates");
        const int index = trayFields.size();
        trayFields.append(field);
        form->addRow("Tray " + axis, field);
        connect(field, &QDoubleSpinBox::valueChanged, this, [this,index](double value) {
            auto robot = canvas->layoutData["robot0"].toObject();
            auto pos = robot["placeStand"].toArray();
            if (pos.size() != 3) return;
            pos[index] = value;
            robot["placeStand"] = pos;
            canvas->updateMount("robot0", robot);
        });
    }
    auto* remove = new QPushButton("Remove device");
    side->addWidget(remove);
    side->addStretch();
    auto* footer = new QHBoxLayout;
    root->addLayout(footer);
    auto* status = new QLabel;
    footer->addWidget(status, 1);
    auto* actions = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    footer->addWidget(actions);
    auto* ok = actions->button(QDialogButtonBox::Ok);
    ok->setText(initial.isEmpty() ? "Create simulation" : "Apply");
    ok->setObjectName("sceneApply");
    connect(palette, &QListWidget::currentRowChanged, this, updateAction);
    canvas->changed = [=]
    {
        const auto id = canvas->selected;
        const auto device = canvas->layoutData.value(id).toObject();
        form->setRowVisible(model, id == "robot0");
        form->setRowVisible(continuous, id == "conveyor0");
        form->setRowVisible(randomAngles, id == "conveyor0");
        continuous->setChecked(device["continuousFeed"].toBool());
        randomAngles->setChecked(device["orientedParts"].toBool());
        const auto stand = device["placeStand"].toArray();
        form->setRowVisible(tray, id == "robot0");
        tray->setChecked(stand.size() == 3);
        for (int i = 0; i < trayFields.size(); ++i) {
            form->setRowVisible(trayFields[i], id == "robot0" && tray->isChecked());
            if (tray->isChecked()) {
                QSignalBlocker block(trayFields[i]);
                trayFields[i]->setValue(stand[i].toDouble());
            }
        }
        if (id == "robot0")
        {
            QSignalBlocker block(model);
            model->setCurrentText(device["model"].toString("Delta X 2"));
        }
        title->setText(id == "encoder0" ? "encoder0 → conveyor0"
                       : id.isEmpty()
                           ? QString()
                           : (id == "robot0" ? model->currentText() : WorkcellScene::label(id)) +
                                 " · " + id);
        for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        {
            QSignalBlocker b(it.value());
            form->setRowVisible(it.value(), (device.contains(it.key()) ||
                                             (id == "camera0" && (it.key() == "height" || it.key()=="tilt")) || (id=="conveyor0" && it.key()=="pitch")) &&
                                                !(id == "encoder0" && it.key() == "angle"));
            it.value()->setValue(
                device[it.key()].toDouble(it.key() == "height" ? WorkcellScene::CameraHeight : 0.));
        }
        const auto issue = WorkcellScene::validate(canvas->layoutData);
        if (canvas->state.value("layout").toObject() != canvas->layoutData)
        {
            canvas->state =
                issue.isEmpty() ? WorkcellScene(canvas->layoutData).snapshot() : QJsonObject{};
        }
        int installed = 0;
        for (int i = 0; i < palette->count(); ++i) {
            auto* item = palette->item(i);
            const auto deviceId = item->data(Qt::UserRole).toString();
            const bool present = canvas->layoutData.contains(deviceId);
            const auto label = WorkcellScene::label(deviceId);
            item->setText(present ? tr("%1  ✓").arg(label)
                                  : deviceId == "encoder0" ? tr("%1 (optional)").arg(label) : label);
            if (present && deviceId != "encoder0") ++installed;
        }
        updateAction();
        status->setText(issue.isEmpty() ? (initial.isEmpty() ? tr("Ready to create") : QString()) :
                        installed < 3 ? tr("%1 of 3 devices · %2").arg(installed).arg(issue) : issue);
        ok->setEnabled(issue.isEmpty());
        remove->setEnabled(!id.isEmpty());
        starter->setVisible(canvas->layoutData.isEmpty());
    };
    auto insert = [=]
    {
        auto id = palette->currentItem()->data(Qt::UserRole).toString();
        if (canvas->layoutData.contains(id)) {
            canvas->selected = id;
            canvas->changed();
            canvas->update();
            return;
        }
        canvas->place(id, layoutPoint(WorkcellScene::defaults(id)));
        for (int i = 0; i < palette->count(); ++i) {
            const auto next = palette->item(i)->data(Qt::UserRole).toString();
            if (next != "encoder0" && !canvas->layoutData.contains(next)) {
                palette->setCurrentRow(i);
                break;
            }
        }
    };
    connect(add, &QPushButton::clicked, this, insert);
    connect(palette, &QListWidget::itemDoubleClicked, this, [=](QListWidgetItem*) { insert(); });
    connect(starter, &QPushButton::clicked, this,
            [=]
            {
                canvas->layoutData = WorkcellScene::starter();
                canvas->selected = "robot0";
                canvas->changed();
                canvas->fit();
            });
    connect(remove, &QPushButton::clicked, this,
            [=]
            {
                canvas->layoutData.remove(canvas->selected);
                canvas->selected.clear();
                canvas->changed();
                canvas->update();
            });
    connect(actions, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(actions, &QDialogButtonBox::rejected, this, &QDialog::reject);
    canvas->changed();
}
