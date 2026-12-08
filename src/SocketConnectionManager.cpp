#include "SocketConnectionManager.h"
#include <QCoreApplication>
#include <QDir>
#include <QDeadlineTimer>
#include <QFileInfo>
#include <QSettings>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <memory>
#include <utility>
#include <QtMath>
#include <cctype>
#include <cmath>
#include <limits>

namespace {
constexpr qint64 kMaxVisionMessageBytes = 32 * 1024 * 1024;
constexpr qint64 kMaxSocketBacklogBytes = 16 * 1024 * 1024;
constexpr int kMaxDetectionObjects = 10000;
constexpr int kMaxDetectorTextLength = 256;

int completeJsonObjectLength(const QByteArray& data)
{
    int start = 0;
    while (start < data.size() && std::isspace(static_cast<unsigned char>(data.at(start))))
        ++start;
    if (start >= data.size() || data.at(start) != '{')
        return -1;

    int depth = 0;
    bool inString = false;
    bool escaped = false;
    for (int i = start; i < data.size(); ++i) {
        const char ch = data.at(i);
        if (inString) {
            if (escaped)
                escaped = false;
            else if (ch == '\\')
                escaped = true;
            else if (ch == '"')
                inString = false;
            continue;
        }
        if (ch == '"')
            inString = true;
        else if (ch == '{')
            ++depth;
        else if (ch == '}' && --depth == 0)
            return i + 1;
    }
    return 0;
}

bool readImagePoint(const QJsonValue& value, QPointF& point)
{
    const auto xy = value.toArray();
    if (xy.size() != 2 || !xy[0].isDouble() || !xy[1].isDouble() ||
        !std::isfinite(xy[0].toDouble()) || !std::isfinite(xy[1].toDouble()))
        return false;
    point = QPointF(xy[0].toDouble(), xy[1].toDouble());
    return true;
}

quint64 jsonUInt64(const QJsonObject& object, const QString& key, bool* ok)
{
    const QJsonValue value = object.value(key);
    bool converted = false;
    quint64 result = 0;
    if (value.isString()) {
        const QString digits = value.toString();
        if (digits.size() <= 20 && !digits.isEmpty() &&
            std::all_of(digits.cbegin(), digits.cend(), [](QChar c) { return c >= '0' && c <= '9'; }))
            result = digits.toULongLong(&converted);
    } else if (value.isDouble()) {
        const double number = value.toDouble();
        // JSON numbers are IEEE-754 doubles. Accept only the exactly representable
        // integer range; larger identifiers must be encoded as strings.
        constexpr double kMaxExactJsonInteger = 9007199254740991.0;
        if (std::isfinite(number) && number >= 0.0 &&
            number <= kMaxExactJsonInteger && std::floor(number) == number) {
            result = static_cast<quint64>(number);
            converted = true;
        }
    }
    if (ok)
        *ok = converted;
    return result;
}
}

SocketConnectionManager::~SocketConnectionManager()
{
    delete m_phoneServer;
    delete Server;
    delete WebServer;
    delete BlocklyServer;
}

bool SocketConnectionManager::IsServerOpen()
{
    return Server->isListening();
}

QString SocketConnectionManager::printLocalIpAddresses() {
    const QHostAddress &localhost = QHostAddress(QHostAddress::LocalHost);
    for (const QNetworkInterface &interface : QNetworkInterface::allInterfaces()) {
        // Accept only active, non-loopback network interfaces.
        if (interface.flags().testFlag(QNetworkInterface::IsUp) &&
                !interface.flags().testFlag(QNetworkInterface::IsLoopBack)) {

            for (const QNetworkAddressEntry &entry : interface.addressEntries()) {
                // Exclude IPv6 and loopback addresses.
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol &&
                        entry.ip() != localhost) {
                    return entry.ip().toString();
                }
            }
        }
    }

    return QStringLiteral("127.0.0.1");
}

SocketConnectionManager::SocketConnectionManager(const QString &address, int port, QObject *parent,
                                                 quint16 webPort, const QString& webAddress)
    : QObject(parent), hostAddress(address), port(port) {

    visionReplyDeadline = new QTimer(this);
    visionReplyDeadline->setSingleShot(true);
    visionReplyDeadline->setTimerType(Qt::PreciseTimer);
    visionReplyDeadline->setInterval(10000);
    connect(visionReplyDeadline, &QTimer::timeout, this, [this] {
        if (primaryExternalVisionClient && !pendingVisionKey.isEmpty()) {
            // A stalled transport is reconnectable. A framed protocol error is terminal.
            emit externalVisionProtocolError(socketPeerName(primaryExternalVisionClient),
                                             QStringLiteral("Detector reply timed out"));
            primaryExternalVisionClient->abort();
        }
    });

    if (hostAddress.isEmpty() || hostAddress == "0.0.0.0")
    {
        hostAddress = printLocalIpAddresses();
    }
    if (hostAddress.isEmpty())
    {
        hostAddress = QStringLiteral("127.0.0.1");
    }

    indexPath = resolveIndexFile(indexPath);
    latestGscript.clear();

    Server = new QTcpServer(this);
    Connect(hostAddress, port);

    WebServer = new QTcpServer(this);
    m_webClock.start();
    const QHostAddress listenAddress(webAddress.isEmpty() ? hostAddress : webAddress);
    m_localWeb.url = startWebEndpoint(WebServer, listenAddress, webPort);
    qDebug() << "Create web server: " << !m_localWeb.url.isEmpty();
    connect(WebServer, &QTcpServer::newConnection, this, [this] { newWebClientConnected(WebServer, false); });
    m_phoneServer = new QTcpServer(this);
    connect(m_phoneServer, &QTcpServer::newConnection, this, [this] { newWebClientConnected(m_phoneServer, true); });
    // Sessions also expire when no request arrives, so the desktop list stays current.
    m_phoneExpiry = new QTimer(this);
    m_phoneExpiry->setInterval(15000);
    connect(m_phoneExpiry, &QTimer::timeout, this, [this] { pruneWebSessions(true); });

    BlocklyServer = new QTcpServer(this);
    const bool legacyBlocklyEnabled = QSettings().value(
        QStringLiteral("PluginSystem/EnableLegacyBlocklyServer"), false).toBool();
    if (legacyBlocklyEnabled) {
        const bool blocklyResult = startBlocklyServer(5050);
        qDebug() << "Create legacy Blockly server:" << blocklyResult
                 << "port" << blocklyPort;
        if (blocklyResult) {
            connect(BlocklyServer, &QTcpServer::newConnection, this,
                    &SocketConnectionManager::newBlocklyClientConnected);
        }
    } else {
        qDebug() << "Legacy Blockly server disabled";
    }
}

bool SocketConnectionManager::Connect(QString address, int port)
{
    for (int i = 0; i < 10; i++)
    {
        bool isSuccess = Server->listen(QHostAddress(hostAddress), port + i);
        if (isSuccess == true)
        {
            connect(Server, &QTcpServer::newConnection, this, &SocketConnectionManager::newClientConnected);
            return true;
        }
    }

    return false;
}

QString SocketConnectionManager::resolveIndexFile(const QString &fileName) const
{
    QStringList candidates;
    QFileInfo providedInfo(fileName);

    const QString resourcePath = QString(":/%1").arg(fileName);
    QFile resourceFile(resourcePath);
    if (resourceFile.exists())
    {
        qDebug() << "Using web control index file from resources:" << resourcePath;
        return resourcePath;
    }

    if (providedInfo.isAbsolute())
    {
        candidates << providedInfo.absoluteFilePath();
    }

    const QString currentDir = providedInfo.isAbsolute()
            ? providedInfo.absoluteFilePath()
            : QDir::current().absoluteFilePath(fileName);
    candidates << currentDir;

    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << QDir(appDir).absoluteFilePath(fileName);
    candidates << QDir(appDir + "/../Resources").absoluteFilePath(fileName);

    QDir walker(appDir);
    for (int i = 0; i < 4; ++i)
    {
        candidates << walker.absoluteFilePath(fileName);
        if (!walker.cdUp())
            break;
    }

    for (const QString &path : candidates)
    {
        QFileInfo info(path);
        if (info.exists() && info.isFile())
        {
            qDebug() << "Using web control index file at:" << info.absoluteFilePath();
            return info.absoluteFilePath();
        }
    }

    qDebug() << "Web control" << fileName << "not found in common locations, fallback to:" << currentDir;
    return currentDir;
}

void SocketConnectionManager::setIndexFileName(const QString &fileName)
{
    indexPath = resolveIndexFile(fileName);
}

void SocketConnectionManager::newClientConnected() {
    QTcpSocket* clientSocket = Server->nextPendingConnection();
    clients.append(clientSocket);

    connect(clientSocket, &QTcpSocket::readyRead, this, &SocketConnectionManager::readFromClient);

    // Remove a destroyed client from the list.
    connect(clientSocket, &QTcpSocket::disconnected, [this, clientSocket]() {
        unregisterExternalVisionClient(clientSocket);
        clients.removeOne(clientSocket);
        clientBuffers.remove(clientSocket);
        clientSocket->deleteLater();
    });

    // Send the "deltax\n" greeting to the client.
    clientSocket->write("deltax\n");
}

QString SocketConnectionManager::socketPeerName(const QTcpSocket* socket) const
{
    if (!socket)
        return QStringLiteral("unknown");
    return QStringLiteral("%1:%2")
        .arg(socket->peerAddress().toString())
        .arg(socket->peerPort());
}

QString SocketConnectionManager::visionFrameKey(quint64 frameId, quint64 requestId,
                                                 int trackingId)
{
    return QStringLiteral("%1:%2:%3").arg(trackingId).arg(requestId).arg(frameId);
}

bool SocketConnectionManager::registerExternalVisionClient(QTcpSocket* socket)
{
    if (!socket || !socket->isOpen())
        return false;
    if (externalVisionClients.contains(socket))
        return true;

    if (primaryExternalVisionClient && primaryExternalVisionClient != socket &&
        primaryExternalVisionClient->isOpen()) {
        reportExternalVisionError(
            socket,
            QStringLiteral("Another External Vision detector is already active"));
        QJsonObject error;
        error.insert(QStringLiteral("type"), QStringLiteral("error"));
        error.insert(QStringLiteral("message"),
                     QStringLiteral("Another External Vision detector is already active"));
        writeVisionMessage(socket, error);
        socket->disconnectFromHost();
        return false;
    }

    socket->setObjectName(QStringLiteral("ExternalVisionClient"));
    if (!writeVisionMessage(socket, {{"type", "ready"}})) {
        socket->abort();
        return false;
    }
    externalVisionClients.insert(socket);
    primaryExternalVisionClient = socket;
    emit externalVisionStatusChanged(true, socketPeerName(socket));
    return true;
}

void SocketConnectionManager::unregisterExternalVisionClient(QTcpSocket* socket)
{
    if (!externalVisionClients.remove(socket))
        return;
    if (primaryExternalVisionClient == socket) {
        primaryExternalVisionClient.clear();
        pendingVisionKey.clear();
        visionReplyDeadline->stop();
        emit externalVisionStatusChanged(false, socketPeerName(socket));
    }
}

void SocketConnectionManager::reportExternalVisionError(QTcpSocket* socket,
                                                         const QString& message)
{
    const QString peer = socketPeerName(socket);
    qWarning() << "External Vision protocol error from" << peer << message;
    emit externalVisionProtocolError(peer, message);

    if (!socket || !socket->isOpen() || !externalVisionClients.contains(socket))
        return;
    QJsonObject error;
    error.insert(QStringLiteral("type"), QStringLiteral("error"));
    error.insert(QStringLiteral("message"), message);
    writeVisionMessage(socket, error);
}

namespace {
constexpr int sessionLifetimeSeconds = 1800;
constexpr int maxWebSessions = 8;

QString webNonce()
{
    return QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex());
}

// A short label for the paired-device list. It is only a hint for the
// operator; the browser chooses what it reports.
QString webDeviceName(const QByteArray& agent)
{
    static const std::pair<const char*, const char*> names[] = {
        {"iPhone", "iPhone"}, {"iPad", "iPad"}, {"Android", "Android"}, {"Windows", "Windows PC"},
        {"Macintosh", "Mac"}, {"CrOS", "Chromebook"}, {"Linux", "Linux"}};
    for (const auto& [token, name] : names)
        if (agent.contains(token))
            return QString::fromLatin1(name);
    return QStringLiteral("Browser");
}

QString webPeerAddress(const QHostAddress& peer)
{
    bool ipv4 = false;
    const auto address = peer.toIPv4Address(&ipv4);
    return ipv4 ? QHostAddress(address).toString() : peer.toString();
}

void sendHttp(QTcpSocket* socket, const QByteArray& status, const QByteArray& mime, const QByteArray& body,
              const QByteArray& extraHeaders = {})
{
    socket->write("HTTP/1.1 " + status + "\r\nContent-Type: " + mime +
                  "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                  "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n" + extraHeaders +
                  "Connection: close\r\nContent-Length: " +
                  QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}

void httpError(QTcpSocket* socket, const QByteArray& status, const QString& code, const QString& message)
{
    const QJsonObject response{{"version", 1}, {"ok", false},
                               {"error", QJsonObject{{"code", code}, {"message", message}}}};
    sendHttp(socket, status, "application/json", QJsonDocument(response).toJson(QJsonDocument::Compact));
}
}

QUrl SocketConnectionManager::startWebEndpoint(QTcpServer* server, const QHostAddress& address, quint16 port)
{
    if (address.isNull() || (!server->listen(address, port) && (!port || !server->listen(address, 0))))
        return {};
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(address.toString());
    url.setPort(server->serverPort());
    url.setPath(QStringLiteral("/"));
    return url;
}

bool SocketConnectionManager::isPrivateWebAddress(const QHostAddress& address)
{
    if (address.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    const auto ip = address.toIPv4Address();
    return (ip >> 24) == 10 || (ip >> 20) == 0xac1 || (ip >> 16) == 0xc0a8;
}

QUrl SocketConnectionManager::enablePhoneControl(const QHostAddress& address)
{
    if (!isPrivateWebAddress(address))
        return {};
    if (m_phoneServer->isListening() && m_phoneServer->serverAddress() == address)
        return m_phoneWeb.url;
    disablePhoneControl();
    m_phoneWeb.url = startWebEndpoint(m_phoneServer, address, quint16(m_localWeb.url.port(5000)));
    if (!m_phoneWeb.url.isEmpty()) {
        m_phoneExpiry->start();
        notifyPhoneControl();
    }
    return m_phoneWeb.url;
}

void SocketConnectionManager::disablePhoneControl()
{
    const bool wasActive = phoneControlActive();
    m_phoneServer->close();
    m_phoneExpiry->stop();
    const auto sessions = m_phoneWeb.sessions.keys();
    m_phoneWeb = {};
    for (const auto& session : sessions)
        emit controlSessionEnded(session);
    for (auto* socket : m_phoneServer->findChildren<QTcpSocket*>(QString(), Qt::FindDirectChildrenOnly))
        socket->abort();
    if (wasActive)
        notifyPhoneControl();
}

QJsonArray SocketConnectionManager::phoneControlDevices() const
{
    QList<const WebSession*> sessions;
    for (const auto& session : m_phoneWeb.sessions)
        sessions.append(&session);
    std::sort(sessions.begin(), sessions.end(), [](const auto* a, const auto* b) { return a->id < b->id; });
    QJsonArray devices;
    for (const auto* session : std::as_const(sessions))
        devices.append(QJsonObject{{"id", QString::number(session->id)},
                                   {"name", session->name},
                                   {"address", session->address},
                                   {"paired", session->paired.toString(Qt::ISODate)}});
    return devices;
}

bool SocketConnectionManager::endPhoneSession(const QString& id)
{
    for (auto it = m_phoneWeb.sessions.begin(); it != m_phoneWeb.sessions.end(); ++it) {
        if (QString::number(it->id) != id)
            continue;
        const auto session = it.key();
        m_phoneWeb.sessions.erase(it);
        emit controlSessionEnded(session);
        notifyPhoneControl();
        return true;
    }
    return false;
}

void SocketConnectionManager::pruneWebSessions(bool phone)
{
    auto& endpoint = phone ? m_phoneWeb : m_localWeb;
    const auto now = m_webClock.elapsed();
    bool changed = false;
    for (auto it = endpoint.sessions.begin(); it != endpoint.sessions.end();) {
        if (it->expiry <= now) {
            const auto ended = it.key();
            it = endpoint.sessions.erase(it);
            emit controlSessionEnded(ended);
            changed = true;
        } else {
            ++it;
        }
    }
    if (phone && changed)
        notifyPhoneControl();
}

void SocketConnectionManager::notifyPhoneControl()
{
    emit phoneControlChanged(phoneControlActive(), phoneControlDevices());
}

QUrl SocketConnectionManager::issueControlPairingLink(bool phone)
{
    auto& endpoint = phone ? m_phoneWeb : m_localWeb;
    auto link = endpoint.url;
    if (!link.isEmpty()) {
        endpoint.pairingCode = webNonce();
        endpoint.pairingExpiry = m_webClock.elapsed() + ControlPairingLifetimeMs;
        link.setFragment(QStringLiteral("pair=") + endpoint.pairingCode);
    }
    return link;
}

void SocketConnectionManager::newWebClientConnected(QTcpServer* server, bool phone)
{
    while (server->hasPendingConnections()) {
        auto* socket = server->nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        if (m_webClients >= 32) {
            httpError(socket, "503 Service Unavailable", "busy", "Too many HTTP connections.");
            continue;
        }
        ++m_webClients;
        socket->setReadBufferSize(16384);
        connect(socket, &QObject::destroyed, this, [this] { --m_webClients; });
        QTimer::singleShot(3000, socket, [socket] { socket->abort(); });
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer, phone] {
            if (socket->property("webRequestDone").toBool()) { socket->readAll(); return; }
            *buffer += socket->readAll();
            const int end = buffer->indexOf("\r\n\r\n");
            if (buffer->size() > 16384 || end > 8192 || (end < 0 && buffer->size() > 8192)) {
                socket->setProperty("webRequestDone", true);
                httpError(socket, "413 Payload Too Large", "too_large", "HTTP request is too large.");
                return;
            }
            if (end < 0) return;
            const auto lines = buffer->left(end).split('\n');
            const auto start = lines.value(0).trimmed().split(' ');
            QHash<QByteArray, QByteArray> headers;
            bool malformed = start.size() != 3 || (start.value(2) != "HTTP/1.1" && start.value(2) != "HTTP/1.0");
            for (int i = 1; i < lines.size(); ++i) {
                const int colon = lines[i].indexOf(':');
                const auto key = lines[i].left(colon).trimmed().toLower();
                if (colon <= 0 || headers.contains(key)) { malformed = true; break; }
                headers.insert(key, lines[i].mid(colon + 1).trimmed());
            }
            bool validLength = false;
            const int length = headers.value("content-length", "0").toInt(&validLength);
            if (malformed || !validLength || length < 0 || headers.contains("transfer-encoding")) {
                socket->setProperty("webRequestDone", true);
                httpError(socket, "400 Bad Request", "bad_request", "Malformed HTTP request.");
                return;
            }
            if (length > 8192) {
                socket->setProperty("webRequestDone", true);
                httpError(socket, "413 Payload Too Large", "too_large", "HTTP body is too large.");
                return;
            }
            if (buffer->size() < end + 4 + length) return;
            socket->setProperty("webRequestDone", true);
            const auto method = start.at(0);
            const auto path = start.at(1).split('?').value(0);
            if (method == "POST" && (path == "/api/v1/control" || path == "/api/v1/pair" ||
                                      path == "/api/v1/session/end")) {
                const auto origin = headers.value("origin");
                auto& endpoint = phone ? m_phoneWeb : m_localWeb;
                const auto authority = endpoint.url.authority(QUrl::FullyEncoded).toLatin1();
                if (headers.value("host").toLower() != authority.toLower() ||
                    (!origin.isEmpty() && origin != "http://" + authority)) {
                    httpError(socket, "403 Forbidden", "bad_origin", "Use the installed Web Control page.");
                    return;
                }
                if (headers.value("content-type").split(';').value(0).trimmed().toLower() != "application/json") {
                    httpError(socket, "415 Unsupported Media Type", "content_type", "Use application/json.");
                    return;
                }
                QJsonParseError error;
                const auto request = QJsonDocument::fromJson(buffer->mid(end + 4, length), &error);
                if (error.error != QJsonParseError::NoError || !request.isObject()) {
                    httpError(socket, "400 Bad Request", "invalid_json", "Send a JSON object.");
                    return;
                }
                const auto now = m_webClock.elapsed();
                pruneWebSessions(phone);
                // Cookies do not isolate ports. Name each project's cookie by port.
                const auto cookie = "DeltaWeb_" + QByteArray::number(endpoint.url.port()) + '=';
                const QByteArray cookieFlags = "; Path=/api/v1/; HttpOnly; SameSite=Strict; Max-Age=";
                const QByteArray success = R"({"version":1,"ok":true,"result":{}})";
                if (path == "/api/v1/pair") {
                    if (endpoint.pairingCode.isEmpty() || now >= endpoint.pairingExpiry ||
                        request.object().value("code").toString() != endpoint.pairingCode) {
                        httpError(socket, "401 Unauthorized", "pairing_expired",
                                  "This QR has expired or was already used. Scan a new QR.");
                        return;
                    }
                    if (endpoint.sessions.size() >= maxWebSessions) {
                        httpError(socket, "503 Service Unavailable", "too_many_sessions",
                                  "Disconnect another phone before pairing.");
                        return;
                    }
                    endpoint.pairingCode.clear();
                    const auto session = webNonce();
                    endpoint.sessions.insert(session, {now + sessionLifetimeSeconds * 1000, ++m_webSessionId,
                                                       webDeviceName(headers.value("user-agent")),
                                                       webPeerAddress(socket->peerAddress()),
                                                       QDateTime::currentDateTime()});
                    sendHttp(socket, "200 OK", "application/json", success,
                             "Set-Cookie: " + cookie + session.toLatin1() + cookieFlags +
                             QByteArray::number(sessionLifetimeSeconds) + "\r\n");
                    emit controlPairingRedeemed(phone);
                    if (phone)
                        notifyPhoneControl();
                    return;
                }
                QString session;
                for (const auto& part : headers.value("cookie").split(';')) {
                    const auto field = part.trimmed();
                    if (field.startsWith(cookie)) { session = QString::fromLatin1(field.mid(cookie.size())); break; }
                }
                if (path == "/api/v1/session/end") {
                    if (endpoint.sessions.remove(session)) {
                        emit controlSessionEnded(session);
                        if (phone)
                            notifyPhoneControl();
                    }
                    sendHttp(socket, "200 OK", "application/json", success,
                             "Set-Cookie: " + cookie + cookieFlags + "0\r\n");
                    return;
                }
                if (!endpoint.sessions.contains(session)) {
                    httpError(socket, "401 Unauthorized", "session_required", "Pair by scanning a new QR in Delta X Software.");
                    return;
                }
                const auto ticket = ++m_webTicket;
                m_webRequests.insert(ticket, socket);
                connect(socket, &QObject::destroyed, this, [this, ticket] { m_webRequests.remove(ticket); });
                emit controlRequest(ticket, request.object(), QDeadlineTimer(350, Qt::PreciseTimer).deadlineNSecs(), session);
                return;
            }
            if (method == "GET" && path == "/feeder") {
                sendHttp(socket, "308 Permanent Redirect", "text/plain", {}, "Location: /feeder/\r\n");
                return;
            }
            if (method == "GET" && (path == "/feeder/" || path == "/web/control-theme.css" || path == "/feeder/feeder.css" ||
                                    path == "/feeder/feeder.js" || path == "/feeder/feeder-physics.mjs" ||
                                    path == "/feeder/feeder-view.mjs" ||
                                    path == "/feeder/vendor/cannon-es-0.20.0.mjs" ||
                                    path == "/feeder/vendor/Cannon-LICENSE.txt")) {
                const auto asset = path == "/feeder/" ? QByteArray("/feeder/index.html") : path;
                const QByteArray mime = asset.endsWith(".css") ? "text/css; charset=utf-8" :
                                        (asset.endsWith(".js") || asset.endsWith(".mjs")) ?
                                            "application/javascript; charset=utf-8" :
                                        asset.endsWith(".txt") ? "text/plain; charset=utf-8" :
                                                               "text/html; charset=utf-8";
                QFile file(QStringLiteral(":") + QString::fromLatin1(asset));
                if (file.open(QIODevice::ReadOnly)) {
                    sendHttp(socket, "200 OK", mime, file.readAll(),
                             "Content-Security-Policy: default-src 'none'; script-src 'self'; "
                             "style-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n");
                    return;
                }
            }
            const bool legacyLocal = !phone && socket->peerAddress().isLoopback() &&
                QSettings().value(QStringLiteral("PluginSystem/EnableLegacyBlocklyServer"), false).toBool();
            if (method == "GET" && path == "/gscript" && legacyLocal) {
                sendHttp(socket, "200 OK", "text/plain; charset=utf-8", latestGscript.toUtf8());
                return;
            }
            if (method == "GET" && (path == "/" || (path == "/blockly" && legacyLocal))) {
                QFile file(path == "/" ? indexPath : resolveIndexFile(QStringLiteral("script-example/blockly/blockly.html")));
                if (file.open(QIODevice::ReadOnly)) {
                    sendHttp(socket, "200 OK", "text/html; charset=utf-8", file.readAll());
                    return;
                }
            }
            httpError(socket, "404 Not Found", "not_found", "Endpoint not found.");
        });
    }
}

void SocketConnectionManager::completeControlRequest(quint64 ticket, const QJsonObject& response)
{
    if (auto socket = m_webRequests.take(ticket); socket && socket->state() == QAbstractSocket::ConnectedState)
        sendHttp(socket, "200 OK", "application/json", QJsonDocument(response).toJson(QJsonDocument::Compact));
}

void SocketConnectionManager::newBlocklyClientConnected()
{
    QTcpSocket *socket = BlocklyServer->nextPendingConnection();
    connect(socket, &QTcpSocket::readyRead, [this, socket]() {
        QByteArray requestData = socket->readAll();
        QString request = QString::fromUtf8(requestData);

        qDebug() << "Blockly client request:" << request;

        if (request.startsWith("POST")) {
            int bodyStart = request.indexOf("\r\n\r\n");
            if (bodyStart != -1) {
                QString body = request.mid(bodyStart + 4);
                processWebPostData(body);

                QString httpResponse = "HTTP/1.1 200 OK\r\n";
                httpResponse += "Content-Type: text/plain\r\n";
                httpResponse += "Access-Control-Allow-Origin: *\r\n";
                httpResponse += "Access-Control-Allow-Methods: POST, GET, OPTIONS\r\n";
                httpResponse += "Access-Control-Allow-Headers: Content-Type\r\n";
                httpResponse += "Content-Length: 2\r\n";
                httpResponse += "\r\n";
                httpResponse += "OK";

                socket->write(httpResponse.toUtf8());
                socket->flush();
                socket->waitForBytesWritten();
            }
            socket->disconnectFromHost();
        }
        else if (request.startsWith("OPTIONS")) {
            QString httpResponse = "HTTP/1.1 200 OK\r\n";
            httpResponse += "Access-Control-Allow-Origin: *\r\n";
            httpResponse += "Access-Control-Allow-Methods: POST, GET, OPTIONS\r\n";
            httpResponse += "Access-Control-Allow-Headers: Content-Type\r\n";
            httpResponse += "Content-Length: 0\r\n";
            httpResponse += "\r\n";

            socket->write(httpResponse.toUtf8());
            socket->flush();
            socket->waitForBytesWritten();
            socket->disconnectFromHost();
        }
        else {
            QString httpResponse = "HTTP/1.1 200 OK\r\n";
            httpResponse += "Content-Type: text/plain\r\n";
            httpResponse += "Access-Control-Allow-Origin: *\r\n";
            httpResponse += "Content-Length: 17\r\n";
            httpResponse += "\r\n";
            httpResponse += "Blockly endpoint";
            socket->write(httpResponse.toUtf8());
            socket->flush();
            socket->waitForBytesWritten();
            socket->disconnectFromHost();
        }
    });
}

void SocketConnectionManager::setVisionSession(const QByteArray& token)
{
    if (visionSession == token)
        return;
    visionSession = token;
    if (primaryExternalVisionClient)
        primaryExternalVisionClient->abort();
}

void SocketConnectionManager::readFromClient() {
    QTcpSocket* senderSocket = static_cast<QTcpSocket*>(sender());
    if (!senderSocket)
        return;

    QByteArray& buffer = clientBuffers[senderSocket];
    buffer.append(senderSocket->readAll());
    if (buffer.size() > kMaxVisionMessageBytes * 2) {
        qWarning() << "Closing client with oversized input buffer";
        senderSocket->disconnectFromHost();
        return;
    }

    while (!buffer.isEmpty()) {
        const QByteArray registration = "ExternalVision DXV2" +
            (visionSession.isEmpty() ? QByteArray() : " " + visionSession) + '\n';
        const bool registered = externalVisionClients.contains(senderSocket);
        if (!registered && buffer.startsWith(registration)) {
            buffer.remove(0, registration.size());
            if (!registerExternalVisionClient(senderSocket))
                return;
            continue;
        }
        if (!registered && (registration.startsWith(buffer) ||
                            QByteArray("ExternalScript\n").startsWith(buffer) ||
                            QByteArray("DXV").startsWith(buffer)) &&
            !buffer.endsWith('\n'))
            return;
        if (!registered && (buffer.startsWith("ExternalVision ") ||
                            buffer.startsWith("ExternalScript\n") || buffer.startsWith("DXV"))) {
            senderSocket->write("Unsupported vision protocol. Register with ExternalVision DXV2.\n");
            senderSocket->disconnectFromHost();
            return;
        }

        if (registered) {
            const int newline = buffer.indexOf('\n');
            if (newline < 0 && buffer.size() < 128)
                return;
            const auto fields = buffer.left(newline >= 0 && newline < 128 ? newline : 0).split(' ');
            bool ok = false;
            const auto length = fields.value(1);
            const qint64 payloadSize = length.toLongLong(&ok);
            if (newline < 0 || newline >= 128 || fields.size() != 3 || fields[0] != "DXV2" ||
                fields[2] != "0" || !ok || payloadSize <= 0 || payloadSize > kMaxVisionMessageBytes ||
                !std::all_of(length.cbegin(), length.cend(), [](char c) { return c >= '0' && c <= '9'; })) {
                reportExternalVisionError(senderSocket, QStringLiteral("Expected DXV2 result header with zero binary length"));
                senderSocket->disconnectFromHost();
                return;
            }
            if (buffer.size() < newline + 1 + payloadSize)
                return;
            const QByteArray payload = buffer.mid(newline + 1, payloadSize);
            buffer.remove(0, newline + 1 + payloadSize);
            if (!processDetectionJson(senderSocket, payload, true))
                reportExternalVisionError(senderSocket, QStringLiteral("Rejected malformed DXV2 detector message"));
            continue;
        }
        const int jsonLength = completeJsonObjectLength(buffer);
        if (jsonLength == 0)
            return;
        if (jsonLength > 0) {
            const QByteArray payload = buffer.left(jsonLength).trimmed();
            buffer.remove(0, jsonLength);
            processDetectionJson(senderSocket, payload);
            continue;
        }

        QByteArray payload = buffer;
        buffer.clear();
        processClientPayload(senderSocket, payload);
    }
}

void SocketConnectionManager::processClientPayload(QTcpSocket* senderSocket, QByteArray data)
{

    // Apply a client name supplied as ClientName=<name>.
    if (data.startsWith("ClientName=")) {
        QString clientName = QString(data).split("=")[1];
        senderSocket->setObjectName(clientName);
        return;
    }

    // JSON object message: { "type": "objects", "list": [ {..}, ... ] }
    if (data.trimmed().startsWith("{")) {
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(data, &err);
        if (err.error == QJsonParseError::NoError && doc.isObject()) {
            QJsonObject obj = doc.object();
            if (obj.value("type").toString() == "objects" && obj.value("list").isArray()) {
                QJsonArray arr = obj.value("list").toArray();
                const QString listName = obj.value("listName").toString("#Objects");
                const QString coordinateSpace = obj.value("coordinateSpace")
                                                    .toString("image")
                                                    .trimmed()
                                                    .toLower();
                QList<QStringList> objects;
                QStringList blobStrings;
                for (const QJsonValue& v : arr) {
                    if (!v.isObject()) continue;
                    QJsonObject o = v.toObject();
                    int type = o.value("type").toInt();
                    double x = o.value("x").toDouble();
                    double y = o.value("y").toDouble();
                    double z = o.value("z").toDouble(0.0);
                    double w = o.value("w").toDouble();
                    double h = o.value("h").toDouble();
                    double angle = o.value("angle").toDouble();
                    bool isPicked = o.value("isPicked").toBool(false);
                    QStringList fields;
                    fields << QString::number(type)
                           << QString::number(x)
                           << QString::number(y)
                           << QString::number(z)
                           << QString::number(w)
                           << QString::number(h)
                           << QString::number(angle)
                           << (isPicked ? "1" : "0");
                    objects.append(fields);
                    QStringList imageFields;
                    imageFields << QString::number(type)
                                << QString::number(x)
                                << QString::number(y)
                                << QString::number(w)
                                << QString::number(h)
                                << QString::number(angle);
                    blobStrings << imageFields.join(",");
                }

                // Image-space detections must pass through the configured camera
                // mapping. Conveyor-space detections are already calibrated and
                // can be sent straight to tracking. Never emit both: doing so
                // creates duplicate tracks in two coordinate systems.
                if (coordinateSpace == "conveyor" || coordinateSpace == "world")
                    emit objectUpdated(listName, objects);
                else
                    emit blobUpdated(blobStrings);
                return;
            }
        }
    }

    // Locate the empty line between HTTP headers and body.
    int headerEnd = data.indexOf("\r\n\r\n") + 4;
    QByteArray body = data.mid(headerEnd);

    if (data.contains("POST"))
    {
        data = body;
        senderSocket->close();
        clients.removeOne(senderSocket);
    }

    QString decodedData = QString::fromUtf8(data);
    QString varName;
    QString value;
    if (extractAssignment(decodedData, varName, value)) {
        handleAssignment(varName, value);
    }
    else if (data.length() >= 2)
    {
        if (data.at(0) == '#')
        {
            QString value = VariableManager::instance().getVarScoped(ProjectName, QString(data).trimmed()).toString();
            senderSocket->write((value + "\n").toUtf8());
        }
    }
    else if (!data.isEmpty()) {
        // Call a function by its name using Qt's meta-object system
        QMetaObject::invokeMethod(this, data.trimmed().toStdString().c_str());
    }
}

bool SocketConnectionManager::processDetectionJson(QTcpSocket* socket, const QByteArray& json,
                                                    bool requireFrameMetadata)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;

    const QJsonObject root = document.object();
    if (!requireFrameMetadata && root.contains("protocol"))
        return false;  // Versioned detector traffic requires registration and framing.
    if (requireFrameMetadata && primaryExternalVisionClient != socket)
        return false;
    if (requireFrameMetadata &&
        (root.value("protocol").toString() != "DXV2" || root.value("schemaVersion").toDouble(-1) != 2))
        return false;
    const QString kind = root.value("type").toString();
    bool frameOk = false;
    bool requestOk = false;
    const quint64 frameId = jsonUInt64(root, "frameId", &frameOk);
    const quint64 requestId = jsonUInt64(root, "requestId", &requestOk);
    const int trackingId = root.value("trackingId").toInt(-2);
    if (requireFrameMetadata) {
        if (!frameOk || !frameId || !requestOk ||
            !(trackingId >= 0 || (trackingId == -1 && requestId == 0) ||
              (trackingId == VisionFrame::DetectionRequest && requestId != 0)))
            return false;
        if (kind != QStringLiteral("objects") && kind != QStringLiteral("error"))
            return false;
        const bool matches = pendingVisionKey == visionFrameKey(frameId, requestId, trackingId);
        if (!matches || pendingVisionRetired) {
            if (matches) {
                pendingVisionKey.clear();
                visionReplyDeadline->stop();
            }
            emit externalVisionReplyIgnored(frameId, requestId, trackingId,
                                           QStringLiteral("No active capture matches this reply"));
            return true;
        }
        if (kind == QStringLiteral("error")) {
            const QString detail = root.value("message").toString().trimmed();
            if (detail.isEmpty() || detail.size() > 1024)
                return false;
            pendingVisionKey.clear();
            visionReplyDeadline->stop();
            emit externalVisionFrameFailed(trackingId, frameId, requestId, detail);
            return true;
        }
    }
    if (kind != QStringLiteral("objects") || !root.value("list").isArray())
        return false;

    const QString coordinateSpace = root.value("coordinateSpace")
                                        .toString("image").trimmed().toLower();
    if (coordinateSpace != "image" && coordinateSpace != "conveyor" &&
        coordinateSpace != "world")
        return false;

    QVector<ObjectInfo> packetObjects;
    QList<QStringList> legacyObjects;
    QStringList legacyBlobs;
    QJsonArray objectList = root.value("list").toArray();
    const auto acceptedCount = objectList.size();
    const auto rejected = root.value("previewRejected");
    if (!rejected.isUndefined()) {
        if (!requireFrameMetadata || trackingId != -1 || coordinateSpace != "image" ||
            !rejected.isArray() || rejected.toArray().size() > 12)
            return false;
        for (const auto& candidate : rejected.toArray())
            objectList.append(candidate);
    }
    const auto failedMeasurements = root.value("measurementRejected");
    if (!failedMeasurements.isUndefined()) {
        if (!requireFrameMetadata || coordinateSpace != "image" || !failedMeasurements.isArray() ||
            failedMeasurements.toArray().size() > 64)
            return false;
        for (const auto& candidate : failedMeasurements.toArray()) {
            if (candidate.toObject().value("reason").toString().trimmed().isEmpty())
                return false;
            objectList.append(candidate);
        }
    }
    if (objectList.size() > kMaxDetectionObjects)
        return false;
    for (const QJsonValue& value : objectList) {
        if (!value.isObject())
            return false;
        const QJsonObject object = value.toObject();
        const QStringList required = { "x", "y", "w", "h", "angle" };
        for (const QString& key : required) {
            if (!object.value(key).isDouble() || !qIsFinite(object.value(key).toDouble()))
                return false;
        }
        if (!object.value("type").isDouble())
            return false;
        const double typeNumber = object.value("type").toDouble();
        if (!qIsFinite(typeNumber) || std::floor(typeNumber) != typeNumber ||
            typeNumber < std::numeric_limits<int>::min() ||
            typeNumber > std::numeric_limits<int>::max())
            return false;
        const int type = static_cast<int>(typeNumber);
        const double x = object.value("x").toDouble();
        const double y = object.value("y").toDouble();
        if (object.contains(QStringLiteral("z")) &&
            !object.value(QStringLiteral("z")).isDouble())
            return false;
        const double z = object.value("z").toDouble(0.0);
        const double width = object.value("w").toDouble();
        const double height = object.value("h").toDouble();
        const double angle = object.value("angle").toDouble();
        if (!qIsFinite(z) || width < 0.0 || height < 0.0)
            return false;
        const QJsonValue confidenceValue = object.value(QStringLiteral("confidence"));
        if (!confidenceValue.isUndefined() && !confidenceValue.isDouble())
            return false;
        const double confidence = confidenceValue.isUndefined()
            ? 1.0 : confidenceValue.toDouble(-1.0);
        if (!qIsFinite(confidence) || confidence < 0.0 || confidence > 1.0)
            return false;
        const QJsonValue labelValue = object.value(QStringLiteral("label"));
        if (!labelValue.isUndefined() && !labelValue.isString())
            return false;
        const QString label = labelValue.toString();
        if (label.size() > kMaxDetectorTextLength)
            return false;
        QString externalId;
        const QJsonValue externalIdValue = object.value(QStringLiteral("externalId"));
        if (externalIdValue.isString()) {
            externalId = externalIdValue.toString();
        } else if (externalIdValue.isDouble() &&
                   qIsFinite(externalIdValue.toDouble())) {
            externalId = QString::number(externalIdValue.toDouble(), 'g', 16);
        } else if (!externalIdValue.isUndefined() && !externalIdValue.isNull()) {
            return false;
        }
        if (externalId.size() > kMaxDetectorTextLength)
            return false;
        const QJsonValue pickedValue = object.value(QStringLiteral("isPicked"));
        if (!pickedValue.isUndefined() && !pickedValue.isBool())
            return false;
        const bool isPicked = pickedValue.toBool(false);
        const QJsonValue angleKnown = object.value(QStringLiteral("angleKnown"));
        if (!angleKnown.isUndefined() && !angleKnown.isBool())
            return false;
        packetObjects.append(ObjectInfo(-1, type, QVector3D(x, y, z),
                                        width, height, angle, isPicked, QVector3D(),
                                        QString(), 0, confidence, label, externalId));
        auto& observation = packetObjects.last();
        observation.angleKnown = angleKnown.toBool(true);
        observation.rejectionReason = object.value("reason").toString().left(96);
        if (!observation.rejectionReason.isEmpty() && packetObjects.size() <= acceptedCount)
            return false;
        const auto outline = object.value("outline");
        if (!outline.isUndefined()) {
            const auto vertices = outline.toArray();
            if (!requireFrameMetadata || coordinateSpace != "image" || vertices.size() < 3 ||
                vertices.size() > 128 || object.contains("corners"))
                return false;
            for (const auto& vertex : vertices) {
                QPointF point;
                if (!readImagePoint(vertex, point)) return false;
                observation.imageCorners << point;
            }
        }
        const auto corners = object.value(QStringLiteral("corners"));
        if (!corners.isUndefined()) {
            if (!requireFrameMetadata || coordinateSpace != "image" || corners.toArray().size() != 4)
                return false;
            for (const auto& vertex : corners.toArray()) {
                QPointF point;
                if (!readImagePoint(vertex, point))
                    return false;
                observation.imageCorners << point;
            }
            // The four successive turns must have the same orientation for a convex outline.
            double firstTurn = 0;
            for (int i = 0; i < 4; ++i) {
                const auto& quad = observation.imageCorners;
                const QPointF a = quad[(i + 1) % 4] - quad[i];
                const QPointF b = quad[(i + 2) % 4] - quad[(i + 1) % 4];
                const double turn = a.x() * b.y() - a.y() * b.x();
                if (!std::isfinite(turn) || turn == 0 || (i && ((turn > 0) != (firstTurn > 0))))
                    return false;
                if (i == 0)
                    firstTurn = turn;
            }
        }
        const auto heading = object.value(QStringLiteral("heading"));
        if (!heading.isUndefined()) {
            if (!requireFrameMetadata || coordinateSpace != "image")
                return false;
            observation.angleDirected = true;
            observation.angleKnown = !heading.isNull();
            observation.angle = 0;
            if (observation.angleKnown) {
                const auto endpoints = heading.toObject();
                QPointF head, tail;
                if (!readImagePoint(endpoints.value("head"), head) ||
                    !readImagePoint(endpoints.value("tail"), tail) || head == tail)
                    return false;
                observation.imageHeading = QLineF(tail, head);
                observation.angle = std::fmod(360.0 + qRadiansToDegrees(
                    std::atan2(head.y() - tail.y(), head.x() - tail.x())), 360.0);
            }
        }
        if (requireFrameMetadata)
            continue;
        legacyObjects.append({ QString::number(type), QString::number(x),
                               QString::number(y), QString::number(z),
                               QString::number(width), QString::number(height),
                               QString::number(angle), isPicked ? "1" : "0" });
        legacyBlobs.append(QStringList({ QString::number(type), QString::number(x),
                                        QString::number(y), QString::number(width),
                                        QString::number(height), QString::number(angle) }).join(','));
    }

    if (requireFrameMetadata) {
        VisionDetections detections;
        detections.frameId = frameId;
        detections.requestId = requestId;
        detections.trackingId = trackingId;
        detections.coordinateSpace = coordinateSpace;
        detections.objects = packetObjects.mid(0, acceptedCount);
        detections.previewRejected = packetObjects.mid(acceptedCount);
        const qint64 latencyMs = visionRoundTrip.elapsed();
        pendingVisionKey.clear();
        visionReplyDeadline->stop();
        emit externalDetectionsReceived(detections);
        emit externalVisionResultReceived(frameId, requestId, trackingId,
                                          acceptedCount, latencyMs);
        return true;
    }

    // Compatibility path for old detector clients. Correlated G-Script jobs
    // must use DXV2 metadata; legacy data remains useful for manual injection.
    const QString listName = root.value("listName").toString("#Objects");
    if (coordinateSpace == "conveyor" || coordinateSpace == "world")
        emit objectUpdated(listName, legacyObjects);
    else
        emit blobUpdated(legacyBlobs);
    return true;
}

void SocketConnectionManager::sendImageToImageClients(const QImage &image) {
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPG");

    for (QTcpSocket* client : clients) {
        if (client->objectName().contains("ImageClient")) {
            client->write("Image\n" + data);
            client->flush();
        }
    }
}

void SocketConnectionManager::processWebPostData(const QString& data)
{
    qDebug() << "Processing web POST data:" << data;
    
    // Process the POST data using the same logic as readFromClient
    QString varName;
    QString value;
    if (extractAssignment(data, varName, value)) {
        handleAssignment(varName, value);
    }
    else if (data.length() >= 2)
    {
        if (data.at(0) == '#')
        {
            QString value = VariableManager::instance().getVarScoped(ProjectName, QString(data)).toString();
            // For web POST, we don't send response back as it's HTTP request
            qDebug() << "Variable query result:" << value;
        }
    }
    else if (!data.isEmpty()) {
        // Call a function by its name using Qt's meta-object system
        QMetaObject::invokeMethod(this, data.trimmed().toStdString().c_str());
    }
}

void SocketConnectionManager::sendImageToImageClients(cv::Mat mat)
{
    if (imageSendingMethod == 0)
    {
        sendImageToExternalScript(mat);
    }
    else if (imageSendingMethod == 1)
    {
        std::vector<uchar> buf;
        cv::imencode(".png", mat, buf);
        QByteArray data(reinterpret_cast<const char*>(buf.data()), buf.size());
        for (QTcpSocket* client : clients) {
            if (client->isOpen() == false)
                continue;
            if (client->objectName().contains("ImageClient")) {
                client->write("Image\n" + data);
                client->flush();
            }
        }
    }
    else if (imageSendingMethod == 2)
    {
        sendImageAsJson(mat);
    }
}

void SocketConnectionManager::sendImageToExternalScript(cv::Mat input)
{
    for (QTcpSocket* client : clients) {
        if (client->isOpen() == false)
            continue;
        if (client->objectName().contains("ImageClient")) {

            if (client == NULL || input.empty())
                return;

            int paras[3];
            paras[0] = input.cols;
            paras[1] = input.rows;
            paras[2] = input.channels();

            int len = 3 * sizeof(int);

            client->write((char*)paras, len);

            int colByte = input.cols*input.channels() * sizeof(uchar);
            for (int i = 0; i < input.rows; i++)
            {
                char* data = (char*)input.ptr<uchar>(i); //first address of the i-th line
                int sedNum = 0;
                char buf[1024] = { 0 };

                while (sedNum < colByte)
                {
                    int sed = (1024 < colByte - sedNum) ? 1024 : (colByte - sedNum);
                    memcpy(buf, &data[sedNum], sed);
                    int SendSize = client->write(buf, sed);

                    if (SendSize == -1)
                        return;
                    sedNum += SendSize;
                }
            }
        }
    }

}

void SocketConnectionManager::updateLatestGscript(const QString& script)
{
    latestGscript = script;
}

void SocketConnectionManager::sendImageAsJson(cv::Mat mat)
{
    if (mat.empty())
        return;

    std::vector<uchar> buf;
    if (!cv::imencode(".jpg", mat, buf))
        return;

    QByteArray binary(reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()));
    QByteArray b64 = binary.toBase64();

    QJsonObject obj;
    obj.insert("type", "image");
    obj.insert("encoding", "jpg");
    obj.insert("width", mat.cols);
    obj.insert("height", mat.rows);
    obj.insert("channels", mat.channels());
    obj.insert("payload", QString::fromLatin1(b64));

    QJsonDocument doc(obj);
    QByteArray json = doc.toJson(QJsonDocument::Compact);

    for (QTcpSocket* client : clients) {
        if (!client || !client->isOpen())
            continue;
        if (client->objectName().contains("ImageClient")) {
            client->write("ImageJson\n");
            client->write(json);
            client->flush();
        }
    }
}

bool SocketConnectionManager::writeVisionMessage(QTcpSocket* socket, QJsonObject metadata,
                                                  const QByteArray& binary)
{
    if (!socket || !socket->isOpen())
        return false;
    metadata.insert("protocol", "DXV2");
    metadata.insert("schemaVersion", 2);
    const QByteArray json = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    if (json.size() > kMaxVisionMessageBytes || binary.size() > kMaxVisionMessageBytes ||
        socket->bytesToWrite() > kMaxSocketBacklogBytes)
        return false;
    const QByteArray prefix = "DXV2 " + QByteArray::number(json.size()) + ' ' +
                              QByteArray::number(binary.size()) + '\n' + json;
    if (socket->write(prefix) != prefix.size() ||
        (!binary.isEmpty() && socket->write(binary.constData(), binary.size()) != binary.size())) {
        socket->abort();  // A partial packet cannot be resumed on this stream.
        return false;
    }
    return true;
}

void SocketConnectionManager::sendVisionFrame(VisionFrame frame, int yoloConfidencePercent, QJsonObject pickRules)
{
    if (!frame.isValid()) {
        emit externalVisionFrameFailed(frame.trackingId, frame.frameId, frame.requestId,
                                       QStringLiteral("Invalid camera frame"));
        return;
    }

    QTcpSocket* detector = primaryExternalVisionClient.data();
    if (!detector || !detector->isOpen()) {
        emit externalVisionFrameFailed(
            frame.trackingId, frame.frameId, frame.requestId,
            QStringLiteral("External Vision detector is not connected"));
        return;
    }

    if (!pendingVisionKey.isEmpty()) {
        emit externalVisionFrameFailed(frame.trackingId, frame.frameId, frame.requestId,
                                       QStringLiteral("External detector is still processing the previous image"));
        return;
    }

    std::vector<uchar> encoded;
    if (!cv::imencode(".jpg", frame.image, encoded)) {
        emit externalVisionFrameFailed(frame.trackingId, frame.frameId, frame.requestId,
                                       QStringLiteral("Could not encode camera frame as JPEG"));
        return;
    }
    const QByteArray binary = QByteArray::fromRawData(reinterpret_cast<const char*>(encoded.data()),
                                                       encoded.size());

    QJsonObject object;
    object.insert("type", "image");
    object.insert("frameId", QString::number(frame.frameId));
    object.insert("requestId", QString::number(frame.requestId));
    object.insert("trackingId", frame.trackingId);
    object.insert("capturedAtMonotonicNs", QString::number(frame.capturedAtMonotonicNs));
    object.insert("source", frame.source);
    object.insert("encoding", "jpg");
    object.insert("width", frame.image.cols);
    object.insert("height", frame.image.rows);
    object.insert("channels", frame.image.channels());

    if (yoloConfidencePercent >= 0) {
        if (!pickRules.isEmpty())
            object.insert("pickRules", pickRules);
        object.insert("minConfidence", yoloConfidencePercent / 100.0);
        if (frame.trackingId == -1 && frame.requestId == 0)
            object.insert("previewConfidenceFloor", 0.10);
    }

    if (!writeVisionMessage(detector, object, binary)) {
        emit externalVisionFrameFailed(
            frame.trackingId, frame.frameId, frame.requestId,
            QStringLiteral("External Vision detector is too slow or disconnected"));
        return;
    }

    pendingVisionKey = visionFrameKey(frame.frameId, frame.requestId, frame.trackingId);
    pendingVisionRetired = false;
    visionRoundTrip.start();
    visionReplyDeadline->start();
    emit externalVisionFrameSent(frame.frameId, frame.requestId, frame.trackingId,
                                 binary.size());
}

void SocketConnectionManager::retireVisionFrame(quint64 frameId, quint64 requestId, int trackingId)
{
    // A cancelled capture stops accepting results, but the worker still owns
    // its image until it replies or the transport deadline closes the session.
    if (pendingVisionKey == visionFrameKey(frameId, requestId, trackingId))
        pendingVisionRetired = true;
}

bool SocketConnectionManager::extractAssignment(const QString &data, QString &varName, QString &value) const
{
    int index = data.indexOf('=');
    if (index <= 0)
        return false;

    varName = data.left(index).trimmed();
    value = data.mid(index + 1);
    return !varName.isEmpty();
}

void SocketConnectionManager::handleAssignment(const QString &varName, QString value)
{
    QString processedValue = value;
    if (varName.contains("GScriptEditor"))
    {
        processedValue.replace("\r\n", "\n");
    }
    else
    {
        processedValue = processedValue.trimmed();
    }

    const bool remoteControlEnabled = VariableManager::instance().getVarScoped(
        ProjectName, QStringLiteral("Network.AllowLegacyRemoteControl"), false).toBool();

    if (varName.contains("Objects"))
    {
        QList<QStringList> objects;
        QStringList objectsString = processedValue.split(";");
        for (int i = 0; i < objectsString.size(); i++)
        {
            QStringList objectString = objectsString[i].split(",");
            objects.append(objectString);
        }

        emit objectUpdated(varName, objects);
    }
    else if (varName.contains("Blobs") || varName.contains("Object"))
    {
        QStringList blobs = processedValue.split(";");
        emit blobUpdated(blobs);
    }
    else if (varName.contains("GScriptEditor"))
    {
        if (!remoteControlEnabled) {
            emit remoteControlRejected(QStringLiteral("GScriptEditor"),
                                       QStringLiteral("Legacy remote control is disabled"));
            return;
        }
        latestGscript = processedValue;
        emit gscriptEditorReceived(processedValue);
    }
    else if (varName.contains("GScript"))
    {
        if (!remoteControlEnabled) {
            emit remoteControlRejected(QStringLiteral("GScript"),
                                       QStringLiteral("Legacy remote execution is disabled"));
            return;
        }
        emit gcodeReceived(processedValue);
    }
    else if (varName.contains("Event"))
    {
        if (!remoteControlEnabled) {
            emit remoteControlRejected(QStringLiteral("Event"),
                                       QStringLiteral("Legacy remote control is disabled"));
            return;
        }
        QStringList values = processedValue.split(",");
        if (values.size() >= 3)
        {
            emit eventReceived(values.at(0).trimmed(), values.at(1).trimmed(), values.at(2).trimmed());
        }
    }
    else
    {
        if (!remoteControlEnabled) {
            emit remoteControlRejected(QStringLiteral("VariableWrite"),
                                       QStringLiteral("Legacy remote variable writes are disabled"));
            return;
        }
        QString normalizedName = varName;
        normalizedName.replace("#", "");
        VariableManager::instance().updateVarScoped(ProjectName, normalizedName, processedValue);
        emit variableChanged(normalizedName, processedValue);
    }
}

bool SocketConnectionManager::startBlocklyServer(quint16 startPort)
{
    if (!BlocklyServer)
        return false;

    for (int i = 0; i < 10; ++i) {
        quint16 tryPort = startPort + i;
        if (BlocklyServer->listen(QHostAddress(hostAddress), tryPort)) {
            blocklyPort = tryPort;
            return true;
        }
    }

    blocklyPort = 0;
    return false;
}
