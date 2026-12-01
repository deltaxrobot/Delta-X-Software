#include "OrangePiCameraClient.h"

#include <QBuffer>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QSharedPointer>
#include <QUrlQuery>

namespace {
constexpr qsizetype MaxPayload = 16 * 1024 * 1024;
constexpr qsizetype MaxJpeg = 8 * 1024 * 1024;
}

OrangePiCameraClient::OrangePiCameraClient(QObject* parent) : QObject(parent)
{
    m_network = new QNetworkAccessManager(this);
    m_openTimeout = new QTimer(this);
    m_frameTimeout = new QTimer(this);
    m_heartbeat = new QTimer(this);
    for (auto* timer : {m_openTimeout, m_frameTimeout, m_heartbeat})
        timer->setSingleShot(true);
    connect(m_openTimeout, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("Orange Pi connection timed out"));
    });
    connect(m_frameTimeout, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("Orange Pi returned no original image within 5 seconds"));
    });
    connect(m_heartbeat, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("Orange Pi heartbeat timed out"));
    });
}

bool OrangePiCameraClient::validEndpoint(const QUrl& endpoint)
{
    return endpoint.isValid() && !endpoint.host().isEmpty()
        && (endpoint.scheme() == "http" || endpoint.scheme() == "https")
        && endpoint.userInfo().isEmpty() && !endpoint.hasQuery() && !endpoint.hasFragment()
        && (endpoint.path().isEmpty() || endpoint.path() == "/")
        && endpoint.port(80) > 0;
}

void OrangePiCameraClient::start(const QUrl& endpoint)
{
    stop();
    m_active = true;
    if (!validEndpoint(endpoint)) {
        fail(QStringLiteral("Enter an HTTP(S) server address, for example http://192.168.50.69:54321"));
        return;
    }
    m_endpoint = endpoint;
    m_heartbeatMs = 45000;
    m_openTimeout->start(8000);
    poll();
}

void OrangePiCameraClient::stop()
{
    ++m_generation;
    m_active = m_joined = m_pending = false;
    m_openTimeout->stop();
    m_frameTimeout->stop();
    m_heartbeat->stop();
    m_outgoing.clear();
    m_sid.clear();
    // Disconnect callbacks before abort: abort may synchronously emit finished.
    for (const auto& reply : {m_get, m_post}) {
        if (reply) {
            disconnect(reply, nullptr, this, nullptr);
            reply->abort();
            reply->deleteLater();
        }
    }
    m_get.clear();
    m_post.clear();
}

void OrangePiCameraClient::fail(const QString& reason)
{
    if (!m_active) return;
    stop();
    emit failed(reason);
}

QUrl OrangePiCameraClient::requestUrl() const
{
    QUrl url = m_endpoint;
    url.setPath(QStringLiteral("/socket.io/"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("EIO"), QStringLiteral("4"));
    query.addQueryItem(QStringLiteral("transport"), QStringLiteral("polling"));
    if (!m_sid.isEmpty()) query.addQueryItem(QStringLiteral("sid"), m_sid);
    url.setQuery(query);
    return url;
}

void OrangePiCameraClient::poll()
{
    if (!m_active || m_get) return;
    QNetworkRequest request(requestUrl());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setTransferTimeout(m_heartbeatMs + 1000);
    m_get = m_network->get(request);
    watch(m_get, false);
}

void OrangePiCameraClient::enqueue(const QByteArray& packet, bool priority)
{
    if (!m_active) return;
    if (m_outgoing.size() >= 8) {
        fail(QStringLiteral("Orange Pi outgoing queue stalled"));
        return;
    }
    if (priority) m_outgoing.prepend(packet);
    else m_outgoing.enqueue(packet);
    postNext();
}

void OrangePiCameraClient::postNext()
{
    if (!m_active || m_post || m_outgoing.isEmpty() || m_sid.isEmpty()) return;
    QNetworkRequest request(requestUrl());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/plain;charset=UTF-8"));
    request.setTransferTimeout(5000);
    m_post = m_network->post(request, m_outgoing.dequeue());
    watch(m_post, true);
}

void OrangePiCameraClient::watch(QNetworkReply* reply, bool posting)
{
    reply->setReadBufferSize(64 * 1024);
    const quint64 generation = m_generation;
    const auto data = QSharedPointer<QByteArray>::create();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, data, generation] {
        if (generation != m_generation) return;
        if (data->size() + reply->bytesAvailable() > MaxPayload) {
            fail(QStringLiteral("Orange Pi response exceeds the image size limit"));
            return;
        }
        data->append(reply->readAll());
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, data, generation, posting] {
        reply->deleteLater();
        if (generation != m_generation || !m_active) return;
        if (posting) m_post.clear();
        else m_get.clear();
        if (reply->error() != QNetworkReply::NoError
            || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            fail(QStringLiteral("Orange Pi HTTP connection failed: %1").arg(reply->errorString()));
            return;
        }
        if (data->size() + reply->bytesAvailable() > MaxPayload) {
            fail(QStringLiteral("Orange Pi response exceeds the image size limit"));
            return;
        }
        data->append(reply->readAll());
        if (posting) {
            if (*data != "ok" && *data != "OK") {
                fail(QStringLiteral("Unexpected Orange Pi polling acknowledgement"));
                return;
            }
            postNext();
        } else {
            for (const auto& packet : data->split('\x1e')) {
                receive(packet);
                if (generation != m_generation || !m_active) return;
            }
            poll();
        }
    });
}

void OrangePiCameraClient::requestFrame()
{
    if (!m_active || !m_joined || m_pending) return;
    m_pending = true;
    m_frameTimeout->start(5000);
    // Never request_camera_image: it changes shared core capture/save flags.
    enqueue(QByteArrayLiteral("42/nextjs,[\"get_original_image\",\"\"]"));
}

void OrangePiCameraClient::receive(const QByteArray& packet)
{
    if (packet.startsWith('0') && m_sid.isEmpty()) {
        const auto object = QJsonDocument::fromJson(packet.mid(1)).object();
        m_sid = object.value("sid").toString();
        const int interval = object.value("pingInterval").toInt();
        const int timeout = object.value("pingTimeout").toInt();
        if (m_sid.isEmpty() || m_sid.size() > 256 || interval <= 0 || timeout <= 0
            || interval > 120000 || timeout > 120000) {
            fail(QStringLiteral("Invalid Engine.IO handshake"));
            return;
        }
        m_heartbeatMs = interval + timeout;
        m_heartbeat->start(m_heartbeatMs);
        enqueue(QByteArrayLiteral("40/nextjs,"));
    } else if (packet == "2" && !m_sid.isEmpty()) {
        m_heartbeat->start(m_heartbeatMs);
        enqueue(QByteArrayLiteral("3"), true);
    } else if (packet.startsWith("40/nextjs,") && !m_sid.isEmpty() && !m_joined) {
        m_joined = true;
        requestFrame(); // Do not report connected until a valid image arrives.
    } else if (packet.startsWith("42/nextjs,")) {
        const auto event = QJsonDocument::fromJson(packet.mid(10)).array();
        if (event.size() >= 2 && event.at(0).toString() == "original_image" && m_pending)
            receiveImage(event.at(1).toObject().value("image").toString());
    } else if (packet == "1" || packet.startsWith("41/nextjs") || packet.startsWith("44/nextjs")) {
        fail(QStringLiteral("Orange Pi closed or rejected the camera connection"));
    }
    // Other namespace events, including detected_image broadcasts, are ignored.
}

void OrangePiCameraClient::receiveImage(const QString& encoded)
{
    if (encoded.isEmpty() || encoded.size() > ((MaxJpeg + 2) / 3) * 4) {
        fail(QStringLiteral("Orange Pi returned an empty or oversized original image"));
        return;
    }
    QByteArray jpeg = QByteArray::fromBase64(encoded.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "JPEG");
    const QSize size = reader.size();
    if (jpeg.size() > MaxJpeg || size.width() <= 0 || size.height() <= 0
        || size.width() > 8192 || size.height() > 8192
        || qint64(size.width()) * size.height() > 16000000) {
        fail(QStringLiteral("Orange Pi returned an invalid or oversized JPEG"));
        return;
    }
    const QImage image = reader.read();
    if (image.isNull()) {
        fail(QStringLiteral("Could not decode the Orange Pi JPEG"));
        return;
    }
    m_pending = false;
    m_frameTimeout->stop();
    m_openTimeout->stop();
    emit frameReady(image);
}
