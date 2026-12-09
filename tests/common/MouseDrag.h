#pragma once

#include <QApplication>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QWidget>

// Moves the mouse over a widget while buttons are held, as in a drag.
//
// Before Qt 6.3, QTest::mouseMove on a widget only calls QCursor::setPos.
// On the offscreen platform that delivers no event, so a drag never reaches
// the widget. Qt 6.2 is the oldest supported Qt, so tests send the move event
// themselves. Use QTest::mousePress before and QTest::mouseRelease after.
inline void dragMouseTo(QWidget* widget, QPoint pos, Qt::MouseButtons held = Qt::LeftButton)
{
    QMouseEvent move(QEvent::MouseMove, pos, widget->mapToGlobal(pos), Qt::NoButton, held,
                     Qt::NoModifier, QPointingDevice::primaryPointingDevice());
    QApplication::sendEvent(widget, &move);
}
