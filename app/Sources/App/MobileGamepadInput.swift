#if os(iOS)
import Foundation
import GameController

/// Normalizes GameController data on the main queue. The engine resolves
/// actions and holds, including stick and trigger thresholds.
final class MobileGamepadInput {
    private struct Sample {
        let buttons: [Bool]
        let axes: [Int32]

        init(_ pad: GCExtendedGamepad) {
            // Apple's face elements describe positions, independent of the glyphs.
            buttons = [
                pad.buttonA.isPressed, pad.buttonB.isPressed, pad.buttonX.isPressed, pad.buttonY.isPressed,
                pad.buttonOptions?.isPressed == true, pad.buttonMenu.isPressed,
                pad.leftShoulder.isPressed, pad.rightShoulder.isPressed,
                pad.leftThumbstickButton?.isPressed == true, pad.rightThumbstickButton?.isPressed == true,
                pad.dpad.up.isPressed, pad.dpad.down.isPressed, pad.dpad.left.isPressed, pad.dpad.right.isPressed
            ]
            func axis(_ value: Float) -> Int32 {
                Int32((min(1, max(-1, value)) * 32767).rounded())
            }
            axes = [
                axis(pad.leftThumbstick.xAxis.value), axis(-pad.leftThumbstick.yAxis.value),
                axis(pad.rightThumbstick.xAxis.value), axis(-pad.rightThumbstick.yAxis.value),
                axis(pad.leftTrigger.value), axis(pad.rightTrigger.value)
            ]
        }

        var neutral: Bool {
            !buttons.contains(true) && axes.allSatisfy { abs($0) < 8192 }
        }
    }

    private final class Device {
        let id: Int32
        let pad: GCExtendedGamepad
        var reported: Sample
        var armed: Bool

        init(id: Int32, pad: GCExtendedGamepad) {
            let initial = Sample(pad)
            self.id = id
            self.pad = pad
            reported = initial
            armed = initial.neutral
        }

        func rearmAtRest() {
            reported = Sample(pad)
            armed = reported.neutral
        }
    }

    private let canRoute: () -> Bool
    var onUnavailableBack: (() -> Void)?
    private var devices: [ObjectIdentifier: Device] = [:]
    private var observers: [NSObjectProtocol] = []
    private var nextID: Int32 = 1
    private var available = false
    private var lastTouch: TimeInterval?

    init(canRoute: @escaping () -> Bool) {
        self.canRoute = canRoute
    }

    func start() {
        guard observers.isEmpty else { return }
        let center = NotificationCenter.default
        observers.append(center.addObserver(forName: .GCControllerDidConnect, object: nil, queue: .main) { [weak self] note in
            if let controller = note.object as? GCController { self?.attach(controller) }
        })
        observers.append(center.addObserver(forName: .GCControllerDidDisconnect, object: nil, queue: .main) { [weak self] note in
            if let controller = note.object as? GCController { self?.detach(ObjectIdentifier(controller)) }
        })
        GCController.controllers().forEach(attach)
    }

    func stop() {
        suspend()
        observers.forEach { NotificationCenter.default.removeObserver($0) }
        observers.removeAll()
        for key in Array(devices.keys) {
            detach(key)
        }
    }

    func refreshAvailability() {
        setAvailable(canRoute())
    }

    func suspend() {
        setAvailable(false)
    }

    func takeTouchOwnership(at timestamp: TimeInterval) {
        guard lastTouch != timestamp else { return }
        lastTouch = timestamp
        refreshAvailability()
        guard available else { return }
        AppleHost_PadTouch()
        devices.values.forEach { $0.rearmAtRest() }
    }

    private func setAvailable(_ value: Bool) {
        guard value != available else { return }
        available = value
        AppleHost_SetPadAvailable(value ? 1 : 0)
        devices.values.forEach { $0.rearmAtRest() }
    }

    private func attach(_ controller: GCController) {
        let key = ObjectIdentifier(controller)
        guard devices[key] == nil, let profile = controller.extendedGamepad else { return }
        controller.handlerQueue = .main
        let device = Device(id: nextID, pad: profile)
        nextID += 1
        devices[key] = device
        let name = controller.vendorName.map { "\($0) \(controller.productCategory)" } ?? controller.productCategory
        name.withCString { AppleHost_PadConnect(device.id, $0) }
        profile.valueChangedHandler = { [weak self, weak device] _, _ in
            guard let self, let device, self.devices[key] === device else { return }
            self.route(device)
        }
    }

    private func detach(_ key: ObjectIdentifier) {
        guard let device = devices.removeValue(forKey: key) else { return }
        device.pad.valueChangedHandler = nil
        AppleHost_PadDisconnect(device.id)
    }

    private func route(_ device: Device) {
        refreshAvailability()
        let sample = Sample(device.pad)
        let previous = device.reported
        device.reported = sample
        if !available && device.armed && sample.buttons[1] && !previous.buttons[1] {
            onUnavailableBack?()
        }
        guard available, device.armed else {
            device.armed = sample.neutral
            return
        }
        for index in sample.buttons.indices where sample.buttons[index] != previous.buttons[index] {
            AppleHost_PadButton(device.id, Int32(index), sample.buttons[index] ? 1 : 0)
        }
        for index in sample.axes.indices where sample.axes[index] != previous.axes[index] {
            AppleHost_PadAxis(device.id, Int32(index), sample.axes[index])
        }
    }
}
#endif
