#ifndef FILTERWORK_H
#define FILTERWORK_H

#include "ColorMask.h"

#include <QList>
#include <QObject>
#include <QRect>
#include <QString>

#include <opencv2/core.hpp>

class FilterWork : public QObject
{
    Q_OBJECT

public:
    enum Algorithm
    {
        THRESHOLD = 0,
        HSV
    };

    explicit FilterWork(QObject* parent = nullptr);

public slots:
    void DoFilter(cv::Mat mat, QList<int> parameters, bool isInvert, int blurSize);
    void Preview(quint64 ticket, cv::Mat image, QList<int> parameters, bool invert, int blur,
                 ColorMask::ObjectSize size);
    void Sample(quint64 ticket, cv::Mat image, QRect box, int blur);

signals:
    void FinishedFilter(cv::Mat result);
    void FilterFailed(const QString& message);
    void PreviewReady(quint64 ticket, cv::Mat image);
    void SampleReady(quint64 ticket, QList<int> parameters, QSizeF measured);
};

#endif // FILTERWORK_H
