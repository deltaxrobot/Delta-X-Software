#include "RelativeMouseCapture.h"
#include <QApplication>
#include <QTimer>
#include <QVector>
#include <QWidget>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

struct RelativeMouseCapture::NativeState {
#ifdef Q_OS_WIN
    HWND window = nullptr;
    bool registered = false;
    RAWINPUTDEVICE previousRegistration{};
    bool hadRegistration = false;
    bool absoluteInput = false;
    QTimer watchdog;
#endif
};

RelativeMouseCapture::RelativeMouseCapture(QObject* parent)
    : QObject(parent), m_native(std::make_unique<NativeState>())
{
#ifdef Q_OS_WIN
    m_native->watchdog.setInterval(16);
    m_native->watchdog.setTimerType(Qt::PreciseTimer);
    connect(&m_native->watchdog, &QTimer::timeout, this, [this] {
        const auto& state = *m_native;
        if (m_active && GetForegroundWindow() == state.window &&
            (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
            return;
        const bool absolute = state.absoluteInput;
        stop();
        if (absolute)
            emit failed(tr("This pointer does not provide relative motion."));
        else
            emit released();
    });
#endif
}
RelativeMouseCapture::~RelativeMouseCapture() { stop(); }

bool RelativeMouseCapture::available() const
{
#ifdef Q_OS_WIN
    return QApplication::platformName() == QStringLiteral("windows");
#else
    return false;
#endif
}
bool RelativeMouseCapture::start(QWidget* pad)
{
    if (!available() || !pad || !pad->isVisible()) return false;
    stop();
#ifdef Q_OS_WIN
    auto& state = *m_native;
    state.window = reinterpret_cast<HWND>(pad->window()->winId());
    if (GetForegroundWindow() != state.window) return false;
    UINT count = 0;
    if (GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return false;
    QVector<RAWINPUTDEVICE> registrations(count);
    if (count && GetRegisteredRawInputDevices(registrations.data(), &count, sizeof(RAWINPUTDEVICE)) == UINT(-1))
        return false;
    state.hadRegistration = false;
    for (const auto& device : registrations) {
        if (device.usUsagePage == 1 && device.usUsage == 2) {
            state.previousRegistration = device;
            state.hadRegistration = true;
        }
    }
    const RAWINPUTDEVICE mouse{1, 2, 0, state.window}; // Foreground only; retain Qt mouse events.
    if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse))) return false;
    state.registered = true;
    // Relative counts continue at screen edges. Qt retains its normal capture
    // during the button press; no global cursor clipping or second grab.
    m_active = true;
    qApp->installNativeEventFilter(this);
    state.watchdog.start();
    return true;
#else
    return false;
#endif
}
void RelativeMouseCapture::stop()
{
    m_active = false;
    if (qApp) qApp->removeNativeEventFilter(this);
#ifdef Q_OS_WIN
    auto& state = *m_native;
    state.watchdog.stop();
    state.absoluteInput = false;
    if (state.registered) {
        RAWINPUTDEVICE device = state.hadRegistration ? state.previousRegistration : RAWINPUTDEVICE{1, 2, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&device, 1, sizeof(device));
        state.registered = false;
    }
    state.window = nullptr;
#endif
}
bool RelativeMouseCapture::nativeEventFilter(const QByteArray& type, void* message, qintptr*)
{
#ifdef Q_OS_WIN
    if (!m_active || (type != "windows_generic_MSG" && type != "windows_dispatcher_MSG")) return false;
    auto* msg = static_cast<MSG*>(message);
    if (msg->message != WM_INPUT || msg->hwnd != m_native->window) return false;
    RAWINPUT input{};
    UINT bytes = sizeof(input);
    const UINT read = GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT,
                                     &input, &bytes, sizeof(RAWINPUTHEADER));
    if (read == UINT(-1) || read < sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) || input.header.dwType != RIM_TYPEMOUSE)
        return false;
    if (input.data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) {
        m_active = false; // Defer unregistering Raw Input until after dispatch.
    } else if (input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
        m_native->absoluteInput = true;
        m_active = false;
    } else {
        if (input.data.mouse.lLastX || input.data.mouse.lLastY)
            emit moved(QPoint(input.data.mouse.lLastX, input.data.mouse.lLastY));
        if (input.data.mouse.usButtonFlags & RI_MOUSE_WHEEL)
            emit scrolled(qint16(input.data.mouse.usButtonData));
    }
    // Let Qt/DefWindowProc perform WM_INPUT cleanup and deliver legacy buttons.
#else
    Q_UNUSED(type)
    Q_UNUSED(message)
#endif
    return false;
}
