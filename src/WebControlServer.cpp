#include "WebControlServer.h"
#include "HttpRequestParser.h"
#include <QTimer>
#include <QUuid>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <cmath>
#include <memory>

WebControlServer::WebControlServer(QObject* parent) : QObject(parent), m_server(new QTcpServer(this))
{
    resetAccess();
    connect(m_server, &QTcpServer::newConnection, this, &WebControlServer::accept);
}

qint64 WebControlServer::monotonicMs()
{
    QElapsedTimer clock; clock.start(); return clock.msecsSinceReference();
}

bool WebControlServer::listen(const QHostAddress& address, quint16 firstPort)
{
    m_server->close();
    for (int i = 0; i < (firstPort ? 32 : 1); ++i)
        if (m_server->listen(address, firstPort ? quint16(firstPort + i) : 0)) return true;
    return false;
}

QUrl WebControlServer::accessUrl(const QString& host) const
{
    QUrl url; url.setScheme("http"); url.setHost(host); url.setPort(m_server->serverPort());
    url.setFragment("access=" + QString::fromLatin1(m_token)); return url;
}

void WebControlServer::resetAccess()
{
    ++m_generation;
    m_token = (QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128)).toLatin1();
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->socket) error(it->socket, 401, it->action ? "Access reset. Outcome unknown; check the cell before repeating." : "Access reset. Open the new desktop link.");
        if (it->timeout) it->timeout->deleteLater();
    }
    m_pending.clear(); m_results.clear(); m_resultOrder.clear(); m_sequences.clear();
}

void WebControlServer::shutdown()
{
    m_server->close(); resetAccess();
    for (auto* socket : findChildren<QTcpSocket*>()) socket->abort();
}

void WebControlServer::reply(QTcpSocket* socket, int status, const QByteArray& body, const QByteArray& type)
{
    if (!socket || socket->state() == QAbstractSocket::UnconnectedState) return;
    const QHash<int, QByteArray> reasons{{200,"OK"},{400,"Bad Request"},{401,"Unauthorized"},
        {403,"Forbidden"},{404,"Not Found"},{405,"Method Not Allowed"},{408,"Request Timeout"},
        {409,"Conflict"},{413,"Payload Too Large"},{429,"Too Many Requests"},{431,"Request Header Fields Too Large"},
        {503,"Service Unavailable"},{504,"Gateway Timeout"}};
    socket->write("HTTP/1.1 " + QByteArray::number(status) + " " + reasons.value(status,"Error") +
        "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "Referrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\n"
        "Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self'; "
        "img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'\r\n"
        "Content-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
    QTimer::singleShot(1000, socket, [socket] { socket->abort(); });
}

void WebControlServer::error(QTcpSocket* socket, int status, const QString& message)
{
    reply(socket, status, QJsonDocument(QJsonObject{{"ok",false},{"message",message}}).toJson(QJsonDocument::Compact));
}

void WebControlServer::accept()
{
    while (m_server->hasPendingConnections()) {
        auto* socket = m_server->nextPendingConnection();
        if (!socket) continue;
        socket->setParent(this);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        if (m_connections >= 32) { error(socket,429,"Too many connections."); continue; }
        ++m_connections;
        connect(socket, &QObject::destroyed, this, [this] { --m_connections; });
        socket->setReadBufferSize(HttpRequestParser::MaxHeaderBytes + HttpRequestParser::MaxBodyBytes + 1);
        auto parser = std::make_shared<HttpRequestParser>();
        auto* timeout = new QTimer(socket); timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, socket, [this,socket] {
            socket->setProperty("responded",true); error(socket,408,"Request timed out.");
        });
        connect(socket, &QTcpSocket::readyRead, this, [this,socket,parser,timeout] {
            if (socket->property("responded").toBool()) return;
            const auto state = parser->append(socket->readAll());
            if (state == HttpRequestParser::State::Pending) return;
            socket->setProperty("responded",true); timeout->stop();
            if (state == HttpRequestParser::State::Rejected) { error(socket,parser->statusCode,"Invalid request."); return; }
            route(socket,parser->method,parser->target,parser->body,parser->headers);
        });
        timeout->start(10000);
    }
}

void WebControlServer::route(QTcpSocket* socket, const QByteArray& method, const QByteArray& target,
                             const QByteArray& body, const QHash<QByteArray,QByteArray>& headers)
{
    const auto path = target.split('?').first();
    if (path.startsWith("/api/")) {
        const auto expectedHost = socket->localAddress().toString().toLatin1() + ':' + QByteArray::number(m_server->serverPort());
        const auto host = headers.value("host");
        const auto origin = headers.value("origin");
        if (host != expectedHost && !(socket->localAddress().isLoopback() && host == "localhost:" + QByteArray::number(m_server->serverPort()))) {
            error(socket,403,"Open the desktop access link."); return;
        }
        if (!origin.isEmpty() && origin != "http://" + host) { error(socket,403,"Cross-origin access is blocked."); return; }
        if (headers.value("authorization") != "Bearer " + m_token) { error(socket,401,"Open the access link from the desktop."); return; }
        if (path == "/api/state" && method == "GET") {
            if (m_pending.size() >= 64) { error(socket,429,"Desktop request queue is full."); return; }
            const auto id = QUuid::createUuid().toString(QUuid::Id128);
            auto* timeout = new QTimer(this); timeout->setSingleShot(true);
            m_pending.insert(id,{socket,{},false,timeout});
            connect(timeout,&QTimer::timeout,this,[this,id] { finish(id,504,{{"ok",false},{"message","Desktop is not responding."}}); });
            timeout->start(3000);
            emit stateRequested(id);
            return;
        }
        if (path != "/api/action") { error(socket,404,"Unknown endpoint."); return; }
        if (method != "POST") { error(socket,405,"Use POST for actions."); return; }
        if (headers.value("content-type").split(';').first().trimmed() != "application/json" || body.size() > 65536) {
            error(socket,400,"Send a small JSON action."); return;
        }
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(body,&parse);
        if (parse.error != QJsonParseError::NoError || !doc.isObject()) { error(socket,400,"Invalid action JSON."); return; }
        auto action = doc.object();
        const auto client = action["client"].toString();
        const double seq = action["sequence"].toDouble(-1);
        const QStringList allowed{"jog","home","output","input","refresh","start","stop","acknowledge"};
        if (!QRegularExpression("^[a-f0-9]{8}-(?:[a-f0-9]{4}-){3}[a-f0-9]{12}$").match(client).hasMatch() || !std::isfinite(seq) || seq < 1 || seq > 1000000000 || std::floor(seq) != seq || !allowed.contains(action["action"].toString())) {
            error(socket,400,"Invalid action or sequence."); return;
        }
        const auto id = QString::number(generation()) + '/' + client + '/' + QString::number(qint64(seq));
        const auto fingerprint = QCryptographicHash::hash(QJsonDocument(action).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
        if (m_results.contains(id)) {
            const auto cached = m_results.value(id);
            if (cached.fingerprint != fingerprint) { error(socket,409,"Sequence already used for a different action."); return; }
            reply(socket,cached.status,QJsonDocument(cached.body).toJson(QJsonDocument::Compact)); return;
        }
        if (m_pending.contains(id)) { error(socket,409,"Action is already pending. Check status."); return; }
        if (seq <= m_sequences.value(client,0)) { error(socket,409,"Old action. Check status before trying again."); return; }
        const bool stop = action["action"].toString()=="stop";
        // Keep a small bounded reserve so ordinary pending actions cannot block Stop.
        if (m_pending.size() >= (stop ? 68 : 64)) { error(socket,429,"Desktop request queue is full."); return; }
        if (!m_sequences.contains(client) && m_sequences.size() >= (stop ? 36 : 32)) { error(socket,429,"Session limit reached. Reset access on the desktop."); return; }
        m_sequences[client] = qint64(seq);
        auto* timeout = new QTimer(this); timeout->setSingleShot(true);
        m_pending.insert(id,{socket,fingerprint,true,timeout});
        connect(timeout,&QTimer::timeout,this,[this,id] { finish(id,504,{{"ok",false},{"message","Action outcome unknown. Check the cell; do not repeat automatically."}}); });
        timeout->start(65000);
        action["_generation"] = QString::number(generation());
        emit actionRequested(id,action,monotonicMs()+3000);
        return;
    }
    if (method == "GET") {
        const QHash<QByteArray,QString> assets{{"/",":/Jogging.html"},{"/Jogging.html",":/Jogging.html"},
            {"/control.js",":/resources/web-control/control.js"},{"/control.css",":/resources/web-control/control.css"}};
        if (assets.contains(path)) {
            QFile file(assets.value(path));
            if (!file.open(QIODevice::ReadOnly)) { error(socket,404,"Control page is unavailable."); return; }
            reply(socket,200,file.readAll(),path.endsWith(".js") ? "text/javascript; charset=utf-8" :
                path.endsWith(".css") ? "text/css; charset=utf-8" : "text/html; charset=utf-8"); return;
        }
        if (path == "/favicon.ico") { reply(socket,200,{},"image/x-icon"); return; }
    }
    // The optional legacy bridge retains its existing explicit opt-in policy.
    if ((path == "/" && method == "POST") || path == "/gscript" || path.startsWith("/blockly")) {
        emit legacyRequest(socket,method,target,body);
        QTimer::singleShot(1000,socket,[socket]{socket->abort();}); return;
    }
    error(socket,404,"Not found.");
}

void WebControlServer::finish(QString id, int status, QJsonObject body)
{
    const auto it = m_pending.find(id);
    if (it == m_pending.end()) return;
    const auto pending = it.value(); m_pending.erase(it);
    if (pending.timeout) pending.timeout->deleteLater();
    if (pending.action) {
        m_results.insert(id,{status,body,pending.fingerprint}); m_resultOrder.enqueue(id);
        while (m_resultOrder.size()>128) m_results.remove(m_resultOrder.dequeue());
    }
    if (pending.socket) reply(pending.socket,status,QJsonDocument(body).toJson(QJsonDocument::Compact));
}
