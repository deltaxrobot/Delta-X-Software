#pragma once
#include <QObject>
#include <QAbstractNativeEventFilter>
#include <QPoint>
#include <memory>

class QWidget;

// Foreground-only relative input; releases all native cursor state on stop.
class RelativeMouseCapture : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    explicit RelativeMouseCapture(QObject* parent = nullptr);
    ~RelativeMouseCapture() override;
    virtual bool available() const;
    virtual bool start(QWidget* pad);
    virtual void stop();
    bool active() const { return m_active; }
    void setHoldRequired(bool required) { m_holdRequired = required; }
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr* result) override;
signals:
    void moved(QPoint counts);
    void released();
    void failed(QString reason);
protected:
    bool m_active = false;
    bool m_holdRequired = true;
private:
    struct NativeState;
    std::unique_ptr<NativeState> m_native;
};
