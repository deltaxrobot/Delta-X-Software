#pragma once

#include "ColorMask.h"
#include "ObjectInfo.h"
#include <QPolygonF>
#include <QVariant>
#include <QVector>

namespace DetectorTools {
inline constexpr int MaxTools = 16;
inline constexpr int MaxObjects = 500;
inline constexpr auto Mode = "Multi-Tool";

struct Tool {
    enum Method { Blob, Circle };
    int id = 1;
    QString label;
    bool enabled = true;
    Method method = Blob;
    QList<int> mask;
    ColorMask::ObjectSize size;
    bool inverted = false;
    int minRadius = 10, maxRadius = 50, edge = 100, votes = 25;
};

struct Result {
    QVector<ObjectInfo> objects;
    QList<QPolygonF> outlines;
    QString error;
};

QVector<Tool> load(const QVariant& settings);
QVariantList save(const QVector<Tool>& tools);
bool sample(Tool& tool, const cv::Mat& image, const QRect& box);
Result run(const cv::Mat& image, const QVector<Tool>& tools, const QPolygonF& region = {});
}
