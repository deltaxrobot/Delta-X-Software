#pragma once
#include <QByteArray>
#include <QList>
#include <QHash>

// One bounded HTTP/1.x request per connection. Commands are released only after
// the exact Content-Length has arrived. Chunking and pipelining are unsupported.
class HttpRequestParser final
{
public:
    static constexpr qsizetype MaxHeaderBytes = 16 * 1024;
    static constexpr qsizetype MaxBodyBytes = 1024 * 1024;
    enum class State { Pending, Complete, Rejected };
    State append(const QByteArray& data)
    {
        if (state != State::Pending) return state;
        if (data.size() > MaxHeaderBytes + MaxBodyBytes - buffer.size()) return reject(413);
        buffer += data;
        if (headerBytes < 0) {
            const qsizetype separator = buffer.indexOf("\r\n\r\n");
            if (separator < 0) {
                if (buffer.size() > MaxHeaderBytes) return reject(431);
                return state;
            }
            headerBytes = separator + 4;
            if (headerBytes > MaxHeaderBytes) return reject(431);
            const auto lines = buffer.left(separator).split('\n');
            const auto request = lines.first().trimmed().split(' ');
            if (request.size() != 3 || request[1].isEmpty() || !request[1].startsWith('/') ||
                (request[2] != "HTTP/1.1" && request[2] != "HTTP/1.0")) return reject(400);
            method = request[0]; target = request[1];
            if (method != "POST" && method != "GET" && method != "OPTIONS") return reject(405);
            bool hasLength = false;
            for (int i = 1; i < lines.size(); ++i) {
                const auto line = lines[i];
                const int colon = line.indexOf(':');
                if (colon <= 0 || line.startsWith(' ') || line.startsWith('\t')) return reject(400);
                const auto name = line.left(colon).toLower();
                for (char c : name)
                    if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-') return reject(400);
                const auto value = line.mid(colon + 1).trimmed();
                if (headers.contains(name) && (name == "host" || name == "authorization" ||
                    name == "origin" || name == "content-type")) return reject(400);
                headers.insert(name, value);
                if (name == "transfer-encoding") return reject(400);
                if (name != "content-length") continue;
                if (hasLength || value.isEmpty()) return reject(400);
                hasLength = true;
                for (char c : value) if (c < '0' || c > '9') return reject(400);
                bool ok = false;
                const auto length = value.toULongLong(&ok);
                if (!ok || length > static_cast<quint64>(MaxBodyBytes)) return reject(413);
                bodyBytes = static_cast<qsizetype>(length);
            }
            if (method == "POST" && !hasLength) return reject(411);
        }
        if (buffer.size() > headerBytes + bodyBytes) return reject(400);
        if (buffer.size() == headerBytes + bodyBytes) {
            body = buffer.mid(headerBytes);
            buffer.clear();
            state = State::Complete;
        }
        return state;
    }
    QByteArray method, target, body;
    QHash<QByteArray, QByteArray> headers;
    int statusCode = 400;
private:
    State reject(int code) { statusCode = code; buffer.clear(); return state = State::Rejected; }
    QByteArray buffer;
    qsizetype headerBytes = -1, bodyBytes = 0;
    State state = State::Pending;
};
