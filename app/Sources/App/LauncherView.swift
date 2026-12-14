import SwiftUI
import UniformTypeIdentifiers
import CoreGraphics
#if os(iOS) && !targetEnvironment(macCatalyst)
import UIKit
#endif

/// The first screen: whether the game files are there, the language, and how
/// to bring the files onto this device.
struct LauncherView: View {
    @EnvironmentObject private var model: AppModel
    @ObservedObject private var transfer: TransferServerObserver = .shared
    @State private var choosingFolder = false
    @State private var choosingProgression = false
    #if os(iOS) && !targetEnvironment(macCatalyst)
    @Environment(\.scenePhase) private var scenePhase
    private enum ImportSource { case folder, zip, pc }
    @State private var importSource: ImportSource = .folder
    @State private var addressCopied = false
    @State private var choosingFont = false
    @State private var fontRole = SetupFonts.Role.dialogue
    @State private var updatingFont = false
    @State private var dialogueFontStatus = ""
    @State private var saveDatesFontStatus = ""
    @State private var fontFeedback: String?
    #endif
    @State private var replacingCopy = false
    @State private var backgroundArtwork: CGImage?
    @State private var titleLogo: CGImage?

    private var setupTint: Color {
        steam ? Color(red: 0.05, green: 0.12, blue: 0.18) : Color(red: 0.13, green: 0.10, blue: 0.17)
    }

    private var steam: Bool { model.installation?.steamSaveProfile != nil }

    private func setupText(_ text: String) -> String {
        let japanese = model.installation?.ready == true
            ? model.language == .japanese : Locale.current.language.languageCode?.identifier == "ja"
        guard japanese else { return text }
        return text.withCString { value in
            Subahibi_JapaneseSetupText(value).map { String(cString: $0) } ?? text
        }
    }

    var body: some View {
        GeometryReader { geometry in
            let landscape = geometry.size.width > geometry.size.height
            let wide = landscape && geometry.size.width >= 580
            ZStack {
                setupBackground(size: geometry.size)
                ScrollView {
                    VStack(spacing: landscape ? 14 : 22) {
                        header(landscape: landscape)
                        Group {
                            if wide {
                                HStack(alignment: .top, spacing: 26) {
                                    statusSection
                                    setupControls
                                }
                            } else {
                                VStack(alignment: .leading, spacing: 18) {
                                    statusSection
                                    setupControls
                                }
                            }
                        }
                    }
                    .padding(.horizontal, wide ? 30 : 16)
                    .padding(.vertical, 16)
                    .frame(maxWidth: wide ? 960 : 530)
                    .frame(maxWidth: .infinity)
                }
            }
        }
        .preferredColorScheme(.dark)
        .environment(\.font, .system(.body, design: .serif))
        .task(id: "\(model.gameFolder?.path ?? "")|\(model.readyToPlay)|\(model.installationArtworkRevision)") {
            backgroundArtwork = nil
            titleLogo = nil
            guard model.installation?.ready == true, let folder = model.gameFolder else { return }
            let editionUsesSteamLogo = steam
            let result = await Task.detached(priority: .utility) {
                (Self.readArtwork(folder: folder, logo: false, steam: editionUsesSteamLogo),
                 Self.readArtwork(folder: folder, logo: true, steam: editionUsesSteamLogo))
            }.value
            if !Task.isCancelled && folder == model.gameFolder {
                (backgroundArtwork, titleLogo) = result
            }
        }
        .onAppear {
            TransferServerObserver.shared.bind(model.transfer)
            model.refreshIfIdle()
        }
        #if os(iOS) && !targetEnvironment(macCatalyst)
        .onDisappear { model.cancelWiFiGameImport() }
        .onChange(of: scenePhase) { _, state in
            if state == .background { model.cancelWiFiGameImport() }
        }
        #endif
    }

    private var setupControls: some View {
        VStack(alignment: .leading, spacing: 14) {
            if let error = model.errorMessage {
                Label(setupText(error), systemImage: "exclamationmark.circle").foregroundStyle(.orange)
            }
            if model.readyToPlay {
                if model.availableLanguages.count > 1 { languageSection }
                startButton
                #if os(iOS) && !targetEnvironment(macCatalyst)
                if model.language == .english && model.supportsCompletedProfile {
                    completedProfile.disabled(updatingFont || model.importingGame)
                }
                #endif
            }
            #if targetEnvironment(macCatalyst)
            macFolderSection
            #else
            importSection
            #if os(iOS)
            if model.readyToPlay && model.language != .chinese { fontSection }
            #endif
            #endif
            footer
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func header(landscape: Bool) -> some View {
        VStack(spacing: 10) {
            if let titleLogo {
                Image(decorative: titleLogo, scale: 1)
                    .resizable().interpolation(.high).scaledToFit()
                    .frame(maxWidth: landscape ? 390 : 316, maxHeight: landscape ? 105 : 104)
                    .accessibilityLabel("Original game logo")
                    .accessibilityAddTraits(.isHeader)
            } else {
                Text("SubaHibi")
                    .font(.system(size: landscape ? 34 : 45, weight: .semibold, design: .serif))
                    .accessibilityAddTraits(.isHeader)
            }
            Divider().overlay(Color.white.opacity(0.16))
        }
        .frame(maxWidth: .infinity, minHeight: landscape ? 58 : 96)
    }

    private func setupBackground(size: CGSize) -> some View {
        ZStack {
            setupTint
            if let backgroundArtwork {
                Image(decorative: backgroundArtwork, scale: 1)
                    .resizable().interpolation(.high).scaledToFill()
                    .frame(width: size.width, height: size.height)
                    .clipped()
                    .accessibilityHidden(true)
                    .transition(.opacity)
            }
            LinearGradient(colors: [setupTint.opacity(0.70), setupTint.opacity(0.92)],
                           startPoint: .top, endPoint: .bottom)
        }
        .ignoresSafeArea()
    }

    nonisolated private static func readArtwork(folder: URL, logo: Bool, steam: Bool) -> CGImage? {
        let width = logo ? 1000 : 1280
        let height = logo ? 350 : 960
        var pixels = Data(count: width * height * MemoryLayout<UInt32>.size)
        let ready = pixels.withUnsafeMutableBytes { (raw: UnsafeMutableRawBufferPointer) in
            let colors = raw.bindMemory(to: UInt32.self)
            let loaded = folder.path.withCString { path in
                logo ? Subahibi_SetupLogo(path, steam ? 1 : 0, colors.baseAddress, Int32(width), Int32(height))
                     : Subahibi_SetupArtwork(path, colors.baseAddress, Int32(width), Int32(height))
            }
            if logo && loaded != 0 {
                for index in colors.indices {
                    let pixel = colors[index]
                    let alpha = pixel >> 24
                    let red = ((pixel >> 16 & 255) * alpha + 127) / 255
                    let green = ((pixel >> 8 & 255) * alpha + 127) / 255
                    let blue = ((pixel & 255) * alpha + 127) / 255
                    colors[index] = alpha << 24 | red << 16 | green << 8 | blue
                }
            }
            return loaded
        }
        guard ready != 0, let provider = CGDataProvider(data: pixels as CFData) else { return nil }
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                       bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB(),
                       bitmapInfo: [.byteOrder32Little, CGBitmapInfo(rawValue: (logo ? CGImageAlphaInfo.premultipliedFirst : .noneSkipFirst).rawValue)],
                       provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
    }

    private var statusSection: some View {
        Card {
            VStack(alignment: .leading, spacing: 8) {
                if let folder = model.gameFolder, let installation = model.installation {
                    if installation.ready {
                        Label(setupText("Game files ready"), systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                    } else {
                        Label(setupText("Installation needs attention"), systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                        ForEach(installation.problems, id: \.self) { problem in
                            Text(problem).font(.footnote)
                        }
                    }
                    Text(folder.lastPathComponent).font(.footnote).foregroundStyle(.secondary)
                    if installation.ready && installation.steamSaveProfile != nil {
                        Label(installation.steamFull ? "English Steam with Full Content Patch" : "English Steam",
                              systemImage: "character.book.closed")
                    } else if model.hasEnglishPatch && installation.ready {
                        Label("English FVHD", systemImage: "character.book.closed")
                        if !installation.missingBonusFiles.isEmpty {
                            Text("Translated bonus files missing. \(installation.missingBonusFiles.joined(separator: ", "))")
                                .font(.footnote).foregroundStyle(.secondary)
                        }
                    } else if model.hasChinesePatch {
                        Label(model.overlayReady ? "Chinese patch ready" : "Chinese patch detected. It will unpack on first launch.",
                              systemImage: "character.book.closed")
                    } else if installation.ready {
                        Label(setupText("Japanese Full Voice HD"), systemImage: "character.book.closed")
                    }
                } else {
                    #if os(iOS) && !targetEnvironment(macCatalyst)
                    if model.missingSelectedGameFolder {
                        Label(setupText("Selected game folder is missing"), systemImage: "exclamationmark.triangle.fill")
                            .foregroundStyle(.orange)
                        Text(setupText("Restore that folder in Files or choose another installation.")).font(.footnote)
                    } else {
                        missingGameFiles
                    }
                    #else
                    missingGameFiles
                    #endif
                }
                #if os(iOS) && !targetEnvironment(macCatalyst)
                if model.installedGameFolders.count > 1 || (model.gameFolder == nil && !model.installedGameFolders.isEmpty) {
                    Menu(setupText("Choose game folder")) {
                        ForEach(model.installedGameFolders) { folder in
                            Button {
                                model.selectInstalledGame(folder)
                            } label: {
                                if folder.url == model.gameFolder {
                                    Label(folder.label, systemImage: "checkmark")
                                } else {
                                    Text(folder.label)
                                }
                            }
                        }
                    }
                }
                #endif
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        } label: {
            Text(setupText("Game files"))
        }
    }

    private var missingGameFiles: some View {
        Label(setupText("Game files not found"), systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
    }

    private var languageSection: some View {
        Picker("Language", selection: Binding(get: { model.language }, set: { model.language = $0 })) {
            ForEach(model.availableLanguages) { lang in
                Text(lang.title).tag(lang)
            }
        }
        .pickerStyle(.segmented)
    }

    private var startButton: some View {
        Button {
            model.start()
        } label: {
            Text(setupText("Play")).font(.system(.title2, design: .serif, weight: .bold))
                .frame(maxWidth: .infinity, minHeight: 44)
        }
        .buttonStyle(SetupPlayStyle(steam: steam))
        #if os(iOS) && !targetEnvironment(macCatalyst)
        .disabled(model.importingGame || updatingFont)
        #endif
    }

    #if os(iOS) && !targetEnvironment(macCatalyst)
    private var fontSection: some View {
        Card {
            VStack(alignment: .leading, spacing: 8) {
                Text(setupText("Dialogue font") + "  ·  " + setupText(dialogueFontStatus))
                if steam { Text(setupText("Save dates") + "  ·  " + setupText(saveDatesFontStatus)) }
                Menu(setupText("Font options")) {
                    Button(setupText("Choose dialogue font")) { pickFont(.dialogue) }
                    if steam { Button(setupText("Choose save dates font")) { pickFont(.saveDates) } }
                    Button(setupText("Use default fonts")) {
                        SetupFonts.reset(useDeviceFonts: false)
                        fontFeedback = "Using default fonts."
                        updateFontStatus()
                    }
                    Button(setupText("Use device fonts")) {
                        SetupFonts.reset(useDeviceFonts: true)
                        fontFeedback = "Using device fonts."
                        updateFontStatus()
                    }
                }
                if updatingFont { ProgressView(setupText("Updating fonts…")) }
                if let fontFeedback { Text(setupText(fontFeedback)).font(.footnote) }
            }
            .disabled(updatingFont || model.importingGame)
            .task(id: model.gameFolder) { updateFontStatus() }
            .fileImporter(isPresented: $choosingFont, allowedContentTypes: [
                .font,
                UTType(filenameExtension: "ttc") ?? .font
            ], onCompletion: finishFontSelection)
        } label: {
            Text(setupText("Fonts (optional)"))
        }
    }

    private func pickFont(_ role: SetupFonts.Role) {
        fontRole = role
        choosingFont = true
    }

    private func updateFontStatus() {
        guard let game = model.gameFolder else { return }
        dialogueFontStatus = SetupFonts.status(.dialogue, in: game)
        saveDatesFontStatus = SetupFonts.status(.saveDates, in: game)
    }

    private func finishFontSelection(_ result: Result<URL, Error>) {
        let file: URL
        do {
            file = try result.get()
        } catch {
            if (error as NSError).code != NSUserCancelledError { fontFeedback = error.localizedDescription }
            return
        }
        let role = fontRole
        updatingFont = true
        fontFeedback = nil
        Task { @MainActor in
            do {
                try await Task.detached(priority: .userInitiated) {
                    try SetupFonts.save(file, as: role)
                }.value
                fontFeedback = role.label + " imported."
            } catch {
                fontFeedback = error.localizedDescription
            }
            updateFontStatus()
            updatingFont = false
        }
    }

    private var completedProfile: some View {
        Card {
            if model.hasCompletedProfile {
                Button("Play completed profile") { model.start(completed: true) }
            } else {
                Text("Import a Windows FVHD BGI.gdb to use its unlocked chapters and gallery in a separate save profile.")
                    .font(.footnote).foregroundStyle(.secondary)
                Button("Import BGI.gdb") { choosingProgression = true }
                    .fileImporter(isPresented: $choosingProgression, allowedContentTypes: [.data]) {
                        model.importCompletedProfile($0)
                    }
            }
        } label: {
            Text("Completed progression")
        }
    }
    #endif

    private var importSection: some View {
        Card {
            VStack(alignment: .leading, spacing: 12) {
                #if os(tvOS)
                Text("Send your game files from a Mac over the local network.")
                #elseif os(visionOS)
                Text("AirDrop the game folder from a Mac and save it to Files › On My Apple Vision Pro › Subahibi.")
                Text("You can also enable local network transfer and run the transfer command on your Mac.")
                #else
                Text(setupText("Choose your game folder in Files. Subahibi validates an independent copy before making it active."))
                    .font(.footnote).foregroundStyle(.secondary)
                #endif
                #if os(iOS) && !targetEnvironment(macCatalyst)
                importControls.disabled(updatingFont)
                #endif
                #if os(iOS) && !targetEnvironment(macCatalyst)
                DisclosureGroup(setupText("Advanced transfer")) { legacyTransferControls }
                    .disabled(model.importingGame)
                #else
                legacyTransferControls
                #endif
                Button(setupText("Check again")) { model.recheckInstallation() }
                #if os(iOS) && !targetEnvironment(macCatalyst)
                    .disabled(model.importingGame)
                #endif
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        } label: {
            Text(setupText("Install game files"))
        }
    }

    @ViewBuilder private var legacyTransferControls: some View {
        Toggle(setupText("Local network transfer for original archives"), isOn: Binding(
            get: { transfer.running },
            set: { $0 ? model.transfer.start() : model.transfer.stop() }))
        if transfer.running {
            #if os(iOS)
            Text(setupText("Network transfer saves files into Game.")).font(.footnote)
            #endif
            Text("Pairing code \(transfer.code)").font(.title3.monospacedDigit().bold())
            ForEach(TransferServer.addresses(), id: \.self) { ip in
                Text("python3 tools/push_data.py --host \(ip) --code \(transfer.code) <game-folder>")
                    .font(.system(.footnote, design: .monospaced))
            }
            if transfer.bytesReceived > 0 {
                Text("Received \(ByteCountFormatter.string(fromByteCount: transfer.bytesReceived, countStyle: .file))")
                    .foregroundStyle(.secondary)
            }
            if !transfer.lastEvent.isEmpty {
                Text(transfer.lastEvent).font(.footnote).foregroundStyle(.secondary)
            }
        }
    }

    #if os(iOS) && !targetEnvironment(macCatalyst)
    private var importControls: some View {
        VStack(alignment: .leading, spacing: 8) {
            if model.importingGame {
                if model.wifiImportActive {
                    if let address = model.wifiImportAddress {
                        Text(setupText("Open this address on your computer while both devices are on the same Wi-Fi network."))
                            .font(.footnote)
                        Text(address)
                            .font(.system(.footnote, design: .monospaced))
                            .textSelection(.enabled)
                            .accessibilityLabel(Text(address))
                        Button(setupText(addressCopied ? "Address copied" : "Copy address")) {
                            UIPasteboard.general.string = address
                            addressCopied = true
                        }
                        .buttonStyle(.bordered)
                    } else {
                        ProgressView(setupText("Starting Wi-Fi transfer…"))
                    }
                }
                if let total = model.importSize, total > 0 {
                    ProgressView(value: Double(model.importedBytes), total: Double(total)) {
                        Text(setupText("Importing game files"))
                    }
                    Text(ByteCountFormatter.string(fromByteCount: model.importedBytes, countStyle: .file))
                        .font(.footnote)
                } else if !model.wifiImportActive {
                    ProgressView(setupText("Importing game files"))
                }
                Button(setupText("Cancel import")) { model.cancelGameImport() }
                    .buttonStyle(.bordered)
            } else {
                Button(setupText("Import game folder")) { chooseImport(.folder) }
                    .buttonStyle(.bordered)
                Button(setupText("Import Game ZIP")) { chooseImport(.zip) }
                    .buttonStyle(.bordered)
                Button(setupText("Install from PC")) { chooseImport(.pc) }
                    .buttonStyle(.bordered)
                if let notice = model.importNotice {
                    Text(setupText(notice)).font(.footnote)
                } else if model.gameFolder?.lastPathComponent == GameFolderImport.folderName && model.readyToPlay {
                    Text(setupText("The validated app copy is ready. You can remove the original transfer if you no longer need it elsewhere."))
                        .font(.footnote)
                }
                ForEach(model.importedSaveNotices, id: \.self) { notice in
                    Text(setupText(notice)).font(.footnote)
                }
            }
            if let capacity = try? GamePaths.documents.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey])
                .volumeAvailableCapacityForImportantUsage {
                Text("\(ByteCountFormatter.string(fromByteCount: capacity, countStyle: .file)) free")
                    .font(.footnote).foregroundStyle(.secondary)
            }
        }
        .confirmationDialog(setupText("Replace the imported game copy?"), isPresented: $replacingCopy,
                            titleVisibility: .visible) {
            Button(setupText("Choose replacement")) { beginImport() }
            Button(setupText("Cancel"), role: .cancel) {}
        } message: {
            Text(setupText("The current game copy stays available unless the replacement passes validation. Saves and preferences are stored separately."))
        }
        .fileImporter(isPresented: $choosingFolder, allowedContentTypes: importSource == .zip ? [.zip] : [.folder]) {
            model.importGameFolder($0, zip: importSource == .zip)
        }
    }

    private func chooseImport(_ source: ImportSource) {
        importSource = source
        addressCopied = false
        if model.installedGameFolders.contains(where: { $0.id == GameFolderImport.folderName }) {
            replacingCopy = true
        } else {
            beginImport()
        }
    }

    private func beginImport() {
        if importSource == .pc { model.startWiFiGameImport() }
        else { choosingFolder = true }
    }
    #endif

    #if targetEnvironment(macCatalyst)
    /// The Mac plays the game where it is installed: the player points at the folder.
    private var macFolderSection: some View {
        Card {
            VStack(alignment: .leading, spacing: 12) {
                Text("Choose the folder containing sysprg.arc to play directly from that installation.")
                Button("Choose game folder…") { choosingFolder = true }
                    .fileImporter(isPresented: $choosingFolder, allowedContentTypes: [.folder]) { result in
                        if case .success(let url) = result { model.choose(folder: url) }
                    }
                Button(setupText("Check again")) { model.recheckInstallation() }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        } label: {
            Text("Game folder")
        }
    }
    #endif

    private var versionLabel: String? {
        guard let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String,
              let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String else { return nil }
        return "\(setupText("Version")) \(version) · \(setupText("Build")) \(build)"
    }

    private var footer: some View {
        VStack(alignment: .leading, spacing: 4) {
            #if targetEnvironment(macCatalyst)
            Text("Right-click for the menu, scroll for the backlog, or hold Control to fast-forward. Press Control–Command–F for full screen.")
            #else
            Text(setupText("Tap to advance. Tap with two fingers for the menu. Choose the long-press action in Controls."))
            #endif
            Text("Use game files from your own installation.")
            if let versionLabel { Text(verbatim: versionLabel).monospacedDigit() }
        }
        .font(.footnote)
        .foregroundStyle(.secondary)
    }
}

private struct SetupPlayStyle: ButtonStyle {
    var steam: Bool
    @Environment(\.isEnabled) private var enabled

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .foregroundStyle(Color(red: 0.10, green: 0.14, blue: 0.18))
            .background(LinearGradient(colors: steam ?
                [Color(red: 0.90, green: 0.95, blue: 0.99), Color(red: 0.57, green: 0.72, blue: 0.80)] :
                [Color(red: 0.94, green: 0.90, blue: 0.84), Color(red: 0.73, green: 0.67, blue: 0.68)],
                startPoint: .top, endPoint: .bottom), in: RoundedRectangle(cornerRadius: steam ? 4 : 22))
            .opacity(!enabled ? 0.38 : configuration.isPressed ? 0.72 : 1)
    }
}

/// A titled panel (GroupBox is not available on tvOS).
struct Card<Content: View, Label: View>: View {
    @ViewBuilder var content: Content
    @ViewBuilder var label: Label

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            label.font(.headline)
            content
        }
        .padding(20)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 14).fill(Color.white.opacity(0.08)))
    }
}

/// Republishes the transfer server's state for SwiftUI (the server itself
/// lives in the model and outlives the view).
final class TransferServerObserver: ObservableObject {
    static let shared = TransferServerObserver()

    @Published var running = false
    @Published var lastEvent = ""
    @Published var bytesReceived: Int64 = 0
    @Published var code = ""
    private var bound = false

    func bind(_ server: TransferServer) {
        guard !bound else { return }
        bound = true
        server.$running.receive(on: DispatchQueue.main).assign(to: &$running)
        server.$lastEvent.receive(on: DispatchQueue.main).assign(to: &$lastEvent)
        server.$bytesReceived.receive(on: DispatchQueue.main).assign(to: &$bytesReceived)
        server.$code.receive(on: DispatchQueue.main).assign(to: &$code)
    }
}
