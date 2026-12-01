#pragma once
#include <QWidget>
#include <QComboBox>
#include <QMediaDevices>
#include <QCameraDevice>
#include <QPushButton>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QCoreApplication>
#include <functional>
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
#include <QPermissions>
#endif

// Enumeration never opens a camera. Persist Qt's opaque device ID, not list order.
class UsbCameraPicker final : public QWidget {
public:
    struct Device { QString id, name; int index; };
    explicit UsbCameraPicker(QWidget* parent = nullptr) : QWidget(parent), combo(new QComboBox(this)) {
        auto* layout = new QHBoxLayout(this); layout->setContentsMargins(0,0,0,0);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(16);
        combo->setToolTip("Choose a webcam by name. Device identity is saved even if camera order changes. Legacy indices are kept for older setups.");
        layout->addWidget(combo,1);
        auto* refresh = new QPushButton("↻",this); refresh->setToolTip("Refresh connected webcams"); layout->addWidget(refresh);
        QObject::connect(refresh,&QPushButton::clicked,this,[this]{requestAccess(this,[this]{refreshDevices();});});
        auto* media = new QMediaDevices(this);
        QObject::connect(media,&QMediaDevices::videoInputsChanged,this,[this]{refreshDevices();});
        setDevices(detected());
    }
    static QList<Device> detected() {
        QList<Device> result; int index=0;
        for(const auto& camera:QMediaDevices::videoInputs())
            result.append({QString::fromLatin1(camera.id().toBase64()),camera.description(),index++});
        return result;
    }
    static void requestAccess(QObject* context, std::function<void()> ready) {
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
        auto* app=QCoreApplication::instance();
        if(app && app->checkPermission(QCameraPermission{})==Qt::PermissionStatus::Undetermined) {
            app->requestPermission(QCameraPermission{},context,[ready](const QPermission&){ready();});
            return;
        }
#endif
        ready();
    }
    void refreshDevices() { setDevices(detected()); }
    void setDevices(const QList<Device>& devices) {
        const bool selected=combo->count()>0; const auto id=deviceId(); const int saved=index(); const QSignalBlocker blocker(combo);
        combo->clear(); m_devices=devices;
        for(const auto& d:devices) {combo->addItem(d.name + " · " + QString::number(d.index+1),d.id);combo->setItemData(combo->count()-1,d.index,Qt::UserRole+1);}
        if(selected) setSelection(id,saved);
        else if(!devices.isEmpty())setSelection(devices.first().id,devices.first().index);
        else setSelection({},saved);
    }
    void setSelection(const QString& id,int index) {
        int at=combo->findData(id);
        if(at<0) {combo->addItem(id.isEmpty()?QString("Index %1 (legacy)").arg(index):"Webcam unplugged",id);at=combo->count()-1;combo->setItemData(at,index,Qt::UserRole+1);}
        combo->setCurrentIndex(at);
    }
    void selectFirst() { if(!m_devices.isEmpty()) combo->setCurrentIndex(0); }
    QString deviceId() const {return combo->currentData().toString();}
    int index() const {return combo->currentData(Qt::UserRole+1).toInt();}
    bool available() const {for(const auto& d:m_devices)if(d.id==deviceId())return true;return false;}
    QComboBox* combo;
private:
    QList<Device> m_devices;
};
