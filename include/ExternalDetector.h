#pragma once
#include "MultiCameraVision.h"
#include <QObject>
#include <QTimer>
#include <QProcess>
#include <QProcessEnvironment>

// GUI-thread ownership/correlation gate; image processing stays in the camera worker.
class ExternalDetector final : public QObject {
    Q_OBJECT
public:
    explicit ExternalDetector(QObject* parent=nullptr);
    void configure(const MultiVision::Config&,quint64 revision,bool active,bool review);
    void offer(const QImage&,quint64 frame,qint64 captured,quint64 revision,bool review);
    QJsonObject request(const QString& owner,const QString& action,const QJsonObject&,QString* error);
    QJsonObject status() const;
    void cancelOwner(const QString& owner);
    void processed(quint64 revision);
    bool acceptsResult(quint64 frame,quint64 revision) const;
    void stopLocal();
    bool runLocal(const QString& executable,const QStringList& args,const QProcessEnvironment&,QString* error);
    static bool decodeObjects(const QJsonArray&,QSize,QVector<MultiVision::Object>*,QString* error);
signals:
    void accepted(QImage image,QVector<MultiVision::Object> objects,quint64 frame,qint64 captured,quint64 revision,bool review);
    void interrupted(QString reason,quint64 revision);
    void changed();
private:
    MultiVision::Config m_config;
    quint64 m_revision=0,m_sequence=0,m_frames=0,m_rejected=0,m_processingFrame=0;
    bool m_active=false,m_review=false,m_taken=false,m_processing=false;
    QString m_owner,m_ticket,m_error;
    qint64 m_captured=0,m_offered=0,m_lastResult=0,m_latency=0;
    QImage m_image;
    QTimer m_timer;
    QProcess* m_process=nullptr;
    QString m_log;
    void clear(const QString& error,bool disconnect=false);
};
Q_DECLARE_METATYPE(QVector<MultiVision::Object>)
