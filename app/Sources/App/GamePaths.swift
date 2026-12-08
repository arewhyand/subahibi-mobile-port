import Foundation

/// Where the port keeps the player's files on each platform.
///
/// * iPhone, iPad, Vision Pro: the game folder is copied into the app's
///   Documents (Finder file sharing, the Files app, AirDrop) or sent over
///   the local network; saves and the unpacked Chinese patch live in
///   Application Support, out of the user's way.
/// * Apple TV has no user-visible documents and lets an app write only to
///   Caches and tmp: the game files, the unpacked patch and the saves all
///   live in Caches, which tvOS may purge when its disk runs low (the
///   launcher then asks for the files again).
enum GamePaths {
    static let fileManager = FileManager.default
    private static let bootArchives = ["sysprg.arc", "sysgrp.arc", "system.arc", "data01000.arc"]
    private static let fvhdArchives: [String] = {
        var names: [String] = []
        while let name = Subahibi_FvhdArchiveName(UInt32(names.count)) {
            names.append(String(cString: name))
        }
        return names
    }()

    struct Installation {
        var english = false
        var steamSaveProfile: String?
        var steamFull = false
        var problems: [String] = []
        var missingBonusFiles: [String] = []

        var ready: Bool { problems.isEmpty }
    }

    static var documents: URL {
        fileManager.urls(for: .documentDirectory, in: .userDomainMask)[0]
    }

    static var applicationSupport: URL {
        var url = fileManager.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        #if targetEnvironment(macCatalyst)
        // a Mac application is not in a container: keep to a folder of its own
        url = url.appendingPathComponent("Subahibi", isDirectory: true)
        #endif
        try? fileManager.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    /// The game folder the player picked (the Mac reads the game where it is
    /// installed rather than a copy); nil when none was chosen.
    static var chosenGameFolder: URL? {
        get {
            guard let path = UserDefaults.standard.string(forKey: "gameFolderPath") else { return nil }
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        set { UserDefaults.standard.set(newValue?.path, forKey: "gameFolderPath") }
    }

    static var caches: URL {
        fileManager.urls(for: .cachesDirectory, in: .userDomainMask)[0]
    }

    /// The folder files sent over the network are written to.
    static var transferTarget: URL {
        #if os(tvOS)
        let url = caches.appendingPathComponent("Game", isDirectory: true)
        #elseif targetEnvironment(macCatalyst)
        let url = applicationSupport.appendingPathComponent("Game", isDirectory: true)
        #else
        let url = documents.appendingPathComponent("Game", isDirectory: true)
        #endif
        try? fileManager.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    static var saveProfiles: URL {
        #if os(tvOS)
        // tvOS lets an app write only to Caches and tmp
        let base = caches
        #else
        let base = applicationSupport
        #endif
        return base.appendingPathComponent("Saves", isDirectory: true)
    }

    /// Saves and the global database, one folder per language: the Chinese
    /// patch's saves hold GBK text and cannot be shared with the original's.
    static func saves(for language: GameLanguage, completed: Bool = false, steamProfile: String? = nil) -> URL {
        let profile = steamProfile ?? (completed ? "en-completed" : language.rawValue)
        return saveProfiles.appendingPathComponent(profile, isDirectory: true)
    }

    static var hasCompletedProfile: Bool {
        fileManager.fileExists(atPath: completedDatabase.path)
    }

    private static var completedDatabase: URL {
        saves(for: .english, completed: true).appendingPathComponent("BGI.gdb")
    }

    static func importCompletedProfile(from source: URL) throws {
        let database = completedDatabase
        if hasCompletedProfile { throw ImportError.profileExists }
        guard source.lastPathComponent.caseInsensitiveCompare("BGI.gdb") == .orderedSame else {
            throw ImportError.invalidDatabase
        }
        let accessing = source.startAccessingSecurityScopedResource()
        defer { if accessing { source.stopAccessingSecurityScopedResource() } }
        let limit = 64 * 1024 * 1024
        guard let size = regularSize(source), size >= 32, size <= limit else { throw ImportError.invalidDatabase }
        let input = try FileHandle(forReadingFrom: source)
        defer { try? input.close() }
        guard let data = try input.read(upToCount: size + 1), data.count == size else {
            throw ImportError.invalidDatabase
        }
        let valid = data.withUnsafeBytes { (buffer: UnsafeRawBufferPointer) -> Bool in
            guard let bytes = buffer.bindMemory(to: UInt8.self).baseAddress else { return false }
            return GlobalDB_ValidateFvhdImport(bytes, UInt32(buffer.count)) == 1
        }
        guard valid else { throw ImportError.invalidDatabase }
        let directory = database.deletingLastPathComponent()
        try fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
        let staged = directory.appendingPathComponent(".import-\(UUID().uuidString)")
        defer { try? fileManager.removeItem(at: staged) }
        try data.write(to: staged, options: .atomic)
        // Move within the same directory. FileManager rejects an existing destination.
        try fileManager.moveItem(at: staged, to: database)
    }

    private enum ImportError: LocalizedError {
        case invalidDatabase
        case profileExists

        var errorDescription: String? {
            switch self {
            case .invalidDatabase:
                return "Choose an intact Windows FVHD BGI.gdb progression file."
            case .profileExists:
                return "A completed profile is already installed."
            }
        }
    }

    /// The unpacked files of BGI-CHS.exe.
    static var chineseOverlay: URL {
        #if os(tvOS)
        caches.appendingPathComponent("CHS", isDirectory: true)
        #else
        applicationSupport.appendingPathComponent("CHS", isDirectory: true)
        #endif
    }

    /// Find a game folder, including a partially copied installation so the
    /// launcher can tell the player which files it still needs.
    static func findGameFolder() -> URL? {
        if let chosen = chosenGameFolder, isGameFolder(chosen) { return chosen }
        return gameFolderCandidates().first(where: isGameFolder)
    }

    private static func gameFolderCandidates() -> [URL] {
        var roots = [transferTarget]
        #if !os(tvOS) && !targetEnvironment(macCatalyst)
        roots.append(documents) // on a Mac, Documents is the user's own: not searched
        #endif
        return roots.flatMap { root in
            let children = (try? fileManager.contentsOfDirectory(at: root, includingPropertiesForKeys: [.isDirectoryKey],
                                                                 options: [.skipsHiddenFiles])) ?? []
            let folders = children.filter { (try? $0.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true }
            return [root] + folders.sorted { $0.lastPathComponent < $1.lastPathComponent }
        }
    }

    #if os(iOS) && !targetEnvironment(macCatalyst)
    struct InstalledGameFolder: Identifiable {
        /// A path relative to Documents survives an update that moves the app container.
        let id: String
        let url: URL

        var label: String { id.isEmpty ? "Subahibi folder" : id }
    }

    static var selectedInstalledGameFolder: String? {
        get { UserDefaults.standard.string(forKey: "installedGameFolder") }
        set { UserDefaults.standard.set(newValue, forKey: "installedGameFolder") }
    }

    static func installedGameFolders() -> [InstalledGameFolder] {
        let root = documents.standardizedFileURL.resolvingSymlinksInPath().pathComponents
        var seen = Set<String>()
        return gameFolderCandidates().compactMap { candidate in
            let folder = candidate.standardizedFileURL.resolvingSymlinksInPath()
            guard folder.pathComponents.starts(with: root), seen.insert(folder.path).inserted,
                  isGameFolder(folder) else { return nil }
            let relative = folder.pathComponents.dropFirst(root.count).joined(separator: "/")
            return InstalledGameFolder(id: relative, url: folder)
        }
    }
    #endif

    static func isGameFolder(_ url: URL) -> Bool {
        (bootArchives + ["ipl._bp"]).contains {
            fileExists(named: $0, in: url)
        }
    }

    static func inspect(_ folder: URL) -> Installation {
        let missingBootstrap = bootArchives.filter { (regularSize(file(named: $0, in: folder)) ?? 0) == 0 }
        if !missingBootstrap.isEmpty {
            return Installation(problems: ["Missing or empty archives. \(missingBootstrap.joined(separator: ", "))"])
        }
        let steam = folder.path.withCString { Subahibi_InspectSteam($0) }
        if steam == SUBAHIBI_STEAM_INCOMPLETE {
            return Installation(problems: ["Steam archives are incomplete or the Full Content Patch is partially applied."])
        }
        if let profile = Subahibi_SteamSaveProfile(steam) {
            return Installation(english: true, steamSaveProfile: String(cString: profile),
                                steamFull: steam == SUBAHIBI_STEAM_FULL)
        }
        guard folder.path.withCString({ Subahibi_HasKnownFvhdBootstrap($0) }) != 0 else {
            return Installation(problems: ["This installation could not be identified. Check that the game files are intact."])
        }
        let scripts = file(named: "Script", in: folder).flatMap { file(named: "CVTD", in: $0) }
        let graphics = file(named: "Graphic", in: folder).flatMap { file(named: "CVTD", in: $0) }
        let bootstrap = file(named: "ipl._bp", in: folder)
        let bootCode = bootstrap.flatMap(readBootstrap)
        let englishBootstrap = bootCode?.range(of: Data("CVTD".utf8)) != nil
        var result = Installation()
        result.english = englishBootstrap || scripts != nil || graphics != nil
        if !result.english && (bootstrap != nil || file(named: "extra", in: folder) != nil) {
            return Installation(problems: ["This Japanese installation includes an unrecognized loose patch. Choose the original archive folder."])
        }
        let required = bootArchives + fvhdArchives
        var missing: [String] = []
        var damaged: [String] = []
        for name in required {
            if let archive = file(named: name, in: folder) {
                if !archiveIsReadable(archive, requireArc20: true) { damaged.append(name) }
            } else {
                missing.append(name)
            }
        }
        if result.english {
            if bootstrap == nil {
                missing.append("ipl._bp")
            } else if !englishBootstrap {
                result.problems.append("ipl._bp is incomplete or does not select the FVHD overrides.")
            }
            if !startsWith("BurikoCompiledSc", file: scripts.flatMap({ file(named: "1-2_0000", in: $0) })) {
                missing.append("Script/CVTD/1-2_0000")
            }
            if !startsWith("CompressedBG___", file: graphics.flatMap({ file(named: "SGTitle000000", in: $0) })) {
                missing.append("Graphic/CVTD/SGTitle000000")
            }
            if !startsWith("BurikoCompiledSc", file: file(named: "extra", in: folder)) {
                result.missingBonusFiles.append("extra")
            }
            for name in ["8-1_extra_01-1", "8-1_extra_01-2"] {
                if !startsWith("CompressedBG___", file: graphics.flatMap({ file(named: name, in: $0) })) {
                    result.missingBonusFiles.append("Graphic/CVTD/\(name)")
                }
            }
        }
        if !missing.isEmpty { result.problems.append("Missing or empty: \(missing.joined(separator: ", "))") }
        if !damaged.isEmpty { result.problems.append("Incomplete or incompatible archives: \(damaged.joined(separator: ", "))") }
        return result
    }

    private static func regularSize(_ url: URL?) -> Int? {
        guard let url, let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]),
              values.isRegularFile == true else { return nil }
        return values.fileSize
    }

    private static func startsWith(_ signature: String, file url: URL?) -> Bool {
        guard let url, regularSize(url) ?? 0 > 0, let input = try? FileHandle(forReadingFrom: url) else {
            return false
        }
        defer { try? input.close() }
        return (try? input.read(upToCount: signature.utf8.count)) == Data(signature.utf8)
    }

    private static func readBootstrap(_ url: URL) -> Data? {
        guard let size = regularSize(url), size > 16, size <= 1024 * 1024,
              let data = try? Data(contentsOf: url), data.count == size,
              littleEndian(in: data, at: 0) == 16 else { return nil }
        let codeSize = Int(littleEndian(in: data, at: 4))
        guard codeSize > 0, codeSize <= size - 16 else { return nil }
        return data
    }

    private static func archiveIsReadable(_ url: URL, requireArc20: Bool) -> Bool {
        guard let size = regularSize(url), let input = try? FileHandle(forReadingFrom: url) else { return false }
        defer { try? input.close() }
        guard let header = try? input.read(upToCount: 16), header.count == 16 else { return false }
        let arc20 = header.prefix(12) == Data("BURIKO ARC20".utf8)
        guard arc20 || (!requireArc20 && header.prefix(12) == Data("PackFile    ".utf8)) else { return false }
        let entrySize = arc20 ? 128 : 32
        let nameSize = arc20 ? 96 : 16
        let count = Int(littleEndian(in: header, at: 12))
        let indexSize = count * entrySize
        // These installations have thousands of entries at most. Bound the read
        // before trusting the file's index count.
        guard count > 0, indexSize <= 8 * 1024 * 1024, size >= 16 + indexSize,
              let entries = try? input.read(upToCount: indexSize), entries.count == indexSize else { return false }
        let payload = size - 16 - indexSize
        for position in stride(from: nameSize, to: indexSize, by: entrySize) {
            let offset = Int(littleEndian(in: entries, at: position))
            let length = Int(littleEndian(in: entries, at: position + 4))
            if offset + length > payload { return false }
        }
        return true
    }

    private static func littleEndian(in data: Data, at offset: Int) -> UInt32 {
        UInt32(data[offset]) | UInt32(data[offset + 1]) << 8 |
            UInt32(data[offset + 2]) << 16 | UInt32(data[offset + 3]) << 24
    }

    /// The file of that name in the folder, the case of the name aside (the
    /// game was made for a case-insensitive file system).
    static func file(named name: String, in folder: URL) -> URL? {
        let direct = folder.appendingPathComponent(name)
        if fileManager.fileExists(atPath: direct.path) { return direct }
        let entries = (try? fileManager.contentsOfDirectory(atPath: folder.path)) ?? []
        if let match = entries.first(where: { $0.caseInsensitiveCompare(name) == .orderedSame }) {
            return folder.appendingPathComponent(match)
        }
        return nil
    }

    static func fontFile(named names: [String], in folder: URL) -> URL? {
        var locations = [folder]
        if let fonts = file(named: "fonts", in: folder) { locations.append(fonts) }
        for location in locations {
            for name in names {
                guard let candidate = file(named: name, in: location),
                      let values = try? candidate.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]),
                      values.isRegularFile == true, (values.fileSize ?? 0) > 0 else { continue }
                return candidate
            }
        }
        return nil
    }

    static func fileExists(named name: String, in folder: URL) -> Bool {
        file(named: name, in: folder) != nil
    }
}

enum GameLanguage: String, CaseIterable, Identifiable {
    case english = "en"
    case japanese = "ja"
    case chinese = "zh"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .english: return "English"
        case .japanese: return "日本語（原版）"
        case .chinese: return "简体中文（汉化补丁）"
        }
    }
}
