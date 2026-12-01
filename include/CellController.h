#pragma once
#include "CellSupervisor.h"
#include "DeviceCommandBroker.h"
#include <QPointer>
#include <QSet>

// Cell policy independent of widgets, script syntax, storage and device drivers.
// All methods are called on the controller's owning thread. Worker operations
// are queued; a pending start is reserved before the desktop opens a dialog.
class CellController final : public QObject
{
    Q_OBJECT
public:
    explicit CellController(QObject* parent = nullptr);
    CellSupervisor* supervisor() const { return m_supervisor; }
    DeviceCommandBroker* broker() const { return m_broker; }
    void registerProgram(int index, QObject* worker);
    bool reserveStart(int index, QString* error = nullptr);
    bool canCommitStart(int index, QString* error = nullptr) const;
    void releaseStart(int index);
    bool startPending(int index) const { return m_pending.contains(index); }
    bool hasPendingStarts() const { return !m_pending.isEmpty(); }
    void programState(int index, bool active, bool validating, bool faulted,
                      const QString& reason);
    void programFinished(int index);
private:
    static QString owner(int index);
    void stopPrograms(const QString& reason);
    CellSupervisor* m_supervisor;
    DeviceCommandBroker* m_broker;
    QHash<int, QPointer<QObject>> m_programs;
    QHash<int, quint64> m_pending;
    quint64 m_admissionRevision = 0;
};
