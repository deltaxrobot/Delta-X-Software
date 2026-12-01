#include "FilterWork.h"

#include "ColorMask.h"
#include <exception>

FilterWork::FilterWork(QObject* parent)
    : QObject(parent)
{
}

void FilterWork::DoFilter(cv::Mat mat, QList<int> parameters, bool isInvert,
                          int blurSize)
{
    try {
        const auto mask = ColorMask::apply(mat, parameters, isInvert, blurSize);
        if (!mask.empty())
            emit FinishedFilter(mask);
    } catch (const std::exception& exception) {
        emit FilterFailed(QString::fromUtf8(exception.what()));
    }
}

void FilterWork::Preview(quint64 ticket, cv::Mat image, QList<int> parameters, bool invert, int blur,
                         ColorMask::ObjectSize size)
{
    try {
        emit PreviewReady(ticket, ColorMask::apply(image, parameters, invert, blur, size));
    } catch (const std::exception& error) {
        qWarning("Color mask preview: %s", error.what());
        emit PreviewReady(ticket, {});
    }
}

void FilterWork::Sample(quint64 ticket, cv::Mat image, QRect box, int blur)
{
    try {
        const auto values = ColorMask::sample(image, box);
        const auto measured = values.isEmpty() ? QSizeF{} :
            ColorMask::measureObject(ColorMask::apply(image, values, false, blur), box);
        emit SampleReady(ticket, values, measured);
    } catch (const std::exception& error) {
        qWarning("Color mask sample: %s", error.what());
        emit SampleReady(ticket, {}, {});
    }
}
