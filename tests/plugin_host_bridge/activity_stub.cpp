#include "ActivityLog.h"
#include "UnityTool.h"

#include <QList>

// Activity entries recorded by the code under test.
QList<ActivityEntry> recordedActivity;

void recordActivity(const ActivityEntry& entry, bool)
{
    recordedActivity.append(entry);
}

namespace UnityTool
{
void UpdateVarToModel(QStandardItem*, QString, QVariant)
{
}
} // namespace UnityTool
