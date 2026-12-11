#ifndef OBJECTINFOMODEL_H
#define OBJECTINFOMODEL_H

#include <QAbstractTableModel>
#include <QSet>
#include <QVector3D>
#include <QVector>
#include <ObjectInfo.h>
#include <algorithm>

class ObjectInfoModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column { Uid = 0, X = 2, Y = 3, LegacyColumnCount = 13, State = LegacyColumnCount };
    enum { ExportHeaderRole = Qt::UserRole };

    ObjectInfoModel(QObject *parent = nullptr)
        : QAbstractTableModel(parent) {}

    void setObjectInfoList(const QVector<ObjectInfo> &objectInfos) {
        auto& current = this->objectInfos;
        if (objectInfos.size() != current.size()
            || !std::equal(objectInfos.cbegin(), objectInfos.cend(), current.cbegin(),
                          [](const ObjectInfo& left, const ObjectInfo& right) {
                return left.uid == right.uid;
            })) {
            reconcileRows(objectInfos);
        }
        current = objectInfos;
        if (!current.isEmpty())
            emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                             {Qt::DisplayRole, Qt::ToolTipRole});
    }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override {
        return parent.isValid() ? 0 : objectInfos.size();
    }

    int columnCount(const QModelIndex &parent = QModelIndex()) const override {
        return parent.isValid() ? 0 : State + 1;
    }

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override {
        if (!index.isValid() || index.row() >= objectInfos.size())
            return QVariant();

        const ObjectInfo &info = objectInfos.at(index.row());
        const auto column = index.column();
        if (role == Qt::TextAlignmentRole) {
            return int((column == X || column == Y ? Qt::AlignRight : Qt::AlignHCenter) |
                       Qt::AlignVCenter);
        }
        if (role == Qt::ToolTipRole) {
            const QString type = info.label.isEmpty() ? tr("Type %1").arg(info.type) : info.label;
            return tr("%1 · %2\nX %3   Y %4   Z %5 mm\nAngle %6°")
                .arg(type, stateText(info))
                .arg(info.center.x(), 0, 'f', 2).arg(info.center.y(), 0, 'f', 2)
                .arg(info.center.z(), 0, 'f', 2).arg(info.angle, 0, 'f', 1);
        }
        if (role != Qt::DisplayRole)
            return {};

        switch (index.column()) {
            case 0: return info.uid;
            case 1: return info.type;
            case 2: return info.center.x();
            case 3: return info.center.y();
            case 4: return info.center.z();
            case 5: return info.width;
            case 6: return info.height;
            case 7: return info.angle;
            case 8: return info.isPicked;
            case 9: return QString("%1, %2").arg(info.offset.x()).arg(info.offset.y());
            case 10: return info.confidence;
            case 11: return info.label;
            case 12: return info.externalId;
            case State: return stateText(info);
            default: return QVariant();
        }
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override {
        if ((role != Qt::DisplayRole && role != ExportHeaderRole) || orientation != Qt::Horizontal)
            return QVariant();

        switch (section) {
            case 0: return QStringLiteral("ID");
            case 1: return QStringLiteral("TYPE");
            case X: return role == ExportHeaderRole ? QStringLiteral("X") : tr("X (mm)");
            case Y: return role == ExportHeaderRole ? QStringLiteral("Y") : tr("Y (mm)");
            case 4: return QStringLiteral("Z");
            case 5: return QStringLiteral("Width");
            case 6: return QStringLiteral("Height");
            case 7: return QStringLiteral("Angle");
            case 8: return QStringLiteral("Is Picked");
            case 9: return QStringLiteral("Offset");
            case 10: return QStringLiteral("Confidence");
            case 11: return QStringLiteral("Label");
            case 12: return QStringLiteral("External ID");
            case State: return tr("State");
            default: return QVariant();
        }
    }

private:
    static QString stateText(const ObjectInfo& info)
    {
        if (info.isPicked)
            return tr("Picked");
        if (!info.claimOwner.isEmpty())
            return tr("Claimed");
        if (info.missedFrames > 0)
            return tr("Lost");
        return info.confirmed ? tr("Ready") : tr("New");
    }

    void reconcileRows(const QVector<ObjectInfo>& next)
    {
        QSet<int> retained;
        retained.reserve(next.size());
        for (const auto& object : next)
            retained.insert(object.uid);

        for (int row = objectInfos.size() - 1; row >= 0; --row) {
            if (retained.contains(objectInfos[row].uid))
                continue;
            beginRemoveRows({}, row, row);
            objectInfos.removeAt(row);
            endRemoveRows();
        }

        for (int row = 0; row < next.size(); ++row) {
            const auto& wanted = next[row];
            if (row < objectInfos.size() && objectInfos[row].uid == wanted.uid)
                continue;
            // Keep persistent indexes attached to UIDs while objects enter and leave the list.
            const auto first = objectInfos.cbegin() + qMin(row, int(objectInfos.size()));
            const auto found = std::find_if(first, objectInfos.cend(), [&](const ObjectInfo& existing) {
                return existing.uid == wanted.uid;
            });
            if (found == objectInfos.cend()) {
                beginInsertRows({}, row, row);
                objectInfos.insert(row, wanted);
                endInsertRows();
            } else {
                const int previous = int(found - objectInfos.cbegin());
                beginMoveRows({}, previous, previous, {}, row);
                objectInfos.move(previous, row);
                endMoveRows();
            }
        }
    }

    QVector<ObjectInfo> objectInfos;
};


#endif // OBJECTINFOMODEL_H
