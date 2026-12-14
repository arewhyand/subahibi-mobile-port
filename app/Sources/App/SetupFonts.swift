import Foundation
import CoreText

enum SetupFonts {
    enum Role: String {
        case dialogue
        case saveDates

        var label: String { self == .dialogue ? "Dialogue font" : "Save dates font" }
        var legacyNames: [String] {
            switch self {
            case .dialogue: return ["msgothic.ttc", "MS-Gothic.ttf"]
            case .saveDates: return ["consola.ttf", "Consolas.ttf"]
            }
        }

        var key: String { "setupFont." + rawValue }
    }

    private static let deviceKey = "setupFont.skipGameFonts"
    private static let maximumSize = 64 * 1024 * 1024

    private static var folder: URL {
        GamePaths.applicationSupport.appendingPathComponent("SetupFonts", isDirectory: true)
    }

    static func imported(_ role: Role) -> URL? {
        guard let filename = UserDefaults.standard.string(forKey: role.key) else { return nil }
        let url = folder.appendingPathComponent(filename)
        return FileManager.default.fileExists(atPath: url.path) ? url : nil
    }

    static func gameFont(_ role: Role, in game: URL) -> URL? {
        guard !UserDefaults.standard.bool(forKey: deviceKey) else { return nil }
        return GamePaths.fontFile(named: role.legacyNames, in: game)
    }

    static func resolved(_ role: Role, in game: URL) -> URL? {
        imported(role) ?? gameFont(role, in: game)
    }

    private static var bundledDialogue: URL? {
        #if os(iOS) && !targetEnvironment(macCatalyst)
        guard !UserDefaults.standard.bool(forKey: deviceKey) else { return nil }
        return Bundle.main.url(forResource: "ipag", withExtension: "ttf")
        #else
        return nil
        #endif
    }

    static func dialogue(in game: URL) -> (url: URL?, bundled: Bool) {
        if let override = imported(.dialogue) { return (override, false) }
        if let bundled = bundledDialogue { return (bundled, true) }
        return (gameFont(.dialogue, in: game), false)
    }

    static func status(_ role: Role, in game: URL) -> String {
        if imported(role) != nil { return "Imported font" }
        if role == .dialogue && bundledDialogue != nil { return "IPA Gothic" }
        return gameFont(role, in: game) == nil ? "Device font" : "From game files"
    }

    static func save(_ source: URL, as role: Role) throws {
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        let ext = source.pathExtension.lowercased()
        guard ["ttf", "otf", "ttc"].contains(ext) else { throw ImportError.invalid }
        let storage = folder
        try FileManager.default.createDirectory(at: storage, withIntermediateDirectories: true)
        let destination = storage.appendingPathComponent(role.rawValue + "-" + UUID().uuidString)
            .appendingPathExtension(ext)
        var coordinationError: NSError?
        var copyError: Error?
        NSFileCoordinator().coordinate(readingItemAt: source, options: [], error: &coordinationError) { file in
            do {
                let attributes = try file.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey])
                guard attributes.isRegularFile == true, let size = attributes.fileSize, size > 0 else {
                    throw ImportError.invalid
                }
                guard size <= maximumSize else { throw ImportError.tooLarge }
                try FileManager.default.copyItem(at: file, to: destination)
                guard let descriptors = CTFontManagerCreateFontDescriptorsFromURL(destination as CFURL)
                        as? [CTFontDescriptor], let first = descriptors.first else { throw ImportError.invalid }
                let font = CTFontCreateWithFontDescriptor(first, 12, nil)
                let sample = Array((role == .saveDates ? "0123456789:/-" : "A0").utf16)
                var glyphs = [CGGlyph](repeating: 0, count: sample.count)
                guard CTFontGetUnitsPerEm(font) > 0,
                      CTFontGetGlyphsForCharacters(font, sample, &glyphs, sample.count),
                      glyphs.allSatisfy({ $0 != 0 }) else { throw ImportError.invalid }
            } catch {
                copyError = error
            }
        }
        if let error = (coordinationError as Error?) ?? copyError {
            try? FileManager.default.removeItem(at: destination)
            throw error
        }
        let previous = imported(role)
        UserDefaults.standard.set(destination.lastPathComponent, forKey: role.key)
        if let previous { try? FileManager.default.removeItem(at: previous) }
    }

    static func reset(useDeviceFonts: Bool) {
        UserDefaults.standard.set(useDeviceFonts, forKey: deviceKey)
        for role in [Role.dialogue, .saveDates] {
            let old = imported(role)
            UserDefaults.standard.removeObject(forKey: role.key)
            if let old { try? FileManager.default.removeItem(at: old) }
        }
    }

    private enum ImportError: LocalizedError {
        case invalid, tooLarge

        var errorDescription: String? {
            switch self {
            case .invalid: return "Choose a readable TrueType, OpenType, or TrueType Collection font."
            case .tooLarge: return "Choose a font file under 64 MB."
            }
        }
    }
}
