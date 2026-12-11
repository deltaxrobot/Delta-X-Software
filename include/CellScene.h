#pragma once

#include "ObjectInfo.h"
#include <QHash>
#include <QMatrix4x4>
#include <QPolygonF>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include <array>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class CellCanvas;

struct CellDevice
{
    QString id, name, status;
};

// Local device coordinates -> project world (mm, right handed, +Z up).
struct CellPose
{
    std::array<double, 6> axis{}; // X, Y, Z, roll X, pitch Y, yaw Z (degrees)
    QMatrix4x4 transform() const;
};

class CellScene final : public QWidget
{
    Q_OBJECT
  public:
    explicit CellScene(QString project, QWidget* parent = nullptr);
    void setDevices(const QVector<CellDevice>& devices);
    void selectDevice(const QString& id);
    void setApplyLocked(bool locked);
    void setVisionFootprint(QPolygonF points, QString method, QString robot);
    void setTrackingObjects(const QVector<ObjectInfo>& objects, QString robot);
    QMatrix4x4 appliedTransform(const QString& id) const;
    bool hasAppliedPose(const QString& id) const;
    bool applyDevicePose(const QString& id, const CellPose& pose, bool replaceDraft = false);
    static QString rememberCamera(const QString& project, const QString& identity,
                                  const QString& name, bool restoreRemoved = false);
    static bool removeCamera(const QString& project, const QString& id);
    static QVector<CellDevice> cameras(const QString& project, const QStringList& connected);
    static QString cameraIdentity(const QString& project, const QString& id);

  signals:
    void deviceSelected(QString id);
    void poseApplied(QString id);

  protected:
    bool event(QEvent* event) override;

  private:
    friend class CellCanvas;
    struct Node
    {
        CellDevice device;
        CellPose saved, draft;
        bool placed = false;
    };
    void syncEditor();
    void readPose(Node& node);
    void save();
    void edit(int axis, double value);
    QString m_project, m_selected;
    QHash<QString, Node> m_nodes;
    QStringList m_order;
    CellCanvas* m_canvas;
    QComboBox* m_devices;
    QLabel* m_state;
    QPushButton *m_save, *m_revert;
    std::array<QDoubleSpinBox*, 6> m_fields;
    bool m_locked = false;
    QPolygonF m_footprint;
    QString m_visionLabel, m_visionRobot, m_trackingRobot;
    QVector<ObjectInfo> m_trackingObjects;
    double m_planeZ = 0.;
};
