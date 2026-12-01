#include "ConveyorVisualization.h"
#include <QPaintEvent>
#include <QLineF>
#include <QDebug>
#include <QtMath>
#include <QSizePolicy>

namespace {
void drawArrow(QPainter& painter, QPointF start, QPointF direction, double length)
{
    const QPointF tip = start + direction * length;
    const QPointF wing(-direction.y(), direction.x());
    painter.drawLine(start, tip);
    painter.drawLine(tip, tip - direction * 5 + wing * 4);
    painter.drawLine(tip, tip - direction * 5 - wing * 4);
}
}

ConveyorVisualization::ConveyorVisualization(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(140, 136);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAccessibleName(tr("Conveyor map"));
    setToolTip(tr("The dashed line is the tracking area. Green objects are waiting to be picked. "
                  "Red objects have been picked. The arrow shows the calibrated belt direction."));
    
    // Enable mouse tracking for future interactivity
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    
}

ConveyorVisualization::~ConveyorVisualization()
{
}

void ConveyorVisualization::setConveyorBounds(float xMin, float xMax, float yMin, float yMax)
{
    if (m_xMin == xMin && m_xMax == xMax && m_yMin == yMin && m_yMax == yMax)
        return;
    m_xMin = xMin;
    m_xMax = xMax;
    m_yMin = yMin;
    m_yMax = yMax;
    update();
}

void ConveyorVisualization::updateObjects(const QVector<ObjectInfo>& objects)
{
    m_objects = objects;
    update(); // Trigger repaint
}

void ConveyorVisualization::clearObjects()
{
    m_objects.clear();
    update();
}

void ConveyorVisualization::setConveyorDirection(const QVector3D& direction)
{
    const auto unit = direction.normalized();
    if (m_conveyorDirection == unit)
        return;
    m_conveyorDirection = unit;
    update();
}

void ConveyorVisualization::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    
    // Enable high-quality rendering
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    
    // Fill background with dark theme matching UI
    painter.fillRect(rect(), QColor(42, 42, 44));
    
    // Only draw if bounds are properly set
    if (m_xMax > m_xMin && m_yMax > m_yMin) {
        drawConveyorBelt(painter);
        drawGrid(painter);
        drawBoundaries(painter);
        drawObjects(painter);
    }
    
    if (width() >= 440 && height() >= 220) {
        drawLegend(painter);
        drawStatusInfo(painter);
    } else {
        const QRect summary = rect().adjusted(6, 0, -6, -3);
        painter.setPen(m_textColor);
        painter.drawText(summary, Qt::AlignLeft | Qt::AlignBottom,
                         tr("Objects: %1").arg(m_objects.size()));
    }
}

void ConveyorVisualization::drawConveyorBelt(QPainter &painter)
{
    painter.fillRect(rect(), m_conveyorColor);
    const QPointF direction = screenBeltDirection();
    if (direction.isNull())
        return;
    painter.setPen(QPen(QColor(190, 210, 224), 2));
    drawArrow(painter, QPointF(28, 27) - direction * 13, direction, 26);
}

void ConveyorVisualization::drawGrid(QPainter &painter)
{
    // Use adaptive grid spacing based on zoom level
    float xRange = m_xMax - m_xMin;
    float yRange = m_yMax - m_yMin;
    float gridSpacing = 100; // Default 100mm
    
    if (xRange > 2000 || yRange > 2000) {
        gridSpacing = 200; // Larger spacing for wide views
    } else if (xRange < 500 && yRange < 500) {
        gridSpacing = 50;  // Smaller spacing for detailed views
    }
    
    // Draw fine grid lines
    painter.setPen(QPen(QColor(60, 60, 60), 1, Qt::DotLine));
    
    // Vertical grid lines (X-axis values)
    for (float x = m_xMin; x <= m_xMax; x += gridSpacing) {
        if (qAbs(x) < 1) continue; // Skip center line
        QPointF screenPos = realToScreen(x, m_yMin);
        QPointF screenEnd = realToScreen(x, m_yMax);
        painter.drawLine(screenPos, screenEnd);
    }
    
    // Horizontal grid lines (Y-axis values)
    for (float y = m_yMin; y <= m_yMax; y += gridSpacing) {
        if (qAbs(y) < 1) continue; // Skip center line
        QPointF screenPos = realToScreen(m_xMin, y);
        QPointF screenEnd = realToScreen(m_xMax, y);
        painter.drawLine(screenPos, screenEnd);
    }
    
    // Draw center axes with thicker lines
    painter.setPen(QPen(QColor(120, 120, 120), 2));
    
    // X=0 axis (vertical line on screen - X is vertical in real world)
    QPointF xAxisStart = realToScreen(0, m_yMin);
    QPointF xAxisEnd = realToScreen(0, m_yMax);
    painter.drawLine(xAxisStart, xAxisEnd);
    
    // Y=0 axis (horizontal line on screen - Y is horizontal in real world)
    QPointF yAxisStart = realToScreen(m_xMin, 0);
    QPointF yAxisEnd = realToScreen(m_xMax, 0);
    painter.drawLine(yAxisStart, yAxisEnd);
    
    // Draw origin marker (0,0)
    painter.setPen(QPen(QColor(255, 80, 80), 3));
    painter.setBrush(QBrush(QColor(255, 80, 80)));
    QPointF origin = realToScreen(0, 0);
    painter.drawEllipse(origin - QPointF(4, 4), 8, 8);
    
    // Draw origin label
    painter.setPen(QColor(255, 255, 255));
    QFont font = painter.font();
    font.setBold(true);
    painter.setFont(font);
    painter.drawText(origin + QPointF(8, -8), "(0,0)");
    
    // Draw axis direction indicators
    painter.setPen(QColor(200, 200, 200));
    font.setBold(false);
    font.setPointSize(10);
    painter.setFont(font);
    
    painter.drawText(realToScreen(m_xMax * 0.9f, 0) + QPointF(5, -5), "X+");
    painter.drawText(realToScreen(m_xMin * 0.9f, 0) + QPointF(5, 15), "X-");
    painter.drawText(realToScreen(0, m_yMax * 0.9f) + QPointF(8, 3), "Y+");
    painter.drawText(realToScreen(0, m_yMin * 0.9f) + QPointF(-25, 3), "Y-");
}

void ConveyorVisualization::drawBoundaries(QPainter &painter)
{
    // Draw tracking boundaries
    painter.setPen(QPen(m_boundaryColor, 2, Qt::DashLine));
    painter.setBrush(Qt::NoBrush);
    
    const QPointF topLeft = realToScreen(m_xMax, m_yMin);
    const QPointF bottomRight = realToScreen(m_xMin, m_yMax);
    const QRectF boundaryRect(topLeft, bottomRight);
    
    painter.drawRect(boundaryRect);
    
    if (width() >= 440) {
        painter.setPen(m_boundaryColor);
        painter.drawText(topLeft + QPointF(5, 15), tr("Tracking area"));
    }
}

void ConveyorVisualization::drawObjects(QPainter &painter)
{
    const QPointF direction = screenBeltDirection();
    for (const auto& obj : m_objects) {
        // Choose color based on picked status
        QColor objectColor = obj.isPicked ? m_pickedObjectColor : m_unpickedObjectColor;
        
        painter.setPen(QPen(objectColor, 2));
        painter.setBrush(QBrush(objectColor));
        
        // Convert real coordinates to screen coordinates
        QPointF center = realToScreen(obj.center.x(), obj.center.y());
        QSizeF size = realToScreenSize(obj.width, obj.height);
        
        // Ensure minimum visible size
        float minSize = 12.0f;
        if (size.width() < minSize) size.setWidth(minSize);
        if (size.height() < minSize) size.setHeight(minSize);
        
        // Draw object with enhanced visuals
        QRectF objectRect(center.x() - size.width()/2, 
                         center.y() - size.height()/2,
                         size.width(), size.height());
        
        // Draw shadow for depth
        painter.setPen(Qt::NoPen);
        painter.setBrush(QBrush(QColor(0, 0, 0, 60)));
        painter.drawRoundedRect(objectRect.translated(2, 2), 4, 4);
        
        // Draw main object with border
        painter.setPen(QPen(objectColor.darker(150), 2));
        painter.setBrush(QBrush(objectColor));
        painter.drawRoundedRect(objectRect, 4, 4);
        
        // Draw UID label with background
        painter.setPen(Qt::NoPen);
        painter.setBrush(QBrush(QColor(0, 0, 0, 200)));
        QRectF labelRect(center.x() - 15, center.y() - 8, 30, 16);
        painter.drawRoundedRect(labelRect, 3, 3);
        
        painter.setPen(QColor(255, 255, 255));
        QFont font = painter.font();
        font.setBold(true);
        font.setPointSize(9);
        painter.setFont(font);
        painter.drawText(labelRect, Qt::AlignCenter, QString::number(obj.uid));
        
        // Draw status indicator
        if (obj.isPicked) {
            // Draw checkmark for picked objects
            painter.setPen(QPen(QColor(0, 255, 0), 3));
            QPointF checkStart = center + QPointF(size.width()/2 - 8, -2);
            QPointF checkMid = center + QPointF(size.width()/2 - 5, 1);
            QPointF checkEnd = center + QPointF(size.width()/2 - 2, -4);
            
            painter.drawLine(checkStart, checkMid);
            painter.drawLine(checkMid, checkEnd);
        } else if (!direction.isNull()) {
            painter.setPen(QPen(QColor(255, 215, 0), 2));
            const double radius = qMax(size.width(), size.height()) / 2 + 5;
            drawArrow(painter, center + direction * radius, direction, 15);
        }
    }
}

void ConveyorVisualization::drawLegend(QPainter &painter)
{
    // Draw legend in top-right corner
    int legendX = width() - 150;
    int legendY = 10;
    
    painter.fillRect(legendX - 5, legendY - 5, 140, 70, QColor(0, 0, 0, 150));
    
    // Unpicked objects
    painter.setPen(QPen(m_unpickedObjectColor, 2));
    painter.setBrush(QBrush(m_unpickedObjectColor));
    painter.drawRect(legendX, legendY, 15, 10);
    painter.setPen(m_textColor);
    painter.drawText(legendX + 20, legendY + 8, "Unpicked");
    
    // Picked objects  
    legendY += 20;
    painter.setPen(QPen(m_pickedObjectColor, 2));
    painter.setBrush(QBrush(m_pickedObjectColor));
    painter.drawRect(legendX, legendY, 15, 10);
    painter.setPen(m_textColor);
    painter.drawText(legendX + 20, legendY + 8, "Picked");
    
    // Object count
    legendY += 20;
    painter.setPen(m_textColor);
    painter.drawText(legendX, legendY + 8, QString("Total: %1").arg(m_objects.size()));
}

void ConveyorVisualization::drawStatusInfo(QPainter &painter)
{
    // Draw status information at bottom-right
    painter.setPen(QColor(180, 180, 180));
    QFont font = painter.font();
    font.setPointSize(9);
    painter.setFont(font);
    
    int statusX = width() - 200;
    int statusY = height() - 60;
    
    // Coordinate system info
    painter.drawText(statusX, statusY, QString("Coordinate System:"));
    painter.drawText(statusX, statusY + 15, QString("X: ±%1mm (Vertical)").arg(qMax(qAbs(m_xMin), qAbs(m_xMax))));
    painter.drawText(statusX, statusY + 30, QString("Y: ±%1mm (Horizontal)").arg(qMax(qAbs(m_yMin), qAbs(m_yMax))));
    painter.drawText(statusX, statusY + 45, QString("Objects: %1 active").arg(m_objects.size()));
}

QPointF ConveyorVisualization::screenBeltDirection() const
{
    const QPointF direction(m_conveyorDirection.y(), -m_conveyorDirection.x());
    const auto length = QLineF({}, direction).length();
    return length > 1e-6 ? direction / length : QPointF();
}

QPointF ConveyorVisualization::realToScreen(float x, float y) const
{
    // Convert real world coordinates (mm) to screen coordinates (pixels)
    // Origin (0,0) at center of widget
    // SWAPPED: X is vertical (up/down), Y is horizontal (left/right)
    
    float scaleX = (height() - 40) / (m_xMax - m_xMin);  // X maps to screen height
    float scaleY = (width() - 40) / (m_yMax - m_yMin);   // Y maps to screen width
    
    // Use smaller scale to maintain aspect ratio
    float scale = qMin(scaleX, scaleY);
    
    // Center coordinate system: (0,0) at widget center
    float centerX = width() / 2.0f;
    float centerY = height() / 2.0f;
    
    // COORDINATE MAPPING:
    // Real X (vertical) → Screen Y (up/down)
    // Real Y (horizontal) → Screen X (left/right)
    float screenX = centerX + (y - (m_yMin + m_yMax) / 2) * scale;
    float screenY = centerY - (x - (m_xMin + m_xMax) / 2) * scale;
    
    return QPointF(screenX, screenY);
}

QSizeF ConveyorVisualization::realToScreenSize(float width, float height) const
{
    float scaleX = (this->height() - 40) / (m_xMax - m_xMin);  // X maps to screen height
    float scaleY = (this->width() - 40) / (m_yMax - m_yMin);   // Y maps to screen width
    float scale = qMin(scaleX, scaleY);
    
    // SWAPPED: width/height mapping follows coordinate swap
    return QSizeF(height * scale, width * scale);  // Swap width/height
}
