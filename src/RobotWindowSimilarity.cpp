#include "RobotWindow.h"

quint64 RobotWindow::nextVisionSnapshotRequest()
{
    static quint64 sequence = 0; // Requests created on the GUI thread.
    return ++sequence;
}
