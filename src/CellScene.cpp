#include "CellScene.h"
#include "UsbCameraDiscovery.h"
#include "CellCalibration.h"
#include "CellViewport.h"
#include "VariableManager.h"

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace
{
const QStringList axes{"X", "Y", "Z", "Roll", "Pitch", "Yaw"};
const QString removedCamerasKey = QStringLiteral("Devices.RemovedCameras");
QString poseKey(const QString& id)
{
    return id + ".Pose.";
}
QString canonicalCameraIdentity(const QString& identity)
{
    if (identity.startsWith(QStringLiteral("webcam:")))
        return QStringLiteral("webcam:") + UsbCameraDiscovery::identityKey(identity.mid(7));
    if (!identity.startsWith("industrial:")) return identity;
    const auto fields=identity.mid(11).split(QStringLiteral("  ·  "));
    if (fields.size()<3) return identity;
    for (const auto& part:fields) {
        if (part.startsWith("S/N ") && !part.mid(4).trimmed().isEmpty())
            return QStringLiteral("industrial:%1:serial:%2")
                .arg(fields.first().section(' ',0,0),part.mid(4).trimmed());
    }
    return identity;
}
CellPose initialPose(const QString& id)
{
    int i = 0;
    while (i < id.size() && !id[i].isDigit())
        ++i;
    const double offset = id.mid(i).toInt() * 260.;
    CellPose p;
    if (id.startsWith("robot"))
        p.axis = {offset, 0, 240, 0, 0, 0};
    else if (id.startsWith("camera"))
        p.axis = {offset - 180, 100, 170, -20, 0, 0};
    else if (id.startsWith("encoder"))
        p.axis = {offset - 140, -72, 0, 0, 0, 0};
    else if (id.startsWith("slider"))
        p.axis = {offset, 150, 0, 0, 0, 0};
    else if (id.startsWith("device"))
        p.axis = {offset + 150, -120, 0, 0, 0, 0};
    else
        p.axis[0] = offset;
    return p;
}
} // namespace

QMatrix4x4 CellPose::transform() const
{
    QMatrix4x4 m;
    m.translate(axis[0], axis[1], axis[2]);
    m.rotate(axis[5], 0, 0, 1);
    m.rotate(axis[4], 0, 1, 0);
    m.rotate(axis[3], 1, 0, 0);
    return m;
}

// The viewport has no access to device transports. Navigation only edits View.
class CellCanvas final : public QWidget
{
  public:
    enum Tool
    {
        Navigate,
        MoveXY,
        MoveZ,
        RotateX,
        RotateY,
        RotateZ
    };
    explicit CellCanvas(CellScene* owner) : QWidget(owner), scene(owner)
    {
        setObjectName("cellCanvas");
        setMinimumSize(160, 150);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(tr("3D cell layout"));
        setToolTip(tr("Drag to orbit. Shift-drag to pan. Alt-right-drag to roll. Scroll to zoom. F "
                      "frames selection."));
    }
    void setTool(int index)
    {
        tool = static_cast<Tool>(index);
        setCursor(tool == Navigate ? Qt::OpenHandCursor : Qt::ArrowCursor);
    }
    void fit(bool selectedOnly = false, bool visionOnly = false)
    {
        QVector3D lo, hi;
        bool first = true;
        auto extend = [&](QVector3D p)
        {
            if (first)
            {
                lo = hi = p;
                first = false;
            }
            for (int j = 0; j < 3; ++j)
            {
                lo[j] = std::min(lo[j], p[j]);
                hi[j] = std::max(hi[j], p[j]);
            }
        };
        for (const auto& id : scene->m_order)
        {
            if (visionOnly)
                break;
            if (selectedOnly && scene->m_selected != id)
                continue;
            const auto pose = scene->m_nodes.value(id).draft.transform();
            for (const auto& t : Cell3D::mesh(id))
                for (const QVector3D& v : {t.a, t.b, t.c})
                    extend(pose.map(v));
        }
        if (visionOnly)
            for (const auto& xy : scene->m_footprint)
                extend(CellCalibration::onPlane(scene->appliedTransform(scene->m_visionRobot), xy,
                                                scene->m_planeZ));
        if (!first)
        {
            view.center = (lo + hi) * .5f;
            view.span = std::max(5., (hi - lo).length() * 1.18);
        }
        update();
    }
    void preset(QQuaternion q)
    {
        view.rotation = q;
        fit();
    }
    void restore()
    {
        view.resetOrientation();
        fit();
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QLinearGradient bg(0, 0, 0, height());
        bg.setColorAt(0, QColor("#273645"));
        bg.setColorAt(1, QColor("#141d27"));
        p.fillRect(rect(), bg);
        auto project = [&](QVector3D v) { return view.project(v, size()); };
        auto line = [&](QVector3D a, QVector3D b, QColor c, double w = 1)
        {
            p.setPen(QPen(c, w));
            p.drawLine(project(a), project(b));
        };
        // Keep the world XY reference legible across scales; faded below/edge-on.
        const float spacing = std::pow(10., std::floor(std::log10(70. / view.scale(size()))));
        const float step = spacing * (spacing * view.scale(size()) < 24 ? 5 : 1);
        const float cx = std::floor(view.center.x() / step) * step,
                    cy = std::floor(view.center.y() / step) * step;
        const int n = std::clamp(
            int(std::ceil(std::hypot(width(), height()) / (step * view.scale(size())))), 16, 100);
        float extent = n * step;
        for (int i = -n; i <= n; ++i)
        {
            const QColor ink(i % 5 == 0 ? "#3a4957" : "#2c3945");
            line({cx - extent, cy + i * step, 0}, {cx + extent, cy + i * step, 0}, ink);
            line({cx + i * step, cy - extent, 0}, {cx + i * step, cy + extent, 0}, ink);
        }
        renderedIds = scene->m_order;
        surface.begin(size(), std::max(1.5, devicePixelRatioF()));
        for (int i = 0; i < renderedIds.size(); ++i)
        {
            const auto& id = renderedIds[i];
            surface.draw(Cell3D::mesh(id), scene->m_nodes.value(id).draft.transform(), view, i);
        }
        surface.outline(renderedIds.indexOf(scene->m_selected));
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(rect(), surface.image());
        // A planar calibration measures an area, not a camera frustum.
        if (!scene->m_footprint.isEmpty())
        {
            QPolygonF poly;
            const auto frame = scene->appliedTransform(scene->m_visionRobot);
            for (const auto& xy : scene->m_footprint)
                poly << project(CellCalibration::onPlane(frame, xy, scene->m_planeZ));
            p.setPen(QPen(QColor("#64ddfc"), 1.8, Qt::DashLine));
            p.setBrush(QColor(49, 186, 220, 43));
            p.drawPolygon(poly);
            p.setPen(QColor("#a0eaff"));
            p.drawText(QRect(12, 10, width() - 24, 26), Qt::AlignLeft | Qt::AlignVCenter,
                       scene->m_visionLabel);
        }
        const auto trackingFrame = scene->appliedTransform(scene->m_trackingRobot);
        for (const auto& object : scene->m_trackingObjects)
        {
            if (object.isPicked)
                continue;
            const QPointF xy(object.center.x(), object.center.y());
            if (!std::isfinite(xy.x()) || !std::isfinite(xy.y()))
                continue;
            p.setPen(QPen(QColor("#f7ddb1"), 1.2));
            p.setBrush(object.claimOwner.isEmpty() ? QColor("#db9d40") : QColor("#fc654f"));
            p.drawEllipse(project(CellCalibration::onPlane(trackingFrame, xy, scene->m_planeZ)), 4,
                          4);
        }
        const QColor colors[] = {QColor("#ff9591"), QColor("#96dfaa"), QColor("#85bbff")};
        for (int i = 0; i < 3; ++i)
        {
            QVector3D axis;
            axis[i] = 1;
            const QVector3D dir = view.rotation.conjugated().rotatedVector(axis);
            QPointF o(40, height() - 37), d(22 * dir.x(), -22 * dir.y());
            p.setPen(QPen(colors[i], 2));
            p.drawLine(o, o + d);
            p.drawText(o + d + QPointF(3, -2), axes[i]);
        }
        if (!scene->m_selected.isEmpty() && tool != Navigate)
        {
            const auto pose = scene->m_nodes.value(scene->m_selected).draft.transform();
            for (int j = 0; j < 3; ++j)
            {
                QVector3D axis;
                axis[j] = 32;
                line(pose.map(QVector3D()), pose.map(axis), colors[j], 2);
            }
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        press = last = e->position();
        dragged = false;
        button = e->button();
        const bool right = button == Qt::RightButton;
        if (button == Qt::MiddleButton || (e->modifiers() & Qt::ShiftModifier))
            action = Pan;
        else if (right && (e->modifiers() & Qt::AltModifier))
            action = Roll;
        else if (right || (button == Qt::LeftButton && tool == Navigate))
            action = Orbit;
        else if (button == Qt::LeftButton)
        {
            const auto id = hit(last);
            if (id.isEmpty())
                action = Orbit;
            else
            {
                scene->selectDevice(id);
                action = Edit;
            }
        }
        else
            action = None;
        if (action != None)
            setCursor(Qt::ClosedHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (action == None || !(e->buttons() & button))
            return;
        if (!dragged &&
            (e->position() - press).manhattanLength() < QApplication::startDragDistance())
            return;
        dragged = true;
        const auto d = e->position() - last;
        last = e->position();
        if (action == Pan)
            view.pan(d, size());
        if (action == Orbit)
            view.orbit(d);
        if (action == Roll)
            view.roll(d.x());
        if (action == Edit && scene->m_nodes.contains(scene->m_selected))
        {
            const auto a = scene->m_nodes.value(scene->m_selected).draft.axis;
            if (tool >= RotateX)
            {
                const int i = 3 + int(tool) - int(RotateX);
                scene->edit(i, std::remainder(a[i] + d.x() * .5, 360.));
            }
            else
            {
                const auto delta = view.planeDrag(d, size(), tool == MoveZ);
                if (tool == MoveZ)
                    scene->edit(2, a[2] + delta.z());
                else
                {
                    scene->edit(0, a[0] + delta.x());
                    scene->edit(1, a[1] + delta.y());
                }
            }
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() != button)
            return;
        if (!dragged && action == Orbit && button == Qt::LeftButton)
        {
            auto id = hit(e->position());
            if (!id.isEmpty())
                scene->selectDevice(id);
        }
        action = None;
        setTool(tool);
    }
    void wheelEvent(QWheelEvent* e) override
    {
        const double steps =
            e->pixelDelta().isNull() ? e->angleDelta().y() / 120. : e->pixelDelta().y() / 70.;
        view.zoomAt(steps, e->position(), size());
        update();
        e->accept();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_F && e->modifiers() == Qt::NoModifier)
        {
            fit(true);
            return;
        }
        if (e->key() == Qt::Key_Home && e->modifiers() == Qt::NoModifier)
        {
            restore();
            return;
        }
        QWidget::keyPressEvent(e);
    }

  private:
    QString hit(QPointF p) const
    {
        return renderedIds.value(surface.pick(p));
    }
    CellScene* scene;
    Cell3D::View view;
    Cell3D::Surface surface;
    QStringList renderedIds;
    Tool tool = Navigate;
    enum
    {
        None,
        Orbit,
        Pan,
        Roll,
        Edit
    } action = None;
    QPointF press, last;
    Qt::MouseButton button = Qt::NoButton;
    bool dragged = false;
};

CellScene::CellScene(QString project, QWidget* parent) : QWidget(parent), m_project(project)
{
    setObjectName("cellScene");
    auto* layout = new QVBoxLayout(this);
    auto* toolbar = new QHBoxLayout;
    m_devices = new QComboBox(this);
    m_devices->setAccessibleName(tr("Scene device"));
    m_devices->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_devices->setMinimumContentsLength(8);
    auto* tool = new QComboBox(this);
    tool->setAccessibleName(tr("Drag tool"));
    tool->addItems(
        {tr("Orbit"), tr("Move XY"), tr("Move Z"), tr("Rotate X"), tr("Rotate Y"), tr("Rotate Z")});
    auto* fit = new QToolButton(this);
    fit->setText(tr("Fit view"));
    fit->setAccessibleName(tr("Fit view and view presets"));
    fit->setPopupMode(QToolButton::MenuButtonPopup);
    fit->setToolTip(tr("Frame all devices. Open the menu for standard views."));
    toolbar->addWidget(m_devices, 1);
    toolbar->addWidget(tool);
    toolbar->addWidget(fit);
    layout->addLayout(toolbar);
    m_canvas = new CellCanvas(this);
    layout->addWidget(m_canvas, 1);
    connect(tool, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i) { m_canvas->setTool(i); });
    m_canvas->setTool(CellCanvas::Navigate);
    connect(fit, &QToolButton::clicked, this, [this] { m_canvas->fit(); });
    auto* views = new QMenu(fit);
    fit->setMenu(views);
    views->addAction(tr("Frame selected (F)"), this, [this] { m_canvas->fit(true); });
    auto* fitVision =
        views->addAction(tr("Frame vision coverage"), this, [this] { m_canvas->fit(false, true); });
    connect(views, &QMenu::aboutToShow, this,
            [this, fitVision] { fitVision->setEnabled(!m_footprint.isEmpty()); });
    views->addAction(tr("Isometric (Home)"), this, [this] { m_canvas->restore(); });
    views->addSeparator();
    auto preset = [this, views](const QString& name, QQuaternion orientation)
    { views->addAction(name, this, [this, orientation] { m_canvas->preset(orientation); }); };
    preset(tr("Top"), QQuaternion());
    preset(tr("Front"), QQuaternion::fromAxisAndAngle(1, 0, 0, 90));
    preset(tr("Right"),
           QQuaternion::fromAxisAndAngle(0, 0, 1, 90) * QQuaternion::fromAxisAndAngle(1, 0, 0, 90));
    preset(tr("Bottom"), QQuaternion::fromAxisAndAngle(1, 0, 0, 180));
    auto* grid = new QGridLayout;
    for (int i = 0; i < 6; ++i)
    {
        auto* box = new QDoubleSpinBox(this);
        m_fields[i] = box;
        box->setRange(i < 3 ? -100000. : -180., i < 3 ? 100000. : 180.);
        box->setDecimals(2);
        box->setSuffix(i < 3 ? tr(" mm") : QString(QChar(0xb0)));
        box->setKeyboardTracking(false);
        box->setObjectName("pose" + axes[i]);
        box->setAccessibleName(axes[i]);
        auto* label = new QLabel(axes[i], this);
        label->setBuddy(box);
        grid->addWidget(label, (i / 3) * 2, i % 3);
        grid->addWidget(box, (i / 3) * 2 + 1, i % 3);
        connect(box, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [this, i](double v) { edit(i, v); });
    }
    layout->addLayout(grid);
    auto* plane = new QDoubleSpinBox(this);
    plane->setRange(-100000, 100000);
    plane->setSuffix(tr(" mm"));
    plane->setKeyboardTracking(false);
    plane->setToolTip(tr(
        "World height of the vision and tracking overlay. This does not recalibrate the camera."));
    m_planeZ =
        VariableManager::instance().getVarScoped(m_project, "Cell.VisionPlaneZ", 0.).toDouble();
    plane->setValue(m_planeZ);
    auto* planeRow = new QHBoxLayout;
    auto* planeLabel = new QLabel(tr("Overlay plane Z"), this);
    planeLabel->setBuddy(plane);
    planeRow->addWidget(planeLabel);
    planeRow->addWidget(plane);
    planeRow->addStretch();
    layout->addLayout(planeRow);
    connect(plane, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double value)
            {
                m_planeZ = value;
                auto& vars = VariableManager::instance();
                vars.updateVarScoped(m_project, "Cell.VisionPlaneZ", value);
                vars.scheduleSave();
                m_canvas->update();
            });
    auto* footer = new QHBoxLayout;
    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    m_save = new QPushButton(tr("Apply pose"), this);
    m_save->setObjectName("applyPose");
    m_revert = new QPushButton(tr("Revert"), this);
    m_revert->setObjectName("revertPose");
    footer->addWidget(m_state, 1);
    footer->addWidget(m_revert);
    footer->addWidget(m_save);
    layout->addLayout(footer);
    connect(m_devices, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int i)
            {
                if (i >= 0)
                    selectDevice(m_devices->itemData(i).toString());
            });
    connect(m_save, &QPushButton::clicked, this, &CellScene::save);
    connect(m_revert, &QPushButton::clicked, this,
            [this]
            {
                if (!m_nodes.contains(m_selected))
                    return;
                auto& n = m_nodes[m_selected];
                n.draft = n.saved;
                syncEditor();
            });
    // Filter at the emitter: do not enqueue camera/robot telemetry on the GUI thread.
    auto notice = [this, root = m_project + "."](const QString& key)
    {
        if (!key.startsWith(root) || !key.contains(".Pose."))
            return;
        const QString id = key.mid(root.size()).section('.', 0, 0);
        QMetaObject::invokeMethod(
            this,
            [this, id]
            {
                auto it = m_nodes.find(id);
                if (it == m_nodes.end())
                    return;
                readPose(it.value());
                syncEditor();
            },
            Qt::QueuedConnection);
    };
    auto& vm = VariableManager::instance();
    connect(
        &vm, &VariableManager::varUpdated, this,
        [notice](const QString& k, const QVariant&) { notice(k); }, Qt::DirectConnection);
    connect(
        &vm, &VariableManager::varsUpdated, this,
        [notice](const QHash<QString, QVariant>& batch)
        {
            QSet<QString> seen;
            for (auto it = batch.cbegin(); it != batch.cend(); ++it)
            {
                const int cut = it.key().indexOf(".Pose.");
                if (cut < 0)
                    continue;
                const auto prefix = it.key().left(cut);
                if (!seen.contains(prefix))
                {
                    seen.insert(prefix);
                    notice(it.key());
                }
            }
        },
        Qt::DirectConnection);
    syncEditor();
}

void CellScene::readPose(Node& node)
{
    const bool dirty = node.saved.axis != node.draft.axis;
    const auto prefix = poseKey(node.device.id);
    auto& vars = VariableManager::instance();
    CellPose p = initialPose(node.device.id);
    node.placed = true;
    for (int i = 0; i < 6; ++i)
    {
        bool ok = false;
        double v = vars.getVarScoped(m_project, prefix + axes[i]).toDouble(&ok);
        if (!ok || !std::isfinite(v) || std::abs(v) > (i < 3 ? 100000. : 180.))
        {
            node.placed = false;
            break;
        }
        p.axis[i] = v;
    }
    node.saved = node.placed ? p : initialPose(node.device.id);
    if (!dirty)
        node.draft = node.saved;
}

void CellScene::setDevices(const QVector<CellDevice>& devices)
{
    QStringList order;
    const QSignalBlocker block(m_devices);
    for (const auto& d : devices)
    {
        if (d.id.isEmpty() || order.contains(d.id))
            continue;
        order << d.id;
        if (!m_nodes.contains(d.id))
        {
            Node node;
            node.device = d;
            readPose(node);
            m_nodes.insert(d.id, node);
        }
        else
            m_nodes[d.id].device = d;
    }
    const bool changed = order != m_order;
    const bool firstLayout = m_order.isEmpty() && !order.isEmpty();
    for (const QString& id : m_order)
        if (!order.contains(id))
            m_nodes.remove(id);
    m_order = order;
    if (!m_nodes.contains(m_selected))
        m_selected = order.value(0);
    if (changed)
        m_devices->clear();
    for (int i = 0; i < order.size(); ++i)
    {
        const auto d = m_nodes.value(order[i]).device;
        if (changed)
            m_devices->addItem(d.name, d.id);
        else
            m_devices->setItemText(i, d.name);
        m_devices->setItemData(i, d.id + " · " + d.status, Qt::ToolTipRole);
    }
    m_devices->setCurrentIndex(order.indexOf(m_selected));
    if (firstLayout)
        m_canvas->fit();
    syncEditor();
}

void CellScene::selectDevice(const QString& id)
{
    if (!m_nodes.contains(id))
        return;
    m_selected = id;
    const QSignalBlocker block(m_devices);
    m_devices->setCurrentIndex(m_order.indexOf(id));
    syncEditor();
    emit deviceSelected(id);
}
bool CellScene::event(QEvent* e)
{
    // Do not let window-wide robot jog shortcuts consume layout-editor input.
    if (e->type() == QEvent::ShortcutOverride)
    {
        const auto* k = static_cast<QKeyEvent*>(e);
        if (!(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
        {
            e->accept();
            return true;
        }
    }
    return QWidget::event(e);
}
void CellScene::edit(int i, double v)
{
    if (!m_nodes.contains(m_selected))
        return;
    auto* field = m_fields[i];
    const QSignalBlocker block(field);
    field->setValue(v);
    m_nodes[m_selected].draft.axis[i] = field->value();
    syncEditor();
}
void CellScene::setApplyLocked(bool locked)
{
    m_locked = locked;
    syncEditor();
}

QMatrix4x4 CellScene::appliedTransform(const QString& id) const
{
    const auto it = m_nodes.constFind(id);
    return it != m_nodes.cend() && it->placed ? it->saved.transform() : QMatrix4x4();
}

bool CellScene::hasAppliedPose(const QString& id) const
{
    const auto it = m_nodes.constFind(id);
    return it != m_nodes.cend() && it->placed;
}

void CellScene::setVisionFootprint(QPolygonF points, QString method, QString robot)
{
    m_footprint = std::move(points);
    m_visionLabel = std::move(method);
    m_visionRobot = std::move(robot);
    m_canvas->update();
}

void CellScene::setTrackingObjects(const QVector<ObjectInfo>& objects, QString robot)
{
    m_trackingObjects = objects;
    m_trackingRobot = std::move(robot);
    m_canvas->update();
}
void CellScene::syncEditor()
{
    const bool active = m_nodes.contains(m_selected);
    const auto n = m_nodes.value(m_selected);
    const bool dirty = n.saved.axis != n.draft.axis;
    for (int i = 0; i < 6; ++i)
    {
        auto* box = m_fields[i];
        const QSignalBlocker block(box);
        box->setEnabled(active);
        box->setValue(n.draft.axis[i]);
    }
    m_state->setText(!active ? tr("No project devices")
                             : n.device.status + " · " +
                                   (dirty      ? tr("Preview")
                                    : n.placed ? tr("Placed")
                                               : tr("Not placed")));
    m_revert->setEnabled(active && dirty);
    m_save->setEnabled(active && !m_locked && (dirty || !n.placed));
    m_save->setToolTip(m_locked
                           ? tr("Stop the running program before applying a pose.")
                           : tr("Save this device layout to the project. Does not move hardware."));
    m_canvas->update();
}
void CellScene::save()
{
    if (m_nodes.contains(m_selected))
        applyDevicePose(m_selected, m_nodes[m_selected].draft, true);
}

bool CellScene::applyDevicePose(const QString& id, const CellPose& pose, bool replaceDraft)
{
    if (m_locked || !m_nodes.contains(id))
        return false;
    auto& n = m_nodes[id];
    if (!replaceDraft && n.saved.axis != n.draft.axis)
        return false;
    QHash<QString, QVariant> values;
    for (int i = 0; i < 6; ++i) {
        const auto v = pose.axis[i];
        if (!std::isfinite(v) || std::abs(v) > (i < 3 ? 100000. : 180.))
            return false;
        values.insert(poseKey(id) + axes[i], v);
    }
    VariableManager::instance().updateBatchScoped(m_project, values);
    VariableManager::instance().scheduleSave();
    n.saved = n.draft = pose;
    n.placed = true;
    syncEditor();
    emit poseApplied(id);
    return true;
}

QString CellScene::rememberCamera(const QString& project, const QString& identity,
                                  const QString& name, bool restoreRemoved)
{
    if (identity.isEmpty())
        return {};
    auto& vm = VariableManager::instance();
    auto registry = vm.getVarScoped(project, "Devices.CameraSources").toStringList();
    const QString canonical=canonicalCameraIdentity(identity);
    int n = registry.indexOf(canonical);
    if (n<0) {
        for (int i=0;i<registry.size();++i) {
            if (canonicalCameraIdentity(registry[i])==canonical) {
                n=i;
                registry[i]=canonical;
                break;
            }
        }
    }
    if (n < 0)
    {
        n = registry.size();
        registry << canonical;
    }
    const QString id = "camera" + QString::number(n);
    auto removed = vm.getVarScoped(project, removedCamerasKey).toStringList();
    if (removed.contains(id) && !restoreRemoved)
        return {};
    QHash<QString, QVariant> changes{{"Devices.CameraSources", registry}, {id + ".DisplayName", name}};
    if (removed.removeAll(id))
        changes.insert(removedCamerasKey, removed);
    vm.updateBatchScoped(project, changes);
    vm.scheduleSave();
    return id;
}

bool CellScene::removeCamera(const QString& project, const QString& id)
{
    if (cameraIdentity(project, id).isEmpty())
        return false;
    auto& vm = VariableManager::instance();
    auto removed = vm.getVarScoped(project, removedCamerasKey).toStringList();
    removed.append(id);
    QHash<QString, QVariant> changes{{removedCamerasKey, removed}};
    // Keep calibration and slot IDs, but do not re-select a restored camera
    // automatically or fall back to another physical input.
    const QString prefix = project + '.';
    for (const QString& key : vm.keys(project, false)) {
        const QString relative = key.mid(prefix.size());
        const auto fields = relative.split('.');
        const bool source = fields.size() == 2 && fields[0].startsWith("detect") &&
                            fields[1] == "CameraSourceId";
        const bool legacySource = fields.size() == 5 && fields[0] == "Cell" &&
                                  fields[1] == "Vision" && fields[4] == "LastCamera";
        if ((source || legacySource) && vm.getVar(key).toString() == id)
            changes.insert(relative, QStringLiteral(""));
    }
    vm.updateBatchScoped(project, changes);
    vm.scheduleSave();
    return true;
}
QVector<CellDevice> CellScene::cameras(const QString& project, const QStringList& connected)
{
    auto& vm = VariableManager::instance();
    QVector<CellDevice> out;
    const int count = vm.getVarScoped(project, "Devices.CameraSources").toStringList().size();
    const auto removed = vm.getVarScoped(project, removedCamerasKey).toStringList();
    for (int i = 0; i < count; ++i)
    {
        const QString id = "camera" + QString::number(i);
        if (removed.contains(id))
            continue;
        const QString name = vm.getVarScoped(project, id + ".DisplayName").toString();
        out.append({id, tr("Camera %1").arg(i + 1) + (name.isEmpty() ? QString() : " · " + name),
                    connected.contains(id) ? tr("Connected") : tr("Offline")});
    }
    return out;
}

QString CellScene::cameraIdentity(const QString& project, const QString& id)
{
    bool ok=false;
    const int index=id.startsWith("camera")?id.mid(6).toInt(&ok):-1;
    if (!ok || index<0 || id!=QStringLiteral("camera%1").arg(index))
        return {};
    const auto& vm = VariableManager::instance();
    if (vm.getVarScoped(project, removedCamerasKey).toStringList().contains(id))
        return {};
    return vm.getVarScoped(project,"Devices.CameraSources").toStringList().value(index);
}
