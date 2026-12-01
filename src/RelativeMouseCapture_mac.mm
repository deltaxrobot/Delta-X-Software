#include "RelativeMouseCapture.h"
#include <QApplication>
#include <QPointer>
#include <QPointF>
#include <QWidget>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

struct RelativeMouseCapture::NativeState {
    QPointer<QWidget> pad;
    NSWindow* window = nil;
    id monitor = nil;
    BOOL acceptedMouseMoves = NO;
    bool detached = false;
    QPointF remainder;
};

RelativeMouseCapture::RelativeMouseCapture(QObject* parent)
    : QObject(parent), m_native(std::make_unique<NativeState>())
{
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (m_active && state != Qt::ApplicationActive) {
            stop();
            emit released();
        }
    });
}
RelativeMouseCapture::~RelativeMouseCapture() { stop(); }

bool RelativeMouseCapture::available() const
{
    return QApplication::platformName() == QStringLiteral("cocoa");
}

bool RelativeMouseCapture::start(QWidget* pad)
{
    if (!available() || !pad || !pad->isVisible() || ![NSApp isActive]) return false;
    stop();
    auto& state = *m_native;
    NSView* view = reinterpret_cast<NSView*>(pad->window()->winId());
    NSWindow* window = [view window];
    if (!window || ![window isKeyWindow]) return false;
    state.pad = pad;
    state.window = [window retain];
    state.acceptedMouseMoves = [window acceptsMouseMovedEvents];
    [window setAcceptsMouseMovedEvents:YES];
    state.remainder = {};
    // Keep the pointer at the clicked point. Relative deltas keep arriving even
    // past a display edge; no cursor warps or global event taps are involved.
    if (CGAssociateMouseAndMouseCursorPosition(false) != kCGErrorSuccess) {
        stop();
        return false;
    }
    state.detached = true;
    m_active = true;
    const NSEventMask mask = NSEventMaskMouseMoved | NSEventMaskLeftMouseDragged |
        NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDragged |
        NSEventMaskLeftMouseUp | NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown;
    state.monitor = [[NSEvent addLocalMonitorForEventsMatchingMask:mask handler:^NSEvent*(NSEvent* event) {
        if (!m_active) return event;
        if (![NSApp isActive] || [event window] != m_native->window) {
            stop();
            emit released();
            return event;
        }
        // Qt handles click-to-toggle and right-click pause, avoiding double
        // handling the same press in native and QWidget event paths.
        const NSEventType type = [event type];
        if (type == NSEventTypeLeftMouseUp) {
            if (m_holdRequired) { stop(); emit released(); }
            return event;
        }
        if (type != NSEventTypeMouseMoved && type != NSEventTypeLeftMouseDragged &&
            type != NSEventTypeRightMouseDragged && type != NSEventTypeOtherMouseDragged)
            return event;
        if (m_holdRequired && !([NSEvent pressedMouseButtons] & 1)) {
            stop(); emit released(); return event;
        }
        // Preserve sub-count deltas from high-resolution pointing devices.
        m_native->remainder += QPointF([event deltaX], [event deltaY]);
        const QPoint delta(qRound(m_native->remainder.x()), qRound(m_native->remainder.y()));
        m_native->remainder -= delta;
        if (!delta.isNull()) emit moved(delta);
        return nil; // Relative movement must not also become Qt pixel movement.
    }] retain];
    if (!state.monitor) { stop(); return false; }
    pad->grabMouse(Qt::BlankCursor);
    if (QWidget::mouseGrabber() != pad) { stop(); return false; }
    return true;
}

void RelativeMouseCapture::stop()
{
    m_active = false;
    auto& state = *m_native;
    if (state.monitor) {
        [NSEvent removeMonitor:state.monitor];
        [state.monitor release];
        state.monitor = nil;
    }
    if (state.detached) {
        CGAssociateMouseAndMouseCursorPosition(true);
        state.detached = false;
    }
    if (state.window) {
        [state.window setAcceptsMouseMovedEvents:state.acceptedMouseMoves];
        [state.window release];
        state.window = nil;
    }
    const auto pad = state.pad;
    state.pad = nullptr;
    if (pad && QWidget::mouseGrabber() == pad) pad->releaseMouse();
}

bool RelativeMouseCapture::nativeEventFilter(const QByteArray&, void*, qintptr*) { return false; }
