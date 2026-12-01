#pragma once
#include "WorkcellView3D.h"
#include <QDialog>
#include <QJsonObject>
#include <QWidget>
#include <functional>

class WorkcellCanvas : public QWidget
{
  public:
    explicit WorkcellCanvas(QWidget* parent = nullptr);
    QJsonObject layoutData, state;
    QString selected;
    bool editable = false;
    std::function<void()> changed;
    void place(const QString& id, QPointF position);
    void fit();
    void updateMount(const QString& id, const QJsonObject& mount);

  protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

  private:
    enum class Drag { None, Device, Orbit, Pan };
    std::optional<QPointF> worldAt(QPointF pixel) const;
    void zoom(double factor, QPointF anchor);
    void pan(QPointF delta);
    double scale() const;
    double span = 640;
    WorkcellView3D view3d;
    bool spatial = true;
    Drag drag = Drag::None;
    Qt::MouseButton dragButton = Qt::NoButton;
    QPointF previousPointer, topCenter;
    QPointF offset;
};

class WorkcellLayoutDialog : public QDialog
{
  public:
    explicit WorkcellLayoutDialog(const QJsonObject& layout, QWidget* parent = nullptr);
    QJsonObject scene() const
    {
        return canvas->layoutData;
    }

  private:
    WorkcellCanvas* canvas;
};
