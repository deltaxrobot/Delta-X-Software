#include "HomographyImageView.h"

#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

HomographyImageView::HomographyImageView(QWidget* parent) : QGraphicsView(parent)
{
    setScene(new QGraphicsScene(this));
    m_image = scene()->addPixmap({});
    setMinimumHeight(315);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setTransformationAnchor(AnchorUnderMouse);
    setBackgroundBrush(palette().color(QPalette::Base));
    setRenderHint(QPainter::SmoothPixmapTransform);
    setCursor(Qt::CrossCursor);
    setAccessibleName(tr("Calibration image"));
    setToolTip(tr("Click to place a reference. Drag its marker to adjust it. Ctrl+scroll to zoom."));
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, &HomographyImageView::viewGeometryChanged);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &HomographyImageView::viewGeometryChanged);
}

void HomographyImageView::setFrame(const QPixmap& pixmap)
{
    QPixmap nativePixels = pixmap;
    nativePixels.setDevicePixelRatio(1.0);
    m_image->setPixmap(nativePixels);
    setSceneRect(m_image->boundingRect());
    clearReferences();
    fitFrame();
}

bool HomographyImageView::hasFrame() const { return !m_image->pixmap().isNull(); }
QSize HomographyImageView::frameSize() const { return m_image->pixmap().size(); }

void HomographyImageView::fitFrame()
{
    m_fit = true;
    if (hasFrame() && viewport()->width() > 8 && viewport()->height() > 8)
        fitInView(m_image->boundingRect(), Qt::KeepAspectRatio);
    emit viewGeometryChanged();
}

void HomographyImageView::setReference(int index, QPointF pixel)
{
    if (index >= 0 && index < int(m_references.size())) {
        m_references[index] = pixel;
        viewport()->update();
    }
}

std::optional<QPointF> HomographyImageView::reference(int index) const
{
    return index >= 0 && index < int(m_references.size()) ? m_references[index] : std::nullopt;
}

void HomographyImageView::clearReferences()
{
    m_references = {};
    m_verifyPoint.reset();
    m_selected = 0;
    m_dragged = -1;
    viewport()->update();
}

void HomographyImageView::selectReference(int index)
{
    m_selected = qBound(0, index, int(m_references.size()) - 1);
    viewport()->update();
}

void HomographyImageView::setVerificationMode(bool enabled)
{
    m_verification = enabled;
    m_verifyPoint.reset();
    m_dragged = -1;
    viewport()->update();
}

void HomographyImageView::setPickingEnabled(bool enabled)
{
    m_pickingEnabled = enabled;
    if (!enabled)
        m_dragged = -1;
    viewport()->setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
}

void HomographyImageView::drawForeground(QPainter* painter, const QRectF&)
{
    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing);
    if (!hasFrame()) {
        painter->setPen(palette().color(QPalette::Text));
        painter->drawText(viewport()->rect(), Qt::AlignCenter, tr("Capture an image to place references"));
        painter->restore();
        return;
    }
    if (m_outlineVisible) {
        QPolygon outline;
        for (const auto& point : m_references)
            if (point)
                outline << mapFromScene(*point);
        painter->setPen(QPen(QColor("#60dfff"), 1.5, Qt::DashLine));
        painter->setBrush(Qt::NoBrush);
        if (outline.size() == 4)
            painter->drawPolygon(outline);
        else if (outline.size() > 1)
            painter->drawPolyline(outline);
    }
    for (int i = 0; i < int(m_references.size()); ++i) {
        if (!m_references[i])
            continue;
        const QPoint p = mapFromScene(*m_references[i]);
        const QRect badge(p.x() + 9, p.y() - 28, 21, 21);
        const QColor color = i == m_selected && !m_verification ? QColor("#ffca65") : QColor("#60dfff");
        for (const auto& pen : {QPen(Qt::black, 4), QPen(color, 2)}) {
            painter->setPen(pen);
            painter->drawLine(p.x() - 8, p.y(), p.x() + 8, p.y());
            painter->drawLine(p.x(), p.y() - 8, p.x(), p.y() + 8);
        }
        painter->setPen(QPen(Qt::black, 1));
        painter->setBrush(color);
        painter->drawEllipse(badge);
        painter->drawText(badge, Qt::AlignCenter, QString::number(i + 1));
    }
    if (m_verifyPoint) {
        const auto p = mapFromScene(*m_verifyPoint);
        QPolygon diamond;
        diamond << p + QPoint(0,-8) << p + QPoint(8,0) << p + QPoint(0,8) << p + QPoint(-8,0);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(Qt::black, 4));
        painter->drawPolygon(diamond);
        painter->setPen(QPen(QColor("#ff9fde"), 2));
        painter->drawPolygon(diamond);
    }
    painter->restore();
}

void HomographyImageView::resizeEvent(QResizeEvent* event)
{
    QGraphicsView::resizeEvent(event);
    if (m_fit)
        fitFrame();
    else
        emit viewGeometryChanged();
}

std::optional<QPointF> HomographyImageView::pixelAt(QPoint position) const
{
    if (!hasFrame() || !viewport()->rect().contains(position))
        return {};
    const auto pixel = mapToScene(position);
    const QSize size = frameSize();
    if (pixel.x() < 0 || pixel.y() < 0 || pixel.x() >= size.width() || pixel.y() >= size.height())
        return {};
    return QPointF(qMin(pixel.x(), qreal(size.width() - 1)), qMin(pixel.y(), qreal(size.height() - 1)));
}

int HomographyImageView::markerAt(QPoint position) const
{
    int closest = -1;
    int distance = 13 * 13;
    for (int i = 0; i < int(m_references.size()); ++i) {
        if (!m_references[i])
            continue;
        const auto delta = position - mapFromScene(*m_references[i]);
        const int squared = QPoint::dotProduct(delta, delta);
        if (squared < distance) {
            closest = i;
            distance = squared;
        }
    }
    return closest;
}

void HomographyImageView::placeReference(int index, QPointF pixel)
{
    setReference(index, pixel);
    emit referencePicked(index, pixel);
}

void HomographyImageView::mousePressEvent(QMouseEvent* event)
{
    const auto p = pixelAt(event->position().toPoint());
    if (!m_pickingEnabled || event->button() != Qt::LeftButton || !p) {
        QGraphicsView::mousePressEvent(event);
        return;
    }
    if (m_verification) {
        m_verifyPoint = *p;
        viewport()->update();
        emit verificationPicked(*p);
    } else if (const int marker = markerAt(event->position().toPoint()); marker >= 0) {
        m_dragged = marker;
        selectReference(marker);
        emit referenceSelected(marker);
    } else {
        placeReference(m_selected, *p);
    }
    event->accept();
}

void HomographyImageView::mouseMoveEvent(QMouseEvent* event)
{
    if (m_dragged >= 0 && event->buttons().testFlag(Qt::LeftButton)) {
        if (const auto p = pixelAt(event->position().toPoint())) {
            placeReference(m_dragged, *p);
            event->accept();
            return;
        }
    }
    QGraphicsView::mouseMoveEvent(event);
}

void HomographyImageView::mouseReleaseEvent(QMouseEvent* event)
{
    m_dragged = -1;
    QGraphicsView::mouseReleaseEvent(event);
}

void HomographyImageView::wheelEvent(QWheelEvent* event)
{
    if (!hasFrame() || !event->modifiers().testFlag(Qt::ControlModifier)) {
        event->ignore(); // The parent Calibration panel owns normal scrolling.
        return;
    }
    const qreal current = transform().m11();
    if (current <= 0 || event->angleDelta().y() == 0)
        return;
    const qreal next = qBound(qMin(current, 0.05), current * (event->angleDelta().y() > 0 ? 1.25 : 0.8), 6.0);
    // Anchor explicitly: Qt's default relies on a prior mouse-move event.
    const QPoint pointer = event->position().toPoint();
    const auto before = mapToScene(pointer);
    setTransformationAnchor(NoAnchor);
    scale(next / current, next / current);
    const QPointF center = mapToScene(viewport()->rect().center());
    centerOn(center + before - mapToScene(pointer));
    m_fit = false;
    emit viewGeometryChanged();
    event->accept();
}
