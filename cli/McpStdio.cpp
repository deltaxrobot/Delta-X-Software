#include "McpStdio.h"
#include "CliProtocol.h"
#include "sdk/DeltaXVersion.h"

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QLocalSocket>
#include <QTimer>
#include <cstdio>
#include <thread>
#include <utility>

namespace {
void send(QJsonObject message)
{
    message.insert("jsonrpc", "2.0");
    const auto bytes = CliProtocol::encode(message);
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    std::fflush(stdout);
}

void result(const QJsonValue& id, const QJsonObject& value)
{
    send({{"id", id}, {"result", value}});
}

void rpcError(const QJsonValue& id, int code, const QString& message)
{
    send({{"id", id.isUndefined() ? QJsonValue(QJsonValue::Null) : id},
          {"error", QJsonObject{{"code", code}, {"message", message}}}});
}

void toolResult(const QJsonValue& id, QJsonObject payload, bool failed)
{
    QJsonArray content;
    if (!failed && payload.value("event") == "vision-frame" && payload.value("jpeg").isString()) {
        content.append(QJsonObject{{"type","image"},{"mimeType","image/jpeg"},{"data",payload.take("jpeg")}});
    }
    const auto text = QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact));
    content.prepend(QJsonObject{{"type","text"},{"text",text}});
    result(id, {{"content", content},
                {"structuredContent", payload}, {"isError", failed}});
}

class McpSession : public QObject
{
public:
    McpSession(bool control, const QString& endpoint, int runTimeout)
        : m_control(control), m_endpoint(endpoint), m_runTimeout(runTimeout)
    {
        m_refresh.setInterval(3000);
        connect(&m_refresh, &QTimer::timeout, this, [this] { refreshTools(); });
    }

    ~McpSession() override
    {
        if (m_catalog) {
            m_catalog->disconnect(this);
            m_catalog->abort();
        }
        for (auto* socket : m_calls.keys())
            finish(socket, {}, false);
    }

    void receive(const QByteArray& line)
    {
        if (line.isEmpty()) {
            rpcError({}, -32700, "MCP message exceeds the size limit");
            return;
        }
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(line, &parse);
        if (parse.error != QJsonParseError::NoError) {
            rpcError({}, -32700, "Invalid JSON");
            return;
        }
        const auto request = doc.object();
        const auto id = request.value("id");
        if (request.value("jsonrpc") != "2.0" || !request.value("method").isString() ||
            !(id.isUndefined() || id.isString() || id.isDouble())) {
            rpcError({}, -32600, "Invalid MCP request");
            return;
        }
        const auto method = request.value("method").toString();
        if (request.contains("params") && !request.value("params").isObject()) {
            if (!id.isUndefined()) rpcError(id, -32602, "Expected an object for params");
            return;
        }
        const auto params = request.value("params").toObject();
        if (id.isUndefined()) {
            if (method == "notifications/initialized" && m_negotiated && !m_initialized) {
                m_initialized = true;
                refreshTools();
                m_refresh.start();
            } else if (method == "notifications/cancelled") {
                const auto cancelled = params.value("requestId");
                for (auto* socket : m_calls.keys()) {
                    if (m_calls.value(socket).id == cancelled) {
                        finish(socket, {}, false);
                        break;
                    }
                }
            }
            return;
        }
        if (method == "ping") {
            result(id, {});
        } else if (method == "initialize" && !m_negotiated) {
            const QString requested = params.value("protocolVersion").toString();
            if (requested.isEmpty()) {
                rpcError(id, -32602, "protocolVersion is required");
                return;
            }
            const QStringList supported{"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
            m_protocol = supported.contains(requested) ? requested : supported.first();
            m_negotiated = true;
            result(id, {{"protocolVersion", m_protocol},
                        {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", true}}}}},
                        {"serverInfo", QJsonObject{{"name", "delta-x-software"},
                                                   {"version", QString::fromLatin1(DeltaXVersion::Application)}}},
                        {"instructions", "Open Delta X Software under the same OS user. Tools reflect the running app. "
                                         "Get operator approval before executing G-Script that can move hardware."}});
        } else if (!m_initialized) {
            rpcError(id, -32600, "Initialize MCP before making tool requests");
        } else if (method == "tools/list") {
            if (m_lists.size() >= 32) {
                rpcError(id,-32603,"Too many pending catalog requests");
                return;
            }
            m_lists.append(id);
            refreshTools();
        } else if (method == "tools/call") {
            call(id, params);
        } else {
            rpcError(id, -32601, "Method not found");
        }
    }

private:
    struct Call {
        QJsonValue id;
        QJsonObject last;
        QJsonArray events;
        int eventBytes = 0;
        bool truncated = false;
    };

    void completeCatalog(QLocalSocket* socket, const QJsonArray& tools)
    {
        if (socket != m_catalog) return;
        m_catalog = nullptr;
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
        if (m_tools != tools) {
            m_tools = tools;
            if (m_listed)
                send({{"method", "notifications/tools/list_changed"}});
        }
        m_listed = true;
        for (const auto& id : std::as_const(m_lists))
            result(id, {{"tools",m_tools}});
        m_lists.clear();
    }

    void refreshTools()
    {
        if (m_catalog) return;
        auto* socket = m_catalog = new QLocalSocket(this);
        socket->setReadBufferSize(CliProtocol::MaxMessageBytes + 1);
        connect(socket,&QLocalSocket::connected,this,[this,socket] {
            socket->write(CliProtocol::encode({{"version",1},{"command","mcp.catalog"},{"control",m_control}}));
        });
        const auto read = [this,socket] {
            if (!socket->canReadLine()) return;
            const auto catalog = QJsonDocument::fromJson(socket->readLine()).object();
            completeCatalog(socket,catalog.value("tools").toArray());
        };
        connect(socket,&QLocalSocket::readyRead,this,read);
        connect(socket,&QLocalSocket::disconnected,this,[this,socket,read] {
            read();
            completeCatalog(socket,{});
        });
        connect(socket,&QLocalSocket::errorOccurred,this,[this,socket](QLocalSocket::LocalSocketError err) {
            if (err != QLocalSocket::PeerClosedError)
                completeCatalog(socket,err == QLocalSocket::ServerNotFoundError ||
                                       err == QLocalSocket::ConnectionRefusedError ? QJsonArray{} : m_tools);
        });
        // A busy desktop is not an empty catalog. Never block Stop/cancel while refreshing.
        QTimer::singleShot(1500,socket,[this,socket] { completeCatalog(socket,m_tools); });
        socket->connectToServer(m_endpoint);
    }

    void call(const QJsonValue& id, const QJsonObject& params)
    {
        const auto name = params.value("name").toString();
        const auto args = params.value("arguments");
        if (name.isEmpty() || (!args.isUndefined() && !args.isObject())) {
            rpcError(id, -32602, "Expected a tool name and an arguments object");
            return;
        }
        // Keep capacity for inspection and Stop even when long runs occupy all normal slots.
        const bool priority = name == "get_status" || name == "stop_gscript" || name == "stop_worker";
        if (m_calls.size() >= (priority ? 10 : 8)) {
            toolResult(id, {{"message", "Too many active Delta X requests"}}, true);
            return;
        }
        for (const auto& active : std::as_const(m_calls)) {
            if (active.id == id) {
                rpcError(id, -32600, "Request ID is already in use");
                return;
            }
        }
        const auto wire = CliProtocol::encode({{"version", 1}, {"command", "mcp.call"},
                                               {"control", m_control}, {"tool", name},
                                               {"arguments", args.toObject()}});
        if (wire.size() > CliProtocol::MaxMessageBytes) {
            rpcError(id, -32602, "Tool request exceeds the Delta X IPC limit");
            return;
        }
        auto* socket = new QLocalSocket(this);
        m_calls.insert(socket, Call{id});
        socket->setReadBufferSize(CliProtocol::MaxMessageBytes + 1);
        connect(socket, &QLocalSocket::connected, this, [socket, wire] { socket->write(wire); });
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { readEvents(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            readEvents(socket);
            finish(socket);
        });
        connect(socket, &QLocalSocket::errorOccurred, this, [this, socket](QLocalSocket::LocalSocketError error) {
            if (error != QLocalSocket::PeerClosedError)
                finish(socket, "Cannot reach Delta X Software. Open the updated app under the same OS user. "
                               "If the tool was executing, check its state before retrying.");
        });
        QTimer::singleShot(3000, socket, [this, socket] {
            if (socket->state() == QLocalSocket::ConnectingState)
                finish(socket, "Timed out connecting to Delta X Software");
        });
        const int seconds = name == "run_gscript" ? m_runTimeout : 120;
        if (seconds > 0)
            QTimer::singleShot(seconds * 1000, socket, [this, socket] {
                finish(socket, "Tool deadline exceeded. Connection closed; check the app before retrying.");
            });
        socket->connectToServer(m_endpoint);
    }

    void readEvents(QLocalSocket* socket)
    {
        auto active = m_calls.find(socket);
        if (active == m_calls.end())
            return;
        while (socket->canReadLine()) {
            const QByteArray line = socket->readLine();
            const auto event = QJsonDocument::fromJson(line).object();
            if (event.isEmpty() || line.size() > CliProtocol::MaxMessageBytes) {
                finish(socket, "Invalid response from Delta X Software");
                return;
            }
            const QString kind = event.value("event").toString();
            if (kind == "accepted" || kind == "log" || kind == "state") {
                if (active->events.size() < 100 && active->eventBytes + line.size() <= 65536) {
                    active->events.append(event);
                    active->eventBytes += int(line.size());
                } else {
                    active->truncated = true;
                }
            } else {
                active->last = event;
            }
        }
        if (socket->bytesAvailable() >= CliProtocol::MaxMessageBytes)
            finish(socket, "Response exceeds the Delta X IPC limit");
    }

    void finish(QLocalSocket* socket, const QString& error = {}, bool reply = true)
    {
        const auto active = m_calls.find(socket);
        if (active == m_calls.end())
            return;
        auto finished = active.value();
        m_calls.erase(active);
        socket->disconnect(this);
        socket->abort(); // Closing a run's IPC connection requests the existing software Stop.
        socket->deleteLater();
        if (!reply)
            return;
        auto payload = finished.last;
        if (!error.isEmpty() || payload.isEmpty()) {
            payload = {{"event", "error"}, {"message", error.isEmpty()
                ? QStringLiteral("Delta X closed the connection before confirming the outcome") : error}};
        }
        if (!finished.events.isEmpty())
            payload.insert("events", finished.events);
        if (finished.truncated)
            payload.insert("eventsTruncated", true);
        if (payload.value("event") == "error" && payload.value("rpcCode").isDouble()) {
            rpcError(finished.id, payload.value("rpcCode").toInt(), payload.value("message").toString());
            return;
        }
        const bool failed = payload.value("event") == "error" || payload.value("success") == false;
        toolResult(finished.id, payload, failed);
    }

    bool m_control;
    QString m_endpoint;
    int m_runTimeout;
    QString m_protocol;
    bool m_negotiated = false;
    bool m_initialized = false;
    bool m_listed = false;
    QJsonArray m_tools;
    QLocalSocket* m_catalog = nullptr;
    QList<QJsonValue> m_lists;
    QHash<QLocalSocket*, Call> m_calls;
    QTimer m_refresh;
};
}

int runMcpStdio(QCoreApplication& app, bool control, const QString& endpoint, int runTimeoutSeconds)
{
    McpSession session(control, endpoint, runTimeoutSeconds);
    // A blocking pipe reader is portable across Windows and Unix. Queuing one
    // line at a time leaves the event loop free for IPC replies and refreshes.
    std::thread reader([&] {
        QByteArray line;
        bool oversized = false;
        for (int byte; (byte = std::getc(stdin)) != EOF;) {
            if (byte == '\n') {
                QMetaObject::invokeMethod(&session, [&] {
                    session.receive(oversized ? QByteArray() : line);
                }, Qt::BlockingQueuedConnection);
                line.clear();
                oversized = false;
            } else if (line.size() < CliProtocol::MaxMessageBytes) {
                line.append(char(byte));
            } else {
                oversized = true;
            }
        }
        QMetaObject::invokeMethod(&app, &QCoreApplication::quit, Qt::QueuedConnection);
    });
    const int code = app.exec();
    reader.join();
    return code;
}
