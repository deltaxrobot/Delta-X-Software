#pragma once

#include <QList>
#include <QMetaType>
#include <QRect>
#include <QSize>
#include <QSizeF>
#include <opencv2/core.hpp>

namespace ColorMask
{
struct ObjectSize
{
    QSizeF sides; // Short and long sides of the rotated contour bounds, in processed pixels.
    QSize frameSize;
    int tolerance = 25;
    bool isValid() const;
    bool matches(const QSizeF& measured) const;
    double allowance(double side) const;
};

// One threshold or H-min/H-max/S-min/S-max/V-min/V-max. H-min > H-max
// represents a hue range that crosses 179 -> 0 (for example red).
cv::Mat apply(const cv::Mat& source, const QList<int>& parameters, bool inverted, int blurSize,
              const ObjectSize& size = {});

// Estimate one dominant color from the object in the box, using nearby
// pixels outside it as background. Return an empty list for unclear samples.
QList<int> sample(const cv::Mat& source, const QRect& box);

// Measure a single, fully enclosed color component using the detector mask,
// not the user's selection rectangle. Reject ambiguous or clipped objects.
QSizeF measureObject(const cv::Mat& mask, const QRect& box);
}

Q_DECLARE_METATYPE(ColorMask::ObjectSize)
