#pragma once

#include <QDir>
#include <QImage>
#include <QSet>
#include <deque>

// One instance processes batches sequentially on a worker thread.
class DatasetImageFilter
{
public:
    explicit DatasetImageFilter(const QDir& directory);
    QStringList analyze(const QStringList& names, const QSet<QString>& kept);

private:
    struct Sample {
        QSize original;
        QImage rgb;
    };
    static Sample read(const QString& path);
    static bool similar(const Sample& a, const Sample& b, bool emptyReference);
    QDir dataset;
    bool loadedReference = false;
    std::deque<Sample> recent, backgrounds;
};
