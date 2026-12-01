#ifndef CAMERASELECTIONDIALOG_H
#define CAMERASELECTIONDIALOG_H

#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QListWidgetItem>
#include <QGraphicsDropShadowEffect>

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QCameraDevice>
#include <QMediaDevices>
using CameraInfoType = QCameraDevice;
#else
#include <QCameraInfo>
using CameraInfoType = QCameraInfo;
#endif

class CameraSelectionDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CameraSelectionDialog(QWidget* parent = nullptr, bool autoScan = true);
    ~CameraSelectionDialog();

    static int getCameraID(QWidget* parent, bool* ok = nullptr,
                           QString* deviceIdentity = nullptr, QString* name = nullptr,
                           int* backend = nullptr, const QString& savedIdentity = {},
                           bool registering = false);
    
    void loadAvailableCameras();
    int getSelectedCameraID() const;
#ifdef QT_TESTLIB_LIB
    void addTestCameraItem(int cameraId, const QString& name, const QString& transport,
                           const QString& backend, const QString& mode,
                           const QString& deviceId, bool isDefault, bool available = true);
#endif

private slots:
    void onOkClicked();
    void onCancelClicked();
    void onCameraItemClicked(QListWidgetItem* item);
    void onCameraItemDoubleClicked(QListWidgetItem* item);

private:
    void setupUI();
    void applyTheme();
    void createTitleBar();
    void createContent();
    void createButtons();
    void addCameraItem(int cameraId, const QString& name, const QString& transport,
                       const QString& backend, const QString& mode,
                       const QString& deviceId, bool isDefault, bool available = true,
                       int backendApi = 0);
    
    // UI Components
    QVBoxLayout* m_mainLayout;
    QLabel* m_titleLabel;
    QListWidget* m_cameraList;
    QPushButton* m_okButton;
    QPushButton* m_cancelButton;
    QPushButton* m_refreshButton;
    QLabel* m_statusLabel;
    
    // State
    int m_selectedCameraID;
    QString m_savedIdentity;
    bool m_registering = false;
    QList<CameraInfoType> m_availableCameras;
};

#endif // CAMERASELECTIONDIALOG_H 
