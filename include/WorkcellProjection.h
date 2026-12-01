#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QVector3D>
#include <QtMath>
#include <opencv2/core.hpp>

// World Z is relative to the belt midpoint. Conveyor X is distance along the belt surface.
struct WorkcellProjection {
    QVector3D beltOrigin, along, across, eye, right, up, forward;
    double focal;
    explicit WorkcellProjection(const QJsonObject& layout) {
        const auto belt = layout["conveyor0"].toObject(), camera = layout["camera0"].toObject();
        const auto by = qDegreesToRadians(belt["angle"].toDouble());
        const auto bp = qDegreesToRadians(belt["pitch"].toDouble());
        const auto cy = qDegreesToRadians(camera["angle"].toDouble());
        const auto ct = qDegreesToRadians(camera["tilt"].toDouble());
        beltOrigin = {float(belt["x"].toDouble()),float(belt["y"].toDouble()),0};
        across = {-float(sin(by)),float(cos(by)),0};
        along = {float(cos(by)*cos(bp)),float(sin(by)*cos(bp)),float(sin(bp))};
        const auto h = camera["height"].toDouble(180.);
        eye = {float(camera["x"].toDouble()),float(camera["y"].toDouble()),float(h)};
        focal = 640.*h/camera["fieldWidth"].toDouble(240.);
        right = {float(cos(cy)*cos(ct)),float(sin(cy)*cos(ct)),float(sin(ct))};
        up = {-float(sin(cy)),float(cos(cy)),0};
        forward = QVector3D::crossProduct(up,right);
    }
    QVector3D surface(double x, double y) const { return beltOrigin + along*x + across*y; }
    double height(double x,double y) const {
        const auto normal = QVector3D::crossProduct(along,across);
        return -(normal.x()*(x-beltOrigin.x())+normal.y()*(y-beltOrigin.y()))/normal.z();
    }
    QPointF pixel(QVector3D world) const {
        const auto ray=world-eye;
        const auto depth=QVector3D::dotProduct(forward,ray);
        if (depth<=1.) return {-10000,-10000};
        return {320+focal*QVector3D::dotProduct(right,ray)/depth,
                240-focal*QVector3D::dotProduct(up,ray)/depth};
    }
    cv::Matx33d imageToBelt() const {
        cv::Matx33d matrix;
        const QVector3D columns[]{along,across,beltOrigin-eye};
        for (int i=0;i<3;++i) {
            const auto depth=QVector3D::dotProduct(forward,columns[i]);
            matrix(0,i)=320*depth+focal*QVector3D::dotProduct(right,columns[i]);
            matrix(1,i)=240*depth-focal*QVector3D::dotProduct(up,columns[i]);
            matrix(2,i)=depth;
        }
        auto inverse=matrix.inv();
        return inverse*(1./inverse(2,2));
    }
};
