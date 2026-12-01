#include "DeviceInventoryRow.h"

#include <QApplication>
#include <QPainter>

namespace {
QFont titleFont(QFont font)
{
    if (font.pointSizeF() > 0) font.setPointSizeF(font.pointSizeF() + 2);
    else font.setPixelSize(font.pixelSize() + 3);
    font.setWeight(QFont::DemiBold);
    return font;
}

// Simple equipment silhouettes, drawn at logical size in the current palette.
void drawDevice(QPainter& p, const QRect& box, const QString& id)
{
    p.save();
    p.translate(box.center().x() - 14, box.center().y() - 14);
    p.setPen(QPen(p.pen().color(), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    if (id.startsWith("robot")) {
        p.drawRoundedRect(QRectF(2, 2, 24, 4), 1, 1);
        p.drawPolyline(QPolygonF{{4, 7}, {7, 16}, {12, 20}, {16, 20}, {21, 16}, {24, 7}});
        p.drawLine(14, 7, 14, 18); p.drawLine(14, 21, 14, 25);
    } else if (id.startsWith("encoder")) {
        p.drawEllipse(QRectF(3, 3, 22, 22)); p.drawEllipse(QRectF(10, 10, 8, 8));
        for (int i = 0; i < 8; ++i) {
            p.save(); p.translate(14, 14); p.rotate(45 * i); p.drawLine(0, -10, 0, -8); p.restore();
        }
    } else if (id.startsWith("conveyor")) {
        p.drawRoundedRect(QRectF(1, 12, 26, 9), 4, 4);
        p.drawRect(QRectF(10, 5, 8, 6)); p.drawLine(6, 21, 6, 25); p.drawLine(22, 21, 22, 25);
    } else if (id.startsWith("camera")) {
        p.drawRoundedRect(QRectF(2, 7, 24, 15), 3, 3);
        p.drawEllipse(QRectF(10, 10, 9, 9));
        p.drawLine(6, 7, 8, 4); p.drawLine(8, 4, 15, 4); p.drawLine(15, 4, 17, 7);
    } else if (id.startsWith("slider")) {
        p.drawLine(2, 10, 26, 10); p.drawLine(2, 20, 26, 20); p.drawRect(9, 7, 10, 16);
    } else {
        p.drawRoundedRect(QRectF(5, 7, 18, 15), 2, 2);
        for (int x : {9, 14, 19}) { p.drawLine(x, 3, x, 7); p.drawLine(x, 22, x, 26); }
    }
    p.restore();
}
}

QSize DeviceInventoryRow::sizeHint(const QStyleOptionViewItem& o, const QModelIndex&) const
{
    return {180, QFontMetrics(titleFont(o.font)).height() + o.fontMetrics.height() + 45};
}

QRect DeviceInventoryRow::menuRect(const QRect& row)
{
    const QRect card = row.adjusted(2, 3, -3, -4);
    return {card.right() - 41, card.center().y() - 15, 32, 30};
}

void DeviceInventoryRow::paint(QPainter* painter, const QStyleOptionViewItem& o,
                               const QModelIndex& index) const
{
    auto& p = *painter;
    const auto& pal = o.palette;
    const QRect card = o.rect.adjusted(2, 3, -3, -4);
    if (card.isEmpty()) return;
    p.save();
    p.setClipRect(card);
    p.setRenderHint(QPainter::Antialiasing);
    const bool hot = o.state.testFlag(QStyle::State_MouseOver);
    const bool focused = o.state.testFlag(QStyle::State_HasFocus);
    const bool online = index.data(Reachable).toBool();
    p.setPen(QPen(pal.color(focused || hot ? QPalette::Highlight : QPalette::Mid), focused ? 2 : 1));
    p.setBrush(pal.color(hot ? QPalette::Button : QPalette::Window));
    p.drawRoundedRect(card.adjusted(1, 1, -1, -1), 7, 7);

    int left = card.left() + 14;
    if (card.width() >= 295) {
        const QRect icon(left, card.center().y() - 21, 42, 42);
        p.setPen(Qt::NoPen); p.setBrush(pal.color(QPalette::AlternateBase));
        p.drawRoundedRect(icon, 7, 7);
        p.setPen(pal.color(QPalette::WindowText));
        drawDevice(p, icon, index.data(Qt::UserRole).toString());
        left = icon.right() + 14;
    }
    const QRect menu = menuRect(o.rect);
    const int available = qMax(0, menu.left() - left - 6);
    const QFont title = titleFont(o.font);
    const QFontMetrics tf(title), fm(o.font);
    const int actionHeight = fm.height() + 8;
    const int top = card.center().y() - (tf.height() + 5 + actionHeight) / 2;
    p.setPen(pal.color(QPalette::Text)); p.setFont(title);
    p.drawText(QRect(left, top, available, tf.height()), Qt::AlignLeft | Qt::AlignVCenter,
               tf.elidedText(index.data().toString(), Qt::ElideRight, available));
    p.setFont(o.font);
    const QString action = index.data(Action).toString(), status = index.data(Status).toString();
    const int width = qMin(available, fm.horizontalAdvance(action) + 24);
    // A little slack avoids truncating the last glyph at fractional Windows DPI.
    // Reserve the same baseline for the two common connection states.
    const int preferred = qMax(fm.horizontalAdvance(status),
                               fm.horizontalAdvance(QCoreApplication::translate("RobotWindow", "Connected"))) + 8;
    const int statusWidth = qMin(preferred, qMax(0, available - width - 24));
    const int y = top + tf.height() + 5, cy = y + actionHeight / 2;
    QColor stateColor = online ? qApp->property("statusSuccessColor").value<QColor>()
                               : pal.color(QPalette::WindowText);
    if (!stateColor.isValid()) stateColor = pal.color(QPalette::Text);
    p.setPen(QPen(stateColor, 1.5)); p.setBrush(online ? QBrush(stateColor) : Qt::NoBrush);
    p.drawEllipse(QPointF(left + 4, cy), 3.5, 3.5);
    p.drawText(QRect(left + 13, y, statusWidth, actionHeight), Qt::AlignLeft | Qt::AlignVCenter,
               fm.elidedText(status, Qt::ElideRight, statusWidth));
    const QRect button(left + 24 + statusWidth, y, width, actionHeight);
    p.setPen(pal.color(online ? QPalette::Highlight : QPalette::Mid));
    p.setBrush(pal.color(online ? QPalette::Highlight : QPalette::AlternateBase));
    p.drawRoundedRect(button, 4, 4);
    p.setPen(pal.color(online ? QPalette::HighlightedText : QPalette::ButtonText));
    p.drawText(button, Qt::AlignCenter, action);
    p.setPen(QPen(pal.color(QPalette::Mid)));
    p.setBrush(pal.color(hot ? QPalette::Window : QPalette::Button));
    p.drawRoundedRect(menu, 5, 5);
    p.setPen(Qt::NoPen);
    p.setBrush(pal.color(QPalette::ButtonText));
    for (int offset : {-6, 0, 6})
        p.drawEllipse(QPointF(menu.center().x() + offset, menu.center().y()), 1.5, 1.5);
    p.restore();
}
