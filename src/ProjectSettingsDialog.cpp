#include "ProjectSettingsDialog.h"
#include "UiTheme.h"
#include <QtWidgets>
#include <tuple>

bool ProjectSettingsDialog::Values::operator==(const Values& other) const
{
    const auto fields = [](const Values& v) {
        return std::tie(v.startupRobot, v.defaultRobot, v.zoom, v.address,
                        v.compact, v.showIds, v.filesVisible, v.port);
    };
    return fields(*this) == fields(other);
}

ProjectSettingsDialog::ProjectSettingsDialog(const Context& ctx, const Values& v, QWidget* parent)
    : QDialog(parent)
{
    setObjectName("projectSettingsDialog");
    setWindowTitle(tr("Project Settings: %1").arg(ctx.project));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 12);
    layout->setSpacing(12);
    auto* tabs = new QTabWidget(this);
    layout->addWidget(tabs);
    const auto page = [tabs](const QString& title) {
        auto* body = new QWidget;
        auto* form = new QFormLayout(body);
        form->setContentsMargins(16, 16, 16, 16);
        form->setSpacing(10);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        tabs->addTab(body, title);
        return form;
    };
    const auto choice = [](QFormLayout* form, const QString& label, const Choices& choices,
                           const QString& value, const char* id) {
        auto* box = new QComboBox;
        box->setObjectName(QString::fromLatin1(id));
        for (const auto& entry : choices)
            box->addItem(entry.first, entry.second);
        box->setCurrentIndex(qMax(0, box->findData(value)));
        form->addRow(label, box);
        return box;
    };
    const auto note = [](QFormLayout* form, const QString& message) {
        auto* label = new QLabel(message);
        label->setWordWrap(true);
        label->setProperty("textRole", "hint");
        form->addRow(label);
    };
    auto* devices = page(tr("Devices"));
    auto startups = ctx.robots;
    startups.prepend({tr("First device"), QString()});
    startup = choice(devices, tr("On project open"), startups, v.startupRobot, "startupDevice");
    density = choice(devices, tr("Device labels"), {{tr("Standard"), "detailed"}, {tr("Compact"), "compact"}},
                     v.compact ? "compact" : "detailed", "deviceDensity");
    showIds = new QCheckBox(tr("Show G-Script IDs beside device names"));
    showIds->setChecked(v.showIds);
    devices->addRow(QString(), showIds);
    auto* configure = new QToolButton;
    configure->setObjectName("configureProjectDevice");
    configure->setText(tr("Configure device..."));
    configure->setAccessibleName(tr("Configure device"));
    configure->setEnabled(!ctx.devices.isEmpty());
    auto* menu = new QMenu(configure);
    configure->setMenu(menu);
    configure->setPopupMode(QToolButton::InstantPopup);
    devices->addRow(tr("Hardware"), configure);

    auto* program = page(tr("Program"));
    target = choice(program, tr("Default robot"), ctx.targets, v.defaultRobot, "defaultProgramRobot");
    target->setEnabled(ctx.editableTarget && ctx.targets.size() > 1);
    target->setToolTip(tr("Target for program commands without an explicit robot ID."));
    if (!ctx.editableTarget)
        note(program, tr("Stop running programs before changing the default robot."));
    Choices scales;
    for (const auto& scale : ctx.zooms) scales.append({scale, scale});
    zoom = choice(program, tr("Editor zoom"), scales, v.zoom, "projectEditorZoom");
    files = new QCheckBox(tr("Show the program file browser"));
    files->setChecked(v.filesVisible);
    program->addRow(QString(), files);

    auto* network = page(tr("Network"));
    auto* endpoint = new QLabel(ctx.endpoint.isEmpty() ? tr("Not listening") : ctx.endpoint);
    endpoint->setTextFormat(Qt::PlainText);
    endpoint->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    network->addRow(tr("Active socket"), endpoint);
    address = choice(network, tr("Listen address"), ctx.addresses, v.address, "projectSocketListenAddress");
    address->setEnabled(ctx.lan);
    if (!ctx.lan)
        address->setToolTip(tr("LAN socket access is disabled for this application."));
    port = new QSpinBox;
    port->setRange(1, 65526);
    port->setValue(v.port);
    network->addRow(tr("Preferred port"), port);
    note(network, tr("Socket changes apply when the project reopens. If the port is busy, the next nine ports are tried."));
    const auto initial = values();
    for (const auto& entry : ctx.devices) {
        menu->addAction(entry.first, this, [this, initial, entry] {
            if (!(values() == initial)) {
                const auto answer = QMessageBox::question(this, tr("Project Settings"),
                    tr("Save your changes before opening %1?").arg(entry.first),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
                if (answer == QMessageBox::Cancel) return;
                if (answer == QMessageBox::Discard) {
                    deviceToOpen = entry.second;
                    reject();
                    return;
                }
            }
            deviceToOpen = entry.second;
            accept();
        });
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    UiTheme::prepareForm(this);
    UiTheme::setControlRole(buttons->button(QDialogButtonBox::Save), "primary");
    resize(482, sizeHint().height());
}

ProjectSettingsDialog::Values ProjectSettingsDialog::values() const
{
    Values v;
    v.startupRobot = startup->currentData().toString();
    v.compact = density->currentData() == QStringLiteral("compact");
    v.showIds = showIds->isChecked();
    v.defaultRobot = target->currentData().toString();
    v.zoom = zoom->currentData().toString();
    v.filesVisible = files->isChecked();
    v.address = address->currentData().toString();
    v.port = port->value();
    return v;
}
