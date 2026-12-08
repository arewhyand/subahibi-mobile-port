import Foundation

#if os(iOS) && !targetEnvironment(macCatalyst)
enum GameFolderImport {
    static let folderName = "Imported Game"
    private static let files = FileManager.default
    private static let stagingPrefix = ".subahibi-import-"
    private static var target: URL { GamePaths.documents.appendingPathComponent(folderName, isDirectory: true) }
    private static var previous: URL { GamePaths.documents.appendingPathComponent(".subahibi-previous", isDirectory: true) }

    private struct Resource {
        let source: URL
        let name: String
        let size: Int64?
    }

    typealias Failure = GameImportPlan.Failure

    struct Installed {
        let folder: URL
        let importedSaves: Bool
        let skippedSaves: Bool
    }

    final class Stage {
        private let root: URL
        private var game: URL { root.appendingPathComponent("Game", isDirectory: true) }
        private var saves: URL { root.appendingPathComponent("Supplied Saves", isDirectory: true) }
        var skippedSaves = false

        init(bytes: Int64) throws {
            let margin: Int64 = 32 * 1024 * 1024
            guard bytes >= 0, bytes <= GameImportPlan.byteLimit else { throw Failure.tooLarge }
            let capacity = try? GamePaths.documents.resourceValues(forKeys: [.volumeAvailableCapacityKey])
            if let free = capacity?.volumeAvailableCapacity, Int64(free) < bytes + margin {
                throw Failure.notEnoughSpace
            }
            root = GamePaths.documents.appendingPathComponent(stagingPrefix + UUID().uuidString, isDirectory: true)
            try files.createDirectory(at: root, withIntermediateDirectories: false)
            do { try files.createDirectory(at: game, withIntermediateDirectories: false) }
            catch {
                try? files.removeItem(at: root)
                throw error
            }
        }

        deinit { try? files.removeItem(at: root) }

        func destination(_ path: String) throws -> URL {
            let location: URL
            if let name = GameImportPlan.saveName(path.components(separatedBy: "/")) {
                location = saves.appendingPathComponent(name)
            } else {
                location = game.appendingPathComponent(path)
            }
            try files.createDirectory(at: location.deletingLastPathComponent(), withIntermediateDirectories: true)
            return location
        }

        func promote(checkCancelled: () throws -> Void) throws -> Installed {
            let installation = GamePaths.inspect(game)
            guard installation.ready else { throw Failure.invalid(installation.problems.joined(separator: "\n")) }
            let importLanguage: GameLanguage? = installation.steamSaveProfile == nil &&
                !GamePaths.fileExists(named: "BGI-CHS.exe", in: game)
                ? (installation.english ? .english : .japanese) : nil
            try checkCancelled()
            if files.fileExists(atPath: previous.path) {
                if !files.fileExists(atPath: target.path) { try files.moveItem(at: previous, to: target) }
                else { try files.removeItem(at: previous) }
            }
            if files.fileExists(atPath: target.path) { try files.moveItem(at: target, to: previous) }
            do {
                try files.moveItem(at: game, to: target)
            } catch {
                if files.fileExists(atPath: previous.path) { try? files.moveItem(at: previous, to: target) }
                throw error
            }
            if files.fileExists(atPath: previous.path) { try? files.removeItem(at: previous) }
            let supplied = ((try? children(saves)) ?? []).sorted { $0.lastPathComponent < $1.lastPathComponent }
            var imported = false
            if let importLanguage {
                let result = IncludedGameSaveTransfer.importFiles(supplied, language: importLanguage)
                imported = result.imported
                skippedSaves = skippedSaves || result.skipped
            } else if installation.steamSaveProfile == nil {
                skippedSaves = skippedSaves || !supplied.isEmpty
            }
            return Installed(folder: target, importedSaves: imported, skippedSaves: skippedSaves)
        }
    }

    // A killed process can leave either a complete staged copy or the old
    // installation behind. Only the managed import namespace is recovered.
    static func recover() {
        if files.fileExists(atPath: previous.path) {
            if !files.fileExists(atPath: target.path) {
                try? files.moveItem(at: previous, to: target)
            } else if GamePaths.inspect(target).ready {
                try? files.removeItem(at: previous)
            }
        }
        guard let entries = try? children(GamePaths.documents) else { return }
        for entry in entries where entry.lastPathComponent.hasPrefix(stagingPrefix) {
            let suffix = String(entry.lastPathComponent.dropFirst(stagingPrefix.count))
            if UUID(uuidString: suffix) != nil { try? files.removeItem(at: entry) }
        }
    }

    static func copy(from picked: URL, progress: (Int64, Int64?) -> Void) throws -> Installed {
        let scoped = picked.startAccessingSecurityScopedResource()
        defer { if scoped { picked.stopAccessingSecurityScopedResource() } }
        try Task.checkCancellation()
        try rejectManagedSource(picked)
        let folder = try installationFolder(picked)
        try rejectManagedSource(folder)
        let supplied = try suppliedSaves(folder)
        let resources = try contents(folder) + supplied.resources
        let expected = try resources.compactMap(\.size).reduce(Int64(0)) { sum, size in
            guard size >= 0, size <= GameImportPlan.byteLimit - sum else { throw Failure.tooLarge }
            return sum + size
        }
        let total: Int64? = resources.allSatisfy { $0.size != nil } ? expected : nil
        let stage = try Stage(bytes: expected)
        stage.skippedSaves = supplied.skipped

        var copied: Int64 = 0
        var lastUpdate: TimeInterval = 0
        progress(0, total)
        for resource in resources {
            try Task.checkCancellation()
            let destination = try stage.destination(resource.name)
            let completed = copied
            copied += try copy(resource, to: destination) { bytes in
                let now = ProcessInfo.processInfo.systemUptime
                if now - lastUpdate > 0.20 {
                    lastUpdate = now
                    progress(completed + bytes, total)
                }
            }
        }
        progress(copied, total)
        return try stage.promote { try Task.checkCancellation() }
    }

    static func copyZIP(from picked: URL, progress: (Int64, Int64?) -> Void) throws -> Installed {
        let scoped = picked.startAccessingSecurityScopedResource()
        defer { if scoped { picked.stopAccessingSecurityScopedResource() } }
        try Task.checkCancellation()
        try rejectManagedSource(picked)
        let zip = try GameZIPArchive(picked)
        let plan = try GameImportPlan.inspect(zip.items)
        let stage = try Stage(bytes: plan.bytes)
        stage.skippedSaves = plan.skippedSaves
        var copied: Int64 = 0
        var lastUpdate: TimeInterval = 0
        progress(0, plan.bytes)
        for resource in plan.files {
            try Task.checkCancellation()
            let completed = copied
            try zip.extract(index: resource.index, to: stage.destination(resource.path)) { bytes in
                let now = ProcessInfo.processInfo.systemUptime
                if now - lastUpdate > 0.20 {
                    lastUpdate = now
                    progress(completed + bytes, plan.bytes)
                }
            }
            copied += resource.size
        }
        progress(copied, plan.bytes)
        return try stage.promote { try Task.checkCancellation() }
    }

    private static func rejectManagedSource(_ url: URL) throws {
        let documents = GamePaths.documents.resolvingSymlinksInPath().standardizedFileURL.pathComponents
        let source = url.resolvingSymlinksInPath().standardizedFileURL.pathComponents
        guard source.count > documents.count,
              source.prefix(documents.count).elementsEqual(documents, by: {
                  $0.caseInsensitiveCompare($1) == .orderedSame
              }) else { return }
        let name = source[documents.count].lowercased()
        if name == folderName.lowercased() || name == previous.lastPathComponent || name.hasPrefix(stagingPrefix) {
            throw Failure.invalid("Choose files from your original game folder.")
        }
    }

    private static func children(_ folder: URL) throws -> [URL] {
        try files.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isDirectoryKey, .isSymbolicLinkKey,
                                                                                 .isRegularFileKey, .fileSizeKey])
    }

    private static func installationFolder(_ folder: URL) throws -> URL {
        if GamePaths.isGameFolder(folder) { return folder }
        let candidates = try children(folder).filter {
            guard let values = try? $0.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey]),
                  values.isDirectory == true, values.isSymbolicLink != true else { return false }
            return GamePaths.isGameFolder($0)
        }
        if candidates.count > 1 { throw Failure.severalFolders }
        guard let candidate = candidates.first else { throw Failure.missingFolder }
        return candidate
    }

    private static func suppliedSaves(_ folder: URL) throws -> (resources: [Resource], skipped: Bool) {
        guard GamePaths.fileExists(named: GameImportPlan.fvhdMarker, in: folder) else { return ([], false) }
        var candidates: [String: [URL]] = [:]
        var directories: [URL] = []
        for child in try children(folder) {
            if let name = GameImportPlan.saveName([child.lastPathComponent]) { candidates[name, default: []].append(child) }
            if child.lastPathComponent.caseInsensitiveCompare("UserData") == .orderedSame { directories.append(child) }
        }
        var skipped = directories.count > 1
        if directories.count == 1, let directory = directories.first,
           let values = try? directory.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey]),
           values.isDirectory == true, values.isSymbolicLink != true {
            for child in (try? children(directory)) ?? [] {
                if let name = GameImportPlan.saveName(["UserData", child.lastPathComponent]) {
                    candidates["UserData/" + name, default: []].append(child)
                }
            }
        } else if !directories.isEmpty {
            skipped = true
        }
        if GamePaths.fileExists(named: "BGI-CHS.exe", in: folder) { return ([], skipped || !candidates.isEmpty) }
        var resources: [Resource] = []
        for (name, source) in candidates.sorted(by: { $0.key < $1.key }) {
            guard source.count == 1, let url = source.first,
                  let properties = try? url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey]),
                  properties.isRegularFile == true, properties.isSymbolicLink != true,
                  let size = properties.fileSize, size > 0, Int64(size) <= GameImportPlan.saveByteLimit else {
                skipped = true
                continue
            }
            resources.append(Resource(source: url, name: name, size: Int64(size)))
        }
        return (resources, skipped)
    }

    private static func contents(_ folder: URL) throws -> [Resource] {
        func resource(_ url: URL, name: String) -> Resource? {
            guard let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey]),
                  values.isRegularFile == true, values.isSymbolicLink != true else { return nil }
            return Resource(source: url, name: name, size: values.fileSize.map(Int64.init))
        }
        var result: [Resource] = []
        for file in try children(folder) {
            let name = file.lastPathComponent.lowercased()
            if name == "script" || name == "graphic" {
                let values = try file.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
                guard values.isDirectory == true, values.isSymbolicLink != true,
                      let overrides = GamePaths.file(named: "CVTD", in: file) else { continue }
                let overrideValues = try overrides.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
                guard overrideValues.isDirectory == true, overrideValues.isSymbolicLink != true else { continue }
                let prefix = name == "script" ? "Script/CVTD" : "Graphic/CVTD"
                result += try children(overrides).compactMap { resource($0, name: "\(prefix)/\($0.lastPathComponent)") }
            } else if name.hasSuffix(".arc") || ["ipl._bp", "extra"].contains(name) {
                if let item = resource(file, name: name) { result.append(item) }
            } else if name == "bgi-chs.exe", let item = resource(file, name: "BGI-CHS.exe") {
                result.append(item)
            }
        }
        let fonts = [("msgothic.ttc", ["msgothic.ttc"]), ("MS-Gothic.ttf", ["MS-Gothic.ttf"]),
                     ("consola.ttf", ["consola.ttf", "Consolas.ttf"]), ("font.ttf", ["font.ttf"])]
        for (name, aliases) in fonts {
            if let file = GamePaths.fontFile(named: aliases, in: folder),
               let item = resource(file, name: name) {
                result.append(item)
            }
        }
        return result
    }

    private static func copy(_ resource: Resource, to destination: URL, progress: (Int64) -> Void) throws -> Int64 {
        guard !files.fileExists(atPath: destination.path), files.createFile(atPath: destination.path, contents: nil) else {
            throw Failure.incomplete(resource.name)
        }
        let input = try FileHandle(forReadingFrom: resource.source)
        defer { try? input.close() }
        let output = try FileHandle(forWritingTo: destination)
        defer { try? output.close() }
        var copied: Int64 = 0
        while let chunk = try input.read(upToCount: 256 * 1024), !chunk.isEmpty {
            try Task.checkCancellation()
            if let expected = resource.size, Int64(chunk.count) > expected - copied {
                throw Failure.incomplete(resource.name)
            }
            try output.write(contentsOf: chunk)
            copied += Int64(chunk.count)
            progress(copied)
        }
        try output.synchronize()
        if let expected = resource.size, copied != expected { throw Failure.incomplete(resource.name) }
        return copied
    }
}
#endif
