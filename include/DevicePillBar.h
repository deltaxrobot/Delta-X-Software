#pragma once

#include <QTabBar>
#include <QVector>

struct DevicePill {
    enum State { Offline, Online, Connecting, Virtual };
    QString id;
    QString label;
    QString name;
    QString status;
    State state;
};

// Single-line device switcher. Tab data always contains the stable project device ID.
class DevicePillBar final : public QTabBar {
public:
    explicit DevicePillBar(QWidget* parent = nullptr);
    void sync(const QVector<DevicePill>& devices, const QString& activeId, bool showIds);
    int indexOfDevice(const QString& id) const;

protected:
    bool event(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
};
