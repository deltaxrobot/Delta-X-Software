#ifndef CAMERAREADER_H
#define CAMERAREADER_H

#include <QObject>
#include <QWidget>
#include <opencv2/core/core.hpp>
#include <opencv2/imgproc/imgproc.hpp>
#include <opencv2/highgui/highgui.hpp>
#include <opencv2/video/video.hpp>
#include <opencv2/calib3d/calib3d.hpp>

#include "xcammanager.h"
#include <QLabel>
#include "ImageUnity.h"
#include <qtimer.h>
#include <QTimer>
#include <QElapsedTimer>
#include <QRunnable>
#include <QMutex>

class CameraReader : public QObject
{
    Q_OBJECT
public:
    explicit CameraReader(QObject *parent = nullptr);
    ~CameraReader();

    bool HasAvailableBackend() const;
    QString BackendStatus() const;

    XCamManager* IndustryCamera;

    cv::Mat* openCvImage = NULL;

    int ResizeWidth = -1;
    int ResizeHeight = 500;

    int Height = 0;
    int Width = 0;

public slots:
    void ConnectCamera(int id);
    void DisconnectCamera();
    void ShotImage();
    void Preview();
    void ChangeFeature(QString name, QVariant value);
    void ScanCameras();
    void GetResizeImageWidth(int width);
    void SetExposureTime(int exposureUs);

signals:
    void StartedCapture();
    void CapturedImage(cv::Mat mat);
    void FinishReadingImage(QImage image);
    void PreviewFailed(QString reason);
    void FeaturesChanged(QVariantMap features);
    void FeatureFailed(QString reason);
    void HadConnectingResult(bool);
    void HadCameraList(QStringList list);
    void CaptureFailed(QString reason);

private:
    void capture(bool preview);
    QMutex captureMutex;
};

#endif // CAMERAREADER_H
