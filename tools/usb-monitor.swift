import AppKit
import IOKit

private enum DeviceKind: CaseIterable {
    case usb, serial

    var serviceClass: String {
        switch self {
        case .usb: return "IOUSBHostDevice"
        case .serial: return "IOSerialBSDClient"
        }
    }

    var label: String {
        switch self {
        case .usb: return "USB"
        case .serial: return "Serial"
        }
    }
}

private struct Device {
    let kind: DeviceKind
    let name: String
}

private final class USBMonitor {
    private let port = IONotificationPortCreate(kIOMainPortDefault)
    private var watches: [io_iterator_t: (kind: DeviceKind, connected: Bool)] = [:]
    private var devices: [UInt64: Device] = [:]

    var onChange: ((Device, Bool) -> Void)?

    deinit {
        for iterator in watches.keys { IOObjectRelease(iterator) }
        if let port { IONotificationPortDestroy(port) }
    }

    func start() -> Bool {
        guard let port else { return false }
        var ready = true
        for kind in DeviceKind.allCases {
            for connected in [false, true] {
                let notification = connected ? kIOFirstMatchNotification : kIOTerminatedNotification
                var iterator: io_iterator_t = 0
                let status = IOServiceAddMatchingNotification(
                    port, notification, IOServiceMatching(kind.serviceClass), { context, iterator in
                        guard let context else { return }
                        Unmanaged<USBMonitor>.fromOpaque(context).takeUnretainedValue()
                            .drain(iterator, report: true)
                    }, Unmanaged.passUnretained(self).toOpaque(), &iterator
                )
                guard status == KERN_SUCCESS else {
                    ready = false
                    continue
                }
                watches[iterator] = (kind, connected)
                // Draining the initial iterator takes inventory and arms future notifications.
                drain(iterator, report: false)
            }
        }
        IONotificationPortSetDispatchQueue(port, .main)
        return ready
    }

    func names(for kind: DeviceKind) -> [String] {
        devices.values.filter { $0.kind == kind }.map(\.name).sorted {
            $0.localizedStandardCompare($1) == .orderedAscending
        }
    }

    private func drain(_ iterator: io_iterator_t, report: Bool) {
        guard let watch = watches[iterator] else { return }
        while case let entry = IOIteratorNext(iterator), entry != IO_OBJECT_NULL {
            defer { IOObjectRelease(entry) }
            var id: UInt64 = 0
            guard IORegistryEntryGetRegistryEntryID(entry, &id) == KERN_SUCCESS else { continue }
            if watch.connected {
                guard devices[id] == nil, let name = deviceName(entry, kind: watch.kind) else { continue }
                let device = Device(kind: watch.kind, name: name)
                devices[id] = device
                if report { onChange?(device, true) }
            } else if let device = devices.removeValue(forKey: id), report {
                onChange?(device, false)
            }
        }
    }

    private func deviceName(_ entry: io_registry_entry_t, kind: DeviceKind) -> String? {
        if kind == .serial {
            guard let path = property(entry, "IOCalloutDevice") as? String else { return nil }
            let commonUSBPath = ["/dev/cu.usb", "/dev/cu.wchusb", "/dev/cu.SLAB_USB"]
                .contains { path.hasPrefix($0) }
            return commonUSBPath || hasUSBParent(entry) ? path : nil
        }

        var registryName = [CChar](repeating: 0, count: 128)
        let name = property(entry, "USB Product Name") as? String
            ?? (IORegistryEntryGetName(entry, &registryName) == KERN_SUCCESS
                ? String(cString: registryName) : "USB device")
        guard let vendor = property(entry, "idVendor") as? NSNumber,
              let product = property(entry, "idProduct") as? NSNumber else { return name }
        return name + String(format: "  [%04X:%04X]", vendor.uint32Value, product.uint32Value)
    }

    private func hasUSBParent(_ entry: io_registry_entry_t) -> Bool {
        var parent: io_registry_entry_t = 0
        guard IORegistryEntryGetParentEntry(entry, kIOServicePlane, &parent) == KERN_SUCCESS else {
            return false
        }
        defer { IOObjectRelease(parent) }
        return IOObjectConformsTo(parent, DeviceKind.usb.serviceClass) != 0 || hasUSBParent(parent)
    }

    private func property(_ entry: io_registry_entry_t, _ key: String) -> Any? {
        IORegistryEntryCreateCFProperty(entry, key as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue()
    }
}

private final class MonitorWindow: NSObject, NSApplicationDelegate {
    private let monitor = USBMonitor()
    private let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 680, height: 440),
                                  styleMask: [.titled, .closable, .miniaturizable, .resizable],
                                  backing: .buffered, defer: false)
    private let devices = NSTextView.scrollableTextView()
    private let events = NSTextView.scrollableTextView()
    private let status = NSTextField(labelWithString: "Waiting for USB changes…")
    private let time = DateFormatter()

    func applicationDidFinishLaunching(_ notification: Notification) {
        time.dateFormat = "HH:mm:ss.SSS"
        window.title = "USB Monitor"
        window.contentMinSize = NSSize(width: 430, height: 300)
        window.center()

        configureText(devices)
        configureText(events)

        let clearButton = NSButton(title: "Clear log", target: self, action: #selector(clearLog))
        let eventHeader = NSStackView(views: [heading("Activity"), NSView(), clearButton])
        let layout = NSStackView(views: [heading("Connected now"), devices, eventHeader, events, status])
        layout.orientation = .vertical
        layout.alignment = .leading
        layout.spacing = 8
        layout.translatesAutoresizingMaskIntoConstraints = false
        let content = window.contentView!
        content.addSubview(layout)
        NSLayoutConstraint.activate([
            layout.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            layout.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            layout.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            layout.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16),
            devices.widthAnchor.constraint(equalTo: layout.widthAnchor),
            devices.heightAnchor.constraint(equalTo: layout.heightAnchor, multiplier: 0.4),
            eventHeader.widthAnchor.constraint(equalTo: layout.widthAnchor),
            events.widthAnchor.constraint(equalTo: layout.widthAnchor),
            events.heightAnchor.constraint(greaterThanOrEqualToConstant: 60),
        ])

        monitor.onChange = { [weak self] device, connected in
            self?.append(device: device, connected: connected)
            self?.showDevices()
        }
        if !monitor.start() {
            status.stringValue = "USB monitoring is partially unavailable."
        }
        showDevices()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    private func heading(_ title: String) -> NSTextField {
        let label = NSTextField(labelWithString: title)
        label.font = .systemFont(ofSize: 14, weight: .semibold)
        return label
    }

    private func configureText(_ scroll: NSScrollView) {
        scroll.borderType = .bezelBorder
        scroll.autohidesScrollers = true
        guard let text = scroll.documentView as? NSTextView else { return }
        text.isEditable = false
        text.isAutomaticLinkDetectionEnabled = false
        text.textContainerInset = NSSize(width: 8, height: 8)
        text.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
    }

    private func showDevices() {
        let usb = monitor.names(for: .usb)
        let serial = monitor.names(for: .serial)
        let usbLines = usb.isEmpty ? "  No USB devices detected" : usb.map { "  \($0)" }.joined(separator: "\n")
        let serialLines = serial.isEmpty ? "  No USB serial ports" : serial.map { "  \($0)" }.joined(separator: "\n")
        (devices.documentView as? NSTextView)?.string = "USB devices\n\(usbLines)\n\nUSB serial ports\n\(serialLines)"
    }

    private func append(device: Device, connected: Bool) {
        guard let text = events.documentView as? NSTextView else { return }
        let action = connected ? "+ Connected" : "− Disconnected"
        let line = "\(time.string(from: Date()))  \(action)  \(device.kind.label)  \(device.name)\n"
        let color: NSColor = connected ? .systemGreen : .systemOrange
        text.textStorage?.append(NSAttributedString(string: line, attributes: [
            .font: NSFont.monospacedSystemFont(ofSize: 12, weight: .regular),
            .foregroundColor: color,
        ]))
        text.scrollToEndOfDocument(nil)
    }

    @objc private func clearLog() {
        (events.documentView as? NSTextView)?.string = ""
    }
}

let app = NSApplication.shared
private let delegate = MonitorWindow()
app.setActivationPolicy(.regular)
app.delegate = delegate
app.run()
