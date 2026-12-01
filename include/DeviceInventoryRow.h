#pragma once

#include <QStyledItemDelegate>

// The action and its label belong to one accessible, keyboard-activatable row.
class DeviceInventoryRow final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    enum Role { Status = Qt::UserRole + 1, Reachable, Action };
    static QRect menuRect(const QRect& row);
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override;
    void paint(QPainter*, const QStyleOptionViewItem&, const QModelIndex&) const override;
};
