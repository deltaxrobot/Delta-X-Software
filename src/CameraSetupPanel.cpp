#include "CameraSetupPanel.h"
#include "SetupCanvas.h"
#include "UsbCameraPicker.h"
#include "UiTheme.h"
#include "VisionGeometry.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPersistentModelIndex>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent>
#include <cmath>
#include <functional>
#include <opencv2/imgproc.hpp>

namespace
{
QPushButton* button(QString text, QString id, QWidget* parent)
{
    auto b = new QPushButton(text, parent);
    b->setObjectName(id);
    return b;
}
cv::Mat bgr(const QImage& image)
{
    auto rgb = image.convertToFormat(QImage::Format_RGB888);
    cv::Mat result;
    cv::cvtColor(cv::Mat(rgb.height(), rgb.width(), CV_8UC3, rgb.bits(), rgb.bytesPerLine()),
                 result, cv::COLOR_RGB2BGR);
    return result;
}
bool inputChanged(const MultiVision::Config& old, const MultiVision::Config& next)
{
    return old.source != next.source || old.address != next.address ||
           old.cameraDeviceId != next.cameraDeviceId ||
           (old.cameraDeviceId.isEmpty() && next.cameraDeviceId.isEmpty() &&
            old.cameraIndex != next.cameraIndex);
}
} // namespace
struct CameraSetupPanel::Impl
{
    CameraSetupPanel* q;
    QHash<QString, MultiVision::Config> configs, drafts;
    QHash<QString, MultiVision::Result> frames;
    QHash<QString, QString> states;
    QHash<QString, bool> running;
    QHash<QString, QList<cv::Mat>> samples;
    QHash<QString, quint64> sampleFrames;
    QHash<QString, QVector<QStringList>> pointDrafts;
    QSet<QString> unsolvedPoints;
    QString id;
    QComboBox *selector, *source, *rotation;
    QLineEdit *name, *address, *target;
    UsbCameraPicker* device;
    QSpinBox *fps, *width, *height, *boardX, *boardY;
    QDoubleSpinBox* square;
    QCheckBox *flipX, *flipY, *startOnStartup;
    QPushButton *run, *apply, *discard, *freeze, *calibrateButton, *captureSample;
    QPushButton *addPoint, *readRobot, *removePoint, *calculate, *test, *clearMap;
    QLabel *status, *notice, *lensStatus, *mapStatus, *sampleStatus;
    QTableWidget* points;
    QTabWidget* sections;
    QWidget* editor;
    SetupCanvas* canvas;
    QJsonObject geometry;
    bool loading = false, frozen = false;
    MultiVision::Result frozenFrame;
    quint64 job = 0;
    quint64 readRequest = 0;
    QPersistentModelIndex pendingRow;
    QFutureWatcher<QPair<QJsonObject, QString>>* watcher;
    Impl(CameraSetupPanel* panel) : q(panel)
    {
        build();
    }
    QSpinBox* integer(int lo, int hi, int value = 0)
    {
        auto box = new QSpinBox;
        box->setRange(lo, hi);
        box->setValue(value);
        connect(box, &QSpinBox::valueChanged, q, [this] { dirty(); });
        return box;
    }
    QLineEdit* edit()
    {
        auto field = new QLineEdit;
        connect(field, &QLineEdit::textEdited, q, [this] { dirty(); });
        return field;
    }
    void build()
    {
        auto root = new QVBoxLayout(q);
        root->setContentsMargins(8, 8, 8, 8);
        auto header = new QHBoxLayout;
        auto back = button("‹ Devices", "setupBack", q);
        selector = new QComboBox;
        selector->setObjectName("setupCameraSelector");
        selector->setMinimumContentsLength(12);
        status = new QLabel;
        status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        run = button("Start", "setupRun", q);
        UiTheme::setControlRole(run, "success");
        header->addWidget(back);
        header->addWidget(selector);
        header->addWidget(status, 1);
        header->addWidget(run);
        root->addLayout(header);
        connect(back, &QPushButton::clicked, q,
                [this]
                {
                    remember();
                    emit q->backRequested();
                });
        connect(selector, &QComboBox::currentIndexChanged, q,
                [this]
                {
                    if (loading)
                        return;
                    remember();
                    emit q->cameraSelected(selector->currentData().toString());
                });
        connect(run, &QPushButton::clicked, q,
                [this]
                {
                    if (!id.isEmpty())
                    {
                        if (apply->isEnabled() && !running.value(id) && !commitDraft())
                            return;
                        emit q->runRequested(id);
                    }
                });
        auto split = new QSplitter;
        split->setChildrenCollapsible(false);
        root->addWidget(split, 1);
        auto preview = new QWidget;
        auto pv = new QVBoxLayout(preview);
        pv->setContentsMargins(0, 0, 0, 0);
        auto tools = new QHBoxLayout;
        auto fit = button("Fit", "setupFit", q);
        auto one = button("1:1", "setupActual", q);
        freeze = button("Freeze view", "setupFreeze", q);
        freeze->setCheckable(true);
        auto save = button("Snapshot", "setupSnapshot", q);
        auto full = button("Enlarge", "setupEnlarge", q);
        for (auto b : {fit, one, freeze, save, full})
            tools->addWidget(b);
        tools->addStretch();
        pv->addLayout(tools);
        canvas = new SetupCanvas(preview);
        pv->addWidget(canvas, 1);
        split->addWidget(preview);
        connect(fit, &QPushButton::clicked, q, [this] { canvas->fit(); });
        connect(one, &QPushButton::clicked, q, [this] { canvas->actual(); });
        connect(freeze, &QPushButton::toggled, q,
                [this](bool value)
                {
                    frozen = value;
                    if (!value)
                    {
                        canvas->selectPoint = canvas->selectRegion = false;
                        canvas->unsetCursor();
                    }
                    frozenFrame = value ? frames.value(id) : MultiVision::Result();
                    freeze->setText(value ? "Frozen · Resume" : "Freeze view");
                    refreshImage();
                });
        connect(save, &QPushButton::clicked, q,
                [this]
                {
                    if (canvas->image.isNull())
                        return;
                    const auto path = QFileDialog::getSaveFileName(q, "Save snapshot", "camera.png",
                                                                   "PNG (*.png)");
                    if (!path.isEmpty() && !canvas->image.save(path))
                        notice->setText("Could not save the image.");
                });
        editor = new QWidget;
        editor->setMinimumWidth(320);
        editor->setObjectName("setupEditorPanel");
        auto editorLayout = new QVBoxLayout(editor);
        editorLayout->setContentsMargins(8, 0, 0, 0);
        auto scroll = new QScrollArea;
        scroll->setObjectName("setupFormScroll");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto formContent = new QWidget;
        auto side = new QVBoxLayout(formContent);
        side->setContentsMargins(0, 0, 0, 0);
        scroll->setWidget(formContent);
        editorLayout->addWidget(scroll, 1);
        split->addWidget(editor);
        split->setSizes({780, 370});
        split->setStretchFactor(0, 1);
        split->setStretchFactor(1, 0);
        connect(full, &QPushButton::clicked, q,
                [this, full]
                {
                    const bool show = editor->isHidden();
                    editor->setVisible(show);
                    full->setText(show ? "Enlarge" : "Show settings");
                });
        sections = new QTabWidget;
        sections->setObjectName("setupSections");
        side->addWidget(sections, 1);
        auto connection = new QWidget;
        auto sf = new QFormLayout(connection);
        name = edit();
        name->setObjectName("setupName");
        source = new QComboBox;
        source->setObjectName("setupSource");
        source->addItems(
            {"Current camera", "USB camera", "Image / video", "Stream URL", "Orange Pi", "Simulation", "External"});
        device = new UsbCameraPicker;
        device->setObjectName("setupUsbCamera");
        connect(device->combo, &QComboBox::currentIndexChanged, q, [this] {
            sourceFields();
            dirty();
        });
        address = edit();
        address->setObjectName("setupAddress");
        auto row = new QWidget;
        auto rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->addWidget(address);
        auto file = button("Browse", "setupBrowse", q);
        rowLayout->addWidget(file);
        sf->addRow("Name", name);
        sf->addRow("Source", source);
        sf->addRow("Device", device);
        sf->addRow("Address", row);
        auto shared = button("Shared source setup…", "setupSharedSource", q);
        shared->setToolTip("Configure the existing industrial, phone or legacy camera feed.");
        sf->addRow(shared);
        startOnStartup = new QCheckBox(CameraSetupPanel::tr("Start on startup"), q);
        startOnStartup->setObjectName("cameraStartOnStartup");
        sf->addRow(startOnStartup);
        connect(startOnStartup, &QCheckBox::toggled, q, [this] { dirty(); });
        connect(shared, &QPushButton::clicked, q, [this] { emit q->legacyRequested(); });
        connect(source, &QComboBox::currentTextChanged, q,
                [this, shared]
                {
                    if (!loading && source->currentText()=="USB camera" && device->deviceId().isEmpty()) device->selectFirst();
                    sourceFields();
                    shared->setVisible(source->currentText() == "Current camera");
                    dirty();
                });
        connect(file, &QPushButton::clicked, q,
                [this]
                {
                    const auto path = QFileDialog::getOpenFileName(q, "Image or video");
                    if (!path.isEmpty())
                    {
                        address->setText(path);
                        source->setCurrentText("Image / video");
                        dirty();
                    }
                });
        sections->addTab(connection, "Source");
        auto imagePage = new QWidget;
        auto im = new QFormLayout(imagePage);
        fps = integer(1, 30, 15);
        width = integer(160, 4096, 640);
        height = integer(120, 4096, 480);
        width->setObjectName("setupWidth");
        height->setObjectName("setupHeight");
        rotation = new QComboBox;
        rotation->addItems({"0°", "90°", "180°", "270°"});
        flipX = new QCheckBox("Horizontal");
        flipY = new QCheckBox("Vertical");
        im->addRow("Max FPS", fps);
        im->addRow("Capture width", width);
        im->addRow("Capture height", height);
        im->addRow("Rotate", rotation);
        im->addRow("Flip", flipX);
        im->addRow("", flipY);
        auto region = button("Select region", "setupRegion", q);
        auto clearRegion = button("Full image", "setupFullImage", q);
        im->addRow(region, clearRegion);
        region->setToolTip(
            "Apply rotation/flip first. Select a rectangle, then Apply to use it for detection.");
        connect(rotation, &QComboBox::currentIndexChanged, q, [this] { dirty(); });
        for (auto box : {flipX, flipY})
            connect(box, &QCheckBox::toggled, q, [this] { dirty(); });
        connect(region, &QPushButton::clicked, q,
                [this]
                {
                    if (canvas->image.isNull())
                        return;
                    if (geometry.contains("roi"))
                    {
                        notice->setText(
                            "Use Full image and Apply before selecting another region.");
                        return;
                    }
                    if (imageChangesPending())
                    {
                        notice->setText("Apply image settings before choosing a region.");
                        return;
                    }
                    freeze->setChecked(true);
                    canvas->selectRegion = true;
                    canvas->selectPoint = false;
                    canvas->setFocus();
                    notice->setText("Drag a region · Esc cancels");
                });
        connect(clearRegion, &QPushButton::clicked, q,
                [this]
                {
                    geometry.remove("roi");
                    canvas->region = {};
                    canvas->update();
                    dirty();
                });
        canvas->regionPicked = [this](QRectF rect)
        {
            const auto size = canvas->image.size();
            geometry["roi"] =
                QJsonArray{rect.x() / size.width(), rect.y() / size.height(),
                           rect.width() / size.width(), rect.height() / size.height()};
            dirty();
            notice->setText("Region ready · Apply or Discard");
        };
        canvas->escaped = [this]
        {
            if (geometry.contains("roi") && !configs.value(id).geometry.contains("roi"))
            {
                geometry.remove("roi");
                dirty();
            }
            notice->setText(apply->isEnabled() ? "Unsaved changes" : "");
        };
        sections->addTab(imagePage, "Image");
        auto lens = new QWidget;
        auto lf = new QFormLayout(lens);
        boardX = integer(3, 20, 9);
        boardY = integer(3, 20, 6);
        square = new QDoubleSpinBox;
        square->setRange(.1, 1000);
        square->setValue(25);
        square->setSuffix(" mm");
        QObject::disconnect(boardX, nullptr, q, nullptr);
        QObject::disconnect(boardY, nullptr, q, nullptr);
        connect(boardX, &QSpinBox::valueChanged, q, [this] { ++job; });
        connect(boardY, &QSpinBox::valueChanged, q, [this] { ++job; });
        connect(square, &QDoubleSpinBox::valueChanged, q, [this] { ++job; });
        lf->addRow("Inner corners X", boardX);
        lf->addRow("Inner corners Y", boardY);
        lf->addRow("Square size", square);
        sampleStatus = new QLabel("0 samples");
        captureSample = button("Capture sample", "setupCaptureSample", q);
        calibrateButton = button("Calibrate", "setupCalibrate", q);
        auto clearSamples = button("Clear samples", "setupClearSamples", q);
        auto resetLens = button("Remove profile", "setupResetLens", q);
        lensStatus = new QLabel;
        lensStatus->setWordWrap(true);
        lf->addRow(captureSample);
        lf->addRow(sampleStatus, clearSamples);
        lf->addRow(calibrateButton);
        lf->addRow(lensStatus);
        lf->addRow(resetLens);
        captureSample->setToolTip("Use a chessboard at different positions and angles; at least 8 "
                                  "sharp images of the same resolution.");
        connect(captureSample, &QPushButton::clicked, q,
                [this]
                {
                    auto image = frames.value(id).rawImage;
                    if (image.isNull() || states.value(id) != "Live")
                    {
                        notice->setText("Start the camera before capturing a sample.");
                        return;
                    }
                    if (samples[id].size() >= 30)
                    {
                        notice->setText("30 samples collected. Clear samples to start again.");
                        return;
                    }
                    if (!samples[id].isEmpty() && (samples[id].first().cols != image.width() ||
                                                   samples[id].first().rows != image.height()))
                    {
                        notice->setText("Image size changed. Clear samples first.");
                        return;
                    }
                    if (sampleFrames.value(id) == frames.value(id).frameId)
                    {
                        notice->setText("Wait for a new frame before capturing again.");
                        return;
                    }
                    sampleFrames[id] = frames.value(id).frameId;
                    samples[id].append(bgr(image));
                    sampleStatus->setText(QString("%1 / 30 samples").arg(samples[id].size()));
                });
        connect(clearSamples, &QPushButton::clicked, q,
                [this]
                {
                    samples[id].clear();
                    sampleFrames.remove(id);
                    sampleStatus->setText("0 samples");
                });
        connect(resetLens, &QPushButton::clicked, q,
                [this]
                {
                    geometry.remove("lens");
                    geometry.remove("mapping");
                    dirty();
                    profiles();
                });
        watcher = new QFutureWatcher<QPair<QJsonObject, QString>>(q);
        connect(calibrateButton, &QPushButton::clicked, q,
                [this]
                {
                    if (samples[id].size() < 8)
                    {
                        notice->setText("Capture at least 8 chessboard views.");
                        return;
                    }
                    if (watcher->isRunning())
                        return;
                    const auto jobId = id;
                    const auto revision = ++job;
                    const auto captured = samples[id];
                    const QSize board(boardX->value(), boardY->value());
                    const double mm = square->value();
                    calibrateButton->setEnabled(false);
                    notice->setText("Calibrating…");
                    auto connection = std::make_shared<QMetaObject::Connection>();
                    *connection =
                        connect(watcher, &QFutureWatcherBase::finished, q,
                                [this, jobId, revision, connection]
                                {
                                    QObject::disconnect(*connection);
                                    calibrateButton->setEnabled(true);
                                    if (id != jobId || revision != job)
                                        return;
                                    auto result = watcher->result();
                                    if (result.first.isEmpty())
                                    {
                                        notice->setText(result.second);
                                        return;
                                    }
                                    geometry["lens"] = result.first;
                                    geometry.remove("mapping");
                                    dirty();
                                    profiles();
                                    notice->setText("Calibration ready · Apply to enable");
                                });
                    watcher->setFuture(QtConcurrent::run(
                        [captured, board, mm]
                        {
                            QString error;
                            auto profile = VisionGeometry::calibrate(captured, board, mm, &error);
                            return qMakePair(profile, error);
                        }));
                });
        sections->addTab(lens, "Lens");
        auto mapping = new QWidget;
        auto ml = new QVBoxLayout(mapping);
        target = edit();
        target->setObjectName("setupCoordinateTarget");
        target->setPlaceholderText("Robot / conveyor name");
        target->setToolTip(
            "Coordinate frame label for exported results; does not command a robot.");
        ml->addWidget(target);
        addPoint = button("Pick point", "setupPickPoint", q);
        addPoint->setToolTip("Click a reference mark on the image. Use at least four well-spaced points on one plane.");
        readRobot = button("Read robot XY", "setupReadRobotXY", q);
        readRobot->setToolTip("Place the tool tip at the selected reference mark. Read the selected robot's current XY without moving it.");
        readRobot->hide();
        removePoint = button("Remove point", "setupRemovePoint", q);
        auto pr = new QHBoxLayout;
        pr->addWidget(addPoint);
        pr->addWidget(removePoint);
        ml->addLayout(pr);
        points = new QTableWidget(0, 4);
        points->setObjectName("setupMappingPoints");
        points->setSelectionMode(QAbstractItemView::SingleSelection);
        points->setHorizontalHeaderLabels({"X px", "Y px", "X mm", "Y mm"});
        points->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        ml->addWidget(points, 1);
        ml->addWidget(readRobot);
        calculate = button("Calculate mapping", "setupCalculateMapping", q);
        test = button("Test point", "setupTestPoint", q);
        test->setToolTip("Check the predicted XY against a separate measured point that was not used to fit the mapping.");
        clearMap = button("Remove mapping", "setupClearMapping", q);
        mapStatus = new QLabel;
        mapStatus->setObjectName("setupMappingStatus");
        mapStatus->setWordWrap(true);
        ml->addWidget(mapStatus);
        auto mappingActions = new QHBoxLayout;
        mappingActions->addWidget(calculate);
        mappingActions->addWidget(test);
        ml->addLayout(mappingActions);
        ml->addWidget(clearMap);
        sections->addTab(mapping, "Coordinates");
        connect(sections, &QTabWidget::currentChanged, q, [this, mapping](int index) {
            if (sections->widget(index) != mapping && canvas->selectPoint) {
                canvas->selectPoint = false;
                canvas->unsetCursor();
                notice->clear();
            }
        });
        connect(addPoint, &QPushButton::clicked, q,
                [this]
                {
                    if (canvas->image.isNull())
                        return;
                    if (imageChangesPending())
                    {
                        notice->setText("Apply image settings before picking points.");
                        return;
                    }
                    beginPointPick("Click a reference mark on the image · Esc cancels", [this](QPointF p)
                    {
                        const int row = points->rowCount();
                        const QSignalBlocker block(points);
                        points->insertRow(row);
                        for (int col = 0; col < 4; ++col)
                            points->setItem(
                                row, col,
                                new QTableWidgetItem(col == 0   ? QString::number(p.x(), 'f', 2)
                                                     : col == 1 ? QString::number(p.y(), 'f', 2)
                                                                : ""));
                        points->setCurrentCell(row, 2);
                        points->setFocus();
                        pointRowsChanged();
                        notice->setText(readRobot->isHidden() ? "Enter the measured X and Y in mm"
                                                             : "Enter X/Y in mm or use Read robot XY");
                    });
                });
        connect(removePoint, &QPushButton::clicked, q,
                [this]
                {
                    int row = points->currentRow();
                    if (row >= 0)
                    {
                        points->removeRow(row);
                        pointRowsChanged();
                    }
                });
        connect(points, &QTableWidget::itemChanged, q, [this] { pointRowsChanged(); });
        connect(points, &QTableWidget::currentCellChanged, q, [this] {
            if (!loading) refreshCoordinates();
        });
        connect(readRobot, &QPushButton::clicked, q, [this] {
            pendingRow = points->model()->index(points->currentRow(), 0);
            notice->setText("Reading robot position…");
            refreshCoordinates();
            emit q->robotPositionRequested(++readRequest, target->text().trimmed());
        });
        connect(calculate, &QPushButton::clicked, q,
                [this]
                {
                    QVector<QPointF> px, mm;
                    for (int row = 0; row < points->rowCount(); ++row)
                    {
                        double v[4];
                        for (int col = 0; col < 4; ++col)
                        {
                            bool ok = false;
                            v[col] = points->item(row, col)
                                         ? points->item(row, col)->text().toDouble(&ok)
                                         : 0;
                            if (!ok || !std::isfinite(v[col]))
                            {
                                notice->setText("Complete every point with numeric coordinates.");
                                return;
                            }
                        }
                        px.append({v[0], v[1]});
                        mm.append({v[2], v[3]});
                    }
                    QString error;
                    auto profile = VisionGeometry::mapping(px, mm, canvas->image.size(),
                                                           target->text().trimmed(), &error);
                    if (profile.isEmpty())
                    {
                        notice->setText(error);
                        return;
                    }
                    QJsonArray savedPoints;
                    for (int i = 0; i < px.size(); ++i)
                        savedPoints.append(QJsonArray{px[i].x(), px[i].y(), mm[i].x(), mm[i].y()});
                    profile["points"] = savedPoints;
                    geometry["mapping"] = profile;
                    unsolvedPoints.remove(id);
                    dirty();
                    profiles();
                    notice->setText("Mapping ready · Test on an independent point, then Apply");
                });
        connect(test, &QPushButton::clicked, q,
                [this]
                {
                    if (canvas->image.isNull())
                        return;
                    beginPointPick("Click an independent reference mark · Esc cancels", [this](QPointF p)
                    {
                        QPointF mm;
                        if (VisionGeometry::mapPoint(geometry.value("mapping").toObject(),
                                                     canvas->image.size(), p, &mm))
                            notice->setText(QString("%1, %2 px → %3, %4 mm")
                                                .arg(p.x(), 0, 'f', 1)
                                                .arg(p.y(), 0, 'f', 1)
                                                .arg(mm.x(), 0, 'f', 2)
                                                .arg(mm.y(), 0, 'f', 2));
                        else
                            notice->setText("Calculate a mapping for this image first.");
                    });
                });
        connect(clearMap, &QPushButton::clicked, q,
                [this]
                {
                    geometry.remove("mapping");
                    const QSignalBlocker block(points);
                    points->setRowCount(0);
                    unsolvedPoints.remove(id);
                    pendingRow = QPersistentModelIndex{};
                    canvas->points.clear();
                    canvas->update();
                    dirty();
                    profiles();
                });
        notice = new QLabel;
        notice->setObjectName("setupNotice");
        notice->setWordWrap(true);
        editorLayout->addWidget(notice);
        auto footer = new QHBoxLayout;
        discard = button("Discard", "setupDiscard", q);
        apply = button("Apply", "setupApply", q);
        UiTheme::setControlRole(apply, "primary");
        footer->addWidget(discard);
        footer->addWidget(apply);
        editorLayout->addLayout(footer);
        connect(discard, &QPushButton::clicked, q,
                [this]
                {
                    drafts.remove(id);
                    pointDrafts.remove(id);
                    unsolvedPoints.remove(id);
                    load(id);
                });
        connect(apply, &QPushButton::clicked, q, [this] { commitDraft(); });
        apply->setEnabled(false);
        discard->setEnabled(false);
        editor->setEnabled(false);
        run->setEnabled(false);
    }
    bool commitDraft()
    {
        if (id.isEmpty()) return false;
        const auto config = read();
        const auto old = configs.value(id);
        const bool legacyWebcam = old.source == "USB camera" && old.cameraDeviceId.isEmpty();
        const auto issue = config.sourceIssue(legacyWebcam);
        if (!issue.isEmpty()) {
            notice->setText(issue);
            return false;
        }
        emit q->applyRequested(config);
        return !apply->isEnabled();
    }
    void sourceFields()
    {
        bool usb = source->currentText() == "USB camera";
        const auto saved = configs.value(id);
        const bool namedWebcam = usb && saved.source == "USB camera" && !saved.cameraDeviceId.isEmpty();
        device->setEnabled(usb && !namedWebcam);
        device->setToolTip(namedWebcam ? "Use Replace camera in Cameras to change this webcam." : QString());
        const bool own=source->currentText()=="External";
        const auto sourceName = source->currentText();
        const bool supportsStartup = (usb && !device->deviceId().isEmpty()) || sourceName == "Stream URL" ||
                                     sourceName == "Orange Pi" || sourceName == "Image / video";
        startOnStartup->setVisible(supportsStartup);
        startOnStartup->setToolTip(CameraSetupPanel::tr("Open this source when the app starts."));
        width->setEnabled(usb || own);height->setEnabled(usb || own);
        rotation->setEnabled(!own);flipX->setEnabled(!own);flipY->setEnabled(!own);
        sections->setTabEnabled(2,!own);
        if(auto region=q->findChild<QPushButton*>("setupRegion"))region->setEnabled(!own);
        if(auto region=q->findChild<QPushButton*>("setupFullImage"))region->setEnabled(!own);
        source->setToolTip(own?"External supplies prepared images at the configured size. Mapping is applied here; crop, lens and rotation must be applied by your detector before returning pixels.":"Choose the camera acquisition source");
        const bool hasAddress = !usb && source->currentText() != "Current camera" &&
                                source->currentText() != "Simulation" && !own;
        address->setEnabled(hasAddress);
        if (auto form = qobject_cast<QFormLayout*>(name->parentWidget()->layout()))
        {
            form->setRowVisible(2, usb);
            form->setRowVisible(3, hasAddress);
        }
        if (auto form = qobject_cast<QFormLayout*>(width->parentWidget()->layout()))
        {
            form->setRowVisible(1, usb || own);
            form->setRowVisible(2, usb || own);
        }
        q->findChild<QPushButton*>("setupBrowse")
            ->setVisible(source->currentText() == "Image / video");
    }
    MultiVision::Config read() const
    {
        auto c = configs.value(id);
        c.name = name->text().trimmed();
        if (c.name.isEmpty())
            c.name = "Camera";
        c.source = source->currentText();
        if(c.source=="External"){c.external["enabled"]=true;c.external["mode"]="own";}
        c.address = address->text().trimmed();
        c.cameraIndex = device->index();
        c.cameraDeviceId = device->deviceId();
        c.fps = fps->value();
        c.startOnStartup = c.hasStartupSource() && startOnStartup->isChecked();
        c.geometry = geometry;
        c.geometry["coordinateTarget"] = target->text().trimmed();
        c.geometry["width"] = width->value();
        c.geometry["height"] = height->value();
        c.geometry["rotation"] = rotation->currentIndex() * 90;
        c.geometry["flipX"] = flipX->isChecked();
        c.geometry["flipY"] = flipY->isChecked();
        if (c.geometry.contains("mapping"))
        {
            auto m = c.geometry.value("mapping").toObject();
            m["target"] = target->text().trimmed();
            c.geometry["mapping"] = m;
        }
        return c;
    }
    bool imageChangesPending() const
    {
        const auto a = configs.value(id), b = read();
        if (inputChanged(a, b))
            return true;
        const auto x = a.geometry, y = b.geometry;
        if (x.value("width").toInt(640) != y.value("width").toInt(640) ||
            x.value("height").toInt(480) != y.value("height").toInt(480) ||
            x.value("rotation").toInt() != y.value("rotation").toInt() ||
            x.value("flipX").toBool() != y.value("flipX").toBool() ||
            x.value("flipY").toBool() != y.value("flipY").toBool())
            return true;
        return x.value("roi") != y.value("roi") || x.value("lens") != y.value("lens");
    }
    void remember()
    {
        if (!id.isEmpty())
        {
            QVector<QStringList> rows;
            for (int r = 0; r < points->rowCount(); ++r)
            {
                QStringList row;
                for (int c = 0; c < 4; ++c)
                    row.append(points->item(r, c) ? points->item(r, c)->text() : QString());
                rows.append(row);
            }
            pointDrafts[id] = rows;
        }
    }
    void dirty()
    {
        if (loading || id.isEmpty())
            return;
        ++job;
        drafts[id] = read();
        notice->setText("Unsaved changes");
        remember();
        refreshState();
    }
    void beginPointPick(const QString& prompt, std::function<void(QPointF)> picked)
    {
        freeze->setChecked(true);
        canvas->selectPoint = true;
        canvas->selectRegion = false;
        canvas->pointPicked = std::move(picked);
        canvas->setCursor(Qt::CrossCursor);
        notice->setText(prompt);
        canvas->setFocus();
    }
    void pointRowsChanged()
    {
        if (loading || id.isEmpty())
            return;
        pendingRow = QPersistentModelIndex{};
        unsolvedPoints.insert(id);
        canvas->points.clear();
        for (int row = 0; row < points->rowCount(); ++row) {
            const auto* x = points->item(row, 0);
            const auto* y = points->item(row, 1);
            canvas->points.append({x ? x->text().toDouble() : 0, y ? y->text().toDouble() : 0});
        }
        canvas->update();
        remember();
        notice->clear();
        refreshState();
    }
    void refreshCoordinates()
    {
        const bool hasImage = !canvas->image.isNull();
        const bool pendingImage = imageChangesPending();
        const bool unsolved = unsolvedPoints.contains(id);
        const bool hasMapping = geometry.contains("mapping");
        const int rowCount = points->rowCount();
        int measured = 0;
        for (int row = 0; row < rowCount; ++row) {
            bool complete = true;
            for (int col : {2, 3}) {
                const auto* item = points->item(row, col);
                bool ok = false;
                const auto value = item ? item->text().toDouble(&ok) : 0;
                complete &= ok && std::isfinite(value);
            }
            measured += complete;
        }
        addPoint->setEnabled(hasImage && !pendingImage && rowCount < 20);
        const bool selected = points->currentRow() >= 0;
        removePoint->setEnabled(selected);
        readRobot->setEnabled(hasImage && !pendingImage && selected && !pendingRow.isValid());
        calculate->setEnabled(hasImage && !pendingImage && measured >= 4 && measured == rowCount);
        test->setEnabled(hasImage && !pendingImage && hasMapping && !unsolved);
        clearMap->setEnabled(hasMapping);
        apply->setEnabled(drafts.contains(id) && (!unsolved || pendingImage));
        discard->setEnabled(drafts.contains(id) || unsolved);
        QString text;
        if (pendingImage)
            text = "Apply source or image changes first";
        else if (!hasImage)
            text = "Start the camera to pick points";
        else if (hasMapping && !unsolved)
            text = QString("Fit RMS %1 mm").arg(geometry.value("mapping").toObject().value("rmsMm").toDouble(), 0, 'f', 3);
        else if (calculate->isEnabled())
            text = QString("%1 measured · Ready to calculate").arg(measured);
        else
            text = QString("%1 measured · %2 required").arg(measured).arg(qMax(4, rowCount));
        if (rowCount >= 20)
            addPoint->setToolTip("Maximum 20 points. Remove a point to add another.");
        else
            addPoint->setToolTip("Click a reference mark on the image. Use at least four well-spaced points on one plane.");
        mapStatus->setText(text);
    }
    void profiles()
    {
        const auto lens = geometry.value("lens").toObject();
        lensStatus->setText(lens.isEmpty() ? "Not calibrated"
                                           : QString("%1 views · RMS %2 px")
                                                 .arg(lens.value("samples").toInt())
                                                 .arg(lens.value("rms").toDouble(), 0, 'f', 3));
    }
    void load(QString selected)
    {
        loading = true;
        ++job;
        id = selected;
        pendingRow = QPersistentModelIndex{};
        freeze->setChecked(false);
        frozen = false;
        frozenFrame = {};
        canvas->image = {};
        canvas->region = {};
        canvas->points.clear();
        canvas->selectPoint = canvas->selectRegion = false;
        canvas->unsetCursor();
        canvas->fit();
        points->setRowCount(0);
        const auto c = drafts.value(id, configs.value(id));
        geometry = c.geometry;
        name->setText(c.name);
        source->setCurrentText(c.source);
        startOnStartup->setChecked(c.startOnStartup);
        device->setSelection(c.cameraDeviceId,c.cameraIndex);
        address->setText(c.address);
        fps->setValue(c.fps);
        width->setValue(geometry.value("width").toInt(640));
        height->setValue(geometry.value("height").toInt(480));
        rotation->setCurrentIndex(geometry.value("rotation").toInt() / 90);
        flipX->setChecked(geometry.value("flipX").toBool());
        flipY->setChecked(geometry.value("flipY").toBool());
        target->setText(geometry.value("mapping").toObject().value("target").toString(
            geometry.value("coordinateTarget").toString()));
        if (!pointDrafts.contains(id))
        {
            QVector<QStringList> rows;
            for (const auto& value : geometry.value("mapping").toObject().value("points").toArray())
            {
                QStringList row;
                for (const auto& cell : value.toArray())
                    row.append(QString::number(cell.toDouble(), 'g', 12));
                rows.append(row);
            }
            pointDrafts[id] = rows;
        }
        for (const auto& row : pointDrafts.value(id))
        {
            int r = points->rowCount();
            points->insertRow(r);
            for (int c = 0; c < 4; ++c)
                points->setItem(r, c, new QTableWidgetItem(row.value(c)));
            canvas->points.append(QPointF(row.value(0).toDouble(), row.value(1).toDouble()));
        }
        profiles();
        sourceFields();
        q->findChild<QPushButton*>("setupSharedSource")->setVisible(c.source == "Current camera");
        sampleStatus->setText(QString("%1 / 30 samples").arg(samples[id].size()));
        editor->setEnabled(configs.contains(id));
        run->setEnabled(configs.contains(id));
        apply->setEnabled(drafts.contains(id));
        discard->setEnabled(drafts.contains(id));
        notice->setText(drafts.contains(id) || unsolvedPoints.contains(id) ? "Unsaved changes" : "");
        loading = false;
        refreshImage();
        refreshState();
    }
    void refreshImage()
    {
        if (frozen)
            return;
        canvas->image = frames.value(id).image;
        canvas->update();
    }
    void refreshState()
    {
        refreshCoordinates();
        auto state = states.value(id, "Stopped");
        auto frame = frames.value(id);
        QString detail = state;
        if (!frame.image.isNull())
            detail += QString(" · %1 × %2").arg(frame.image.width()).arg(frame.image.height());
        status->setText(detail);
        status->setToolTip(frame.errors.join('\n'));
        run->setText(running.value(id) ? "Stop" : (apply->isEnabled() ? "Apply & start" : "Start"));
        UiTheme::setControlRole(run, running.value(id) ? "danger" : "success");
        if (notice->text().isEmpty() && !frame.errors.isEmpty())
            notice->setText(frame.errors.join('\n'));
    }
};
CameraSetupPanel::CameraSetupPanel(QWidget* parent)
    : QWidget(parent), d(std::make_unique<Impl>(this))
{
    setObjectName("cameraSetupPanel");
}
CameraSetupPanel::~CameraSetupPanel() = default;
void CameraSetupPanel::setCameras(const QVector<MultiVision::Config>& configs, const QString& id)
{
    d->remember();
    QSignalBlocker block(d->selector);
    d->selector->clear();
    QHash<QString, MultiVision::Config> next;
    for (const auto& c : configs)
    {
        next[c.id] = c;
        d->selector->addItem(c.name, c.id);
    }
    for (const auto& removed : d->configs.keys())
        if (!next.contains(removed))
        {
            d->frames.remove(removed);
            d->samples.remove(removed);
            d->sampleFrames.remove(removed);
            d->pointDrafts.remove(removed);
            d->unsolvedPoints.remove(removed);
            d->states.remove(removed);
            d->running.remove(removed);
        }
    d->configs = next;
    d->selector->setCurrentIndex(d->selector->findData(id));
    for (auto it = d->drafts.begin(); it != d->drafts.end();)
        if (!next.contains(it.key()))
            it = d->drafts.erase(it);
        else
            ++it;
    if (d->id != id || id.isEmpty())
        d->load(id);
}
void CameraSetupPanel::setFrame(const MultiVision::Result& r)
{
    d->frames[r.cameraId] = r;
    if (d->id == r.cameraId)
    {
        d->refreshImage();
        d->refreshState();
    }
}
void CameraSetupPanel::setState(const QString& id, const QString& state, bool running)
{
    d->states[id] = state;
    d->running[id] = running;
    if (d->id == id)
        d->refreshState();
}
void CameraSetupPanel::configCommitted(const MultiVision::Config& c)
{
    auto old = d->configs.value(c.id);
    if (inputChanged(old, c) || old.geometry != c.geometry)
    {
        d->samples[c.id].clear();
        d->sampleFrames.remove(c.id);
        d->frames.remove(c.id);
    }
    d->pointDrafts.remove(c.id);
    d->unsolvedPoints.remove(c.id);
    d->configs[c.id] = c;
    d->drafts.remove(c.id);
    if (d->id == c.id)
    {
        d->load(c.id);
        const bool lensRemoved = old.geometry.contains("lens") && !c.geometry.contains("lens");
        const bool mappingRemoved =
            old.geometry.contains("mapping") && !c.geometry.contains("mapping");
        d->notice->setText(lensRemoved      ? "Applied · Lens and coordinates need recalibration"
                           : mappingRemoved ? "Applied · Recalculate coordinates"
                                            : "Applied");
    }
}

void CameraSetupPanel::setStartOnStartup(const QString& id, bool enabled)
{
    if (auto config = d->configs.find(id); config != d->configs.end())
        config->startOnStartup = enabled;
    if (auto draft = d->drafts.find(id); draft != d->drafts.end())
        draft->startOnStartup = enabled;
    if (d->id == id) {
        const QSignalBlocker blocker(d->startOnStartup);
        d->startOnStartup->setChecked(enabled);
    }
}

void CameraSetupPanel::enableRobotPositionRead()
{
    d->readRobot->show();
}

void CameraSetupPanel::completeRobotPositionRead(quint64 request, const QString& robot, QPointF xy,
                                               const QString& error)
{
    if (request != d->readRequest || !d->pendingRow.isValid())
        return;
    const int row = d->pendingRow.row();
    d->pendingRow = QPersistentModelIndex{};
    const auto target = d->target->text().trimmed();
    if (!error.isEmpty() || d->imageChangesPending() || (!target.isEmpty() && target != robot) ||
        !std::isfinite(xy.x()) || !std::isfinite(xy.y())) {
        d->refreshCoordinates();
        d->notice->setText(error.isEmpty() ? "Camera or target changed. Read XY again." : error);
        return;
    }
    if (target.isEmpty()) {
        d->target->setText(robot);
        d->dirty();
    }
    {
        const QSignalBlocker block(d->points);
        d->points->item(row, 2)->setText(QString::number(xy.x(), 'g', 12));
        d->points->item(row, 3)->setText(QString::number(xy.y(), 'g', 12));
    }
    d->pointRowsChanged();
    d->notice->setText(QString("Point %1 · %2 XY recorded").arg(row + 1).arg(robot));
}

void CameraSetupPanel::showIssue(const QString& message) { d->notice->setText(message); }
