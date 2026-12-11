#include "form.h"
#include "ui_form.h"
#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QThread>
#include <QTimer>
#include <cmath>

namespace {
QString identityKey(const QString& name)
{
    const auto fields = name.split(QStringLiteral("  ·  "));
    for (const auto& field : fields)
        if (field.startsWith("S/N "))
            return fields.first().section(' ', 0, 0) + "/" + field;
    return name;
}
}

Form::Form(QWidget* parent) : QWidget(parent), CameraReaderWork(new CameraReader),
    ui(new Ui::Form), timer(new QTimer(this))
{
    ui->setupUi(this);
    ui->lbCameraDisplay->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    ui->contentLayout->setStretch(ui->contentLayout->indexOf(ui->lbCameraDisplay), 1);
    ui->lbCameraDisplay->installEventFilter(this);
    ui->cbCameraList->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ui->cbCameraList->setMinimumContentsLength(8);
    ui->discoveryLayout->setContentsMargins(0,0,0,0);
    ui->connectionLayout->setStretch(0,1);
    ui->previewActions->setStretch(0,1);
    ui->identity->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ui->driver->setText(BackendStatus());
    ui->pbConnectCamera->setProperty("controlRole", "primary");
    ui->previewRate->setRange(0.1, 60);
    ui->previewRate->setDecimals(1);
    ui->previewRate->setValue(15);
    timer->setInterval(67);
    timer->setTimerType(Qt::PreciseTimer);
    connect(timer, &QTimer::timeout, this, &Form::requestFrame);
    connect(ui->previewRate, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
            [this](double fps) { timer->setInterval(qRound(1000 / fps)); });
    const auto section = [](QToolButton* button, QWidget* body) {
        body->hide();
        QObject::connect(button, &QToolButton::toggled, body, [button, body](bool open) {
            button->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
            body->setVisible(open);
        });
    };
    section(ui->advancedToggle, ui->advanced);
    section(ui->imageToggle, ui->imageSettings);
    connect(ui->pbRefresh, &QPushButton::clicked, this, &Form::scan);
    connect(ui->cbCameraList, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]{ refresh(); });
    connect(ui->pbConnectCamera, &QPushButton::clicked, this, [this] {
        if (connected) { StopCapture(); return; }
        if (scanning || targetIndex() < 0) {
            connectAfterScan = true;
            scan();
        } else connectSelected();
    });
    connect(ui->pbShotVideo, &QPushButton::clicked, this, [this] {
        paused = !paused;
        clock.invalidate();
        intervals = 0;
        measuredRate = 0;
        refresh();
        requestFrame();
    });
    connect(ui->pbShotImage, &QPushButton::clicked, this, [this] {
        const QImage snapshot = image;
        if (snapshot.isNull()) return;
        const QString path = QFileDialog::getSaveFileName(this, tr("Save snapshot"),
            QDateTime::currentDateTime().toString("'Camera-'yyyyMMdd-HHmmss'.png'"), tr("PNG image (*.png)"));
        if (!path.isEmpty() && !snapshot.save(path, "PNG"))
            QMessageBox::warning(this, tr("Snapshot"), tr("Could not save the image."));
    });
    connect(ui->pbExpand, &QPushButton::clicked, this, [this] {
        if (expanded) { expanded->raise(); return; }
        expanded = new QDialog(this);
        expanded->setAttribute(Qt::WA_DeleteOnClose);
        expanded->setWindowTitle(activeName.section(QStringLiteral("  ·  "), 0, 0));
        auto* layout = new QVBoxLayout(expanded);
        largeDisplay = new QLabel(expanded);
        largeDisplay->setAlignment(Qt::AlignCenter);
        largeDisplay->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        largeDisplay->setStyleSheet(ui->lbCameraDisplay->styleSheet());
        largeDisplay->installEventFilter(this);
        layout->addWidget(largeDisplay);
        expanded->resize(960, 640);
        expanded->show();
        render(largeDisplay);
    });
    for (auto* spin : {ui->exposure, ui->gain}) {
        spin->setKeyboardTracking(false);
        connect(spin, &QDoubleSpinBox::editingFinished, this, [this, spin] {
            if (connected && !spin->isHidden() && spin->value() != spin->property("readback").toDouble())
                emit changeFeature(spin->objectName(), spin->value());
        });
    }
    for (auto* box : {ui->trigger, ui->balance})
        connect(box, qOverload<int>(&QComboBox::activated), this, [this, box] {
            emit changeFeature(box->objectName(), box->currentText());
        });
    auto* worker = new QThread(this);
    CameraReaderWork->moveToThread(worker);
    connect(worker, &QThread::finished, CameraReaderWork, &QObject::deleteLater);
    connect(this, &Form::RequestPreview, CameraReaderWork, &CameraReader::Preview);
    connect(this, &Form::RequestConnectCamera, CameraReaderWork, &CameraReader::ConnectCamera);
    connect(this, &Form::RequestDisconnectCamera, CameraReaderWork, &CameraReader::DisconnectCamera);
    connect(this, &Form::RequestCameraList, CameraReaderWork, &CameraReader::ScanCameras);
    connect(this, &Form::changeFeature, CameraReaderWork, &CameraReader::ChangeFeature);
    connect(CameraReaderWork, &CameraReader::HadCameraList, this, &Form::receiveList);
    connect(CameraReaderWork, &CameraReader::HadConnectingResult, this, &Form::connectionResult);
    connect(CameraReaderWork, &CameraReader::FinishReadingImage, this, &Form::receiveFrame);
    connect(CameraReaderWork, &CameraReader::FeaturesChanged, this, &Form::setFeatures);
    connect(CameraReaderWork, &CameraReader::FeatureFailed, this, [this](const QString& error) {
        QMessageBox::warning(this, tr("Camera setting"), error);
    });
    connect(CameraReaderWork, &CameraReader::PreviewFailed, this, [this](const QString& reason) {
        inFlight = false;
        if (!connected || paused) return;
        measuredRate = 0;
        intervals = 0;
        clock.invalidate();
        problem = ui->trigger->currentIndex() > 0 ? tr("Waiting for trigger") : reason;
        refresh();
    });
    worker->start();
    setFeatures({});
    refresh();
    QTimer::singleShot(0, this, &Form::scan);
}

Form::~Form()
{
    auto* worker = CameraReaderWork->thread();
    worker->quit();
    worker->wait();
    delete ui;
}

bool Form::HasAvailableBackend() const { return CameraReaderWork->HasAvailableBackend(); }
QString Form::BackendStatus() const { return CameraReaderWork->BackendStatus(); }

void Form::LoadSettings(QSettings* s)
{
    const int oldMs = qMax(1, s->value("Interval", 67).toInt());
    ui->previewRate->setValue(s->value("PreviewRate", 1000.0 / oldMs).toDouble());
    if (s->value("IsOpen", false).toBool()) restoreName = s->value("CameraName").toString();
}

void Form::SaveSettings(QSettings* s)
{
    s->setValue("IsOpen", connected);
    s->setValue("CameraName", activeName);
    s->setValue("PreviewRate", ui->previewRate->value());
}

int Form::targetIndex() const
{
    if (target.isEmpty()) return ui->cbCameraList->currentIndex();
    for (int i = 0; i < ui->cbCameraList->count(); ++i)
        if (identityKey(ui->cbCameraList->itemText(i)) == identityKey(target)) return i;
    return -1;
}

bool Form::SelectCameraByName(const QString& name)
{
    if (target != name) { connectAfterScan = false; problem.clear(); }
    target = name;
    restoreName.clear();
    const int index = targetIndex();
    if (!connected && !connecting)
        ui->cbCameraList->setCurrentIndex(target.isEmpty() && index < 0 && ui->cbCameraList->count() ? 0 : index);
    refresh();
    return index >= 0;
}

void Form::scan()
{
    if (scanning || connected || connecting || !HasAvailableBackend()) return;
    scanning = true;
    problem.clear();
    refresh();
    emit RequestCameraList();
}

void Form::receiveList(const QStringList& names)
{
    scanning = false;
    const QString selected = ui->cbCameraList->currentText();
    {
        const QSignalBlocker guard(ui->cbCameraList);
        ui->cbCameraList->clear();
        ui->cbCameraList->addItems(names);
        if (!target.isEmpty()) ui->cbCameraList->setCurrentIndex(targetIndex());
        else if (names.contains(selected)) ui->cbCameraList->setCurrentText(selected);
    }
    emit cameraListChanged(names);
    if (!restoreName.isEmpty() && target.isEmpty()) {
        const auto saved = restoreName;
        if (SelectCameraByName(saved) && !connecting) connectAfterScan = true;
    }
    if (connectAfterScan && targetIndex() >= 0) {
        connectAfterScan = false;
        connectSelected();
        return;
    }
    connectAfterScan = false;
    if (targetIndex() < 0) problem = tr("Camera not found. Check power and link.");
    refresh();
}

void Form::connectSelected()
{
    const int index = targetIndex();
    if (connected || connecting || scanning || index < 0) return;
    activeName = ui->cbCameraList->itemText(index);
    connecting = true;
    restoreName.clear();
    problem.clear();
    refresh();
    emit RequestConnectCamera(index);
}

void Form::connectionResult(bool ok)
{
    connecting = false;
    connected = ok;
    paused = false;
    problem = ok ? QString() : tr("Connection failed. Check the link and camera access.");
    emit cameraConnectionChanged(ok, activeName);
    refresh();
    requestFrame();
}

void Form::StopCapture()
{
    connectAfterScan = false;
    restoreName.clear();
    timer->stop();
    connected = false;
    paused = false;
    if (expanded) expanded->close();
    image = {};
    clock.invalidate();
    intervals = 0;
    measuredRate = 0;
    problem.clear();
    emit RequestDisconnectCamera();
    emit cameraConnectionChanged(false, activeName);
    setFeatures({});
    refresh();
}

void Form::requestFrame()
{
    if (!connected || paused || inFlight || !isVisible()) return;
    inFlight = true;
    emit RequestPreview();
}

void Form::receiveFrame(const QImage& frame)
{
    inFlight = false;
    if (!connected || paused || frame.isNull()) return;
    if (!clock.isValid()) clock.start();
    else {
        ++intervals;
        if (clock.elapsed() >= 1000) {
            measuredRate = intervals * 1000.0 / clock.restart();
            intervals = 0;
        }
    }
    image = frame;
    problem.clear();
    render(ui->lbCameraDisplay);
    render(largeDisplay);
    refresh();
}

void Form::render(QLabel* display)
{
    if (!display || image.isNull()) return;
    display->setPixmap(QPixmap::fromImage(image.scaled(display->contentsRect().size(),
                                                      Qt::KeepAspectRatio, Qt::SmoothTransformation)));
}

bool Form::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize) render(qobject_cast<QLabel*>(watched));
    return QWidget::eventFilter(watched, event);
}

void Form::showEvent(QShowEvent* e) { QWidget::showEvent(e); refresh(); requestFrame(); }
void Form::hideEvent(QHideEvent* e) { timer->stop(); if (expanded) expanded->close(); QWidget::hideEvent(e); }

void Form::setFeatures(const QVariantMap& values)
{
    for (auto* spin : {ui->exposure, ui->gain}) {
        const auto key = spin->objectName();
        const bool supported = values.contains(key);
        spin->setVisible(supported);
        ui->imageSettingsLayout->labelForField(spin)->setVisible(supported);
        if (supported) {
            spin->setRange(values.value(key+"Min", 0).toDouble(), values.value(key+"Max", 2147483647).toDouble());
            spin->setValue(values.value(key).toDouble());
            spin->setProperty("readback", spin->value());
        }
    }
    for (auto* box : {ui->balance, ui->trigger}) {
        const auto key = box->objectName();
        box->clear();
        box->addItems(values.value(key+"Choices").toStringList());
        box->setCurrentText(values.value(key).toString());
        box->setVisible(box->count() > 0);
        auto* layout = box == ui->trigger ? ui->advancedLayout : ui->imageSettingsLayout;
        layout->labelForField(box)->setVisible(box->count() > 0);
    }
    ui->imageToggle->setVisible(values.contains("exposure") || values.contains("gain") || ui->balance->count());
    if (ui->imageToggle->isHidden()) ui->imageToggle->setChecked(false);
}

void Form::refresh()
{
    const bool discovery = target.isEmpty();
    const bool usable = HasAvailableBackend();
    ui->discoveryRow->setVisible(discovery && !connected);
    ui->pbRefresh->setEnabled(usable && !scanning && !connected && !connecting);
    ui->cbCameraList->setEnabled(!scanning && !connecting && !connected);
    ui->pbConnectCamera->setText(connected ? tr("Disconnect") : connecting ? tr("Connecting…") : tr("Connect"));
    ui->pbConnectCamera->setEnabled(usable && !connecting && !connectAfterScan &&
        (connected || !discovery || (!scanning && targetIndex() >= 0)));
    ui->lbBackendStatus->setText(!usable ? BackendStatus() : connecting ? tr("Connecting…") :
        !problem.isEmpty() ? problem : connected ? (paused ? tr("Paused") : image.isNull() ? tr("Waiting for frame") : tr("Live")) :
        scanning ? tr("Finding cameras…") : tr("Offline"));
    ui->identity->setText(connected ? activeName : discovery ? ui->cbCameraList->currentText() : target);
    if (image.isNull())
        ui->lbCameraDisplay->setText(connected ? tr("Waiting for frame") : tr("Camera offline"));
    ui->lbTelemetry->setText(image.isNull() ? QString() :
        tr("%1 × %2  ·  %3 fps").arg(image.width()).arg(image.height()).arg(measuredRate, 0, 'f', 1));
    ui->pbShotVideo->setText(paused ? tr("Resume") : tr("Pause"));
    ui->pbShotVideo->setEnabled(connected);
    ui->pbShotImage->setEnabled(connected && !image.isNull());
    ui->pbExpand->setEnabled(!image.isNull());
    const bool playing = connected && !paused && isVisible();
    if (playing && !timer->isActive()) timer->start();
    if (!playing && timer->isActive()) timer->stop();
}
