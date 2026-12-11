#pragma once

#include "UpdateRelease.h"

#include <QCryptographicHash>
#include <QObject>
#include <QTimer>
#include <memory>

class QAction;
class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;
class QTemporaryDir;
class QWidget;

class VersionManager final : public QObject
{
    Q_OBJECT
public:
    explicit VersionManager(QWidget* owner, QAction* action);
    ~VersionManager() override;
    void setAutomatic(bool enabled);
    bool launchInstaller(QString* error);
    // The version that is downloaded, verified and waiting to install; empty otherwise.
    QString readyVersion() const { return m_ready ? m_package.version : QString(); }

signals:
    void restartRequested();
    void notice(const QString& message);
    void downloadProgress(const QString& version, int percent);
    void downloadFailed();
    void updateReady(const QString& version);

private:
    void check(bool manual);
    void download();
    void appendDownload(QNetworkReply* reply);
    void showResult(const QString& message, bool manual);
    void restoreAction();
    bool canInstall() const;

    QWidget* m_owner;
    QAction* m_action;
    QNetworkAccessManager* m_network;
    QTimer m_periodic;
    UpdateRelease::Package m_package;
    std::unique_ptr<QTemporaryDir> m_workspace;
    std::unique_ptr<QSaveFile> m_archive;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    QByteArray m_metadata;
    QString m_resultFile;
    QString m_error;
    qint64 m_received = 0;
    bool m_automatic = false;
    bool m_busy = false;
    bool m_ready = false;
    bool m_manual = false;
};
