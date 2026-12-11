#pragma once

#include <QString>
#include <QSet>
#include <atomic>

namespace YoloTrainingKit {
struct Result {
    QString directory;
    QString error;
    int reviewed = 0;
    int unreviewed = 0;
};

QString readExclusions(const QString& dataset, QSet<QString>& names);
QString writeExclusions(const QString& dataset, const QSet<QString>& names);

QString readTrash(const QString& dataset, QSet<QString>& names);
QString writeTrash(const QString& dataset, const QSet<QString>& names);

Result exportTo(const QString& dataset, const QString& destination, const std::atomic_bool& cancel);
}
