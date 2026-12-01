#pragma once
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QWidget>
#include <cmath>
#include <functional>

class SetupCanvas final : public QWidget
{
  public:
    QImage image;
    double zoom = 1;
    QPointF pan;
    QRectF region;
    QVector<QPointF> points;
    bool selectRegion = false, selectPoint = false;
    std::function<void(QRectF)> regionPicked;
    std::function<void(QPointF)> pointPicked;
    std::function<void()> escaped;
    SetupCanvas(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(280, 220);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName("Setup image preview");
        setObjectName("setupCanvas");
    }
    QRectF target() const
    {
        if (image.isNull())
            return {};
        QSizeF s = image.size();
        s.scale(size(), Qt::KeepAspectRatio);
        s *= zoom;
        return QRectF(QPointF((width() - s.width()) / 2, (height() - s.height()) / 2) + pan, s);
    }
    QPointF pixel(QPointF p) const
    {
        auto r = target();
        return {(p.x() - r.x()) * image.width() / r.width(),
                (p.y() - r.y()) * image.height() / r.height()};
    }
    void fit()
    {
        zoom = 1;
        pan = {};
        update();
    }
    void actual()
    {
        if (image.isNull())
            return;
        QSizeF s = image.size();
        s.scale(size(), Qt::KeepAspectRatio);
        zoom = image.width() / s.width();
        pan = {};
        update();
    }

  protected:
    QPointF anchor, last;
    bool dragging = false;
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), palette().base());
        auto r = target();
        if (r.isEmpty())
        {
            p.setPen(palette().text().color());
            p.drawText(rect(), Qt::AlignCenter, "Connect a source to see its image");
            return;
        }
        p.drawImage(r, image);
        p.save();
        p.translate(r.topLeft());
        p.scale(r.width() / image.width(), r.height() / image.height());
        p.setPen(QPen(QColor(255, 200, 70), 2 * image.width() / r.width()));
        if (!region.isEmpty())
            p.drawRect(region);
        for (int i = 0; i < points.size(); ++i)
        {
            p.drawEllipse(points[i], 4 * image.width() / r.width(), 4 * image.width() / r.width());
            p.drawText(points[i] + QPointF(8, 0), QString::number(i + 1));
        }
        p.restore();
        if (dragging && selectRegion)
        {
            p.setPen(QPen(QColor(255, 200, 70), 2, Qt::DashLine));
            p.drawRect(QRectF(anchor, last).normalized().intersected(r));
        }
    }
    void wheelEvent(QWheelEvent* e) override
    {
        if (image.isNull())
            return;
        auto before = target();
        auto fraction = QPointF((e->position().x() - before.x()) / before.width(),
                                (e->position().y() - before.y()) / before.height());
        zoom = qBound(.1, zoom * std::pow(1.0015, e->angleDelta().y()), 20.0);
        auto after = target();
        pan += e->position() - (after.topLeft() + QPointF(fraction.x() * after.width(),
                                                          fraction.y() * after.height()));
        update();
        e->accept();
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        setFocus();
        if (image.isNull() || e->button() != Qt::LeftButton)
            return;
        if (selectPoint && target().contains(e->position()))
        {
            selectPoint = false;
            unsetCursor();
            if (pointPicked)
                pointPicked(pixel(e->position()));
            return;
        }
        anchor = last = e->position();
        dragging = true;
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!dragging)
            return;
        if (!selectRegion)
            pan += e->position() - last;
        last = e->position();
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (!dragging)
            return;
        dragging = false;
        if (selectRegion)
        {
            const auto r = QRectF(anchor, e->position()).normalized().intersected(target());
            if (r.width() > 4 && r.height() > 4)
            {
                region = QRectF(pixel(r.topLeft()), pixel(r.bottomRight()));
                if (regionPicked)
                    regionPicked(region);
            }
            selectRegion = false;
        }
        update();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape)
        {
            selectPoint = selectRegion = dragging = false;
            unsetCursor();
            region = {};
            if (escaped)
                escaped();
            update();
        }
        else
            QWidget::keyPressEvent(e);
    }
};
