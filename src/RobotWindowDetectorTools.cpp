#include "RobotWindow.h"
#include "ColorSampleView.h"
#include "ImageUnity.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QPainter>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTextBrowser>
#include <QtConcurrentRun>
#include <algorithm>
#include <limits>

void RobotWindow::refreshDetectorToolProfile()
{
    const auto tools = DetectorTools::load(VariableManager::instance()
        .getVarScoped(ProjectName, ui->cbSelectedDetecting->currentText() + ".VisionTools"));
    m_visionPartCount = int(std::count_if(tools.cbegin(), tools.cend(),
                                          [](const DetectorTools::Tool& tool) { return tool.enabled; }));
    if (m_imagePipelineController)
        m_imagePipelineController->configureTools(tools, VariableManager::instance().getVarScoped(
            ProjectName, ui->cbSelectedDetecting->currentText() + ".PickRoi").toRectF());
    updateVisionState();
}

void RobotWindow::openDetectorTools()
{
    const auto profile = ui->cbSelectedDetecting->currentText();
    const auto source = sceneVisionKey();
    const auto epoch = m_cameraInputEpoch;
    const auto available = [this, profile, source, epoch] {
        return !source.isEmpty() && source == sceneVisionKey() && epoch == m_cameraInputEpoch &&
            profile == ui->cbSelectedDetecting->currentText() && cameraEditsAllowed() &&
            !m_detectorTracking && !m_detectorBackend.isEmpty() && m_detectorBackend != "Offline" &&
            ui->cbDetectingAlgorithm->currentText() == QLatin1String(DetectorTools::Mode);
    };
    if (!m_imagePipelineController || !available()) return;
    const bool resume = CameraTimer.isActive();
    if (resume) StartContinuousCapture(false);

    const auto key = profile + ".VisionTools";
    auto& vars = VariableManager::instance();
    auto draft = DetectorTools::load(vars.getVarScoped(ProjectName, key));
    int nextId = qMax(1, vars.getVarScoped(ProjectName, key + "NextId", 1).toInt());
    for (const auto& tool : draft)
        nextId = qMax(nextId, tool.id < std::numeric_limits<int>::max() ? tool.id + 1 : tool.id);

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("detectorToolsEditor"));
    dialog.setWindowTitle(tr("Detector Tools — %1").arg(profile));
    dialog.resize(900, 610);
    auto* root = new QVBoxLayout(&dialog);
    auto* toolbar = new QHBoxLayout;
    auto* capture = new QPushButton(tr("Capture image"), &dialog);
    auto* sample = new QPushButton(tr("Sample color and size"), &dialog);
    sample->setCheckable(true);
    auto* test = new QPushButton(tr("Test tools"), &dialog);
    for (auto* button : {capture, sample, test}) toolbar->addWidget(button);
    toolbar->addStretch();
    root->addLayout(toolbar);

    const QRectF savedRoi = vars.getVarScoped(ProjectName, profile + ".PickRoi").toRectF();
    auto* roiRow = new QHBoxLayout;
    auto* roiEnabled = new QCheckBox(tr("Pick ROI (mm)"), &dialog);
    roiEnabled->setToolTip(tr("Detect whole parts inside these calibrated work XY bounds. The full camera image stays visible."));
    roiRow->addWidget(roiEnabled);
    auto coordinate = [&](const QString& label, double initial) {
        auto* field = new QDoubleSpinBox(&dialog);
        field->setRange(-100000, 100000);
        field->setDecimals(2);
        field->setPrefix(label + " ");
        field->setAccessibleName(label);
        field->setValue(initial);
        field->setEnabled(savedRoi.isValid());
        connect(roiEnabled, &QCheckBox::toggled, field, &QWidget::setEnabled);
        roiRow->addWidget(field);
        return field;
    };
    auto* minX = coordinate(tr("Min X"), savedRoi.left());
    auto* maxX = coordinate(tr("Max X"), savedRoi.right());
    auto* minY = coordinate(tr("Min Y"), savedRoi.top());
    auto* maxY = coordinate(tr("Max Y"), savedRoi.bottom());
    roiEnabled->setChecked(savedRoi.isValid());
    root->addLayout(roiRow);
    const auto roi = [&] {
        return roiEnabled->isChecked() ? QRectF(QPointF(minX->value(), minY->value()),
                                                QPointF(maxX->value(), maxY->value())) : QRectF();
    };

    auto* content = new QHBoxLayout;
    auto* view = new ColorSampleView(true, &dialog);
    view->setAccessibleName(tr("Detector sample image"));
    content->addWidget(view, 1);
    auto* side = new QVBoxLayout;
    content->addLayout(side);
    auto* list = new QListWidget(&dialog);
    list->setAccessibleName(tr("Detector tools and type IDs"));
    list->setMinimumWidth(245);
    side->addWidget(list, 1);
    auto* manage = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add tool"), &dialog);
    auto* remove = new QPushButton(tr("Remove"), &dialog);
    manage->addWidget(add);
    manage->addWidget(remove);
    side->addLayout(manage);
    auto* form = new QFormLayout;
    side->addLayout(form);
    auto* enabled = new QCheckBox(tr("Enabled"), &dialog);
    form->addRow(enabled);
    auto* name = new QLineEdit(&dialog);
    name->setMaxLength(48);
    form->addRow(tr("Name"), name);
    auto* method = new QComboBox(&dialog);
    method->addItems({tr("Color Blob"), tr("Intensity Blob"), tr("Circle")});
    form->addRow(tr("Method"), method);
    auto number = [&](const QString& label, int min, int max) {
        auto* value = new QSpinBox(&dialog);
        value->setRange(min, max);
        value->setKeyboardTracking(false);
        form->addRow(label, value);
        return value;
    };
    auto* tolerance = number(tr("Size tolerance (%)"), 5, 100);
    auto* threshold = number(tr("Threshold"), 0, 255);
    auto* dark = new QCheckBox(tr("Find dark blobs"), &dialog);
    form->addRow(dark);
    auto* minRadius = number(tr("Min. radius (px)"), 2, 2000);
    auto* maxRadius = number(tr("Max. radius (px)"), 3, 2001);
    auto* edge = number(tr("Edge threshold"), 1, 1000);
    auto* votes = number(tr("Center threshold"), 1, 1000);
    root->addLayout(content, 1);
    auto* status = new QLabel(&dialog);
    status->setWordWrap(true);
    root->addWidget(status);
    auto* actions = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto* help = actions->addButton(QDialogButtonBox::Help);
    auto* save = actions->button(QDialogButtonBox::Save);
    UiTheme::setControlRole(save, QStringLiteral("primary"));
    root->addWidget(actions);
    for (auto* button : dialog.findChildren<QPushButton*>()) button->setAutoDefault(false);
    UiTheme::prepareForm(&dialog);
    connect(help, &QPushButton::clicked, &dialog, [&] {
        QFile guide(QStringLiteral(":/docs/detector-tools.md"));
        if (!guide.open(QIODevice::ReadOnly)) return;
        QDialog reader(&dialog);
        reader.setWindowTitle(tr("Detector Tools Guide"));
        reader.resize(720, 570);
        auto* layout = new QVBoxLayout(&reader);
        auto* body = new QTextBrowser(&reader);
        body->setMarkdown(QString::fromUtf8(guide.readAll()));
        layout->addWidget(body);
        auto* close = new QDialogButtonBox(QDialogButtonBox::Close, &reader);
        connect(close, &QDialogButtonBox::rejected, &reader, &QDialog::reject);
        layout->addWidget(close);
        reader.exec();
    });

    cv::Mat image;
    QPixmap pictured;
    quint64 request = 0;
    int activeRow = -1;
    bool loading = false;
    QTimer timeout;
    timeout.setSingleShot(true);
    QFutureWatcher<DetectorTools::Tool> sampler;
    QFutureWatcher<DetectorTools::Result> tester;
    const auto busy = [&] { return request || sampler.isRunning() || tester.isRunning(); };
    const auto ready = [&] {
        if (roiEnabled->isChecked() && m_imagePipelineController->pickRoiPixels(roi()).isEmpty()) return false;
        bool any = false;
        for (const auto& tool : draft) {
            if (!tool.enabled) continue;
            any = true;
            if (tool.label.trimmed().isEmpty()) return false;
            if (tool.method == DetectorTools::Tool::Circle && tool.maxRadius <= tool.minRadius) return false;
            if (tool.method == DetectorTools::Tool::Blob && tool.mask.isEmpty()) return false;
        }
        return any;
    };
    const auto refresh = [&] {
        const bool idle = !busy() && available();
        const bool selected = activeRow >= 0 && activeRow < draft.size();
        const bool color = selected && method->currentIndex() == 0;
        const bool intensity = selected && method->currentIndex() == 1;
        const bool circle = selected && method->currentIndex() == 2;
        auto show = [&](QWidget* field, bool visible) {
            field->setVisible(visible);
            field->setEnabled(idle);
            if (auto* caption = form->labelForField(field)) caption->setVisible(visible);
        };
        show(name, selected);
        show(method, selected);
        show(enabled, selected);
        show(tolerance, color);
        show(threshold, intensity);
        show(dark, intensity);
        for (auto* field : {minRadius, maxRadius, edge, votes}) show(field, circle);
        list->setEnabled(idle);
        add->setEnabled(idle && draft.size() < DetectorTools::MaxTools && nextId < std::numeric_limits<int>::max());
        remove->setEnabled(idle && selected);
        capture->setEnabled(idle);
        sample->setEnabled(idle && color && !image.empty());
        test->setEnabled(idle && ready() && !image.empty());
        save->setEnabled(idle && ready());
        if (!sample->isEnabled()) sample->setChecked(false);
        view->setSamplingEnabled(sample->isEnabled() && sample->isChecked());
    };
    for (auto* coordinate : {minX, maxX, minY, maxY})
        connect(coordinate, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog, refresh);
    connect(roiEnabled, &QCheckBox::toggled, &dialog, refresh);
    const auto itemText = [&](const DetectorTools::Tool& tool) {
        return QStringLiteral("%1 · %2%3").arg(tool.id).arg(tool.label,
            tool.enabled ? QString() : tr(" (off)"));
    };
    const auto choose = [&](int row) {
        activeRow = row;
        if (row >= 0 && row < draft.size()) {
            loading = true;
            const auto& tool = draft[row];
            name->setText(tool.label);
            enabled->setChecked(tool.enabled);
            method->setCurrentIndex(tool.method == DetectorTools::Tool::Circle ? 2 : tool.mask.size() == 1 ? 1 : 0);
            tolerance->setValue(tool.size.tolerance);
            threshold->setValue(tool.mask.size() == 1 ? tool.mask[0] : 128);
            dark->setChecked(tool.inverted);
            minRadius->setValue(tool.minRadius);
            maxRadius->setValue(tool.maxRadius);
            edge->setValue(tool.edge);
            votes->setValue(tool.votes);
            loading = false;
        }
        sample->setChecked(false);
        view->clearBox();
        refresh();
    };
    const auto rebuild = [&](int row) {
        const QSignalBlocker blocker(list);
        list->clear();
        for (const auto& tool : draft) list->addItem(itemText(tool));
        list->setCurrentRow(row);
        choose(row);
    };
    const auto edit = [&] {
        if (loading || activeRow < 0 || activeRow >= draft.size()) return;
        auto& tool = draft[activeRow];
        tool.label = name->text();
        tool.enabled = enabled->isChecked();
        tool.method = method->currentIndex() == 2 ? DetectorTools::Tool::Circle : DetectorTools::Tool::Blob;
        if (method->currentIndex() == 1) {
            tool.mask = {threshold->value()};
            tool.inverted = dark->isChecked();
            tool.size = {};
        } else if (tool.mask.size() == 1) {
            tool.mask.clear();
            tool.inverted = false;
        }
        tool.size.tolerance = tolerance->value();
        tool.minRadius = minRadius->value();
        tool.maxRadius = maxRadius->value();
        tool.edge = edge->value();
        tool.votes = votes->value();
        list->item(activeRow)->setText(itemText(tool));
        if (!pictured.isNull()) view->setFrame(pictured);
        status->setText(method->currentIndex() == 0 && tool.mask.isEmpty()
            ? tr("Sample one whole object before testing or saving.") : QString());
        refresh();
    };
    connect(list, &QListWidget::currentRowChanged, &dialog, choose);
    connect(add, &QPushButton::clicked, &dialog, [&] {
        DetectorTools::Tool tool;
        tool.id = nextId++;
        tool.label = tr("Type %1").arg(tool.id);
        draft << tool;
        rebuild(draft.size() - 1);
        status->setText(tr("Sample one whole object before testing or saving."));
        name->setFocus();
        name->selectAll();
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (activeRow < 0) return;
        draft.removeAt(activeRow);
        rebuild(qMin(activeRow, int(draft.size()) - 1));
        status->setText(draft.isEmpty() ? tr("Add a tool to start.") : QString());
    });
    connect(enabled, &QCheckBox::toggled, &dialog, edit);
    connect(name, &QLineEdit::textEdited, &dialog, edit);
    connect(method, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, edit);
    connect(dark, &QCheckBox::toggled, &dialog, edit);
    for (auto* field : {tolerance, threshold, minRadius, maxRadius, edge, votes})
        connect(field, qOverload<int>(&QSpinBox::valueChanged), &dialog, edit);
    connect(sample, &QPushButton::toggled, &dialog, [&](bool checked) {
        if (checked) {
            view->setFrame(pictured);
            status->setText(tr("Box one whole object, with a little background around it."));
        }
        view->setSamplingEnabled(checked && sample->isEnabled());
    });
    connect(view, &ColorSampleView::boxSelected, &dialog, [&](const QRect& box) {
        if (busy() || !sample->isChecked() || activeRow < 0) return;
        sampler.setFuture(QtConcurrent::run([image, box, tool = draft[activeRow]]() mutable {
            try { if (DetectorTools::sample(tool, image, box)) return tool; }
            catch (const std::exception&) {}
            tool.id = 0;
            return tool;
        }));
        status->setText(tr("Sampling…"));
        refresh();
    });
    connect(&sampler, &QFutureWatcherBase::finished, &dialog, [&] {
        const auto tool = sampler.result();
        if (tool.id > 0 && activeRow >= 0 && draft[activeRow].id == tool.id) {
            draft[activeRow] = tool;
            status->setText(tr("Sample saved in this tool. Test tools to check the result."));
        } else {
            status->setText(tr("No clear sample. Box one whole object with visible background."));
        }
        refresh();
    });
    connect(test, &QPushButton::clicked, &dialog, [&] {
        const auto region = m_imagePipelineController->pickRoiPixels(roi());
        tester.setFuture(QtConcurrent::run([image, draft, region] { return DetectorTools::run(image, draft, region); }));
        status->setText(tr("Testing…"));
        refresh();
    });
    connect(&tester, &QFutureWatcherBase::finished, &dialog, [&] {
        const auto result = tester.result();
        QPixmap display = pictured;
        QPainter painter(&display);
        painter.setPen(QPen(QColor("#23c9c0"), 2, Qt::DashLine));
        painter.drawPolygon(m_imagePipelineController->pickRoiPixels(roi()));
        int accepted = 0, ambiguous = 0;
        for (qsizetype i = 0; i < result.objects.size(); ++i) {
            const auto& object = result.objects[i];
            if (object.type < 0) ++ambiguous;
            else ++accepted;
            painter.setPen(QPen(Qt::black, 4));
            painter.drawPolygon(result.outlines[i]);
            painter.setPen(QPen(object.type < 0 ? Qt::yellow : Qt::cyan, 2));
            painter.drawPolygon(result.outlines[i]);
            const auto point = result.outlines[i].boundingRect().topLeft() + QPointF(0, -3);
            painter.setPen(QPen(Qt::black));
            painter.drawText(point + QPointF(1, 1), object.label);
            painter.setPen(QPen(Qt::white));
            painter.drawText(point, object.label);
        }
        painter.end();
        view->setFrame(display);
        status->setText(result.error.isEmpty() ? tr("%1 detected · %2 ambiguous").arg(accepted).arg(ambiguous) : result.error);
        refresh();
    });
    const auto failure = [&](const QString& reason) {
        request = 0;
        timeout.stop();
        status->setText(reason);
        refresh();
    };
    const auto takeImage = [&] {
        if (!available() || busy()) return;
        request = nextVisionSnapshotRequest();
        status->setText(tr("Capturing image…"));
        timeout.start(6500);
        refresh();
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, id = request] {
            camera->CaptureCalibration(id);
        }, Qt::QueuedConnection);
    };
    connect(&timeout, &QTimer::timeout, &dialog, [&] { failure(tr("No image received. Try Capture image again.")); });
    connect(CameraInstance, &Camera::CaptureFailed, &dialog, [&](int target, quint64 id, const QString& reason) {
        if (target == VisionFrame::CalibrationSnapshot && request && id == request) failure(reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, &dialog,
            [&](quint64 id, const QString& reason) { if (request && id == request) failure(reason); });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, &dialog,
            [&](quint64 id, const QPixmap& frame) {
        if (!request || id != request) return;
        pictured = frame;
        image = ImageTool::QImageToCvMat(frame.toImage());
        view->setFrame(pictured);
        failure(draft.isEmpty() ? tr("Add a tool to start.") : QString());
    });
    connect(capture, &QPushButton::clicked, &dialog, takeImage);
    connect(actions, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    rebuild(draft.isEmpty() ? -1 : 0);
    takeImage();
    if (dialog.exec() == QDialog::Accepted && available() && !busy() && ready()) {
        vars.updateBatchScoped(ProjectName, {{key, DetectorTools::save(draft)}, {key + "NextId", nextId}, {profile + ".PickRoi", roi()}});
        vars.scheduleSave();
        refreshDetectorToolProfile();
    }
    if (resume && available()) StartContinuousCapture(true);
}
