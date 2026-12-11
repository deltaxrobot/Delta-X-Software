#pragma once

#include "CameraReader.h"
#include <QElapsedTimer>
#include <QImage>
#include <QPointer>
#include <QSettings>
#include <QWidget>

class QDialog;
class QLabel;
class QTimer;
namespace Ui { class Form; }

class Form : public QWidget
{
    Q_OBJECT
public:
    explicit Form(QWidget* parent = nullptr);
    ~Form() override;
    void LoadSettings(QSettings* settings);
    void SaveSettings(QSettings* settings);
    void GetMessageFromOtherModule(QString) {}
    bool HasAvailableBackend() const;
    QString BackendStatus() const;
    bool SelectCameraByName(const QString& name);
    CameraReader* CameraReaderWork;

public slots:
    void StopCapture();

signals:
    void cameraConnectionChanged(bool connected, QString name);
    void cameraListChanged(QStringList names);
    void RequestConnectCamera(int index);
    void RequestDisconnectCamera();
    void RequestCameraList();
    void RequestPreview();
    void changeFeature(QString name, QVariant value);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void scan();
    void receiveList(const QStringList& names);
    void connectSelected();
    void connectionResult(bool connected);
    void requestFrame();
    void receiveFrame(const QImage& frame);
    void render(QLabel* display);
    void refresh();
    void setFeatures(const QVariantMap& features);
    int targetIndex() const;
    Ui::Form* ui;
    QTimer* timer;
    QElapsedTimer clock;
    QImage image;
    QPointer<QDialog> expanded;
    QPointer<QLabel> largeDisplay;
    QString target, activeName, restoreName, problem;
    bool scanning = false, connecting = false, connected = false;
    bool paused = false, inFlight = false, connectAfterScan = false;
    int intervals = 0;
    double measuredRate = 0;
};
