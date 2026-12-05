// Include GLib before Qt defines its "signals" macro.
#include <arv.h>
#include "xcamaravis.h"
#include "xcam.h"

#include <QDebug>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <mutex>

namespace {
// The Aravis discovery list is process-wide even with separate project workers.
std::mutex discoveryMutex;

struct Format {
    ArvPixelFormat pixel;
    int channels;
    int toBgr;
};
constexpr std::array<Format, 7> formats{{
    {ARV_PIXEL_FORMAT_BAYER_RG_8, 1, cv::COLOR_BayerRGGB2BGR},
    {ARV_PIXEL_FORMAT_BAYER_BG_8, 1, cv::COLOR_BayerBGGR2BGR},
    {ARV_PIXEL_FORMAT_BAYER_GR_8, 1, cv::COLOR_BayerGRBG2BGR},
    {ARV_PIXEL_FORMAT_BAYER_GB_8, 1, cv::COLOR_BayerGBRG2BGR},
    {ARV_PIXEL_FORMAT_BGR_8_PACKED, 3, -1},
    {ARV_PIXEL_FORMAT_RGB_8_PACKED, 3, cv::COLOR_RGB2BGR},
    {ARV_PIXEL_FORMAT_MONO_8, 1, cv::COLOR_GRAY2BGR}
}};

auto findFormat(ArvPixelFormat pixel)
{
    return std::find_if(formats.begin(), formats.end(),
                        [pixel](const Format& f) { return f.pixel == pixel; });
}

class GigECamera final : public XCam {
public:
    explicit GigECamera(QByteArray id) : deviceId(std::move(id)) {}
    ~GigECamera() override { Disconnect(); }

    bool Connect() override
    {
        Disconnect();
        GError* error = nullptr;
        {
            std::lock_guard lock(discoveryMutex);
            camera = arv_camera_new(deviceId.constData(), &error);
        }
        if (camera && !error) {
            const auto pixel = arv_camera_get_pixel_format(camera, &error);
            if (!error && findFormat(pixel) == formats.end()) {
                guint count = 0;
                auto* available = arv_camera_dup_available_pixel_formats(camera, &count, &error);
                const auto f = std::find_if(formats.begin(), formats.end(), [&](const Format& item) {
                    return available && std::find(available, available + count, item.pixel) != available + count;
                });
                g_free(available);
                if (!error && f == formats.end()) {
                    qWarning() << "No supported 8-bit pixel format for" << deviceId;
                    Disconnect();
                    return false;
                }
                if (!error)
                    arv_camera_set_pixel_format(camera, f->pixel, &error);
            }
            if (!error && arv_camera_is_feature_available(camera, "TriggerMode", nullptr))
                arv_camera_clear_triggers(camera, &error);
            if (!error)
                arv_camera_set_acquisition_mode(camera, ARV_ACQUISITION_MODE_CONTINUOUS, &error);
            if (!error)
                stream = arv_camera_create_stream(camera, nullptr, nullptr, &error);
            if (stream && !error) {
                if (ARV_IS_GV_STREAM(stream))
                    g_object_set(stream, "socket-buffer", ARV_GV_STREAM_SOCKET_BUFFER_AUTO,
                                 "socket-buffer-size", 0, nullptr);
                const auto bytes = arv_camera_get_payload(camera, &error);
                if (!error && bytes > 0 && bytes <= 128u * 1024u * 1024u) {
                    for (int i = 0; i < bufferCount; ++i)
                        arv_stream_push_buffer(stream, arv_buffer_new_allocate(bytes));
                    arv_camera_start_acquisition(camera, &error);
                    acquiring = !error;
                }
            }
        }
        if (acquiring)
            return true;
        qWarning() << "Cannot open GigE camera" << deviceId
                   << (error ? error->message : "Invalid stream or payload");
        g_clear_error(&error);
        Disconnect();
        return false;
    }

    bool Disconnect() override
    {
        if (acquiring)
            arv_camera_stop_acquisition(camera, nullptr);
        acquiring = false;
        g_clear_object(&stream);
        g_clear_object(&camera);
        return true;
    }

    bool IsOpen() override { return acquiring; }

    unsigned char* Capture() override
    {
        if (!acquiring)
            return nullptr;
        // The detector can request frames much slower than the camera produces them.
        // Recycle the backlog before waiting for a fresh exposure.
        for (int i = 0; i < bufferCount; ++i) {
            auto* stale = arv_stream_try_pop_buffer(stream);
            if (!stale)
                break;
            arv_stream_push_buffer(stream, stale);
        }
        const auto recycle = [this](ArvBuffer* b) { arv_stream_push_buffer(stream, b); };
        std::unique_ptr<ArvBuffer, decltype(recycle)> frame(nullptr, recycle);
        const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
        for (;;) {
            const gint64 remaining = deadline - g_get_monotonic_time();
            if (remaining <= 0)
                return nullptr;
            frame.reset(arv_stream_timeout_pop_buffer(stream, remaining));
            if (!frame)
                return nullptr;
            if (arv_buffer_get_status(frame.get()) == ARV_BUFFER_STATUS_SUCCESS)
                break;
            frame.reset();
        }
        const int w = arv_buffer_get_image_width(frame.get());
        const int h = arv_buffer_get_image_height(frame.get());
        const auto fmt = findFormat(arv_buffer_get_image_pixel_format(frame.get()));
        int padding = 0;
        arv_buffer_get_image_padding(frame.get(), &padding, nullptr);
        size_t bytes = 0;
        const void* pixels = arv_buffer_get_image_data(frame.get(), &bytes);
        if (!pixels || fmt == formats.end() || w <= 0 || h <= 0 || padding < 0)
            return nullptr;
        const size_t row = size_t(w) * fmt->channels;
        const size_t stride = row + size_t(padding);
        if (row > bytes || size_t(h - 1) > (bytes - row) / stride)
            return nullptr;
        cv::Mat raw(h, w, CV_8UC(fmt->channels), const_cast<void*>(pixels), stride);
        if (fmt->toBgr < 0)
            raw.copyTo(bgr);
        else
            cv::cvtColor(raw, bgr, fmt->toBgr);
        width = w;
        height = h;
        return bgr.data;
    }

    QVariantMap Features() override
    {
        QVariantMap result;
        double low = 0, high = 0;
        if (arv_camera_is_exposure_time_available(camera, nullptr)) {
            arv_camera_get_exposure_time_bounds(camera, &low, &high, nullptr);
            if (high > low) {
                result.insert("exposure", arv_camera_get_exposure_time(camera, nullptr));
                result.insert("exposureMin", low);
                result.insert("exposureMax", high);
            }
        }
        if (arv_camera_is_gain_available(camera, nullptr)) {
            arv_camera_get_gain_bounds(camera, &low, &high, nullptr);
            if (high > low) {
                result.insert("gain", arv_camera_get_gain(camera, nullptr));
                result.insert("gainMin", low);
                result.insert("gainMax", high);
            }
        }
        const bool color = arv_camera_get_pixel_format(camera, nullptr) != ARV_PIXEL_FORMAT_MONO_8;
        const auto choices = [&](const char* feature) {
            QStringList list;
            guint n = 0;
            if (arv_camera_is_feature_available(camera, feature, nullptr)) {
                auto** entries = arv_camera_dup_available_enumerations_as_strings(camera, feature, &n, nullptr);
                for (guint i = 0; entries && i < n; ++i) list.append(QString::fromUtf8(entries[i]));
                g_free(entries);
            }
            return list;
        };
        if (color) {
            const auto modes = choices("BalanceWhiteAuto");
            if (modes.size() > 1) {
                result.insert("balanceChoices", modes);
                result.insert("balance", QString::fromUtf8(arv_camera_get_string(camera, "BalanceWhiteAuto", nullptr)));
            }
        }
        QStringList triggers{QStringLiteral("Continuous")};
        for (const auto& source : choices("TriggerSource"))
            if (source.startsWith("Line")) triggers.append(source);
        if (triggers.size() > 1) {
            result.insert("triggerChoices", triggers);
            const bool triggered = QString::fromUtf8(arv_camera_get_string(camera, "TriggerMode", nullptr)) == "On";
            result.insert("trigger", triggered ? QString::fromUtf8(arv_camera_get_trigger_source(camera, nullptr))
                                               : triggers.first());
        }
        return result;
    }

    QString ChangeFeature(const QString& name, const QVariant& value) override
    {
        GError* error = nullptr;
        if (name == "exposure") {
            if (arv_camera_is_exposure_auto_available(camera, nullptr))
                arv_camera_set_exposure_time_auto(camera, ARV_AUTO_OFF, &error);
            if (!error) arv_camera_set_exposure_time(camera, value.toDouble(), &error);
        } else if (name == "gain") {
            if (arv_camera_is_gain_auto_available(camera, nullptr))
                arv_camera_set_gain_auto(camera, ARV_AUTO_OFF, &error);
            if (!error) arv_camera_set_gain(camera, value.toDouble(), &error);
        } else if (name == "balance") {
            arv_camera_set_string(camera, "BalanceWhiteAuto", value.toString().toUtf8().constData(), &error);
        } else if (name == "trigger") {
            if (value.toString() == "Continuous") arv_camera_clear_triggers(camera, &error);
            else arv_camera_set_trigger(camera, value.toString().toUtf8().constData(), &error);
        } else return QStringLiteral("Setting unavailable");
        const auto message = error ? QString::fromUtf8(error->message) : QString();
        g_clear_error(&error);
        return message;
    }

    void SetExposureTime(int us) override
    {
        if (camera && us > 0) {
            if (arv_camera_is_exposure_auto_available(camera, nullptr))
                arv_camera_set_exposure_time_auto(camera, ARV_AUTO_OFF, nullptr);
            arv_camera_set_exposure_time(camera, us, nullptr);
        }
    }
    int GetExposureTime() override
    {
        return camera ? int(arv_camera_get_exposure_time(camera, nullptr)) : 0;
    }

private:
    static constexpr int bufferCount = 4;
    QByteArray deviceId;
    ArvCamera* camera = nullptr;
    ArvStream* stream = nullptr;
    bool acquiring = false;
    cv::Mat bgr;
};
}

QStringList discoverGigECameras(QList<XCam*>& cameras)
{
    std::lock_guard lock(discoveryMutex);
    arv_update_device_list();
    QStringList names;
    for (unsigned i = 0; i < arv_get_n_devices(); ++i) {
        if (qstrcmp(arv_get_device_protocol(i), "GigEVision") != 0)
            continue;
        const QByteArray id(arv_get_device_id(i));
        if (id.isEmpty())
            continue;
        const auto vendor = QString::fromUtf8(arv_get_device_vendor(i));
        const auto model = QString::fromUtf8(arv_get_device_model(i));
        const auto serial = QString::fromUtf8(arv_get_device_serial_nbr(i));
        QStringList identity{(vendor + " " + model).trimmed(), QStringLiteral("GigE Vision")};
        if (!serial.isEmpty())
            identity << QStringLiteral("S/N %1").arg(serial);
        identity << QString::fromUtf8(arv_get_device_address(i));
        names << identity.join(QStringLiteral("  ·  "));
        cameras << new GigECamera(id);
    }
    return names;
}
