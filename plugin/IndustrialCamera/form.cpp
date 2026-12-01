#include "form.h"
#include "ui_form.h"
#include <QStyle>

namespace
{
void setStatusRole(QWidget* widget, const char* role)
{
    widget->setProperty("statusRole", role);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}
}

Form::Form(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::Form)
{
    ui->setupUi(this);

    CameraReaderWork = new CameraReader();
    const bool hasIndustrialBackend = CameraReaderWork->HasAvailableBackend();
    ui->lbBackendStatus->setText(CameraReaderWork->BackendStatus());
    setStatusRole(ui->lbBackendStatus, hasIndustrialBackend ? "success" : "warning");
    ui->pbConnectCamera->setEnabled(false);
    CameraReaderWork->moveToThread(new QThread(this));
    connect(CameraReaderWork->thread(), SIGNAL(finished()), CameraReaderWork, SLOT(deleteLater()));
    connect(this, &Form::RequestImage, CameraReaderWork, &CameraReader::ShotImage);
    connect(CameraReaderWork, &CameraReader::HadConnectingResult, this, &Form::GetResultOfCameraConnecting);
    connect(this, &Form::RequestConnectCamera, CameraReaderWork, &CameraReader::ConnectCamera);
    connect(this, &Form::RequestDisconnectCamera, CameraReaderWork, &CameraReader::DisconnectCamera);
//    connect(CameraReaderWork, &CameraReader::CapturedImage, this, &Form::CapturedImage);
//    connect(CameraReaderWork, &CameraReader::StartedCapture, this, &Form::StartedCapture);
    connect(CameraReaderWork, &CameraReader::FinishReadingImage, this, &Form::GetImageToDisplay);
    connect(this, &Form::RequestCameraList, CameraReaderWork, &CameraReader::ScanCameras);
    connect(CameraReaderWork, &CameraReader::HadCameraList, this, &Form::GetCameraList);
    connect(this, &Form::UpdateResizeWidth, CameraReaderWork, &CameraReader::GetResizeImageWidth);
    connect(this, &Form::RequestExposureTime, CameraReaderWork, &CameraReader::SetExposureTime);

    CameraReaderWork->thread()->start();

    CameraDisplayUpdatingTimer = new QTimer(this);
    CameraDisplayUpdatingTimer->setTimerType(Qt::PreciseTimer);
    connect(CameraDisplayUpdatingTimer, SIGNAL(timeout()), this, SLOT(intervalFunction()));

    QTimer::singleShot(2000, this, SLOT(on_pbRefresh_clicked()));
//    emit RequestCameraList();

}

bool Form::HasAvailableBackend() const
{
    return CameraReaderWork && CameraReaderWork->HasAvailableBackend();
}

QString Form::BackendStatus() const
{
    return CameraReaderWork
        ? CameraReaderWork->BackendStatus()
        : QStringLiteral("Industrial camera backend is unavailable");
}

Form::~Form()
{
//    CameraProcessorThread->IsLoopRunning = false;

    CameraReaderWork->thread()->quit();
    CameraReaderWork->thread()->wait();

//    delete CameraReaderWork;

    delete ui;
}

void Form::LoadSettings(QSettings *setting)
{
    bool isOpen = setting->value("IsOpen", false).toBool();
    cameraName = setting->value("CameraName", "").toString();

    int scaleWidth = setting->value("ScaleWidth", 800).toInt();
    int interval = setting->value("Interval", 500).toInt();
    autoPlay = setting->value("ContiniousShot", false).toBool();

    ui->leImageWidth->setText(QString::number(scaleWidth));
    ui->leInterval->setText(QString::number(interval));

    if (isOpen == true)
    {
        QTimer::singleShot(3000, this, SLOT(TryToConnectCamera()));
    }
}

void Form::SaveSettings(QSettings *setting)
{
    bool isOpen = cameraConnected;
    QString cameraName = ui->cbCameraList->currentText();

    setting->setValue("IsOpen", isOpen);
    setting->setValue("CameraName", cameraName);
    setting->setValue("ScaleWidth", ui->leImageWidth->text());
    setting->setValue("Interval", ui->leInterval->text());
    setting->setValue("ContiniousShot", CameraDisplayUpdatingTimer->isActive());
}

void Form::GetMessageFromOtherModule(QString cmd)
{

}

void Form::GetEventFromUI()
{
    emit EmitEventFromUI("Hello");
}

void Form::GetStateLastJob(bool state)
{
    IsLastJobDone = state;
}

void Form::TryToConnectCamera()
{
    for (int i = 0; i < ui->cbCameraList->count(); ++i)
    {
        if (ui->cbCameraList->itemText(i) == cameraName)
        {
            on_pbConnectCamera_clicked();
            QTimer::singleShot(3000, ui->pbShotVideo, SLOT(click()));
            break;
        }
    }
}

void Form::GetResultOfCameraConnecting(bool result)
{
    cameraConnected = result;
    emit cameraConnectionChanged(result, pendingCameraName);
    if (result == true)
    {
        ui->lbCameraName->setEnabled(true);
        ui->leCameraName->setEnabled(true);
        ui->pbShotImage->setEnabled(true);
        ui->pbShotVideo->setEnabled(true);

        ui->pbConnectCamera->setText("Disconnect");

        emit RequestImage();
    }
    else
    {
        ui->lbBackendStatus->setText(
            QStringLiteral("Connection failed. Check camera access, network/USB link and vendor runtime."));
        setStatusRole(ui->lbBackendStatus, "danger");
        ui->pbConnectCamera->setText(QStringLiteral("Connect"));
    }
}

void Form::GetImageToDisplay(QPixmap pixmap)
{
    ui->lbCameraDisplay->setPixmap(pixmap);
    ui->lbCameraDisplay->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Ignored );
}

void Form::GetCameraList(QStringList list)
{
    emit cameraListChanged(list);
    if (cameraConnected)
        return;
    ui->cbCameraList->clear();
    ui->cbCameraList->addItems(list);
    const bool hasCamera = !list.isEmpty();
    ui->pbConnectCamera->setEnabled(hasCamera);
    if (hasCamera) {
        ui->lbBackendStatus->setText(
            QStringLiteral("%1 GigE/USB3 Vision camera(s) found\n%2")
                .arg(list.size())
                .arg(BackendStatus()));
        setStatusRole(ui->lbBackendStatus, "success");
    } else {
        ui->lbBackendStatus->setText(
            HasAvailableBackend()
                ? QStringLiteral("Runtime ready, but no GigE/USB3 Vision camera was found.\n%1")
                      .arg(BackendStatus())
                : BackendStatus());
        setStatusRole(ui->lbBackendStatus, "warning");
    }
}

bool Form::SelectCameraByName(const QString& name)
{
    if (cameraConnected)
        return false;
    const int index=ui->cbCameraList->findText(name);
    if (index < 0)
        return false;
    ui->cbCameraList->setCurrentIndex(index);
    return true;
}

void Form::on_pbRefresh_clicked()
{
    emit RequestCameraList();
}

void Form::on_pbConnectCamera_clicked()
{
    if (ui->pbConnectCamera->text() == "Connect")
    {
        if (ui->cbCameraList->count() == 0)
        {
            ui->lbBackendStatus->setText(
                HasAvailableBackend()
                    ? QStringLiteral("No GigE/USB3 Vision camera is available. Refresh after checking the connection.")
                    : BackendStatus());
            setStatusRole(ui->lbBackendStatus, "warning");
            return;
        }

        pendingCameraName = ui->cbCameraList->currentText();
        emit RequestConnectCamera(ui->cbCameraList->currentIndex());
    }
    else
    {
        StopCapture();
    }

}

void Form::on_cbStream_toggled(bool checked)
{

}


void Form::on_pbShotImage_clicked()
{
    emit RequestImage();
}


void Form::on_pbShotVideo_clicked()
{
    if (ui->pbShotVideo->isChecked() == true)
    {
        int inputValue = ui->leInterval->text().toInt();

        ui->lbFPS->setText(QString::number((float)1000/inputValue));

        CameraDisplayUpdatingTimer->setInterval(inputValue);
        CameraDisplayUpdatingTimer->setTimerType(Qt::PreciseTimer);
        CameraDisplayUpdatingTimer->start();
        ui->pbShotVideo->setText("Stop");

        ui->cbCameraList->setEnabled(false);

    }
    else
    {
        CameraDisplayUpdatingTimer->stop();
        ui->pbShotVideo->setText("Continious Shot");
        ui->cbCameraList->setEnabled(true);

        ui->lbFPS->setText("0");
    }
}

void Form::intervalFunction()
{
    emit RequestImage();
}

void Form::on_leExposureTime_returnPressed()
{
    int exposureTime = ui->leExposureTime->text().toInt();
    if (exposureTime > 0)
        emit RequestExposureTime(exposureTime);
}

void Form::StopCapture()
{
    CameraDisplayUpdatingTimer->stop();
    cameraConnected = false;
    emit cameraConnectionChanged(false, pendingCameraName);
    emit RequestDisconnectCamera();
    ui->pbShotVideo->setChecked(false);
    ui->pbShotVideo->setText("Continious Shot");
    ui->pbConnectCamera->setText("Connect");
    ui->cbCameraList->setEnabled(true);
}


void Form::on_leGain_returnPressed()
{
    int gain = ui->leGain->text().toInt();
}


void Form::on_leImageWidth_returnPressed()
{
    emit UpdateResizeWidth(ui->leImageWidth->text().toInt());
}


void Form::on_cbEnoughResize_toggled(bool checked)
{
    if (checked == true)
    {
        ui->leImageWidth->setEnabled(true);
        ui->lbWidth->setEnabled(true);
        ui->lbWidthUnit->setEnabled(true);

        emit UpdateResizeWidth(ui->lbWidth->text().toInt());
    }
    else
    {
        ui->leImageWidth->setEnabled(false);
        ui->lbWidth->setEnabled(false);
        ui->lbWidthUnit->setEnabled(false);

        emit UpdateResizeWidth(-1);
    }
}

