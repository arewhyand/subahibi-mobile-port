import AVFoundation
import SwiftUI

@main
struct SubahibiApp: App {
    @StateObject private var model = AppModel()
    @Environment(\.scenePhase) private var scenePhase

    init() {
        Self.configureAudio()
    }

    var body: some Scene {
        WindowGroup {
            RootView()
                .environmentObject(model)
                .preferredColorScheme(.dark)
        }
        .onChange(of: scenePhase, initial: true) { _, phase in
            AppleHost_SetActive(phase == .active ? 1 : 0)
            if phase == .active {
                Self.resumeAudio()
                model.activate()
            }
        }
        #if os(visionOS)
        .defaultSize(width: 1280, height: 960)
        #endif
    }

    /// Game sound plays even with the silent switch on, and comes back after a call.
    private static func configureAudio() {
        NotificationCenter.default.addObserver(forName: AVAudioSession.interruptionNotification, object: nil,
                                               queue: .main) { note in
            guard let raw = note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt,
                  AVAudioSession.InterruptionType(rawValue: raw) == .ended,
                  let options = note.userInfo?[AVAudioSessionInterruptionOptionKey] as? UInt,
                  AVAudioSession.InterruptionOptions(rawValue: options).contains(.shouldResume) else { return }
            Self.resumeAudio()
        }
    }

    static func applyAudioMix(_ allowsOtherAudio: Bool) {
        let session = AVAudioSession.sharedInstance()
        let options: AVAudioSession.CategoryOptions = allowsOtherAudio ? [.mixWithOthers] : []
        do {
            if session.category != .playback || session.categoryOptions != options {
                try session.setCategory(.playback, mode: .default, options: options)
            }
            try session.setActive(true)
        } catch {
            fputs("bgi: audio mixing could not be set: \(error)\n", stderr)
        }
    }

    private static func resumeAudio() {
        guard Reading_AudioPreferenceReady() != 0 else { return }
        do {
            try AVAudioSession.sharedInstance().setActive(true)
            AppleHost_AudioResume()
        } catch {
            fputs("bgi: audio session could not resume: \(error)\n", stderr)
        }
    }
}

struct RootView: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        switch model.phase {
        case .starting:
            Color.black
                .ignoresSafeArea()
                .persistentSystemOverlays(.hidden)
                .accessibilityHidden(true)
        case .playing:
            #if os(iOS)
            GameView(pollSaveTransfers: model.pollSaveTransfers(in:))
                .ignoresSafeArea()
                .persistentSystemOverlays(.hidden)
            #else
            GameView()
                .ignoresSafeArea()
                .persistentSystemOverlays(.hidden)
            #endif
        case .preparing(let message):
            ProgressScreen(message: message, progress: model.progress)
        case .ended:
            EndedScreen()
        case .launcher:
            LauncherView()
        }
    }
}

struct GameView: UIViewControllerRepresentable {
    var pollSaveTransfers: ((GameViewController) -> Void)? = nil

    func makeUIViewController(context: Context) -> GameViewController {
        let controller = GameViewController()
        controller.pollSaveTransfers = pollSaveTransfers
        return controller
    }

    func updateUIViewController(_ controller: GameViewController, context: Context) {}

    static func dismantleUIViewController(_ controller: GameViewController, coordinator: ()) {
        controller.stopCursorUpdates()
    }
}

struct ProgressScreen: View {
    let message: String
    let progress: Double

    var body: some View {
        VStack(spacing: 24) {
            Text(message).font(.title2)
            ProgressView(value: progress).frame(maxWidth: 480)
            Text("\(Int(progress * 100))%").monospacedDigit().foregroundStyle(.secondary)
        }
        .padding(48)
    }
}

struct EndedScreen: View {
    @EnvironmentObject private var model: AppModel

    var body: some View {
        VStack(spacing: 24) {
            Text("Game closed").font(.largeTitle)
            #if os(iOS)
            if model.finishingSaveTransfer {
                ProgressView("Finishing save transfer…")
            } else {
                if let status = model.saveTransferStatus { Text(status) }
                close
            }
            #else
            close
            #endif
        }
        .padding(48)
    }

    private var close: some View {
        VStack(spacing: 24) {
            Text("Reopen SubaHibi to play again.").foregroundStyle(.secondary)
            Button("Close app") { model.quitApp() }.buttonStyle(.borderedProminent)
        }
    }
}
