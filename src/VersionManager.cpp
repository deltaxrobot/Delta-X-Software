#include "VersionManager.h"
#include "sdk/DeltaXVersion.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>

namespace {
QString currentVersion() { return QString::fromLatin1(DeltaXVersion::Application); }

QString updateDirectory()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("updates");
}

QNetworkRequest requestFor(const QUrl& url)
{
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "DeltaXSoftware/" + currentVersion().toLatin1());
    request.setRawHeader("Accept-Encoding", "identity");
    request.setTransferTimeout(20000);
    return request;
}
}

VersionManager::VersionManager(QWidget* owner, QAction* action)
    : QObject(owner), m_owner(owner), m_action(action), m_network(new QNetworkAccessManager(this)),
      m_resultFile(QDir(updateDirectory()).filePath("last-update.txt"))
{
    m_periodic.setInterval(6 * 60 * 60 * 1000);
    connect(&m_periodic, &QTimer::timeout, this, [this] { check(false); });
    connect(m_action, &QAction::triggered, this, [this] {
        if (m_ready) emit restartRequested();
        else check(true);
    });
    restoreAction();
    QTimer::singleShot(0, this, [this] {
        QFile result(m_resultFile);
        if (!result.open(QIODevice::ReadOnly)) return;
        const auto message = QString::fromUtf8(result.read(4096)).trimmed();
        result.close();
        result.remove();
        if (!message.isEmpty()) emit notice(message);
    });
}

VersionManager::~VersionManager() = default;

void VersionManager::setAutomatic(bool enabled)
{
    if (enabled == m_automatic) return;
    m_automatic = enabled;
    if (enabled) {
        m_periodic.start();
        QTimer::singleShot(3000, this, [this] { if (m_automatic) check(false); });
    } else {
        m_periodic.stop();
    }
}

bool VersionManager::canInstall() const
{
#if defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64) && !defined(DELTA_X_WIN7_PORTABLE)
    const QDir dir(QCoreApplication::applicationDirPath());
    return QCoreApplication::applicationFilePath().endsWith("/DeltaRobotSoftware.exe", Qt::CaseInsensitive) &&
           QFileInfo(dir.filePath("BUILD-METADATA.json")).isFile() &&
           QFileInfo(dir.filePath("SHA256SUMS.txt")).isFile() &&
           QFileInfo(dir.filePath("VERSION.txt")).isFile() &&
           QFileInfo(dir.absolutePath()).isWritable();
#else
    return false;
#endif
}

void VersionManager::restoreAction()
{
    m_action->setEnabled(!m_busy);
    m_action->setText(m_ready ? tr("Install and restart (Delta X %1)").arg(m_package.version)
                              : tr("Check for Updates..."));
}

void VersionManager::showResult(const QString& message, bool manual)
{
    m_busy = false;
    restoreAction();
    if (manual) QMessageBox::information(m_owner, tr("Software Update"), message);
    else emit notice(message);
}

void VersionManager::check(bool manual)
{
    if (m_busy || m_ready) return;
#ifdef DELTA_X_WIN7_PORTABLE
    if (manual)
        showResult(tr("Windows 7 requires a separate portable release."), true);
    return;
#endif
    if (!manual && !canInstall()) return;
    m_busy = true;
    m_manual = manual;
    m_metadata.clear();
    m_action->setEnabled(false);
    m_action->setText(tr("Checking for Updates..."));
    auto request = requestFor(QUrl(QString::fromLatin1(UpdateRelease::LatestApi)));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto* reply = m_network->get(request);
    reply->setReadBufferSize(256 * 1024 + 1);
    const auto consume = [this, reply] {
        m_metadata.append(reply->readAll());
        if (m_metadata.size() > 256 * 1024) {
            reply->abort();
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, consume);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && code == 200;
        auto json = std::move(m_metadata);
        json.append(reply->readAll());
        reply->deleteLater();
        if (!m_manual && !m_automatic) {
            m_busy = false;
            restoreAction();
            return;
        }
        if (code == 404 || (!ok || json.size() > 256 * 1024)) {
            showResult(code == 404 ? tr("No stable version has been published yet.")
                                   : tr("Could not check GitHub for updates. Try again later."), m_manual);
            return;
        }
        switch (UpdateRelease::inspect(json, currentVersion(), &m_package)) {
        case UpdateRelease::Status::Current:
            showResult(tr("Delta X Software %1 is up to date.").arg(currentVersion()), m_manual);
            break;
        case UpdateRelease::Status::Invalid:
            showResult(tr("GitHub returned invalid release information."), m_manual);
            break;
        case UpdateRelease::Status::Unavailable:
            showResult(tr("There is no verified Windows x64 update package for this release."), m_manual);
            break;
        case UpdateRelease::Status::Available:
            if (canInstall()) download();
            else showResult(tr("Delta X %1 is available. In-app installation requires the official "
                               "Windows x64 setup or portable package in a writable folder.").arg(m_package.version), m_manual);
            break;
        }
    });
}

void VersionManager::download()
{
    if (QDir().mkpath(updateDirectory()))
        m_workspace = std::make_unique<QTemporaryDir>(QDir(updateDirectory()).filePath("download-XXXXXX"));
    if (!m_workspace || !m_workspace->isValid()) {
        showResult(tr("Cannot create the update download folder."), m_manual);
        return;
    }
    m_archive = std::make_unique<QSaveFile>(m_workspace->filePath("update.zip"));
    if (!m_archive->open(QIODevice::WriteOnly)) {
        m_archive.reset();
        m_workspace.reset();
        showResult(tr("Cannot write the update download."), m_manual);
        return;
    }
    m_error.clear();
    m_hash.reset();
    m_received = 0;
    auto request = requestFor(m_package.url);
    request.setMaximumRedirectsAllowed(4);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    auto* reply = m_network->get(request);
    reply->setReadBufferSize(256 * 1024);
    connect(reply, &QNetworkReply::redirected, this, [reply](const QUrl& url) {
        if (UpdateRelease::isTrustedDownload(url)) emit reply->redirectAllowed();
        else reply->abort();
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { appendDownload(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_error.isEmpty() && reply->error() == QNetworkReply::NoError) appendDownload(reply);
        const bool ok = m_error.isEmpty() && reply->error() == QNetworkReply::NoError &&
                        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
                        m_received == m_package.bytes && m_hash.result().toHex() == m_package.sha256 &&
                        m_archive->commit();
        m_archive.reset();
        reply->deleteLater();
        if (!ok) {
            m_workspace.reset();
            emit downloadFailed();
            showResult(m_error.isEmpty() ? tr("The download failed or could not be verified; nothing was installed.")
                                         : m_error, m_manual);
            return;
        }
        m_ready = true;
        m_busy = false;
        restoreAction();
        emit updateReady(m_package.version);
    });
    m_action->setText(tr("Downloading Delta X %1...").arg(m_package.version));
    emit downloadProgress(m_package.version, 0);
}

void VersionManager::appendDownload(QNetworkReply* reply)
{
    const auto bytes = reply->readAll();
    if (!m_error.isEmpty() || bytes.isEmpty()) return;
    if (bytes.size() > m_package.bytes - m_received || m_archive->write(bytes) != bytes.size()) {
        m_error = tr("Update exceeded its expected size or could not be saved.");
        // finished() can be emitted directly from abort().
        if (!reply->isFinished()) reply->abort();
        return;
    }
    const int previousPercent = int(100 * m_received / m_package.bytes);
    m_received += bytes.size();
    m_hash.addData(bytes);
    const int percent = int(100 * m_received / m_package.bytes);
    if (percent != previousPercent) {
        m_action->setText(tr("Downloading Delta X %1 (%2%)...").arg(m_package.version).arg(percent));
        emit downloadProgress(m_package.version, percent);
    }
}

bool VersionManager::launchInstaller(QString* error)
{
#ifdef Q_OS_WIN
    QFile script(":/updates/apply-desktop-update.ps1");
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const auto windows = environment.value("SystemRoot");
    const auto shell = QDir(windows).filePath("System32/WindowsPowerShell/v1.0/powershell.exe");
    if (!m_ready || !canInstall() || windows.isEmpty() || !QFileInfo(shell).isFile() ||
        !script.open(QIODevice::ReadOnly)) {
        *error = tr("The verified update or Windows updater is no longer available.");
        return false;
    }
    // The Windows PowerShell CLI uses UTF-16LE for -EncodedCommand. Encoding the
    // embedded script avoids native argument quoting; file paths are data only.
    const QString source = QString::fromUtf8(script.readAll());
    QByteArray encoded(source.size() * 2, '\0');
    for (qsizetype i = 0; i < source.size(); ++i)
        qToLittleEndian(source.at(i).unicode(), encoded.data() + i * 2);
    environment.insert("DELTAX_UPDATE_ARCHIVE", m_workspace->filePath("update.zip"));
    environment.insert("DELTAX_UPDATE_ROOT", QCoreApplication::applicationDirPath());
    environment.insert("DELTAX_UPDATE_PID", QString::number(QCoreApplication::applicationPid()));
    environment.insert("DELTAX_UPDATE_SHA256", QString::fromLatin1(m_package.sha256));
    environment.insert("DELTAX_UPDATE_FROM", currentVersion());
    environment.insert("DELTAX_UPDATE_TO", m_package.version);
    environment.insert("DELTAX_UPDATE_RESULT", m_resultFile);
    QProcess installer;
    installer.setProgram(shell);
    installer.setArguments({"-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden",
                            "-EncodedCommand", QString::fromLatin1(encoded.toBase64())});
    installer.setWorkingDirectory(m_workspace->path());
    installer.setProcessEnvironment(environment);
    if (installer.startDetached()) {
        m_workspace->setAutoRemove(false);
        return true;
    }
#endif
    *error = tr("The update installer could not be started.");
    return false;
}
