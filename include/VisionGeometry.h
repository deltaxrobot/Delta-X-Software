#pragma once
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>
#include <opencv2/core.hpp>
namespace VisionGeometry
{
cv::Mat transform(const cv::Mat& input, const QJsonObject& settings, QStringList* errors = nullptr);
QJsonObject calibrate(const QList<cv::Mat>& images, QSize board, double squareMm, QString* error);
QJsonObject mapping(const QVector<QPointF>& pixels, const QVector<QPointF>& world, QSize size,
                    const QString& target, QString* error);
bool mapPoint(const QJsonObject& profile, QSize imageSize, QPointF point, QPointF* mapped);
bool mappingMatchesImage(const QJsonObject& profile, QSize imageSize);
QJsonObject invalidate(const QJsonObject& oldSettings, QJsonObject next, bool sourceChanged);
} // namespace VisionGeometry
