#pragma once

#include <QGraphicsView>
#include <QPixmap>
#include <array>
#include <optional>

class QGraphicsPixmapItem;

class HomographyImageView final : public QGraphicsView
{
    Q_OBJECT
public:
    explicit HomographyImageView(QWidget* parent = nullptr);
    void setFrame(const QPixmap& frame);
    bool hasFrame() const;
    QSize frameSize() const;
    void setReference(int index, QPointF pixel);
    void clearReferences();
    std::optional<QPointF> reference(int index) const;
    void selectReference(int index);
    void setVerificationMode(bool enabled);
    void setVerificationPoint(QPointF pixel) { m_verifyPoint = pixel; viewport()->update(); }
    void setPickingEnabled(bool enabled);
    void setReferenceOutlineVisible(bool visible) { m_outlineVisible = visible; viewport()->update(); }
    void fitFrame();

signals:
    void referenceSelected(int index);
    void referencePicked(int index, QPointF pixel);
    void verificationPicked(QPointF pixel);
    void viewGeometryChanged();

protected:
    void drawForeground(QPainter* painter, const QRectF& rect) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    std::optional<QPointF> pixelAt(QPoint viewportPosition) const;
    int markerAt(QPoint viewportPosition) const;
    void placeReference(int index, QPointF pixel);

    QGraphicsPixmapItem* m_image = nullptr;
    std::array<std::optional<QPointF>, 4> m_references;
    std::optional<QPointF> m_verifyPoint;
    int m_selected = 0;
    int m_dragged = -1;
    bool m_verification = false;
    bool m_fit = true;
    bool m_pickingEnabled = true;
    bool m_outlineVisible = false;
};
