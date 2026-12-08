// SPDX-License-Identifier: GPL-2.0-only
#if os(iOS)
import CoreHaptics
import GameController
import QuartzCore
import UIKit

/// Presents the engine's story pulses on a controller or the handset.
@MainActor
final class MobileStoryHaptics {
    private static weak var activeView: MobileStoryHaptics?
    private let canPlay: () -> Bool
    private var attachedAt: CFTimeInterval = 0
    private var controllerObservers: [NSObjectProtocol] = []
    private var controller: GCController?
    private var controllerEngine: CHHapticEngine?
    private var handsetEngine: CHHapticEngine?
    private var player: CHHapticPatternPlayer?
    private var playingController = false
    private var storyUntil: CFTimeInterval = 0
    private var invalidatedThrough: CFTimeInterval = 0
    private let holdFeedback = UIImpactFeedbackGenerator(style: .medium)
    private let stepFeedback = UIImpactFeedbackGenerator(style: .light)

    init(canPlay: @escaping () -> Bool) {
        self.canPlay = canPlay
    }

    /// Install before starting the VM. The app callbacks only receive
    /// copied values after the synchronous engine callback returns.
    nonisolated static func installBridge() {
        TouchFeedback_SetHapticSink { kind in
            let request = CACurrentMediaTime()
            DispatchQueue.main.async {
                MobileStoryHaptics.activeView?.playTouchFeedback(kind, requestedAt: request)
            }
        }
        StoryHaptics_SetSink { pulses, count, controller in
            guard let pulses, (1...16).contains(count) else { return }
            let request = CACurrentMediaTime()
            let envelope = Array(UnsafeBufferPointer(start: pulses, count: count))
            let activeName = controller.map { String(cString: $0) }
            DispatchQueue.main.async {
                MobileStoryHaptics.activeView?.play(envelope, controllerName: activeName, requestedAt: request)
            }
        }
    }

    func attach() {
        guard controllerObservers.isEmpty else { return }
        attachedAt = CACurrentMediaTime()
        Self.activeView = self
        let notifications = NotificationCenter.default
        controllerObservers.append(notifications.addObserver(
            forName: .GCControllerDidDisconnect, object: nil, queue: .main
        ) { [weak self] notification in
            guard let removed = notification.object as? GCController else { return }
            DispatchQueue.main.async {
                guard let self, self.controller === removed else { return }
                self.cancel()
                self.releaseController()
            }
        })
        controllerObservers.append(notifications.addObserver(
            forName: .GCControllerDidConnect, object: nil, queue: .main
        ) { [weak self] notification in
            guard let connected = notification.object as? GCController, connected.extendedGamepad != nil else { return }
            DispatchQueue.main.async {
                guard let self, !self.playingController else { return }
                self.cancel()
            }
        })
    }

    func detach() {
        if Self.activeView === self { Self.activeView = nil }
        for observer in controllerObservers { NotificationCenter.default.removeObserver(observer) }
        controllerObservers.removeAll()
        cancel()
        releaseController()
        handsetEngine?.stop(completionHandler: nil)
        handsetEngine = nil
    }

    func cancel() {
        invalidatedThrough = CACurrentMediaTime()
        stopPlayer()
    }

    private func stopPlayer() {
        try? player?.cancel()
        player = nil
        playingController = false
        storyUntil = 0
    }

    private func playTouchFeedback(_ kind: Int32, requestedAt: CFTimeInterval) {
        let now = CACurrentMediaTime()
        guard requestedAt >= attachedAt, now - requestedAt <= 0.085, now >= storyUntil,
              UIApplication.shared.applicationState == .active, canPlay() else { return }
        if kind == 0 {
            holdFeedback.impactOccurred(intensity: 0.8)
        } else {
            stepFeedback.impactOccurred(intensity: 0.65)
        }
    }

    private func releaseController() {
        controllerEngine?.stop(completionHandler: nil)
        controllerEngine = nil
        controller = nil
    }

    private func play(_ pulses: [StoryHapticPulse_t], controllerName: String?, requestedAt: CFTimeInterval) {
        let age = CACurrentMediaTime() - requestedAt
        guard requestedAt >= attachedAt, requestedAt > invalidatedThrough, age <= 0.1,
              UIApplication.shared.applicationState == .active, canPlay() else { return }
        let duration = Self.duration(pulses)
        guard duration <= 4000, age * 1000 < Double(duration) else { return }
        if let controllerName {
            if player != nil && !playingController { stopPlayer() }
            let matches = GCController.controllers().filter { device in
                let name = device.vendorName.map { "\($0) \(device.productCategory)" } ?? device.productCategory
                return device.extendedGamepad != nil && name == controllerName
            }
            guard matches.count == 1, let target = matches.first else { return }
            guard let actuators = target.haptics, !actuators.supportedLocalities.isEmpty else { return }
            if controller !== target || controllerEngine == nil {
                if playingController { stopPlayer() }
                releaseController()
                controller = target
                controllerEngine = actuators.createEngine(withLocality: .default)
                configure(controllerEngine)
            }
            if !play(on: controllerEngine, pulses: pulses, duration: duration,
                     requestedAt: requestedAt, usingController: true), !playingController {
                releaseController()
            }
            return
        }
        // A controller can connect after the engine queued a handset cue.
        if GCController.controllers().contains(where: { $0.extendedGamepad != nil }) {
            if player != nil && !playingController { stopPlayer() }
            return
        }
        if playingController { stopPlayer() }
        releaseController()
        guard CHHapticEngine.capabilitiesForHardware().supportsHaptics else { return }
        if handsetEngine == nil {
            handsetEngine = try? CHHapticEngine()
            configure(handsetEngine)
        }
        if !play(on: handsetEngine, pulses: pulses, duration: duration,
                 requestedAt: requestedAt, usingController: false), player == nil {
            handsetEngine = nil
        }
    }

    private func configure(_ engine: CHHapticEngine?) {
        engine?.playsHapticsOnly = true
        engine?.isAutoShutdownEnabled = true
    }

    private func play(on engine: CHHapticEngine?, pulses: [StoryHapticPulse_t], duration: Int,
                      requestedAt: CFTimeInterval, usingController: Bool) -> Bool {
        guard let engine else { return false }
        do {
            try engine.start()
            let age = CACurrentMediaTime() - requestedAt
            guard let pattern = try Self.makePattern(pulses, duration: duration, elapsed: age) else { return false }
            let pending = try engine.makePlayer(with: pattern)
            stopPlayer()
            do {
                try pending.start(atTime: CHHapticTimeImmediate)
                player = pending
                playingController = usingController
                storyUntil = requestedAt + Double(duration) / 1000
                return true
            } catch {
                try? pending.cancel()
                return false
            }
        } catch {
            return false
        }
    }

    private static func duration(_ pulses: [StoryHapticPulse_t]) -> Int {
        pulses.map { Int($0.startMs) + Int($0.durationMs) }.max() ?? 0
    }

    private static func makePattern(_ pulses: [StoryHapticPulse_t], duration: Int,
                                    elapsed: TimeInterval) throws -> CHHapticPattern? {
        let startMs = max(Int((elapsed * 1000).rounded(.up)), Int(pulses.map(\.startMs).min() ?? 0))
        guard startMs < duration else { return nil }
        var intensity = [Float](repeating: 0, count: duration - startMs + 1)
        var sharpness = intensity
        var includesPulse = false
        // Core Haptics applies dynamic curves to all events in a pattern.
        // Emit one envelope, using the strongest pulse at each millisecond.
        for pulse in pulses {
            let start = Int(pulse.startMs), end = start + Int(pulse.durationMs)
            let begin = max(start, startMs)
            guard (1...100).contains(pulse.strength), begin < end else { continue }
            includesPulse = true
            for time in begin..<end {
                let envelope = min(1, Float(time - start + 1) / Float(max(1, pulse.attackMs)),
                                   Float(end - time) / Float(max(1, pulse.releaseMs)))
                let value = envelope * Float(pulse.strength) / 100
                let index = time - startMs
                if value > intensity[index] {
                    intensity[index] = value
                    sharpness[index] = Float(min(pulse.sharpness, 100)) / 100
                }
            }
        }
        guard includesPulse else { return nil }
        let delay = max(0, Double(startMs) / 1000 - elapsed)
        let event = CHHapticEvent(eventType: .hapticContinuous, parameters: [
            .init(parameterID: .hapticIntensity, value: 1), .init(parameterID: .hapticSharpness, value: 0),
            .init(parameterID: .attackTime, value: 0), .init(parameterID: .releaseTime, value: 0)
        ], relativeTime: delay, duration: Double(duration - startMs) / 1000)
        let curves: [CHHapticParameterCurve] = [
            .init(parameterID: .hapticIntensityControl, controlPoints: controlPoints(intensity), relativeTime: delay),
            .init(parameterID: .hapticSharpnessControl, controlPoints: controlPoints(sharpness), relativeTime: delay)
        ]
        return try CHHapticPattern(events: [event], parameterCurves: curves)
    }

    private static func controlPoints(_ samples: [Float]) -> [CHHapticParameterCurve.ControlPoint] {
        var points: [CHHapticParameterCurve.ControlPoint] = [.init(relativeTime: 0, value: samples[0])]
        for i in 1..<(samples.count - 1) {
            let rise = samples[i] - samples[i - 1], next = samples[i + 1] - samples[i]
            if abs(rise - next) > 0.00001 {
                points.append(.init(relativeTime: Double(i) / 1000, value: samples[i]))
            }
        }
        points.append(.init(relativeTime: Double(samples.count - 1) / 1000, value: samples[samples.count - 1]))
        return points
    }
}
#endif
