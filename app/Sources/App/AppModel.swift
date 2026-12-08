import Foundation
import SwiftUI

/// The launcher's state: where the game is, which languages it can run in,
/// the unpacking of the Chinese patch and the running engine.
@MainActor
final class AppModel: ObservableObject {
    enum Phase: Equatable {
        case starting
        case launcher
        case preparing(String)
        case playing
        case ended(Int32)
    }

    #if os(iOS) && !targetEnvironment(macCatalyst)
    @Published var phase: Phase = .starting
    #else
    @Published var phase: Phase = .launcher
    #endif
    @Published var gameFolder: URL?
    @Published var installation: GamePaths.Installation?
    @Published var hasCompletedProfile = false
    @Published var hasChinesePatch = false
    @Published var overlayReady = false
    @Published var progress: Double = 0
    @Published var errorMessage: String?
    @Published private(set) var installationArtworkRevision = 0
    @AppStorage("language") var languageRaw: String = GameLanguage.english.rawValue

    #if os(iOS)
    @Published private(set) var finishingSaveTransfer = false
    @Published private(set) var saveTransferStatus: String?
    private var saveTransfers: SaveTransferHost?
    private var afterSaveTransferStop: (() -> Void)?

    func pollSaveTransfers(in controller: GameViewController) {
        guard phase == .playing else { return }
        saveTransfers?.poll(in: controller)
    }

    func stopForSaveTransfer(then action: @escaping () -> Void) -> Bool {
        guard afterSaveTransferStop == nil else { return false }
        if phase == .playing {
            finishingSaveTransfer = true
            afterSaveTransferStop = action
            AppleHost_RequestQuit()
        } else {
            guard AppleHost_Running() == 0 else { return false }
            action()
        }
        return true
    }

    func finishOfflineSaveTransfer(_ message: String) {
        saveTransferStatus = message
        finishingSaveTransfer = false
    }
    #endif

    #if os(iOS) && !targetEnvironment(macCatalyst)
    @Published private(set) var installedGameFolders: [GamePaths.InstalledGameFolder] = []
    @Published private(set) var importingGame = false
    @Published private(set) var importedBytes: Int64 = 0
    @Published private(set) var importSize: Int64?
    @Published private(set) var wifiImportActive = false
    @Published private(set) var wifiImportAddress: String?
    @Published private(set) var importNotice: String?
    @Published private(set) var importedSaveNotices: [String] = []
    private var gameImport: Task<Void, Never>?
    private var importIdentity: UUID?
    var missingSelectedGameFolder: Bool {
        GamePaths.selectedInstalledGameFolder != nil && gameFolder == nil
    }

    func selectInstalledGame(_ folder: GamePaths.InstalledGameFolder) {
        guard phase == .launcher, !importingGame,
              installedGameFolders.contains(where: { $0.id == folder.id }) else { return }
        GamePaths.selectedInstalledGameFolder = folder.id
        errorMessage = nil
        refresh()
    }

    private func beginGameImport() -> UUID {
        let identity = UUID()
        importIdentity = identity
        errorMessage = nil
        importNotice = nil
        importedSaveNotices = []
        importingGame = true
        importedBytes = 0
        importSize = nil
        return identity
    }

    func importGameFolder(_ result: Result<URL, Error>, zip: Bool = false) {
        guard phase == .launcher, !importingGame else { return }
        let url: URL
        do {
            url = try result.get()
        } catch {
            if (error as NSError).code != NSUserCancelledError { errorMessage = error.localizedDescription }
            return
        }
        transfer.stop()
        let identity = beginGameImport()
        gameImport = Task.detached(priority: .userInitiated) { [weak self] in
            let report: (Int64, Int64?) -> Void = { bytes, size in
                Task { @MainActor [weak self] in
                    self?.reportGameImport(identity, bytes: bytes, size: size)
                }
            }
            do {
                let installed: GameFolderImport.Installed
                if zip { installed = try GameFolderImport.copyZIP(from: url, progress: report) }
                else { installed = try GameFolderImport.copy(from: url, progress: report) }
                await self?.completeGameImport(identity, installed: installed, error: nil,
                    notice: zip ? (installed.skippedSaves ? "Import complete. Keep the ZIP to review skipped saves." :
                        "Import complete. You can delete the downloaded ZIP.") : nil)
            } catch is CancellationError {
                await self?.completeGameImport(identity, installed: nil, error: nil)
            } catch {
                await self?.completeGameImport(identity, installed: nil, error: error.localizedDescription)
            }
        }
    }

    func startWiFiGameImport() {
        guard phase == .launcher, !importingGame else { return }
        let identity = beginGameImport()
        wifiImportActive = true
        do {
            try transfer.startBrowser(address: { [weak self] address in
                Task { @MainActor in
                    guard let self, self.importIdentity == identity else { return }
                    self.wifiImportAddress = address
                }
            }, progress: { [weak self] bytes, size in
                Task { @MainActor in self?.reportGameImport(identity, bytes: bytes, size: size) }
            }, completion: { [weak self] installed, error in
                Task { @MainActor in
                    self?.completeGameImport(identity, installed: installed, error: error,
                        notice: installed == nil ? nil : "Transfer complete. You can play now.")
                }
            })
        } catch {
            completeGameImport(identity, installed: nil, error: error.localizedDescription)
        }
    }

    func cancelGameImport() {
        gameImport?.cancel()
        cancelWiFiGameImport()
    }

    func cancelWiFiGameImport() {
        if wifiImportActive { transfer.cancelBrowser() }
    }

    private func reportGameImport(_ identity: UUID, bytes: Int64, size: Int64?) {
        guard importIdentity == identity else { return }
        importedBytes = bytes
        importSize = size
    }

    private func completeGameImport(_ identity: UUID, installed: GameFolderImport.Installed?, error: String?,
                                    notice: String? = nil) {
        guard importIdentity == identity else { return }
        if installed != nil { GamePaths.selectedInstalledGameFolder = GameFolderImport.folderName }
        importingGame = false
        gameImport = nil
        importIdentity = nil
        wifiImportActive = false
        wifiImportAddress = nil
        importNotice = notice
        if installed?.importedSaves == true {
            importedSaveNotices.append("Included FVHD saves or progress imported.")
        }
        if installed?.skippedSaves == true {
            importedSaveNotices.append("Existing saves and progress were kept. Use Save Transfers to review any files that were skipped.")
        }
        errorMessage = error
        refresh()
        if installed != nil { installationArtworkRevision += 1 }
    }
    #endif

    let transfer = TransferServer()

    var hasEnglishPatch: Bool { installation?.english == true }
    var supportsCompletedProfile: Bool { hasEnglishPatch && installation?.steamSaveProfile == nil }
    var readyToPlay: Bool { installation?.ready == true }

    var language: GameLanguage {
        get { GameLanguage(rawValue: languageRaw) ?? .japanese }
        set { languageRaw = newValue.rawValue }
    }

    var availableLanguages: [GameLanguage] {
        var choices: [GameLanguage] = [hasEnglishPatch ? .english : .japanese]
        if hasChinesePatch && !hasEnglishPatch { choices.append(.chinese) }
        return choices
    }

    init() {
        transfer.onFileReceived = { [weak self] in
            Task { @MainActor in self?.refreshIfIdle() }
        }
        #if os(iOS) && !targetEnvironment(macCatalyst)
        GameFolderImport.recover()
        #endif
        refresh()
        DebugScript.redirectLogIfRequested()
        if let lang = DebugScript.autostart {
            language = lang
            if phase == .launcher { DispatchQueue.main.async { self.start() } }
        }
    }

    func activate() {
        if phase == .starting {
            start()
        } else {
            refreshIfIdle()
        }
    }

    /// The game folder the player picked (Mac): remembered for the next launches.
    func choose(folder: URL) {
        let accessing = folder.startAccessingSecurityScopedResource()
        defer { if accessing { folder.stopAccessingSecurityScopedResource() } }
        if GamePaths.isGameFolder(folder) {
            GamePaths.chosenGameFolder = folder
            errorMessage = nil
        } else {
            errorMessage = "Select the game folder that contains sysprg.arc and system.arc."
        }
        refresh()
    }

    /// Coming back to the front: files may have been copied in meanwhile.
    func refreshIfIdle() {
        #if os(iOS) && !targetEnvironment(macCatalyst)
        if importingGame { return }
        #endif
        if phase == .launcher { refresh() }
    }

    func recheckInstallation() {
        errorMessage = nil
        refresh()
        installationArtworkRevision += 1
    }

    /// Look for the game files and the patch again (after a copy or a transfer).
    func refresh() {
        #if os(iOS) && !targetEnvironment(macCatalyst)
        installedGameFolders = GamePaths.installedGameFolders()
        if let selected = GamePaths.selectedInstalledGameFolder {
            gameFolder = installedGameFolders.first(where: { $0.id == selected })?.url
        } else {
            gameFolder = installedGameFolders.first?.url
        }
        #else
        gameFolder = GamePaths.findGameFolder()
        #endif
        installation = gameFolder.map(GamePaths.inspect)
        hasCompletedProfile = GamePaths.hasCompletedProfile
        if let folder = gameFolder {
            overlayReady = overlayIsCurrent(for: folder)
            hasChinesePatch = overlayReady || GamePaths.fileExists(named: "BGI-CHS.exe", in: folder)
        } else {
            hasChinesePatch = false
            overlayReady = false
        }
        if gameFolder != nil && !availableLanguages.contains(language) {
            language = availableLanguages[0]
        }
    }

    /// The unpacked patch matches the BGI-CHS.exe of this folder (size and date recorded at unpacking).
    private func overlayIsCurrent(for folder: URL) -> Bool {
        let marker = GamePaths.chineseOverlay.appendingPathComponent(".source")
        guard let recorded = try? String(contentsOf: marker, encoding: .utf8) else { return false }
        #if os(iOS) && !targetEnvironment(macCatalyst)
        let fields = recorded.split(separator: "\n", maxSplits: 1, omittingEmptySubsequences: false)
        guard let first = fields.first, !first.isEmpty else { return false }
        if fields.count == 2 {
            guard let installed = installedGameFolders.first(where: { $0.url == folder }),
                  installed.id == String(fields[1]) else { return false }
        } else if installedGameFolders.first?.url != folder {
            return false // A legacy marker belongs to the former automatic selection.
        }
        let signature = String(first)
        #else
        let signature = recorded
        #endif
        guard let exe = GamePaths.file(named: "BGI-CHS.exe", in: folder) else {
            return true // the patch was unpacked earlier and the executable removed since: keep using it
        }
        return signature == Self.signature(of: exe)
    }

    private static func signature(of url: URL) -> String {
        let attrs = try? FileManager.default.attributesOfItem(atPath: url.path)
        let size = (attrs?[.size] as? NSNumber)?.int64Value ?? 0
        let date = (attrs?[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0
        return "\(size)-\(Int(date))"
    }

    func importCompletedProfile(_ result: Result<URL, Error>) {
        guard phase == .launcher, readyToPlay, language == .english, supportsCompletedProfile else { return }
        do {
            try GamePaths.importCompletedProfile(from: result.get())
            hasCompletedProfile = true
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func start(completed: Bool = false) {
        let automatic = phase == .starting
        guard automatic || phase == .launcher else { return }
        defer {
            if phase == .starting { phase = .launcher }
        }
        #if os(iOS) && !targetEnvironment(macCatalyst)
        guard !importingGame else { return }
        #endif
        let selectedFolder = gameFolder?.resolvingSymlinksInPath().standardizedFileURL
        let selectedSteamProfile = installation?.steamSaveProfile
        refresh()
        guard let folder = gameFolder, readyToPlay, availableLanguages.contains(language) else {
            if !automatic { errorMessage = "Check that the game files finished copying, then try Play again." }
            return
        }
        if !automatic, let selectedFolder,
           folder.resolvingSymlinksInPath().standardizedFileURL != selectedFolder ||
           installation?.steamSaveProfile != selectedSteamProfile {
            errorMessage = "The installation changed. Check the selection and tap Play again."
            return
        }
        if completed && (language != .english || !supportsCompletedProfile || !hasCompletedProfile) { return }
        errorMessage = nil
        if language == .chinese && !overlayReady {
            unpackChinesePatch(folder: folder)
            return
        }
        launch(folder: folder, completed: completed)
    }

    private func launch(folder: URL, completed: Bool = false) {
        let overlay = language == .chinese ? GamePaths.chineseOverlay : nil
        let steamProfile = installation?.steamSaveProfile
        let saves = GamePaths.saves(for: language, completed: completed, steamProfile: steamProfile)
        do {
            try FileManager.default.createDirectory(at: saves, withIntermediateDirectories: true)
        } catch {
            errorMessage = "Could not open the save profile. \(error.localizedDescription)"
            phase = .launcher
            return
        }
        EngineBridge.onEnd = { [weak self] code in self?.gameEnded(code) }
        transfer.stop()
        if EngineBridge.start(gameFolder: folder, saveFolder: saves, language: language, overlay: overlay, steam: steamProfile != nil) {
            #if os(iOS)
            let profile = SaveTransferProfile(language: language, steamProfile: steamProfile, completed: completed)
            saveTransfers = SaveTransferHost(profile: profile, model: self)
            #endif
            phase = .playing
            DebugScript.runIfRequested()
        } else {
            errorMessage = "Could not start the engine. Check that the game files finished copying."
            phase = .launcher
        }
    }

    private func gameEnded(_ code: Int32) {
        phase = code == Int32(ENGINE_EXIT_SETUP) ? .launcher : .ended(code)
        #if os(iOS)
        saveTransfers = nil
        let action = afterSaveTransferStop
        afterSaveTransferStop = nil
        action?()
        #endif
    }

    /// Unpack BGI-CHS.exe's virtual file system (the translated scripts and pictures).
    private func unpackChinesePatch(folder: URL) {
        guard let exe = GamePaths.file(named: "BGI-CHS.exe", in: folder) else {
            errorMessage = "BGI-CHS.exe is missing. The Chinese patch could not be loaded."
            return
        }
        let signature = Self.signature(of: exe)
        #if os(iOS) && !targetEnvironment(macCatalyst)
        guard let installed = installedGameFolders.first(where: { $0.url == folder }) else {
            errorMessage = "Select the game folder again before unpacking the patch."
            return
        }
        let receipt = signature + "\n" + installed.id
        #else
        let receipt = signature
        #endif
        phase = .preparing("Unpacking the Chinese patch…")
        progress = 0
        let out = GamePaths.chineseOverlay
        Task.detached(priority: .userInitiated) {
            try? FileManager.default.removeItem(at: out)
            var err = [CChar](repeating: 0, count: 256)
            let box = await ProgressBox(model: self)
            let count = withExtendedLifetime(box) {
                Evb_Extract(exe.path, out.path, { user, done, total in
                    let box = Unmanaged<ProgressBox>.fromOpaque(user!).takeUnretainedValue()
                    let fraction = total > 0 ? Double(done) / Double(total) : 0
                    box.report(fraction)
                    return 1
                }, Unmanaged.passUnretained(box).toOpaque(), &err, err.count)
            }
            let message = String(cString: err)
            await MainActor.run {
                guard case .preparing = self.phase, self.gameFolder == folder else { return }
                if count > 0 {
                    guard GamePaths.isGameFolder(folder), Self.signature(of: exe) == signature else {
                        self.phase = .launcher
                        self.errorMessage = "The game files changed during unpacking. Check the installation and try again."
                        self.refresh()
                        return
                    }
                    try? receipt.write(to: out.appendingPathComponent(".source"), atomically: true, encoding: .utf8)
                    self.overlayReady = true
                    self.launch(folder: folder)
                } else {
                    self.errorMessage = "Could not unpack the Chinese patch. \(message)"
                    self.phase = .launcher
                }
            }
        }
    }

    /// Back to the launcher after the engine ended: the engine cannot run twice
    /// in one process, so the app quits when the player asks to play again.
    func quitApp() {
        exit(0)
    }
}

/// Carries the unpacker's progress from its C callback to the model.
private final class ProgressBox: @unchecked Sendable {
    private weak var model: AppModel?

    @MainActor init(model: AppModel) {
        self.model = model
    }

    func report(_ fraction: Double) {
        Task { @MainActor in self.model?.progress = fraction }
    }
}
