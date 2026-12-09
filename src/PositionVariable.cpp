#include "PositionVariable.h"

#include <QRegularExpression>
#include <QStringList>

namespace PositionVariable
{

QString normalizedName(const QString& rawName)
{
    QString name = rawName;
    name.remove(QRegularExpression(QStringLiteral("\\s+")));
    while (name.startsWith(QLatin1Char('#')))
        name.remove(0, 1);
    return name.isEmpty() ? QString() : QLatin1Char('#') + name;
}

bool toVector(const QVariant& value, QVector3D* point)
{
    if (!value.isValid())
        return false;
    if (value.canConvert<QVector3D>())
    {
        *point = value.value<QVector3D>();
        return true;
    }
    if (!value.canConvert<QString>())
        return false;
    const QString text = value.toString().trimmed();
    const QStringList parts =
        text.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
    if (parts.size() < 3)
        return false;
    bool okX = false, okY = false, okZ = false;
    const double x = parts[0].toDouble(&okX);
    const double y = parts[1].toDouble(&okY);
    const double z = parts[2].toDouble(&okZ);
    if (!okX || !okY || !okZ)
        return false;
    *point = QVector3D(x, y, z);
    return true;
}

QString declaration(const QString& name, const QVector3D& point)
{
    return QStringLiteral("%1 = (%2, %3, %4)")
        .arg(name)
        .arg(point.x(), 0, 'f', 3)
        .arg(point.y(), 0, 'f', 3)
        .arg(point.z(), 0, 'f', 3);
}

QString withDeclaration(const QString& program, const QString& name, const QVector3D& point)
{
    static const QRegularExpression lineNumber(QStringLiteral("^N\\d+\\s*"),
                                               QRegularExpression::CaseInsensitiveOption);
    // The name, then the end of the line, a space or '=': #Pick is not #PickPoint.
    const QRegularExpression declares(QStringLiteral("^%1(?=$|[\\s=])")
                                          .arg(QRegularExpression::escape(name)));
    const QString line = declaration(name, point);
    if (program.isEmpty())
        return line;
    QStringList lines = program.split(QLatin1Char('\n'));
    int insertAt = 0;
    for (int i = 0; i < lines.size(); ++i)
    {
        const QString trimmed = lines[i].trimmed();
        if (trimmed.isEmpty())
        {
            if (insertAt == i)
                insertAt = i + 1; // Leading blank lines stay above.
            continue;
        }
        QString number;
        QString content = trimmed;
        const QRegularExpressionMatch match = lineNumber.match(content);
        if (match.hasMatch())
        {
            number = content.left(match.capturedLength()).trimmed();
            content = content.mid(match.capturedLength()).trimmed();
        }
        if (!content.startsWith(QLatin1Char('#')))
            break; // The first statement ends the block of declarations.
        insertAt = i + 1;
        if (declares.match(content).hasMatch())
        {
            lines[i] = number.isEmpty() ? line : number + QLatin1Char(' ') + line;
            return lines.join(QLatin1Char('\n'));
        }
    }
    lines.insert(insertAt, line);
    return lines.join(QLatin1Char('\n'));
}

} // namespace PositionVariable
