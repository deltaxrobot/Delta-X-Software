#include "CellController.h"

CellController::CellController(QObject* parent)
    : QObject(parent), m_supervisor(new CellSupervisor(this)),
      m_broker(new DeviceCommandBroker(this))
{
    connect(m_supervisor, &CellSupervisor::StateChanged, m_broker,
            [this](CellSupervisor::State, const QString& state, const QString&) {
                m_broker->SetCellState(state);
            });
    connect(m_supervisor, &CellSupervisor::ControlledStopRequested, this,
            &CellController::stopPrograms);
    connect(m_broker, &DeviceCommandBroker::CommandTimedOut, this,
            [this](quint64, const QString& who, const QString& device, const QString& command) {
                // Queue the transition: timeout expiry is iterating broker queues.
                const QString reason = QString("Command broker timeout [%1 → %2]: %3")
                                           .arg(who, device, command);
                QMetaObject::invokeMethod(m_supervisor,
                    [this, reason] { m_supervisor->ReportFault(reason); }, Qt::QueuedConnection);
            });
}
QString CellController::owner(int index) { return QString("gscript/thread%1").arg(index); }
void CellController::registerProgram(int index, QObject* worker)
{
    Q_ASSERT(!m_programs.contains(index));
    if (!worker || m_programs.contains(index)) return;
    m_programs.insert(index, worker);
    connect(worker, &QObject::destroyed, this, [this, index] {
        programFinished(index);
        m_programs.remove(index);
    });
}
bool CellController::reserveStart(int index, QString* error)
{
    if (!m_programs.value(index) || m_pending.contains(index) ||
        m_supervisor->activeOwners().contains(owner(index))) {
        if (error) *error = "The selected program is unavailable or already running.";
        return false;
    }
    if (!m_supervisor->automationAllowed()) {
        if (error) *error = "Cannot run while cell is " + m_supervisor->stateName();
        return false;
    }
    m_pending.insert(index, m_admissionRevision);
    return true;
}
bool CellController::canCommitStart(int index, QString* error) const
{
    if (!m_pending.contains(index) || m_pending.value(index) != m_admissionRevision ||
        !m_programs.value(index) ||
        !m_supervisor->automationAllowed()) {
        if (error) *error = "The cell stopped or the program changed while preparing to run.";
        return false;
    }
    return true;
}
void CellController::releaseStart(int index) { m_pending.remove(index); }
void CellController::programFinished(int index)
{
    releaseStart(index);
    m_broker->CancelOwner(owner(index), "G-Script finished");
    m_supervisor->EndAutomation(owner(index));
}
void CellController::programState(int index, bool active, bool validating, bool faulted,
                                  const QString& reason)
{
    if (faulted) {
        m_supervisor->ReportFault(reason.isEmpty() ? "G-Script faulted" : reason);
        programFinished(index);
    } else if (active) {
        const bool stale = m_pending.contains(index) && m_pending.value(index) != m_admissionRevision;
        if (stale || !m_supervisor->BeginAutomation(owner(index))) {
            if (auto worker = m_programs.value(index))
                QMetaObject::invokeMethod(worker, "Stop", Qt::QueuedConnection);
        }
    } else if (!validating) {
        m_supervisor->EndAutomation(owner(index));
    }
}
void CellController::stopPrograms(const QString& reason)
{
    ++m_admissionRevision;
    m_broker->RequestControlledStop(reason);
    // Retain reservations until Finished: an already queued ExecuteGcode must
    // not become available to a second start before its Stop is processed.
    for (auto worker : m_programs)
        if (worker) QMetaObject::invokeMethod(worker, "Stop", Qt::QueuedConnection);
}
