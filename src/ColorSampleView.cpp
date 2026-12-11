#include "ColorSampleView.h"

#include "CropOverlay.h"
#include <QMouseEvent>
#include <QtMath>
#include <utility>

ColorSampleView::ColorSampleView(bool source, QWidget* parent)
    : QWidget(parent), m_source(source)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(170, 150);
    setAccessibleName(source ? tr("Source image. Drag around one object to sample its color and size.")
                             : tr("Binary mask. White pixels match the current filter."));
}

void ColorSampleView::setFrame(QPixmap frame)
{
    frame.setDevicePixelRatio(1.);
    m_frame = std::move(frame);
    clearBox();
    if (m_source)
        setCursor(m_sampling && !m_frame.isNull() ? Qt::CrossCursor : Qt::ArrowCursor);
}

void ColorSampleView::setSamplingEnabled(bool enabled)
{
    m_sampling = enabled;
    setCursor(m_source && enabled && !m_frame.isNull() ? Qt::CrossCursor : Qt::ArrowCursor);
    if (!enabled)
        m_dragging = false;
}

void ColorSampleView::clearBox()
{
    m_dragging = false;
    m_box = {};
    update();
}

QRectF ColorSampleView::imageRect() const
{
    if (m_frame.isNull())
        return {};
    const QRectF available = QRectF(rect()).adjusted(1,1,-1,-1);
    const QSizeF size = QSizeF(m_frame.size()).scaled(available.size(), Qt::KeepAspectRatio);
    return {available.center() - QPointF(size.width()*.5,size.height()*.5), size};
}

QPointF ColorSampleView::imagePoint(QPointF point) const
{
    const auto display = imageRect();
    const auto offset = point - display.topLeft();
    return {qBound(0., offset.x() / display.width() * m_frame.width(), double(m_frame.width())),
            qBound(0., offset.y() / display.height() * m_frame.height(), double(m_frame.height()))};
}

void ColorSampleView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Base));
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawRect(rect().adjusted(0,0,-1,-1));
    if (m_frame.isNull()) {
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(rect(), Qt::AlignCenter, m_source ? tr("No image") : tr("No mask"));
        return;
    }
    const auto display = imageRect();
    if (display.isEmpty())
        return;
    const QRectF imagePixels(0,0,m_frame.width(),m_frame.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_source);
    painter.drawPixmap(display, m_frame, imagePixels);
    if (m_source && !m_box.isEmpty()) {
        painter.translate(display.topLeft());
        painter.scale(display.width()/imagePixels.width(), display.height()/imagePixels.height());
        CropOverlay::paint(painter, imagePixels, m_box);
    }
}

void ColorSampleView::mousePressEvent(QMouseEvent* event)
{
    if (m_source && m_sampling && event->button() == Qt::LeftButton && imageRect().contains(event->position())) {
        m_anchor = imagePoint(event->position());
        m_box = QRectF(m_anchor, m_anchor);
        m_dragging = true;
        update();
        event->accept();
    } else {
        QWidget::mousePressEvent(event);
    }
}

void ColorSampleView::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_dragging)
        return;
    m_box = QRectF(m_anchor, imagePoint(event->position())).normalized();
    update();
}

void ColorSampleView::mouseReleaseEvent(QMouseEvent* event)
{
    if (!m_dragging || event->button() != Qt::LeftButton)
        return;
    m_dragging = false;
    m_box = QRectF(m_anchor, imagePoint(event->position())).normalized();
    const int x = qFloor(m_box.left()), y = qFloor(m_box.top());
    const QRect sample(x, y, qCeil(m_box.right())-x, qCeil(m_box.bottom())-y);
    update();
    if (!sample.isEmpty())
        emit boxSelected(sample);
}
