#pragma once
#include "MultiCameraVision.h"
#include "FirmwareMotion.h"
#include <functional>
#include "EncoderPocketPlanner.h"
#include <QHash>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

// One bridge per project, owned and updated on the workspace's GUI thread.
// Script threads only access it through queued requests/replies.
class VisionScriptBridge final : public QObject
{
    Q_OBJECT
  public:
    explicit VisionScriptBridge(QObject* parent = nullptr);
    void configure(const MultiVision::Config& config, quint64 revision);
    void update(const MultiVision::Result& result);
    void state(const QString& camera, const QString& state);
    void remove(const QString& camera);
    void registerEncoder(int trackingId);
    void setEncoderEstimated(int trackingId, bool estimated);
    using MotionProvider = std::function<FirmwareMotion::State(const QString&)>;
    using ProfileProvider = std::function<QVariantMap(const QString&, const QString&, QString&)>;
    void setPickProviders(MotionProvider state, ProfileProvider profile) {
        motionState=std::move(state); pickProfile=std::move(profile);
    }
    static QVariantMap emptyResult();
    QJsonArray readiness() const;
    QJsonArray pocketReadiness() const;
    QVariantMap cameraStatus(const QString& camera) const;
    QVariantMap webcamBeltStatus(const QString& camera) const;
    QJsonObject webcamTrackingBindings() const;
    void zeroWebcamDisplay(const QString& camera);
    static QString readTemplate(const QString& camera);
  public slots:
    void request(quint64 requestId, QString owner, QString action, QString camera,
                 QVariantMap arguments);
    void cancelOwner(QString owner);
    void abortPocketOwner(QString owner);
    void stopPockets();
    void invalidateEncoder(int trackingId);
    void encoderSample(int trackingId, double position, qint64 sampledMs);
  signals:
    void replied(quint64 requestId, QString owner, QVariantMap result, QString error);
    void controlRequested(QString camera, bool start);
    void encoderRequested(int trackingId);
    void cycleEvent(QJsonObject record);

  private:
    struct Motion
    {
        int tracking = -1;
        QPointF direction;
        double latencyMs = 0;
        double directionZ = 0;
    };
    struct Sample
    {
        qint64 time;
        double position;
    };
    QHash<int, QVector<Sample>> encoders;
    QSet<int> estimatedEncoders;
    struct WebcamBelt
    {
        QString camera;
        QString state;
        QHash<QString, QPointF> marks;
        qint64 capturedMs = 0;
        double position = 0;
        double displayOrigin = 0;
    };
    QHash<int, WebcamBelt> webcamBelts;
    void syncWebcamBinding(int trackingId);
    void breakWebcamObservation(int trackingId, const QString& reason);
    void observeWebcamBelt(int trackingId, const MultiVision::Result& result);
    double encoderVelocity(int trackingId, const QVector<Sample>& samples) const;
    void requestEncoder(int trackingId);
    void appendEncoderSample(int trackingId, double position, qint64 time);
    void clearEncoder(int trackingId, const QString& reason);
    QHash<QString, EncoderPocketPlanner> pockets;
    QHash<QString, QHash<QString, Motion>> motions;
    struct PickRoute {
        QString robot;
        double hover=0, travelFeed=0, contactFeed=0, w=0;
        QVector3D offset;
        bool rotate=true, directedW=false;
        double angleScale=1, angleOffset=0;
    };
    MotionProvider motionState;
    ProfileProvider pickProfile;
    QHash<QString,QHash<QString,PickRoute>> routes;
    bool planPick(QVariantMap& object, const PickRoute& route, const QVariantMap& zone,
                  const FirmwareMotion::State& state, bool contactOnly) const;
    struct RobotFrame { QString robot; QJsonObject transform; };
    QHash<QString, QHash<QString, RobotFrame>> frames;
    qint64 lastEncoderRequest = 0;
    bool encoderPose(const Motion&, qint64 capture, double& atCapture, double& current,
                     double& velocity, qint64& age) const;
    bool pickPose(QVariantMap& output, const Motion&, qint64 captured, double anchor = 0,
                  bool anchored = false) const;
    bool inPickZone(const QVariantMap& output, const QVariantMap& options) const;
    struct Lease
    {
        QString owner;
        quint64 uid = 0;
        qint64 deadline = 0;
        QVariantMap snapshot;
        QVariantMap pickOptions;
        Motion motion;
        double encoderAnchor = 0;
        qint64 captured = 0;
        RobotFrame frame;
        PickRoute route;
    };
    struct QueuedObject {
        MultiVision::Object object;
        qint64 captured = 0, firstCaptured = 0;
        double anchor = 0, firstAnchor = 0;
    };
    struct Camera
    {
        MultiVision::Config config;
        MultiVision::Result result;
        QString state = "Stopped";
        quint64 revision = 0;
        QHash<QString, Lease> leases;
        QSet<quint64> consumed;
        bool shared = false;
        Motion queueMotion;
        double queueTravel = 2000, queueMerge = 3;
        int queueAge = 120000;
        QString queueFault;
        quint64 queuedFrame = 0;
        QHash<quint64, QueuedObject> queue;
        QHash<quint64, quint64> aliases;
    };
    struct Wait
    {
        quint64 id, afterFrame, revision;
        QString owner, camera;
        qint64 requestedAt, deadline;
    };
    QHash<QString, Camera> cameras;
    struct Read
    {
        QVariantMap fields;
        QVector<MultiVision::Object> objects;
        qint64 capturedMs;
        quint64 revision;
    };
    QHash<QString, QHash<QString, Read>> reads;
    QList<Wait> waits;
    QTimer timer;
    static qint64 now();
    QVariantMap snapshot(const Camera& camera) const;
    void quarantine(Camera& camera);
    void updateQueue(Camera& camera);
    void recordCycle(const Camera&, const QString& token, const Lease&, const QString& phase);
    void poll();
    void remember(const QString& owner, const QString& camera, const QVariantMap& fields);
};
