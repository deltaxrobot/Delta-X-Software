#pragma once

#include <QFrame>

class QLabel;
class QMessageBox;
class QPushButton;
class QToolButton;

// Stays in the status bar while a verified update waits to be installed, so the
// operator sees it without opening the Help menu. It never installs by itself.
class UpdateNotice final : public QFrame
{
    Q_OBJECT
public:
    explicit UpdateNotice(QWidget* parent = nullptr);

    void showDownload(const QString& version, int percent);
    void showReady(const QString& version, bool canInstall);
    void setInstallAvailable(bool available);
    QString version() const { return m_version; }

    // The question shown when the app is closed while an update is ready.
    // With canInstall false (programs running or devices connected) it only
    // explains what to do and offers Close and Cancel.
    static QMessageBox* createCloseQuestion(QWidget* parent, const QString& version, bool canInstall);
    static QPushButton* installButton(QMessageBox* question);

signals:
    void installRequested();

private:
    QLabel* m_text;
    QPushButton* m_install;
    QToolButton* m_dismiss;
    QString m_version;
};
