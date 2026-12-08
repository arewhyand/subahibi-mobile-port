import Foundation

enum GameImportPlan {
    static let fileLimit = 20_000
    static let byteLimit: Int64 = 48 * 1024 * 1024 * 1024
    static let saveByteLimit: Int64 = 64 * 1024 * 1024
    static let fvhdMarker = "data01801.arc"
    private static let bootArchives: Set<String> = ["system.arc", "sysprg.arc", "sysgrp.arc", "data01000.arc"]

    struct Item {
        let index: Int
        let path: String
        let size: Int64
        var directory = false
    }

    struct Plan {
        let files: [Item]
        let bytes: Int64
        let edition: String
        let skippedSaves: Bool
    }

    enum Failure: LocalizedError {
        case missingFolder, severalFolders, notEnoughSpace, incomplete(String), invalid(String)
        case invalidPath, duplicatePath, tooLarge, invalidZIP, localZIP, linkedFile

        var errorDescription: String? {
            switch self {
            case .missingFolder: return "Choose the game installation folder containing system.arc and sysprg.arc."
            case .severalFolders: return "More than one installation was found. Choose the folder for the edition you want."
            case .notEnoughSpace: return "There is not enough free storage to copy this installation."
            case .incomplete(let name): return "The copy of \(name) could not be completed."
            case .invalid(let message): return message
            case .invalidPath: return "A game file has an unsupported path."
            case .duplicatePath: return "Game files have duplicate names or conflicting capitalization."
            case .tooLarge: return "The installation contains too many files or exceeds the size limit."
            case .invalidZIP: return "The ZIP is incomplete or uses an unsupported format."
            case .localZIP: return "Download the ZIP to your device and select the local copy."
            case .linkedFile: return "A game ZIP cannot contain linked files."
            }
        }
    }

    static func components(_ raw: String, directory: Bool) throws -> [String] {
        // ZIPs created on Windows sometimes use backslashes. Treat them
        // as separators before checking for absolute paths or traversal.
        var path = raw.replacingOccurrences(of: "\\", with: "/")
        if directory && path.hasSuffix("/") { path.removeLast() }
        let parts = path.split(separator: "/", omittingEmptySubsequences: false)
        let reserved = CharacterSet(charactersIn: "<>:\"|?*")
        guard path.utf8.count <= 1024, parts.count <= 16, parts.allSatisfy({ part in
            !part.isEmpty && part.utf8.count <= 255 && part != "." && part != ".." &&
                !part.hasSuffix(" ") && !part.hasSuffix(".") &&
                part.unicodeScalars.allSatisfy { !CharacterSet.controlCharacters.contains($0) && !reserved.contains($0) }
        }) else { throw Failure.invalidPath }
        return parts.map(String.init)
    }

    private static func key(_ path: String) -> String {
        path.precomposedStringWithCanonicalMapping.lowercased()
    }

    static func inspect(_ entries: [Item]) throws -> Plan {
        guard !entries.isEmpty, entries.count <= fileLimit else { throw Failure.tooLarge }
        var files = Set<String>()
        var directories: [String: String] = [:]
        var explicitDirectories = Set<String>()
        var roots: [String: Set<String>] = [:]
        var paths: [[String]] = []
        var expanded: Int64 = 0
        for item in entries {
            let parts = try components(item.path, directory: item.directory)
            let path = parts.joined(separator: "/")
            let folded = key(path)
            guard item.size >= 0, item.size <= byteLimit - expanded else { throw Failure.tooLarge }
            expanded += item.size
            let parentCount = item.directory ? parts.count : parts.count - 1
            for depth in 1..<(parentCount + 1) {
                let name = parts.prefix(depth).joined(separator: "/")
                let directory = key(name)
                guard !files.contains(directory), directories[directory] == nil || directories[directory] == name else {
                    throw Failure.duplicatePath
                }
                directories[directory] = name
            }
            if item.directory {
                guard explicitDirectories.insert(folded).inserted else { throw Failure.duplicatePath }
            } else {
                guard directories[folded] == nil, files.insert(folded).inserted else { throw Failure.duplicatePath }
                let leaf = key(parts[parts.count - 1])
                if item.size > 0 && bootArchives.contains(leaf) {
                    roots[key(parts.dropLast().joined(separator: "/")), default: []].insert(leaf)
                }
            }
            paths.append(parts)
        }
        let candidates = roots.filter { $0.value == bootArchives }.map(\.key)
        guard candidates.count <= 1 else { throw Failure.severalFolders }
        guard let root = candidates.first else { throw Failure.missingFolder }
        let depth = root.isEmpty ? 0 : root.split(separator: "/").count
        var selected: [Item] = []
        var destinations = Set<String>()
        var total: Int64 = 0
        var sized: [String: Int64] = [:]
        var suppliedSaves: [Item] = []
        var skippedSaves = false
        // Prefer a root font to a backup in fonts/, then the original
        // Consolas filename to its alias. Both can legitimately be present.
        var optionalFonts: [String: (Int, Item)] = [:]
        for (item, parts) in zip(entries, paths) where !item.directory && parts.count > depth {
            guard key(parts.prefix(depth).joined(separator: "/")) == root else { continue }
            let relative = Array(parts.dropFirst(depth))
            if let save = saveName(relative) {
                suppliedSaves.append(Item(index: item.index, path: relative.count == 1 ? save : "UserData/" + save,
                                          size: item.size))
                continue
            }
            guard let destination = resourceName(relative) else { continue }
            let keyName = key(destination)
            let target = Item(index: item.index, path: destination, size: item.size)
            if !destination.contains("/") && (keyName.hasSuffix(".ttf") || keyName.hasSuffix(".ttc")) {
                guard item.size > 0 else { continue }
                let priority = relative.count * 2 + (key(relative.last ?? "") == "consolas.ttf" ? 1 : 0)
                if optionalFonts[keyName].map({ $0.0 > priority }) ?? true {
                    optionalFonts[keyName] = (priority, target)
                }
                continue
            }
            guard destinations.insert(keyName).inserted else { throw Failure.duplicatePath }
            total += item.size
            sized[keyName] = item.size
            selected.append(target)
        }
        for font in optionalFonts.values.sorted(by: { $0.1.index < $1.1.index }) {
            total += font.1.size
            selected.append(font.1)
        }
        if sized[fvhdMarker] != nil && sized["bgi-chs.exe"] == nil {
            for save in suppliedSaves {
                if save.size > 0 && save.size <= saveByteLimit {
                    selected.append(save)
                    total += save.size
                } else {
                    skippedSaves = true
                }
            }
        } else if sized[fvhdMarker] != nil {
            skippedSaves = !suppliedSaves.isEmpty
        }
        let overrides = sized["ipl._bp"] != nil || destinations.contains { $0.hasPrefix("script/cvtd/") || $0.hasPrefix("graphic/cvtd/") }
        let edition: String
        if overrides {
            edition = "English FVHD"
        } else if sized[fvhdMarker] != nil {
            edition = "Japanese Full Voice HD"
        } else {
            switch sized["data01101.arc"] {
            case 223_730?: edition = "English Steam with Full Content Patch"
            case 223_601?: edition = "English Steam"
            default: edition = "SubaHibi game files"
            }
        }
        return Plan(files: selected, bytes: total, edition: edition, skippedSaves: skippedSaves)
    }

    static func saveName(_ path: [String]) -> String? {
        if path.count == 1 && key(path[0]) == "bgi.gdb" { return "BGI.gdb" }
        guard path.count == 2, key(path[0]) == "userdata" else { return nil }
        let leaf = key(path[1])
        let prefix = "subarashikihibihd"
        guard leaf.hasPrefix(prefix), leaf.hasSuffix(".sud"), leaf.utf8.count == prefix.utf8.count + 7 else { return nil }
        let digits = leaf.utf8.dropFirst(prefix.utf8.count).prefix(3)
        guard digits.allSatisfy({ (48...57).contains($0) }) else { return nil }
        return "SubarashikihibiHD" + String(decoding: digits, as: UTF8.self) + ".sud"
    }

    private static func resourceName(_ path: [String]) -> String? {
        guard !path.contains(where: { $0.hasPrefix(".") || key($0) == "__macosx" }) else { return nil }
        let names = path.map(key)
        if names.count == 3 && names[1] == "cvtd" {
            switch names[0] {
            case "script": return "Script/CVTD/\(path[2])"
            case "graphic": return "Graphic/CVTD/\(path[2])"
            default: return nil
            }
        }
        guard let name = names.last else { return nil }
        if names.count == 1 {
            if name.hasSuffix(".arc") || name == "ipl._bp" || name == "extra" { return name }
            if name == "bgi-chs.exe" { return "BGI-CHS.exe" }
        }
        guard names.count == 1 || (names.count == 2 && names[0] == "fonts") else { return nil }
        switch name {
        case "msgothic.ttc", "font.ttf": return name
        case "ms-gothic.ttf": return "MS-Gothic.ttf"
        case "consola.ttf", "consolas.ttf": return "consola.ttf"
        default: return nil
        }
    }
}
