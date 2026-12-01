#include "SocketControlApi.h"
#include "WebControlServer.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QUuid>
#include <QThread>
#include <limits>

namespace {
const QStringList readMethods = {"ping", "api.describe", "cell.state", "devices.list",
    "variables.list", "variables.get", "programs.list", "programs.get", "programs.validate",
    "vision.status", "vision.request", "vision.external.status", "events.subscribe", "events.unsubscribe"};
const QStringList writeMethods = {"variables.set", "variables.setBatch", "variables.add", "variables.compareExchange", "variables.remove", "programs.set", "programs.create", "vision.external.bind", "vision.external.next", "vision.external.begin", "vision.external.submit", "vision.external.unbind"};
const QStringList controlMethods = {"devices.command", "programs.start", "cell.stop", "cell.acknowledge"};
QJsonObject response(const QString& id, const QJsonObject& result, const QString& code = {}, const QString& message = {})
{
    QJsonObject output{{"id", id}, {"ok", code.isEmpty()}};
    if (code.isEmpty()) output["result"] = result;
    else output["error"] = QJsonObject{{"code", code}, {"message", message}};
    return output;
}
}

SocketControlApi::SocketControlApi(QObject* parent) : QObject(parent)
{
    m_token = QUuid::createUuid().toString(QUuid::WithoutBraces) + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_timer.setInterval(250);
    m_timer.setParent(this);
    connect(&m_timer, &QTimer::timeout, this, &SocketControlApi::poll);
    m_timer.start();
}

QByteArray SocketControlApi::frame(const QJsonObject& object)
{
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return "DXS1 " + QByteArray::number(bytes.size()) + '\n' + bytes;
}

QString SocketControlApi::permission(const QString& method, const QJsonObject& params)
{
    if (method == "vision.request") {
        const auto action = params["action"].toString().toLower();
        return QStringList{"visionread", "visionobject", "visionwait", "pocketstatus"}.contains(action) ? "read" : "control";
    }
    if (readMethods.contains(method)) return "read";
    if (writeMethods.contains(method)) return "write";
    if (controlMethods.contains(method)) return "control";
    return {};
}

QJsonObject SocketControlApi::description()
{
    QJsonArray methods;
    for (const auto& list : {readMethods, writeMethods, controlMethods})
        for (const auto& method : list) {
            QJsonObject entry{{"method", method}, {"permission", permission(method, {})}};
            if(method=="vision.request") {entry["permission"]="read/control";entry["readActions"]=QJsonArray{"visionread","visionobject","visionwait","pocketstatus"};}
            methods.append(entry);
        }
    return {{"protocol", "DXS1"}, {"version", 1}, {"methods", methods},
        {"maxMessageBytes", MaxMessageBytes}, {"maxInflight", 64}, {"replayCache", 256},
        {"topics", QJsonArray{"state", "variables", "device", "program", "vision"}},
        {"variableWritePrefix", "External."}};
}

QJsonObject SocketControlApi::access() const
{
    QReadLocker lock(&m_accessLock);
    return {{"token", m_token}, {"mode", m_mode}};
}

void SocketControlApi::configure(QString mode)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!QStringList{"read", "write", "control"}.contains(mode)) return;
    ++m_generation;
    { QWriteLocker lock(&m_accessLock); m_mode = mode;
      m_token = QUuid::createUuid().toString(QUuid::WithoutBraces) + QUuid::createUuid().toString(QUuid::WithoutBraces); }
    const auto sockets = m_sessions.keys();
    for (auto* socket : sockets) { remove(socket); socket->disconnectFromHost(); }
    emit accessChanged();
}

void SocketControlApi::send(QTcpSocket* socket, const QJsonObject& output)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState) return;
    const auto bytes = frame(output);
    if (bytes.size() > MaxMessageBytes + 32 || socket->bytesToWrite() > 4 * MaxMessageBytes) {
        socket->abort(); return;
    }
    socket->write(bytes);
}

void SocketControlApi::consume(QTcpSocket* socket, const QByteArray& bytes)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_sessions.contains(socket)) {
        if (m_sessions.size() >= 64) { socket->abort(); return; }
        Session session;
        session.owner = "socket/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_sessions.insert(socket, session);
    }
    auto& session = m_sessions[socket];
    if (session.buffer.isEmpty()) session.partialSince = WebControlServer::monotonicMs();
    session.buffer += bytes;
    // Bound buffering even if the sender never completes a frame.
    if (session.buffer.size() > 2 * MaxMessageBytes + 64) { socket->abort(); return; }
    while (!session.buffer.isEmpty()) {
        const int newline = session.buffer.indexOf('\n');
        if (newline < 0) { if (session.buffer.size() > 32) socket->abort(); return; }
        const auto header = session.buffer.left(newline);
        bool ok = false;
        const auto lengthText = header.mid(5);
        const int size = lengthText.toInt(&ok);
        if (!header.startsWith("DXS1 ") || !ok || size < 2 || size > MaxMessageBytes ||
            QByteArray::number(size) != lengthText) { socket->abort(); return; }
        if (session.buffer.size() < newline + 1 + size) return;
        const auto payload = session.buffer.mid(newline + 1, size);
        session.buffer.remove(0, newline + 1 + size);
        session.partialSince = session.buffer.isEmpty() ? 0 : WebControlServer::monotonicMs();
        request(socket, payload);
        if (socket->state() != QAbstractSocket::ConnectedState) return;
    }
}

void SocketControlApi::request(QTcpSocket* socket, const QByteArray& payload)
{
    auto& session = m_sessions[socket];
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(payload, &parse);
    const auto object = doc.object();
    const auto id = object["id"].toString();
    bool validId = false;
    const quint64 sequence = id.toULongLong(&validId);
    const auto method = object["method"].toString();
    if (parse.error != QJsonParseError::NoError || !doc.isObject() || !validId || !sequence ||
        QString::number(sequence) != id || method.isEmpty() || method.size() > 64 ||
        (object.contains("params") && !object["params"].isObject())) {
        const bool close = ++session.failures >= 3;
        send(socket, response(id, {}, "invalid_request", "Use a positive integer string ID, method and object params."));
        if (close) socket->disconnectFromHost();
        return;
    }
    const auto params = object["params"].toObject();
    const auto fingerprint = QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    if (session.results.contains(id)) {
        const auto cached = session.results.value(id);
        send(socket, cached.fingerprint == fingerprint ? cached.response : response(id, {}, "id_conflict", "ID already used with different content."));
        return;
    }
    if (session.inflight.contains(id)) {
        if (m_pending.value(session.inflight[id]).fingerprint != fingerprint)
            send(socket, response(id, {}, "id_conflict", "ID already pending with different content."));
        return; // Identical retry receives the original completion.
    }
    if (sequence <= session.sequence) {
        send(socket, response(id, {}, "stale_id", "ID is older than the replay window; check state before sending a new action.")); return;
    }
    session.sequence = sequence;
    auto local = [&](QJsonObject result, QString code = {}, QString message = {}) {
        const auto output = response(id, result, code, message);
        cache(session, id, fingerprint, output);
        send(socket, output);
    };
    if (method == "auth") {
        const auto supplied = params["token"].toString().toUtf8(), expected = access()["token"].toString().toUtf8();
        unsigned char difference = supplied.size() == expected.size() ? 0 : 1;
        for (qsizetype i = 0; i < expected.size(); ++i) difference |= static_cast<unsigned char>(expected[i]) ^ static_cast<unsigned char>(i < supplied.size() ? supplied[i] : 0);
        session.authenticated = difference == 0;
        updateSubscriptions();
        if (!session.authenticated) {
            const bool close = ++session.failures >= 3;
            local({}, "unauthorized", "Invalid access key.");
            if (close) socket->disconnectFromHost();
        } else local({{"session", session.owner}, {"mode", access()["mode"]}, {"protocol", "DXS1"}});
        return;
    }
    if (!session.authenticated) { local({}, "unauthorized", "Authenticate with the desktop Socket access key first."); return; }
    const auto required = permission(method, params);
    if (required.isEmpty()) { local({}, "unknown_method", "Unknown method. Use api.describe."); return; }
    const auto mode = access()["mode"].toString();
    if ((required == "write" && mode == "read") || (required == "control" && mode != "control")) {
        local({}, "forbidden", "Enable the required access mode on the desktop."); return;
    }
    if (method == "ping") { local({{"protocol", "DXS1"}, {"cell", object["cell"]}}); return; }
    if (method == "api.describe") { local(description()); return; }
    if (method == "events.subscribe" || method == "events.unsubscribe") {
        const auto topics = params["topics"].toArray();
        if (!params["topics"].isArray() || topics.isEmpty() || topics.size() > 5) { local({}, "invalid_params", "Supply an array of event topics."); return; }
        for (const auto& topic : topics) if (!QStringList{"state", "variables", "device", "program", "vision"}.contains(topic.toString())) { local({}, "invalid_params", "Unknown event topic."); return; }
        for (const auto& topic : topics) {
            if (method == "events.subscribe") session.topics.insert(topic.toString());
            else session.topics.remove(topic.toString());
        }
        updateSubscriptions();
        local({{"topics", QJsonArray::fromStringList(session.topics.values())}}); return;
    }
    if (method != "cell.stop" && (session.inflight.size() >= 64 || m_pending.size() >= 256)) { local({}, "busy", "Too many pending requests."); return; }
    if (m_pending.size() >= 272) { local({}, "busy", "Stop reserve is full."); return; }
    const auto ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto now = WebControlServer::monotonicMs();
    m_pending.insert(ticket, {socket, id, fingerprint, now + 125000});
    session.inflight[id] = ticket;
    { QWriteLocker lock(&m_accessLock); m_liveTickets.insert(ticket); }
    emit requested(ticket, session.owner, method, params, now + 3000, generation());
}

void SocketControlApi::finish(QString ticket, QJsonObject result, QString code, QString message)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_pending.contains(ticket)) return;
    const auto pending = m_pending.take(ticket);
    { QWriteLocker lock(&m_accessLock); m_liveTickets.remove(ticket); }
    if (!pending.socket || !m_sessions.contains(pending.socket)) return;
    auto& session = m_sessions[pending.socket];
    session.inflight.remove(pending.id);
    const auto output = response(pending.id, result, code, message);
    cache(session, pending.id, pending.fingerprint, output);
    send(pending.socket, output);
}

void SocketControlApi::remove(QTcpSocket* socket)
{
    if (!m_sessions.contains(socket)) return;
    const auto session = m_sessions.take(socket);
    for (const auto& ticket : session.inflight) {
        m_pending.remove(ticket);
        QWriteLocker lock(&m_accessLock); m_liveTickets.remove(ticket);
    }
    updateSubscriptions();
    emit cancelled(session.owner);
}

void SocketControlApi::publish(QString topic, QJsonObject data)
{
    Q_ASSERT(QThread::currentThread() == thread());
    const auto sockets = m_sessions.keys();
    for (auto* socket : sockets)
        if (m_sessions.contains(socket) && m_sessions[socket].authenticated && m_sessions[socket].topics.contains(topic))
            send(socket, {{"event", topic}, {"data", data}});
}

void SocketControlApi::poll()
{
    const auto now = WebControlServer::monotonicMs();
    const auto sockets = m_sessions.keys();
    for (auto* socket : sockets) if (m_sessions.contains(socket) && m_sessions[socket].partialSince && now - m_sessions[socket].partialSince > 10000) socket->abort();
    const auto tickets = m_pending.keys();
    for (const auto& ticket : tickets) if (m_pending.contains(ticket) && m_pending[ticket].deadline < now) {
        const auto socket = m_pending[ticket].socket;
        finish(ticket, {}, "timeout", "Completion timed out. Check cell state before retrying.");
        if (socket) { remove(socket); socket->disconnectFromHost(); }
    }
}

bool SocketControlApi::active(const QString& ticket) const
{
    QReadLocker lock(&m_accessLock);
    return m_liveTickets.contains(ticket);
}

void SocketControlApi::cache(Session& session, const QString& id, const QByteArray& fingerprint, const QJsonObject& output)
{
    session.results[id] = {fingerprint, output};
    session.cachedBytes += frame(output).size();
    while (session.results.size() > 256 || session.cachedBytes > 4 * MaxMessageBytes) {
        QString oldest; quint64 low = std::numeric_limits<quint64>::max();
        for (auto it = session.results.cbegin(); it != session.results.cend(); ++it)
            if (oldest.isEmpty() || it.key().toULongLong() < low) { low = it.key().toULongLong(); oldest = it.key(); }
        session.cachedBytes -= frame(session.results.take(oldest).response).size();
    }
}

void SocketControlApi::updateSubscriptions()
{
    bool subscribed = false;
    for (const auto& session : std::as_const(m_sessions))
        if (session.authenticated && session.topics.contains("state")) { subscribed = true; break; }
    m_stateSubscribers.store(subscribed);
}
