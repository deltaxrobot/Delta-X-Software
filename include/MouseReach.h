#pragma once

#include <QString>
#include <QVector3D>

// Where mouse control may send the tool: a cylinder in robot coordinates
// (the frame of the "Position" reply, before the user origin offset).
struct MouseReach {
    double radius = 0;
    double zMin = 0;
    double zMax = 0;

    bool valid() const { return radius > 0 && zMax > zMin; }
    // Known models only; Delta X 1 and Delta X S have no published reach,
    // so the operator must enter one.
    static MouseReach forModel(const QString& model);
};

// Targets are in G-code coordinates (the "PositionOffset" reply).
// offset = Position - PositionOffset. floorZ is the operator's lowest Z,
// also in G-code coordinates. Returns false when no Z satisfies both the
// reach and the floor; otherwise writes the nearest allowed target.
bool clampMouseTarget(const MouseReach& reach, QVector3D offset, double floorZ,
                      QVector3D desired, QVector3D* allowed, bool* clamped = nullptr);
