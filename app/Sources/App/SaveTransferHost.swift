#if os(iOS)
import UIKit
import UniformTypeIdentifiers

struct SaveTransferProfile: Sendable {
    let id: String?
    let displayName: String
    let selection: Int32
    let directory: URL

    init(language: GameLanguage, steamProfile: String?, completed: Bool) {
        directory = GamePaths.saves(for: language, completed: completed, steamProfile: steamProfile)
        let sourceName: String
        switch steamProfile {
        case .some("steam-en"):
            id = "steam-en"
            selection = 3
            sourceName = "English Steam without the Full Content Patch"
        case .some("steam-full-en"):
            id = "steam-full-en"
            selection = 4
            sourceName = "English Steam with the Full Content Patch"
        case .some(_):
            id = nil
            selection = 0
            sourceName = "Steam"
        case nil:
            switch language {
            case .english:
                id = "fvhd-en"
                selection = 1
                sourceName = "English FVHD"
            case .japanese:
                id = "fvhd-ja"
                selection = 2
                sourceName = "Japanese FVHD"
            case .chinese:
                id = nil
                selection = 0
                sourceName = "FVHD with the Chinese patch"
            }
        }
        displayName = completed ? sourceName + " (completed profile)" : sourceName
    }
}

private struct TransferFile: Sendable {
    let url: URL
    func remove() { try? FileManager.default.removeItem(at: url.deletingLastPathComponent()) }
}

private enum TransferKind: Equatable, Sendable {
    case save, progress
}

private struct TransferError: LocalizedError {
    let errorDescription: String?

    init(_ message: String) { errorDescription = message }
}

private enum SaveTransferFiles {
    static func stage(_ source: URL, exportName: String? = nil, slotProfile: SaveTransferProfile? = nil) throws -> TransferFile {
        guard isRegularFile(source), !source.lastPathComponent.isEmpty else {
            throw TransferError("Choose a regular file in Files.")
        }
        let manager = FileManager.default
        let folder = manager.temporaryDirectory.appendingPathComponent("SaveTransfer-\(UUID().uuidString)", isDirectory: true)
        try manager.createDirectory(at: folder, withIntermediateDirectories: false,
                                    attributes: [.protectionKey: FileProtectionType.completeUntilFirstUserAuthentication])
        let file = TransferFile(url: folder.appendingPathComponent(exportName ?? source.lastPathComponent))
        do {
            if let id = slotProfile?.id, let root = slotProfile?.directory {
                let result = root.path.withCString { directory in
                    id.withCString { key in
                        source.path.withCString { path in
                            file.url.lastPathComponent.withCString { name in
                                folder.path.withCString { destination in
                                    SaveTransfer_ExportSlot(directory, key, path, name, destination)
                                }
                            }
                        }
                    }
                }
                guard result == 1 else { throw TransferError("The numbered save could not be exported.") }
            } else {
                try manager.copyItem(at: source, to: file.url)
            }
            return file
        } catch {
            file.remove()
            throw error
        }
    }

    static func isRegularFile(_ url: URL) -> Bool {
        guard url.isFileURL, let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey]) else { return false }
        return values.isRegularFile == true && values.isSymbolicLink != true
    }

    static func saves(in profile: SaveTransferProfile) -> [Int32: URL] {
        let folder = profile.directory.appendingPathComponent("UserData", isDirectory: true)
        let entries = (try? FileManager.default.contentsOfDirectory(at: folder,
                            includingPropertiesForKeys: [.isRegularFileKey, .isSymbolicLinkKey], options: .skipsHiddenFiles)) ?? []
        let prefix = profile.selection >= 3 ? "subarashikihibieng" : "subarashikihibihd"
        var files: [Int32: URL] = [:]
        for entry in entries where entry.pathExtension.lowercased() == "sud" {
            let stem = entry.deletingPathExtension().lastPathComponent.lowercased()
            guard stem.hasPrefix(prefix), stem.count == prefix.count + 3,
                  let slot = Int32(stem.suffix(3)), (0...999).contains(slot), isRegularFile(entry) else { continue }
            if files[slot] == nil { files[slot] = entry }
        }
        return files
    }

    static func progress(in profile: SaveTransferProfile) -> URL? {
        guard let file = GamePaths.file(named: "BGI.gdb", in: profile.directory), isRegularFile(file) else { return nil }
        return file
    }

    static func recovery(in profile: SaveTransferProfile) -> URL? {
        let file = profile.directory.appendingPathComponent("BGI.gdb.before-import")
        return isRegularFile(file) ? file : nil
    }

    static func importCandidate(_ source: URL, profile: SaveTransferProfile, kind: TransferKind) throws -> TransferFile {
        let accessing = source.startAccessingSecurityScopedResource()
        defer { if accessing { source.stopAccessingSecurityScopedResource() } }
        guard let id = profile.id else { throw TransferError("PC import is unavailable for this profile.") }
        let name = source.lastPathComponent
        let expectedType = kind == .progress ? name.lowercased() == "bgi.gdb" : source.pathExtension.lowercased() == "sud"
        guard expectedType else {
            throw TransferError(kind == .progress ? "Choose the original Windows BGI.gdb file." : "Choose a numbered .sud save file.")
        }
        let size = try source.resourceValues(forKeys: [.fileSizeKey]).fileSize ?? 0
        guard size > 0, size <= 64 * 1024 * 1024 else {
            throw TransferError("Choose a non-empty save or progression file up to 64 MB.")
        }
        let staged = try stage(source)
        let valid = staged.url.path.withCString { path in
            id.withCString { key in name.withCString { SaveTransfer_Validate(path, key, $0) } }
        }
        guard valid == 1 else {
            staged.remove()
            throw TransferError("The file is invalid or cannot be imported into \(profile.displayName).")
        }
        return staged
    }

    static func apply(_ file: TransferFile, profile: SaveTransferProfile, kind: TransferKind, slot: Int32, overwrite: Bool = false) throws -> Int32 {
        guard let id = profile.id else { throw TransferError("PC import is unavailable for this profile.") }
        try FileManager.default.createDirectory(at: profile.directory, withIntermediateDirectories: true)
        let name = file.url.lastPathComponent
        let result = profile.directory.path.withCString { root in
            id.withCString { key in
                file.url.path.withCString { source in
                    if kind == .progress { return SaveTransfer_ReplaceProgress(root, key, source) }
                    return name.withCString { SaveTransfer_ImportSlot(root, key, source, $0, slot, overwrite ? 1 : 0) }
                }
            }
        }
        guard result == 1 || (result == -1 && kind == .save) else {
            throw TransferError("The file could not be imported. Check the edition and available storage.")
        }
        return result
    }

    static func eraseAllProfiles() throws -> String {
        let root = GamePaths.saveProfiles
        let manager = FileManager.default
        if manager.fileExists(atPath: root.path) { try manager.removeItem(at: root) }
        return "Erased saves, progress and settings for every profile."
    }
}

#if !targetEnvironment(macCatalyst)
/// A prepared FVHD installation may include its own Windows saves. Use
/// the existing validated no-replace bridge for progress and numbered slots.
enum IncludedGameSaveTransfer {
    static func importFiles(_ supplied: [URL], language: GameLanguage) -> (imported: Bool, skipped: Bool) {
        guard !supplied.isEmpty else { return (false, false) }
        let profile = SaveTransferProfile(language: language, steamProfile: nil, completed: false)
        guard let id = profile.id else { return (false, true) }
        do { try FileManager.default.createDirectory(at: profile.directory, withIntermediateDirectories: true) }
        catch { return (false, true) }
        var imported = false
        var skipped = false
        for source in supplied {
            let result = profile.directory.path.withCString { root in
                id.withCString { key in
                    source.path.withCString { path in
                        source.lastPathComponent.withCString { SaveTransfer_ImportIncludedFvhd(root, key, path, $0) }
                    }
                }
            }
            if result == 1 { imported = true }
            else { skipped = true }
        }
        return (imported, skipped)
    }

}
#endif

/// Presents the system file picker and performs storage operations for the engine’s page.
@MainActor
final class SaveTransferHost: NSObject, UIDocumentPickerDelegate {
    private weak var model: AppModel?
    private let profile: SaveTransferProfile
    private enum Picker: Sendable {
        case importFile(TransferKind)
        case exportFile(TransferFile)
    }
    private var picker: Picker?
    private var candidate: (file: TransferFile, kind: TransferKind)?
    private var didConfigure = false

    init(profile: SaveTransferProfile, model: AppModel) {
        self.profile = profile
        self.model = model
    }

    deinit {
        candidate?.file.remove()
        if case .exportFile(let file) = picker { file.remove() }
    }

    func poll(in controller: UIViewController) {
        guard controller.viewIfLoaded?.window != nil, controller.presentedViewController == nil else { return }
        if !didConfigure {
            SaveTransferUI_Configure(1, profile.selection)
            didConfigure = true
        }
        var selectedProfile: Int32 = 0
        var slot: Int32 = 0
        let command = SaveTransferUI_TakeRequest(&selectedProfile, &slot)
        guard command != 0 else { return }
        guard selectedProfile == 0 || selectedProfile == profile.selection else {
            finish("Switch to the matching game profile to transfer its saves.")
            return
        }
        switch command {
        case Int32(SAVE_TRANSFER_LIST_SLOTS), Int32(SAVE_TRANSFER_LIST_IMPORT_SLOTS):
            sendSlots()
        case Int32(SAVE_TRANSFER_PICK_SLOT), Int32(SAVE_TRANSFER_PICK_PROGRESS):
            guard profile.id != nil else {
                finish("PC import is unavailable for this profile.")
                return
            }
            candidate?.file.remove()
            candidate = nil
            picker = .importFile(command == Int32(SAVE_TRANSFER_PICK_SLOT) ? .save : .progress)
            show(UIDocumentPickerViewController(forOpeningContentTypes: [.data], asCopy: false), in: controller)
        case Int32(SAVE_TRANSFER_EXPORT_SLOT):
            export(SaveTransferFiles.saves(in: profile)[slot], slotProfile: profile, in: controller)
        case Int32(SAVE_TRANSFER_EXPORT_PROGRESS):
            export(SaveTransferFiles.progress(in: profile), in: controller)
        case Int32(SAVE_TRANSFER_EXPORT_RECOVERY):
            export(SaveTransferFiles.recovery(in: profile), as: "BGI.gdb", in: controller)
        case Int32(SAVE_TRANSFER_ERASE):
            runOffline { try SaveTransferFiles.eraseAllProfiles() }
        case Int32(SAVE_TRANSFER_COMMIT_SLOT), Int32(SAVE_TRANSFER_OVERWRITE_SLOT), Int32(SAVE_TRANSFER_COMMIT_PROGRESS):
            commit(command == Int32(SAVE_TRANSFER_COMMIT_PROGRESS) ? .progress : .save,
                   slot: slot, overwrite: command == Int32(SAVE_TRANSFER_OVERWRITE_SLOT))
        case Int32(SAVE_TRANSFER_CANCEL_IMPORT):
            candidate?.file.remove()
            candidate = nil
            finish()
        default:
            finish("This transfer action could not be opened.")
        }
    }

    private func show(_ documentPicker: UIDocumentPickerViewController, in controller: UIViewController) {
        documentPicker.delegate = self
        documentPicker.isModalInPresentation = true
        controller.present(documentPicker, animated: true)
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let picked = picker else { return }
        picker = nil
        switch picked {
        case .importFile(let kind):
            if let source = urls.first { prepareImport(source, kind: kind) }
            else { finish() }
        case .exportFile(let file):
            file.remove()
            finish(urls.isEmpty ? nil : "Exported \(file.url.lastPathComponent) to Files.")
        }
    }

    func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        if case .exportFile(let file) = picker { file.remove() }
        picker = nil
        finish()
    }

    private func prepareImport(_ source: URL, kind: TransferKind) {
        let profile = self.profile
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                Result { try SaveTransferFiles.importCandidate(source, profile: profile, kind: kind) }
            }.value
            switch result {
            case .success(let file):
                candidate = (file, kind)
                file.url.lastPathComponent.withCString { SaveTransferUI_ImportReady($0) }
            case .failure(let error):
                finish(error.localizedDescription)
            }
        }
    }

    private func sendSlots() {
        let slots = SaveTransferFiles.saves(in: profile).keys.sorted()
        slots.withUnsafeBufferPointer { SaveTransferUI_SetSlots($0.baseAddress, Int32($0.count)) }
    }

    private func commit(_ kind: TransferKind, slot: Int32, overwrite: Bool) {
        guard let staged = candidate, staged.kind == kind else {
            finish("Choose the transfer file again.")
            return
        }
        candidate = nil
        let profile = self.profile
        if kind == .progress {
            runOffline(abandoned: { staged.file.remove() }) {
                defer { staged.file.remove() }
                _ = try SaveTransferFiles.apply(staged.file, profile: profile, kind: kind, slot: slot)
                return "Imported PC progress into \(profile.displayName)."
            }
            return
        }
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                Result { try SaveTransferFiles.apply(staged.file, profile: profile, kind: kind, slot: slot, overwrite: overwrite) }
            }.value
            if case .success(-1) = result {
                candidate = staged
                sendSlots()
                return
            }
            staged.file.remove()
            switch result {
            case .success: SaveTransferUI_SlotImported(slot)
            case .failure(let error): finish(error.localizedDescription)
            }
        }
    }

    private func runOffline(abandoned: () -> Void = {}, _ work: @escaping @Sendable () throws -> String) {
        guard let model, model.stopForSaveTransfer(then: { [weak model] in
            Task {
                let result = await Task.detached(priority: .userInitiated) { Self.run(work) }.value
                model?.finishOfflineSaveTransfer(result)
            }
        }) else {
            abandoned()
            finish("Wait for the game to finish closing and try again.")
            return
        }
    }

    private nonisolated static func run(_ work: () throws -> String) -> String {
        do { return try work() }
        catch { return error.localizedDescription }
    }

    private func export(_ source: URL?, as name: String? = nil,
                        slotProfile: SaveTransferProfile? = nil, in controller: UIViewController) {
        guard let source else {
            finish("There is no file to export for this profile.")
            return
        }
        Task { [weak controller] in
            let result = await Task.detached(priority: .userInitiated) {
                Result { try SaveTransferFiles.stage(source, exportName: name, slotProfile: slotProfile) }
            }.value
            switch result {
            case .success(let file):
                guard let controller, controller.viewIfLoaded?.window != nil,
                      controller.presentedViewController == nil else {
                    file.remove()
                    finish("Files could not be opened. Try exporting again.")
                    return
                }
                picker = .exportFile(file)
                show(UIDocumentPickerViewController(forExporting: [file.url], asCopy: true), in: controller)
            case .failure(let error):
                finish(error.localizedDescription)
            }
        }
    }

    private func finish(_ status: String? = nil) {
        if let status {
            status.withCString { SaveTransferUI_Finish($0) }
        } else {
            SaveTransferUI_Finish(nil)
        }
    }
}
#endif
