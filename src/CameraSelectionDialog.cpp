#include "CameraSelectionDialog.h"
#include "UiTheme.h"
#include "UsbCameraDiscovery.h"
#include <QApplication>
#include <QCoreApplication>
#include <QDebug>
#include <QMessageBox>
#include <QTimer>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QPermissions>
#endif
#include <QScreen>
#include <opencv2/videoio.hpp>

namespace {
enum CameraItemRole {
    CameraIdRole = Qt::UserRole,
    CameraNameRole,
    CameraDetailsRole,
    CameraDeviceIdRole,
    CameraBackendApiRole
};


QString compactDeviceIdentity(const QString& deviceId)
{
    const auto match = QRegularExpression(
        QStringLiteral("vid[_-]?([0-9a-f]{4}).*pid[_-]?([0-9a-f]{4})"),
        QRegularExpression::CaseInsensitiveOption).match(deviceId);
    if (match.hasMatch())
        return QStringLiteral("VID:PID %1:%2")
            .arg(match.captured(1).toUpper(), match.captured(2).toUpper());
    if (deviceId.isEmpty())
        return {};
    return QStringLiteral("ID %1")
        .arg(QString::fromLatin1(QCryptographicHash::hash(
            deviceId.toUtf8(), QCryptographicHash::Sha256).toHex().left(8)).toUpper());
}

// Only the OpenCV listing uses it; macOS lists cameras through Qt Multimedia.
[[maybe_unused]] QString cameraTransport(const QString& name, const QString& deviceId)
{
    const QString identity = (name + QLatin1Char(' ') + deviceId).toLower();
    if (identity.contains(QStringLiteral("virtual")) ||
        identity.contains(QStringLiteral("obs camera")) ||
        identity.contains(QStringLiteral("obs-camera")) ||
        identity.contains(QStringLiteral("snap camera")))
        return QStringLiteral("Virtual camera");
    return QStringLiteral("USB / UVC");
}

#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
Qt::PermissionStatus ensureCameraPermission(QWidget *parent)
{
    auto *app = QCoreApplication::instance();
    if (!app)
        return Qt::PermissionStatus::Denied;

    QCameraPermission permission;
    Qt::PermissionStatus status = app->checkPermission(permission);
    qDebug() << "Camera permission status before request:" << status;
    if (status == Qt::PermissionStatus::Undetermined) {
        app->requestPermission(permission, parent, [&](const QPermission &grantedPermission) {
            qDebug() << "Camera permission callback status:" << grantedPermission.status();
        });
    }

    return status;
}
#endif
}

CameraSelectionDialog::CameraSelectionDialog(QWidget* parent, bool autoScan)
    : QDialog(parent)
    , m_mainLayout(nullptr)
    , m_titleLabel(nullptr)
    , m_cameraList(nullptr)
    , m_okButton(nullptr)
    , m_cancelButton(nullptr)
    , m_refreshButton(nullptr)
    , m_statusLabel(nullptr)
    , m_selectedCameraID(-1)
{
    setupUI();
    applyTheme();
    
    // Set dialog properties
    setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
    setModal(true);
    resize(620, 390);
    setMinimumSize(520, 320);
    
    // Center the dialog
    if (parent) {
        move(parent->geometry().center() - rect().center());
    }
    if (autoScan)
        QTimer::singleShot(0, this, &CameraSelectionDialog::loadAvailableCameras);
}

CameraSelectionDialog::~CameraSelectionDialog()
{
}

int CameraSelectionDialog::getCameraID(QWidget* parent, bool* ok, QString* deviceIdentity,
                                       QString* name,int* backend,const QString& savedIdentity,
                                       bool registering)
{
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::PermissionStatus permissionStatus = ensureCameraPermission(parent);
    if (permissionStatus != Qt::PermissionStatus::Granted) {
        if (ok)
            *ok = false;

        if (permissionStatus == Qt::PermissionStatus::Denied) {
            QMessageBox::warning(
                parent,
                QObject::tr("Camera Permission"),
                QObject::tr("Delta X Software does not have permission to access the camera. Please allow camera access in System Settings > Privacy & Security > Camera, then try again.")
            );
        } else {
            QMessageBox::information(
                parent,
                QObject::tr("Camera Permission"),
                QObject::tr("Delta X Software has requested camera access from macOS. Please choose Allow in the system prompt, then click Load Camera again.")
            );
        }
        return -1;
    }
#endif

    CameraSelectionDialog dialog(parent, savedIdentity.isEmpty());
    dialog.m_savedIdentity = savedIdentity;
    dialog.m_registering = registering;
    if (registering)
        dialog.m_okButton->setText(tr("Add"));
    
    // Older slots and backends without direct identity-based opening still
    // need a scan. The filtered result already represents the chosen camera.
    if (!savedIdentity.isEmpty())
        dialog.loadAvailableCameras();
    const int result = savedIdentity.startsWith(QStringLiteral("webcam:")) && dialog.getSelectedCameraID() >= 0
        ? QDialog::Accepted : dialog.exec();
    if (ok) *ok = (result == QDialog::Accepted);
    if (result == QDialog::Accepted && dialog.m_cameraList->currentItem()) {
        const auto* item = dialog.m_cameraList->currentItem();
        if (deviceIdentity) *deviceIdentity = item->data(CameraDeviceIdRole).toString();
        if (name) *name = item->data(CameraNameRole).toString();
        if (backend) *backend = item->data(CameraBackendApiRole).toInt();
    }
    
    return (result == QDialog::Accepted) ? dialog.getSelectedCameraID() : -1;
}

void CameraSelectionDialog::loadAvailableCameras()
{
    m_cameraList->clear();
    m_selectedCameraID = -1;
    m_okButton->setEnabled(false);
    m_refreshButton->setEnabled(false);
    m_statusLabel->setText(tr("Scanning connected cameras…"));
    UiTheme::setStatusRole(m_statusLabel, QStringLiteral("muted"));
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    m_availableCameras = QMediaDevices::videoInputs();
#else
    m_availableCameras = QCameraInfo::availableCameras();
#endif
    int found = 0;
    QString emptyStatus;
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    for (int i = 0; i < m_availableCameras.size(); ++i) {
        const auto& device = m_availableCameras.at(i);
        const auto identity = QString::fromUtf8(device.id());
        if (identity.isEmpty() || (!m_savedIdentity.isEmpty() &&
            !UsbCameraDiscovery::matchesSaved(m_savedIdentity, i, identity)))
            continue;
        addCameraItem(i, device.description(), tr("macOS camera"), {}, {}, identity,
                      device.isDefault());
        ++found;
    }
    if (m_savedIdentity.startsWith(QStringLiteral("webcam-index:")))
        emptyStatus = tr("This camera was saved by number. Add it again by name in Devices.");
    else if (m_savedIdentity.isEmpty())
        emptyStatus = tr("No cameras detected");
    else
        emptyStatus = tr("Saved camera not found. Reconnect it and refresh.");
    const auto availableStatus = tr("%n camera(s) found", nullptr, found);
#else
    using UsbCameraDiscovery::Endpoint;
    struct Candidate { Endpoint device; int api; };
    QList<Candidate> candidates;
#ifdef Q_OS_WIN
    for (const auto api : {cv::CAP_MSMF, cv::CAP_DSHOW})
        for (const auto& device : UsbCameraDiscovery::enumerate(api))
            candidates.append({device,api});
#else
    for (int i=0;i<10;++i) {
        const auto media=m_availableCameras.value(i);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        candidates.append({{i,media.description(),QString::fromUtf8(media.id())},cv::CAP_ANY});
#else
        candidates.append({{i,media.description(),media.deviceName()},cv::CAP_ANY});
#endif
    }
#endif
    QSet<QString> opened;
    QList<Endpoint> unavailable;
    for (const auto& candidate : candidates) {
        const auto& device=candidate.device;
        const auto key=UsbCameraDiscovery::identityKey(device.nativeId);
        if (!m_savedIdentity.isEmpty() &&
            !UsbCameraDiscovery::matchesSaved(m_savedIdentity,device.index,device.nativeId))
            continue;
        if (!key.isEmpty() && opened.contains(key))
            continue;
        const QString name=device.name.isEmpty() ? tr("USB Camera %1").arg(device.index) : device.name;
        cv::VideoCapture probe;
        QSize mode;
        double fps=0;
        bool ok=false;
        try {
            ok=probe.open(device.index,candidate.api);
            if (ok) {
                mode=QSize(qRound(probe.get(cv::CAP_PROP_FRAME_WIDTH)),
                           qRound(probe.get(cv::CAP_PROP_FRAME_HEIGHT)));
                fps=probe.get(cv::CAP_PROP_FPS);
            }
        } catch (const cv::Exception& error) {
            qWarning() << "USB camera probe failed:" << name << candidate.api << error.what();
        }
        probe.release();
        if (!ok) {
            if (!key.isEmpty()) unavailable.append({device.index,name,device.nativeId});
            continue;
        }
        if (!key.isEmpty()) opened.insert(key);
        QString backend;
        if (candidate.api==cv::CAP_MSMF) backend=QStringLiteral("Media Foundation");
        else if (candidate.api==cv::CAP_DSHOW) backend=QStringLiteral("DirectShow");
        else backend=QStringLiteral("OpenCV");
        QString sizeText;
        if (mode.width()>0 && mode.height()>0) {
            sizeText=tr("opens at %1 × %2").arg(mode.width()).arg(mode.height());
            if (fps>0) sizeText+=tr(" @ %1 fps").arg(fps,0,'f',1);
        }
        addCameraItem(device.index,name,cameraTransport(name,device.nativeId),backend,sizeText,
                      device.nativeId,false,true,candidate.api);
        ++found;
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    for (const auto& device : unavailable) {
        const auto key=UsbCameraDiscovery::identityKey(device.nativeId);
        if (opened.contains(key)) continue;
        opened.insert(key);
        addCameraItem(-1,device.name,cameraTransport(device.name,device.nativeId),
                      {},{},device.nativeId,false,false);
    }

    emptyStatus = m_savedIdentity.isEmpty()
        ? (unavailable.isEmpty() ? tr("No compatible USB/UVC camera was found")
                                 : tr("No camera could be opened. Close other apps using the camera and refresh."))
        : (unavailable.isEmpty() ? tr("This saved camera was not found. Check the USB port and refresh.")
                                 : tr("The saved camera is present but could not be opened. Close other apps using it and refresh."));
    const auto availableStatus = tr("%1 verified camera(s) available").arg(found);
#endif

    if (!found) {
        m_statusLabel->setText(emptyStatus);
        UiTheme::setStatusRole(m_statusLabel,QStringLiteral("error"));
    } else {
        m_cameraList->setCurrentRow(0);
        m_selectedCameraID=m_cameraList->item(0)->data(CameraIdRole).toInt();
        m_statusLabel->setText(availableStatus);
        UiTheme::setStatusRole(m_statusLabel,QStringLiteral("success"));
        m_okButton->setEnabled(true);
    }
    m_refreshButton->setEnabled(true);
}

void CameraSelectionDialog::addCameraItem(int cameraId, const QString& name,
    const QString& transport, const QString& backend, const QString& mode,
    const QString& deviceId, bool isDefault, bool available, int backendApi)
{
    QStringList details{transport};
    if (!available) details << tr("Not available to the capture backend");
    if (!mode.isEmpty()) details << mode;
    if (!backend.isEmpty()) details << backend;
    const QString identity = compactDeviceIdentity(deviceId);
    if (!identity.isEmpty()) details << identity;
    const QString detailText = details.join(QStringLiteral("  ·  "));
    const QString cameraIdText = cameraId >= 0 ? QString::number(cameraId) : tr("Not available");
    QString title = isDefault ? tr("%1  ·  Default").arg(name) : name;
    if (!available) title += tr("  ·  Unavailable");

    auto* item = new QListWidgetItem();
    item->setData(Qt::AccessibleTextRole, title + QLatin1Char('\n') + detailText);
    item->setData(CameraIdRole, cameraId);
    item->setData(CameraNameRole, name);
    item->setData(CameraDetailsRole, detailText);
    item->setData(CameraDeviceIdRole, deviceId);
    item->setData(CameraBackendApiRole,backendApi);
    item->setSizeHint(QSize(0, 62));
    item->setToolTip(tr("%1\nType: %2\nList index: %3\nBackend: %4\nMode: %5\nDevice ID: %6")
        .arg(name).arg(transport).arg(cameraIdText)
        .arg(backend.isEmpty() ? tr("Not reported") : backend)
        .arg(mode.isEmpty() ? tr("Not reported") : mode)
        .arg(deviceId.isEmpty() ? tr("Not reported") : deviceId));
    if (!available)
        item->setFlags(item->flags() & ~Qt::ItemIsEnabled & ~Qt::ItemIsSelectable);
    m_cameraList->addItem(item);

    auto* row = new QWidget(m_cameraList);
    row->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* layout = new QVBoxLayout(row);
    layout->setContentsMargins(10, 7, 10, 7);
    layout->setSpacing(3);
    auto* titleLabel = new QLabel(title, row);
    QFont titleFont = titleLabel->font(); titleFont.setBold(true); titleLabel->setFont(titleFont);
    titleLabel->setTextInteractionFlags(Qt::NoTextInteraction);
    auto* detailLabel = new QLabel(detailText, row);
    QFont detailFont = detailLabel->font(); detailFont.setPointSizeF(std::max(8.0, detailFont.pointSizeF()-1));
    detailLabel->setFont(detailFont);
    detailLabel->setForegroundRole(QPalette::PlaceholderText);
    detailLabel->setTextInteractionFlags(Qt::NoTextInteraction);
    layout->addWidget(titleLabel);
    layout->addWidget(detailLabel);
    m_cameraList->setItemWidget(item, row);
}

#ifdef QT_TESTLIB_LIB
void CameraSelectionDialog::addTestCameraItem(int cameraId, const QString& name,
    const QString& transport, const QString& backend, const QString& mode,
    const QString& deviceId, bool isDefault, bool available)
{
    addCameraItem(cameraId, name, transport, backend, mode, deviceId, isDefault, available);
}
#endif

int CameraSelectionDialog::getSelectedCameraID() const
{
    return m_selectedCameraID;
}

void CameraSelectionDialog::onOkClicked()
{
    if (m_cameraList->currentItem() && m_cameraList->currentItem()->flags().testFlag(Qt::ItemIsEnabled)) {
        m_selectedCameraID = m_cameraList->currentItem()->data(CameraIdRole).toInt();
        accept();
    }
}

void CameraSelectionDialog::onCancelClicked()
{
    m_selectedCameraID = -1;
    reject();
}

void CameraSelectionDialog::onCameraItemClicked(QListWidgetItem* item)
{
    if (item && item->flags().testFlag(Qt::ItemIsEnabled)) {
        m_selectedCameraID = item->data(CameraIdRole).toInt();
        m_okButton->setEnabled(true);
        
        // Update status
        m_statusLabel->setText((m_registering?tr("Ready to add: %1"):tr("Ready to connect: %1"))
            .arg(item->data(CameraNameRole).toString()));
        UiTheme::setStatusRole(m_statusLabel, QStringLiteral("success"));
    }
}

void CameraSelectionDialog::onCameraItemDoubleClicked(QListWidgetItem* item)
{
    onCameraItemClicked(item);
    onOkClicked();
}

void CameraSelectionDialog::setupUI()
{
    m_mainLayout = new QVBoxLayout(this);
    m_mainLayout->setSpacing(0);
    m_mainLayout->setContentsMargins(0, 0, 0, 0);
    
    createTitleBar();
    createContent();
    createButtons();
    
    setLayout(m_mainLayout);
}

void CameraSelectionDialog::createTitleBar()
{
    // Title bar
    QWidget* titleBar = new QWidget();
    titleBar->setMinimumHeight(40);
    titleBar->setObjectName("titleBar");
    
    QHBoxLayout* titleLayout = new QHBoxLayout(titleBar);
    titleLayout->setContentsMargins(12, 8, 12, 8);
    
    m_titleLabel = new QLabel(tr("Select Camera"));
    m_titleLabel->setObjectName("titleLabel");
    QFont titleFont = m_titleLabel->font();
    titleFont.setPointSize(12);
    titleFont.setBold(true);
    m_titleLabel->setFont(titleFont);
    
    titleLayout->addWidget(m_titleLabel);
    titleLayout->addStretch();
    
    m_mainLayout->addWidget(titleBar);
}

void CameraSelectionDialog::createContent()
{
    // Content area
    QWidget* contentWidget = new QWidget();
    contentWidget->setObjectName("contentWidget");
    
    QVBoxLayout* contentLayout = new QVBoxLayout(contentWidget);
    contentLayout->setContentsMargins(12, 10, 12, 8);
    contentLayout->setSpacing(8);
    
    // Camera list
    m_cameraList = new QListWidget();
    m_cameraList->setObjectName("cameraList");
    m_cameraList->setAlternatingRowColors(true);
    m_cameraList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_cameraList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_cameraList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    
    connect(m_cameraList, &QListWidget::itemClicked, 
            this, &CameraSelectionDialog::onCameraItemClicked);
    connect(m_cameraList, &QListWidget::itemDoubleClicked, 
            this, &CameraSelectionDialog::onCameraItemDoubleClicked);
    
    contentLayout->addWidget(m_cameraList);
    
    // Status label
    m_statusLabel = new QLabel(tr("Scanning connected cameras…"));
    m_statusLabel->setObjectName("statusLabel");
    QFont statusFont = m_statusLabel->font();
    statusFont.setPointSize(8);
    m_statusLabel->setFont(statusFont);
    contentLayout->addWidget(m_statusLabel);
    
    m_mainLayout->addWidget(contentWidget);
}

void CameraSelectionDialog::createButtons()
{
    // Button area
    QWidget* buttonWidget = new QWidget();
    buttonWidget->setObjectName("buttonWidget");
    buttonWidget->setMinimumHeight(50);
    
    QHBoxLayout* buttonLayout = new QHBoxLayout(buttonWidget);
    buttonLayout->setContentsMargins(12, 8, 12, 8);
    buttonLayout->setSpacing(8);
    
    m_refreshButton = new QPushButton(tr("Refresh"));
    m_refreshButton->setObjectName("refreshButton");
    m_refreshButton->setMinimumSize(80, 32);
    connect(m_refreshButton, &QPushButton::clicked,
            this, &CameraSelectionDialog::loadAvailableCameras);
    buttonLayout->addWidget(m_refreshButton);

    buttonLayout->addStretch();
    
    // Cancel button
    m_cancelButton = new QPushButton(tr("Cancel"));
    m_cancelButton->setObjectName("cancelButton");
    m_cancelButton->setMinimumSize(80, 32);
    connect(m_cancelButton, &QPushButton::clicked, this, &CameraSelectionDialog::onCancelClicked);
    buttonLayout->addWidget(m_cancelButton);
    
    // OK button
    m_okButton = new QPushButton(tr("Connect"));
    m_okButton->setObjectName("okButton");
    m_okButton->setMinimumSize(80, 32);
    m_okButton->setDefault(true);
    m_okButton->setEnabled(false);
    connect(m_okButton, &QPushButton::clicked, this, &CameraSelectionDialog::onOkClicked);
    buttonLayout->addWidget(m_okButton);
    
    m_mainLayout->addWidget(buttonWidget);
}



void CameraSelectionDialog::applyTheme()
{
    setProperty("deltaDialog", true);
    setStyleSheet(QString());
    UiTheme::polishWidgetTree(this);
    
    // Add shadow effect
    QGraphicsDropShadowEffect* shadowEffect = new QGraphicsDropShadowEffect();
    shadowEffect->setBlurRadius(25);
    shadowEffect->setColor(QColor(0, 0, 0, 120));
    shadowEffect->setOffset(0, 8);
    setGraphicsEffect(shadowEffect);
} 
