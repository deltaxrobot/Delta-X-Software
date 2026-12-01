#include "SocketConnectionManager.h"
#include "HttpRequestParser.h"
#include <QTimer>
#include <memory>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QThread>
#include <QUrl>
#include <QSettings>
#include <QtMath>
#include <algorithm>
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
    delete Server;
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

QList<QPair<QString, QString>> SocketConnectionManager::webControlAddresses()
{
    QList<QPair<QString, QString>> physical, other;
    QSet<QString> seen;
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack))
            continue;

        auto& addresses = interface.type() == QNetworkInterface::Wifi ||
                          interface.type() == QNetworkInterface::Ethernet ? physical : other;
        for (const auto& entry : interface.addressEntries()) {
            const auto ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol ||
                ip.isLoopback() || ip.isLinkLocal() || ip == QHostAddress::AnyIPv4)
                continue;
            const auto host = ip.toString();
            if (!seen.contains(host)) {
                addresses.append({interface.humanReadableName(), host});
                seen.insert(host);
            }
        }
    }
    physical.append(other);
    return physical;
}

SocketConnectionManager::SocketConnectionManager(const QString &address, int port, QObject *parent)
    : QObject(parent), hostAddress(address), port(port) {

    externalVisionClock.start();
    m_socketApi = new SocketControlApi(this);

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
    { QWriteLocker lock(&endpointLock); endpointSnapshot = {hostAddress, Server->serverPort()}; }

    m_webControl = new WebControlServer(this);
    WebServer = m_webControl->server();
    m_webAdvertisedHost = "127.0.0.1";
    bool result = m_webControl->listen(QHostAddress::LocalHost);
    qDebug() << "Create web server: " << result;
    connect(m_webControl, &WebControlServer::legacyRequest, this,
        [this](QTcpSocket* socket, const QByteArray& method, const QByteArray& target, const QByteArray& body) {
            const bool enabled = VariableManager::instance().getVarScoped(ProjectName,"Network.AllowLegacyRemoteControl",false).toBool();
            if (!enabled) { respondHttp(socket,403,"Legacy remote control is disabled"); return; }
            if (method == "POST") { processWebPostData(QString::fromUtf8(body)); respondHttp(socket,200,"OK"); return; }
            if (target.split('?').first() == "/gscript") { respondHttp(socket,200,latestGscript.toUtf8()); return; }
            QFile file(resolveIndexFile("script-example/blockly/blockly.html"));
            if (!file.open(QIODevice::ReadOnly)) { respondHttp(socket,404,"File not found"); return; }
            respondHttp(socket,200,file.readAll(),"text/html; charset=utf-8");
        });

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

void SocketConnectionManager::openWebControl()
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!WebServer->isListening()) {
        if (!m_webControl->listen(QHostAddress::LocalHost)) {
            reportWebControl(WebServer->errorString());
            return;
        }
        m_webAdvertisedHost = "127.0.0.1";
        m_webControl->resetAccess();
    }
    reportWebControl();
}

void SocketConnectionManager::openWebControlPairing()
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (WebServer->isListening() && WebServer->serverAddress() == QHostAddress::AnyIPv4) {
        const auto addresses = webControlAddresses();
        const auto current = std::find_if(addresses.cbegin(), addresses.cend(),
            [this](const auto& address) { return address.second == m_webAdvertisedHost; });
        if (current != addresses.cend()) {
            reportWebControl();
            return;
        }
    }
    configureWebControl(true);
}

void SocketConnectionManager::reportWebControl(const QString& error)
{
    emit webControlReady(WebServer->isListening() ? m_webControl->accessUrl(m_webAdvertisedHost) : QUrl(),
                         error);
}

void SocketConnectionManager::configureWebControl(bool lan)
{
    Q_ASSERT(QThread::currentThread() == thread());
    QString host = "127.0.0.1";
    QString notice;
    if (lan) {
        const auto addresses = webControlAddresses();
        if (addresses.isEmpty()) {
            lan = false;
            notice = "Connect this computer to Wi-Fi or Ethernet, then enable Phone access.";
        } else {
            host = addresses.first().second;
        }
    }
    const QHostAddress address(lan ? QHostAddress::AnyIPv4 : QHostAddress::LocalHost);
    const auto previousAddress = WebServer->serverAddress();
    const auto previousPort = WebServer->serverPort();
    if (WebServer->isListening() && address == previousAddress && host == m_webAdvertisedHost) {
        reportWebControl(notice);
        return;
    }
    if (!m_webControl->listen(address, previousPort ? previousPort : 5000)) {
        const auto error = WebServer->errorString();
        if (previousPort)
            m_webControl->listen(previousAddress, previousPort);
        reportWebControl(error);
        return;
    }
    m_webAdvertisedHost = host;
    m_webControl->resetAccess();
    reportWebControl(notice);
}

void SocketConnectionManager::setWebControlHost(QString host)
{
    Q_ASSERT(QThread::currentThread() == thread());
    const auto addresses = webControlAddresses();
    const auto chosen = std::find_if(addresses.cbegin(), addresses.cend(),
        [&host](const auto& address) { return address.second == host; });
    if (chosen == addresses.cend() || WebServer->serverAddress() != QHostAddress::AnyIPv4) {
        reportWebControl("Enable Phone access and select a current computer address.");
        return;
    }
    m_webAdvertisedHost = chosen->second;
    m_webControl->resetAccess();
    reportWebControl();
}

void SocketConnectionManager::resetWebAccess()
{
    m_webControl->resetAccess(); openWebControl();
}

void SocketConnectionManager::setImageSendingMethod(int method)
{
    Q_ASSERT(QThread::currentThread() == thread());
    imageSendingMethod = qBound(0, method, 2);
}

void SocketConnectionManager::shutdown()
{
    Q_ASSERT(QThread::currentThread() == thread());
    Server->close(); m_webControl->shutdown(); BlocklyServer->close();
    for (auto* socket : findChildren<QTcpSocket*>()) socket->abort();
}

bool SocketConnectionManager::Connect(QString address, int port)
{
    hostAddress = address;
    for (int i = 0; i < 10; i++)
    {
        bool isSuccess = Server->listen(QHostAddress(hostAddress), port + i);
        if (isSuccess == true)
        {
            connect(Server, &QTcpServer::newConnection, this, &SocketConnectionManager::newClientConnected, Qt::UniqueConnection);
            return true;
        }
    }

    return false;
}

void SocketConnectionManager::configureSocketAccess(bool lan, QString mode, QString selectedAddress)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!QStringList{"read", "write", "control"}.contains(mode)) {
        emit socketAccessChanged("Invalid access mode."); return;
    }
    const QString address = lan ? (selectedAddress.isEmpty() ? printLocalIpAddresses() : selectedAddress) : QStringLiteral("127.0.0.1");
    if (lan) {
        bool local = false;
        for (const auto& interface : QNetworkInterface::allInterfaces()) {
            if (!interface.flags().testFlag(QNetworkInterface::IsUp) || interface.flags().testFlag(QNetworkInterface::IsLoopBack)) continue;
            for (const auto& entry : interface.addressEntries())
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.ip().toString() == address) local = true;
        }
        if (!local) { emit socketAccessChanged("Select a current computer network address."); return; }
    }
    if (lan && address == "127.0.0.1") { emit socketAccessChanged("Connect to Wi-Fi or Ethernet first."); return; }
    const auto previous = Server->serverAddress();
    const auto previousPort = Server->serverPort();
    Server->close();
    if (!Server->listen(QHostAddress(address), previousPort)) {
        const auto error = Server->errorString();
        if (previousPort && !previous.isNull()) Server->listen(previous, previousPort);
        { QWriteLocker lock(&endpointLock); endpointSnapshot = {previous.toString(), Server->serverPort()}; }
        emit socketAccessChanged(error); return;
    }
    hostAddress = address;
    { QWriteLocker lock(&endpointLock); endpointSnapshot = {address, Server->serverPort()}; }
    // Revoke all old sessions and external vision clients when access changes.
    m_socketApi->configure(mode);
    const auto previousClients = clients;
    for (auto* socket : previousClients) socket->disconnectFromHost();
    emit socketAccessChanged({});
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
    if (!clientSocket) return;
    if (clients.size() >= 64) { clientSocket->abort(); clientSocket->deleteLater(); return; }
    clientSocket->setReadBufferSize(2 * kMaxVisionMessageBytes);
    clients.append(clientSocket);

    connect(clientSocket, &QTcpSocket::readyRead, this, &SocketConnectionManager::readFromClient);

    // Remove a destroyed client from the list.
    connect(clientSocket, &QTcpSocket::disconnected, this, [this, clientSocket]() {
        unregisterExternalVisionClient(clientSocket);
        m_socketApi->remove(clientSocket);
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

void SocketConnectionManager::respondHttp(QTcpSocket* socket, int status,
                                          const QByteArray& body, const QByteArray& contentType)
{
    const QByteArray reason = status == 200 ? "OK" : status == 404 ? "Not Found" :
        status == 408 ? "Request Timeout" : status == 413 ? "Payload Too Large" :
        status == 431 ? "Request Header Fields Too Large" : status == 405 ? "Method Not Allowed" :
        status == 411 ? "Length Required" : "Bad Request";
    socket->write("HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n"
                  "Connection: close\r\nContent-Type: " + contentType + "\r\n"
                  "Access-Control-Allow-Origin: *\r\n"
                  "Access-Control-Allow-Methods: POST, GET, OPTIONS\r\n"
                  "Access-Control-Allow-Headers: Content-Type\r\nContent-Length: " +
                  QByteArray::number(body.size()) + "\r\n\r\n" + body);
    // Qt drains pending writes before disconnecting. Never block the input worker.
    socket->disconnectFromHost();
}

void SocketConnectionManager::attachHttpClient(QTcpSocket* socket, bool blockly)
{
    if (!socket) return;
    socket->setReadBufferSize(HttpRequestParser::MaxHeaderBytes + HttpRequestParser::MaxBodyBytes + 1);
    auto request = std::make_shared<HttpRequestParser>();
    auto* deadline = new QTimer(socket);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, this, [this, socket] {
        socket->setProperty("httpResponded", true);
        respondHttp(socket, 408, "Request timed out");
        // A peer that does not read must not keep a timed-out socket alive.
        QTimer::singleShot(1000, socket, [socket] { socket->abort(); });
    });
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, this, [this, socket, request, deadline, blockly] {
        if (socket->property("httpResponded").toBool()) return;
        const auto state = request->append(socket->readAll());
        if (state == HttpRequestParser::State::Pending) return;
        socket->setProperty("httpResponded", true);
        deadline->stop();
        // Also bound the lifetime of a peer that stops consuming a response.
        QTimer::singleShot(10000, socket, [socket] { socket->abort(); });
        if (state == HttpRequestParser::State::Rejected) {
            respondHttp(socket, request->statusCode, "Invalid request"); return;
        }
        if (request->method == "POST") {
            processWebPostData(QString::fromUtf8(request->body));
            respondHttp(socket, 200, "OK"); return;
        }
        if (request->method == "OPTIONS") { respondHttp(socket, 200, {}); return; }
        if (blockly) { respondHttp(socket, 200, "Blockly endpoint"); return; }
        const auto target = request->target.split('?').first();
        if (target == "/gscript") { respondHttp(socket, 200, latestGscript.toUtf8()); return; }
        const QString path = target.startsWith("/blockly")
            ? resolveIndexFile(QStringLiteral("script-example/blockly/blockly.html")) : indexPath;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            respondHttp(socket, 404, "File not found"); return;
        }
        const auto html = QString::fromUtf8(file.readAll()).replace("127.0.0.1", hostAddress).toUtf8();
        respondHttp(socket, 200, html, "text/html; charset=utf-8");
    });
    deadline->start(10000);
}
void SocketConnectionManager::newWebClientConnected()
{
    while (WebServer->hasPendingConnections()) attachHttpClient(WebServer->nextPendingConnection(), false);
}
void SocketConnectionManager::newBlocklyClientConnected()
{
    while (BlocklyServer->hasPendingConnections()) attachHttpClient(BlocklyServer->nextPendingConnection(), true);
}

void SocketConnectionManager::readFromClient() {
    QTcpSocket* senderSocket = static_cast<QTcpSocket*>(sender());
    if (!senderSocket)
        return;

    if (senderSocket->property("socketControlApi").toBool()) {
        m_socketApi->consume(senderSocket, senderSocket->readAll()); return;
    }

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
        const QByteArray controlPrefix("DXS1 ");
        if (controlPrefix.startsWith(buffer) && buffer.size() < controlPrefix.size()) return;
        if (buffer.startsWith(controlPrefix)) {
            if (externalVisionClients.contains(senderSocket)) { senderSocket->abort(); return; }
            senderSocket->setProperty("socketControlApi", true);
            senderSocket->setReadBufferSize(2 * SocketControlApi::MaxMessageBytes + 64);
            const auto input = buffer; buffer.clear();
            m_socketApi->consume(senderSocket, input); return;
        }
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
    const int trackingId = root.value("trackingId").toInt(-1);
    if (requireFrameMetadata && frameOk && frameId != 0 && requestOk && trackingId >= 0) {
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
    Q_ASSERT(QThread::currentThread() == thread());
    if (input.empty() || input.depth() != CV_8U || input.total() * input.elemSize() > kMaxVisionMessageBytes) return;
    const int dimensions[] = {input.cols, input.rows, input.channels()};
    for (auto* client : std::as_const(clients)) {
        if (!client || !client->isOpen() || client->objectName() != "ImageClient" ||
            client->bytesToWrite() > kMaxSocketBacklogBytes) continue;
        if (client->write(reinterpret_cast<const char*>(dimensions), sizeof dimensions) != sizeof dimensions) continue;
        for (int row = 0; row < input.rows; ++row) {
            const qint64 bytes = input.cols * input.elemSize();
            if (client->write(reinterpret_cast<const char*>(input.ptr(row)), bytes) != bytes) break;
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
