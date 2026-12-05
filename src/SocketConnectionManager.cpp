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

quint64 jsonUInt64(const QJsonObject& object, const QString& key, bool* ok)
{
    const QJsonValue value = object.value(key);
    bool converted = false;
    quint64 result = 0;
    if (value.isString())
        result = value.toString().toULongLong(&converted);
    else if (value.isDouble()) {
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

    externalVisionClock.start();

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

bool SocketConnectionManager::registerExternalVisionClient(QTcpSocket* socket,
                                                            const QString& protocol)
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
        error.insert(QStringLiteral("protocol"), QStringLiteral("DXV1"));
        error.insert(QStringLiteral("message"),
                     QStringLiteral("Another External Vision detector is already active"));
        writeFramedJson(socket, error);
        socket->disconnectFromHost();
        return false;
    }

    socket->setObjectName(QStringLiteral("ExternalVisionClient"));
    socket->setProperty("externalVisionProtocol", protocol);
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
        pendingVisionFrames.clear();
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
    error.insert(QStringLiteral("protocol"), QStringLiteral("DXV1"));
    error.insert(QStringLiteral("message"), message);
    writeFramedJson(socket, error);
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
            if (method == "GET" && (path == "/feeder/" || path == "/feeder/feeder.css" ||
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
        const QByteArray registrationLine("ExternalVision DXV1\n");
        const QByteArray legacyRegistrationLine("ExternalScript\n");
        const QByteArray framedPrefix("DXV1 ");
        if ((registrationLine.startsWith(buffer) && buffer.size() < registrationLine.size()) ||
            (legacyRegistrationLine.startsWith(buffer) &&
             buffer.size() < legacyRegistrationLine.size()) ||
            (framedPrefix.startsWith(buffer) && buffer.size() < framedPrefix.size())) {
            // TCP may split even a short protocol prefix across packets.
            return;
        }

        if (buffer.startsWith(registrationLine)) {
            buffer.remove(0, registrationLine.size());
            if (!registerExternalVisionClient(senderSocket, QStringLiteral("DXV1")))
                return;
            continue;
        }

        if (buffer.startsWith("ExternalScript\n")) {
            buffer.remove(0, QByteArray("ExternalScript\n").size());
            if (!registerExternalVisionClient(senderSocket, QStringLiteral("DXV1-legacy-handshake")))
                return;
            continue;
        }

        if (buffer.startsWith("DXV1 ")) {
            if (!externalVisionClients.contains(senderSocket) &&
                !registerExternalVisionClient(senderSocket, QStringLiteral("DXV1-implicit")))
                return;
            const int newline = buffer.indexOf('\n');
            if (newline < 0)
                return;
            bool ok = false;
            const qint64 payloadSize = buffer.mid(5, newline - 5).trimmed().toLongLong(&ok);
            if (!ok || payloadSize < 0 || payloadSize > kMaxVisionMessageBytes) {
                qWarning() << "Invalid DXV1 payload length";
                senderSocket->disconnectFromHost();
                return;
            }
            if (buffer.size() < newline + 1 + payloadSize)
                return;
            const QByteArray payload = buffer.mid(newline + 1, payloadSize);
            buffer.remove(0, newline + 1 + payloadSize);
            if (!processDetectionJson(senderSocket, payload, true))
                reportExternalVisionError(senderSocket,
                                          QStringLiteral("Rejected malformed DXV1 detector message"));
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

    if (data.startsWith("ExternalVision DXV1\n")) {
        registerExternalVisionClient(senderSocket, QStringLiteral("DXV1"));
        return;
    }

    if (data.startsWith("ExternalScript\n")) {
        registerExternalVisionClient(senderSocket, QStringLiteral("DXV1-legacy-handshake"));
        return;
    }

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
    if (requireFrameMetadata && primaryExternalVisionClient != socket)
        return false;
    if (root.contains(QStringLiteral("protocol")) &&
        root.value(QStringLiteral("protocol")).toString() != QStringLiteral("DXV1"))
        return false;
    if (root.contains(QStringLiteral("schemaVersion"))) {
        const QJsonValue schema = root.value(QStringLiteral("schemaVersion"));
        if (!schema.isDouble() || schema.toDouble() != 1.0)
            return false;
    }
    if (root.value("type").toString() != QStringLiteral("objects") ||
        !root.value("list").isArray())
        return false;

    const QString coordinateSpace = root.value("coordinateSpace")
                                        .toString("image").trimmed().toLower();
    if (coordinateSpace != "image" && coordinateSpace != "conveyor" &&
        coordinateSpace != "world")
        return false;

    QVector<ObjectInfo> packetObjects;
    QList<QStringList> legacyObjects;
    QStringList legacyBlobs;
    const QJsonArray objectList = root.value("list").toArray();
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
        packetObjects.append(ObjectInfo(-1, type, QVector3D(x, y, z),
                                        width, height, angle, isPicked, QVector3D(),
                                        QString(), 0, confidence, label, externalId));
        legacyObjects.append({ QString::number(type), QString::number(x),
                               QString::number(y), QString::number(z),
                               QString::number(width), QString::number(height),
                               QString::number(angle), isPicked ? "1" : "0" });
        legacyBlobs.append(QStringList({ QString::number(type), QString::number(x),
                                        QString::number(y), QString::number(width),
                                        QString::number(height), QString::number(angle) }).join(','));
    }

    bool frameOk = false;
    bool requestOk = false;
    const quint64 frameId = jsonUInt64(root, "frameId", &frameOk);
    const quint64 requestId = jsonUInt64(root, "requestId", &requestOk);
    const int trackingId = root.value("trackingId").toInt(-2);
    if (requireFrameMetadata && frameOk && frameId != 0 && requestOk &&
        (trackingId >= 0 || (trackingId == -1 && requestId == 0) ||
         (trackingId == VisionFrame::DetectionRequest && requestId != 0))) {
        VisionDetections detections;
        detections.frameId = frameId;
        detections.requestId = requestId;
        detections.trackingId = trackingId;
        detections.coordinateSpace = coordinateSpace;
        detections.objects = packetObjects;
        const QString key = visionFrameKey(frameId, requestId, trackingId);
        qint64 latencyMs = -1;
        const auto pending = pendingVisionFrames.find(key);
        if (pending != pendingVisionFrames.end()) {
            latencyMs = externalVisionClock.elapsed() - pending.value();
            pendingVisionFrames.erase(pending);
        }
        emit externalDetectionsReceived(detections);
        emit externalVisionResultReceived(frameId, requestId, trackingId,
                                          packetObjects.size(), latencyMs);
        return true;
    }

    if (requireFrameMetadata)
        return false;

    // Compatibility path for old detector clients. Correlated G-Script jobs
    // must use DXV1 metadata; legacy data remains useful for manual injection.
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

bool SocketConnectionManager::writeFramedJson(QTcpSocket* socket, const QJsonObject& object)
{
    if (!socket || !socket->isOpen())
        return false;
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (payload.size() > kMaxVisionMessageBytes || socket->bytesToWrite() > kMaxSocketBacklogBytes) {
        qWarning() << "Dropping vision frame for slow image client" << socket->peerAddress();
        return false;
    }
    const QByteArray wire = "DXV1 " + QByteArray::number(payload.size()) + "\n" + payload;
    return socket->write(wire) == wire.size();
}

void SocketConnectionManager::sendVisionFrame(VisionFrame frame)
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

    std::vector<uchar> encoded;
    if (!cv::imencode(".jpg", frame.image, encoded)) {
        emit externalVisionFrameFailed(frame.trackingId, frame.frameId, frame.requestId,
                                       QStringLiteral("Could not encode camera frame as JPEG"));
        return;
    }
    const QByteArray binary(reinterpret_cast<const char*>(encoded.data()),
                            static_cast<int>(encoded.size()));

    QJsonObject object;
    object.insert("type", "image");
    object.insert("protocol", "DXV1");
    object.insert("schemaVersion", 1);
    object.insert("frameId", QString::number(frame.frameId));
    object.insert("requestId", QString::number(frame.requestId));
    object.insert("trackingId", frame.trackingId);
    object.insert("capturedAtMonotonicNs", QString::number(frame.capturedAtMonotonicNs));
    object.insert("source", frame.source);
    object.insert("encoding", "jpg");
    object.insert("width", frame.image.cols);
    object.insert("height", frame.image.rows);
    object.insert("channels", frame.image.channels());
    object.insert("payload", QString::fromLatin1(binary.toBase64()));

    if (!writeFramedJson(detector, object)) {
        emit externalVisionFrameFailed(
            frame.trackingId, frame.frameId, frame.requestId,
            QStringLiteral("External Vision detector is too slow or disconnected"));
        return;
    }

    if (pendingVisionFrames.size() > 128)
        pendingVisionFrames.clear();
    pendingVisionFrames.insert(visionFrameKey(frame.frameId, frame.requestId,
                                              frame.trackingId),
                               externalVisionClock.elapsed());
    emit externalVisionFrameSent(frame.frameId, frame.requestId, frame.trackingId,
                                 binary.size());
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
