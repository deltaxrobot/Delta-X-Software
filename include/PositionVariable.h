#ifndef POSITIONVARIABLE_H
#define POSITIONVARIABLE_H

#include <QString>
#include <QVariant>
#include <QVector3D>

// A named XYZ point that a G-Script program declares at its top, for example
// `#PickPoint = (10.000, 250.000, -320.000)`.
namespace PositionVariable
{
// The name as a G-Script variable: spaces removed, one leading '#'. Empty
// when no name is left.
QString normalizedName(const QString& rawName);

// Reads a stored point: a QVector3D, or text with three numbers separated by
// commas or spaces.
bool toVector(const QVariant& value, QVector3D* point);

QString declaration(const QString& name, const QVector3D& point);

// The program with the declaration of name set to point. An existing
// declaration of that name in the block of declarations at the top is
// replaced, keeping its line number; otherwise the declaration is added at
// the end of that block.
QString withDeclaration(const QString& program, const QString& name, const QVector3D& point);
} // namespace PositionVariable

#endif // POSITIONVARIABLE_H
