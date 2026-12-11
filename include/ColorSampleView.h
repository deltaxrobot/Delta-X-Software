#pragma once

#include <QPixmap>
#include <QWidget>

class ColorSampleView final : public QWidget
{
    Q_OBJECT
public:
    explicit ColorSampleView(bool source, QWidget* parent = nullptr);
    void setFrame(QPixmap frame);
    void setSamplingEnabled(bool enabled);
    void clearBox();
    QRectF imageRect() const;

signals:
    void boxSelected(QRect imagePixels);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QPointF imagePoint(QPointF widgetPoint) const;
    QPixmap m_frame;
    QPointF m_anchor;
    QRectF m_box;
    bool m_dragging = false;
    bool m_sampling = false;
    const bool m_source;
};
